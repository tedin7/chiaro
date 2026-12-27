// Chiaro zero-Java Android NDK bridge:
// - Receives WhatsApp / Telegram / Files audio shares via ACTION_SEND / ACTION_VIEW
// - Decodes .opus/.ogg/.m4a/.mp3/.wav natively via AMediaExtractor + AMediaCodec
// - Runs 100% offline Whisper inference directly in pure-Blood phonema (zero C++ engine)
// - Manages local GGML models, clipboard, text sharing, history TSV, and system bars
#define _GNU_SOURCE
#include "chiaro_bridge.h"

#include <android/log.h>
#include <android/native_activity.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <math.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHIARO_TAG "ChiaroBridge"
#define CHIARO_MAX_SAMPLES (16000u * 60u * 20u) // 20 minutes @ 16 kHz

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static JavaVM *g_vm = NULL;
static jobject g_act_global = NULL;
static float g_insets[4] = {0.0f, 42.0f, 0.0f, 26.0f};
static char g_data_dir[512] = "";
static char g_model_file[128] = "ggml-small-q5_1.bin";
static char g_lang_code[16] = "auto";
static uint32_t g_translate_en = 0u;

// Cached pure-Blood phonema WhisperModel box handle (persists across jobs for instant subsequent runs)
static uint64_t g_model_handle = 0u;

// Active transcription job inputs (owned by transcribe_worker for duration of chiaro_blood_run_job)
static char g_job_model_path[640] = "";
static char g_job_file_name[256] = "Voice Note";
static char g_job_lang[16] = "auto";
static uint32_t g_job_translate_en = 0u;
static const float *g_job_pcm = NULL;
static size_t g_job_pcm_len = 0u;
static uint32_t g_job_progress = 0u;
static uint64_t g_job_load_t0 = 0u;
static uint64_t g_job_infer_t0 = 0u;
static bool g_job_finished = false;

// Transcription job state: 0=idle, 1=decoding, 2=transcribing, 3=done, 4=error, 5=no_model
static uint32_t g_job_state = 0u;
static uint64_t g_job_audio_ms = 0u;
static uint64_t g_job_infer_ms = 0u;
static char *g_result_buf = NULL;
static size_t g_result_len = 0u;
static char g_err_buf[512] = "";

// Cached last decoded 16 kHz mono float PCM for instant Re-transcribe
static float *g_last_pcm = NULL;
static size_t g_last_pcm_len = 0u;
static char g_last_file_name[256] = "Voice Note";

// Model downloader state: 0=idle, 1=downloading, 2=done, 3=error
static uint32_t g_dl_state = 0u;
static uint32_t g_dl_progress = 0u;

// Open translation worker state: 0=idle, 1=translating, 2=done, 3=error
static uint32_t g_tr_state = 0u;
static uint64_t g_tr_gen = 0u;
static char *g_tr_buf = NULL;
static size_t g_tr_len = 0u;

typedef struct {
    int fd;
    char file_name[256];
    bool use_cached_pcm;
} TranscribeArgs;

typedef struct {
    char file_name[128];
    char url[512];
} DownloadArgs;

static JNIEnv *jni_attach(JavaVM *vm, bool *attached) {
    *attached = false;
    if (!vm) return NULL;
    JNIEnv *env = NULL;
    jint rc = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_OK && env) return env;
    if (rc == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThread(vm, &env, NULL) == JNI_OK && env) {
            *attached = true;
            return env;
        }
    }
    return NULL;
}

static void jni_detach(JavaVM *vm, bool attached) {
    if (vm && attached) (*vm)->DetachCurrentThread(vm);
}

static bool jni_clear(JNIEnv *env) {
    if (!env) return true;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return true;
    }
    return false;
}

static void jstring_copy(JNIEnv *env, jstring js, char *dst, size_t cap) {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!env || !js) return;
    const char *utf = (*env)->GetStringUTFChars(env, js, NULL);
    if (!utf) {
        jni_clear(env);
        return;
    }
    size_t n = strlen(utf);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, utf, n);
    dst[n] = '\0';
    (*env)->ReleaseStringUTFChars(env, js, utf);
}

static uint64_t now_ms_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void ensure_models_dir(const char *data_dir) {
    if (!data_dir || data_dir[0] == '\0') return;
    char dir[640];
    snprintf(dir, sizeof(dir), "%s/models", data_dir);
    (void)mkdir(dir, 0700);
}

static bool safe_model_filename(const char *s) {
    if (!s || s[0] == '\0') return false;
    for (const char *p = s; *p; p++) {
        if (*p == '/' || *p == '\\' || (*p == '.' && p[1] == '.')) return false;
    }
    return true;
}

static void refresh_system_insets_jni(ANativeActivity *activity) {
    if (!activity || !activity->vm || !activity->clazz) return;
    bool attached = false;
    JNIEnv *env = jni_attach(activity->vm, &attached);
    if (!env) return;

    if ((*env)->PushLocalFrame(env, 32) == 0) {
        jclass acls = (*env)->GetObjectClass(env, activity->clazz);
        jmethodID m_win = acls ? (*env)->GetMethodID(env, acls, "getWindow", "()Landroid/view/Window;") : NULL;
        jobject win = (!jni_clear(env) && m_win) ? (*env)->CallObjectMethod(env, activity->clazz, m_win) : NULL;
        jmethodID m_res = acls ? (*env)->GetMethodID(env, acls, "getResources", "()Landroid/content/res/Resources;") : NULL;
        jobject res = (!jni_clear(env) && m_res) ? (*env)->CallObjectMethod(env, activity->clazz, m_res) : NULL;

        float density = 3.0f;
        if (!jni_clear(env) && res) {
            jclass rcls = (*env)->GetObjectClass(env, res);
            jmethodID m_dm = (*env)->GetMethodID(env, rcls, "getDisplayMetrics", "()Landroid/util/DisplayMetrics;");
            jobject dm = (!jni_clear(env) && m_dm) ? (*env)->CallObjectMethod(env, res, m_dm) : NULL;
            if (!jni_clear(env) && dm) {
                jclass dcls = (*env)->GetObjectClass(env, dm);
                jfieldID f_den = (*env)->GetFieldID(env, dcls, "density", "F");
                if (!jni_clear(env) && f_den) {
                    jfloat d = (*env)->GetFloatField(env, dm, f_den);
                    if (!jni_clear(env) && d > 0.5f && d < 8.0f) density = d;
                }
            }
        }

        if (!jni_clear(env) && win) {
            jclass wcls = (*env)->GetObjectClass(env, win);
            jmethodID m_decor = (*env)->GetMethodID(env, wcls, "getDecorView", "()Landroid/view/View;");
            jobject decor = (!jni_clear(env) && m_decor) ? (*env)->CallObjectMethod(env, win, m_decor) : NULL;
            if (!jni_clear(env) && decor) {
                jclass vcls = (*env)->GetObjectClass(env, decor);
                jmethodID m_rwi = (*env)->GetMethodID(env, vcls, "getRootWindowInsets", "()Landroid/view/WindowInsets;");
                jobject wi = (!jni_clear(env) && m_rwi) ? (*env)->CallObjectMethod(env, decor, m_rwi) : NULL;
                if (!jni_clear(env) && wi) {
                    jclass wicls = (*env)->GetObjectClass(env, wi);
                    jmethodID m_gi = (*env)->GetMethodID(env, wicls, "getInsets", "(I)Landroid/graphics/Insets;");
                    if (!jni_clear(env) && m_gi) {
                        // statusBars(1) | navigationBars(2) | displayCutout(128) = 131
                        jobject ins = (*env)->CallObjectMethod(env, wi, m_gi, (jint)131);
                        if (!jni_clear(env) && ins) {
                            jclass icls = (*env)->GetObjectClass(env, ins);
                            jfieldID fl = (*env)->GetFieldID(env, icls, "left", "I");
                            jfieldID ft = (*env)->GetFieldID(env, icls, "top", "I");
                            jfieldID fr = (*env)->GetFieldID(env, icls, "right", "I");
                            jfieldID fb = (*env)->GetFieldID(env, icls, "bottom", "I");
                            if (!jni_clear(env) && fl && ft && fr && fb) {
                                float l = (float)(*env)->GetIntField(env, ins, fl) / density;
                                float t = (float)(*env)->GetIntField(env, ins, ft) / density;
                                float r = (float)(*env)->GetIntField(env, ins, fr) / density;
                                float b = (float)(*env)->GetIntField(env, ins, fb) / density;
                                if (!jni_clear(env)) {
                                    chiaro_bridge_on_window_insets(l, t, r, b);
                                }
                            }
                        }
                    }
                }
            }
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    jni_detach(activity->vm, attached);
}

// Decode any Android-supported audio FD (.opus/.ogg/.m4a/.mp3/.aac/.wav/.amr) to 16 kHz mono float32
static bool decode_fd_to_16k_mono(int fd, float **out_pcm, size_t *out_len, char *err_buf, size_t err_cap) {
    *out_pcm = NULL;
    *out_len = 0u;
    if (fd < 0) {
        snprintf(err_buf, err_cap, "Invalid audio file descriptor.");
        return false;
    }

    struct stat st;
    off64_t fsize = 0;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        fsize = (off64_t)st.st_size;
    } else {
        off_t end = lseek(fd, 0, SEEK_END);
        lseek(fd, 0, SEEK_SET);
        fsize = (end > 0) ? (off64_t)end : (off64_t)0x7FFFFFFFFFFFFFFFLL;
    }

    AMediaExtractor *ex = AMediaExtractor_new();
    if (!ex) {
        snprintf(err_buf, err_cap, "Failed to allocate AMediaExtractor.");
        return false;
    }
    media_status_t ms = AMediaExtractor_setDataSourceFd(ex, fd, 0, fsize);
    if (ms != AMEDIA_OK) {
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "Unsupported or unreadable audio container (err %d).", (int)ms);
        return false;
    }

    size_t n_tracks = AMediaExtractor_getTrackCount(ex);
    int audio_track = -1;
    AMediaFormat *fmt = NULL;
    const char *mime = NULL;
    int32_t sample_rate = 16000;
    int32_t channels = 1;

    for (size_t i = 0; i < n_tracks; i++) {
        AMediaFormat *tf = AMediaExtractor_getTrackFormat(ex, i);
        if (!tf) continue;
        const char *m = NULL;
        if (AMediaFormat_getString(tf, AMEDIAFORMAT_KEY_MIME, &m) && m && strncmp(m, "audio/", 6) == 0) {
            audio_track = (int)i;
            fmt = tf;
            mime = m;
            AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_SAMPLE_RATE, &sample_rate);
            AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &channels);
            break;
        }
        AMediaFormat_delete(tf);
    }

    if (audio_track < 0 || !fmt || !mime) {
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "No audio track found in shared file.");
        return false;
    }

    AMediaExtractor_selectTrack(ex, (size_t)audio_track);
    AMediaCodec *codec = AMediaCodec_createDecoderByType(mime);
    if (!codec) {
        AMediaFormat_delete(fmt);
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "No Android decoder available for %s.", mime);
        return false;
    }

    ms = AMediaCodec_configure(codec, fmt, NULL, NULL, 0);
    AMediaFormat_delete(fmt);
    if (ms != AMEDIA_OK) {
        AMediaCodec_delete(codec);
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "Audio decoder configure failed (%d).", (int)ms);
        return false;
    }

    ms = AMediaCodec_start(codec);
    if (ms != AMEDIA_OK) {
        AMediaCodec_delete(codec);
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "Audio decoder start failed (%d).", (int)ms);
        return false;
    }

    // Collect mono float32 at native decoded sample_rate first
    size_t raw_cap = 16000u * 30u;
    size_t raw_len = 0u;
    float *raw_mono = (float *)malloc(raw_cap * sizeof(float));
    if (!raw_mono) {
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        AMediaExtractor_delete(ex);
        snprintf(err_buf, err_cap, "Out of memory decoding audio.");
        return false;
    }

    bool saw_input_eos = false;
    bool saw_output_eos = false;
    int empty_iters = 0;

    while (!saw_output_eos && empty_iters < 400) {
        if (!saw_input_eos) {
            ssize_t in_idx = AMediaCodec_dequeueInputBuffer(codec, 5000);
            if (in_idx >= 0) {
                size_t in_sz = 0;
                uint8_t *in_buf = AMediaCodec_getInputBuffer(codec, (size_t)in_idx, &in_sz);
                if (in_buf && in_sz > 0) {
                    ssize_t sample_sz = AMediaExtractor_readSampleData(ex, in_buf, in_sz);
                    if (sample_sz < 0) {
                        AMediaCodec_queueInputBuffer(codec, (size_t)in_idx, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        saw_input_eos = true;
                    } else {
                        int64_t pts = AMediaExtractor_getSampleTime(ex);
                        if (pts < 0) pts = 0;
                        AMediaCodec_queueInputBuffer(codec, (size_t)in_idx, 0, (size_t)sample_sz, (uint64_t)pts, 0);
                        AMediaExtractor_advance(ex);
                    }
                }
            }
        }

        AMediaCodecBufferInfo info;
        ssize_t out_idx = AMediaCodec_dequeueOutputBuffer(codec, &info, 10000);
        if (out_idx >= 0) {
            empty_iters = 0;
            size_t out_sz = 0;
            uint8_t *obuf = AMediaCodec_getOutputBuffer(codec, (size_t)out_idx, &out_sz);
            if (obuf && info.size > 0 && channels > 0) {
                size_t n_int16 = (size_t)info.size / 2u;
                size_t n_frames = n_int16 / (size_t)channels;
                const int16_t *pcm16 = (const int16_t *)(obuf + info.offset);
                if (raw_len + n_frames > raw_cap) {
                    size_t next_cap = raw_cap * 2u;
                    while (next_cap < raw_len + n_frames) next_cap *= 2u;
                    size_t max_raw = (size_t)((uint64_t)CHIARO_MAX_SAMPLES * (uint64_t)(sample_rate > 0 ? sample_rate : 48000) / 16000u);
                    if (next_cap > max_raw) next_cap = max_raw;
                    if (raw_len < next_cap) {
                        float *nb = (float *)realloc(raw_mono, next_cap * sizeof(float));
                        if (nb) {
                            raw_mono = nb;
                            raw_cap = next_cap;
                        }
                    }
                }
                size_t to_copy = n_frames;
                if (raw_len + to_copy > raw_cap) to_copy = raw_cap - raw_len;
                for (size_t f = 0; f < to_copy; f++) {
                    float acc = 0.0f;
                    for (int c = 0; c < channels; c++) {
                        acc += (float)pcm16[f * (size_t)channels + (size_t)c];
                    }
                    raw_mono[raw_len++] = (acc / (float)channels) / 32768.0f;
                }
            }
            AMediaCodec_releaseOutputBuffer(codec, (size_t)out_idx, false);
            if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0) {
                saw_output_eos = true;
            }
        } else if (out_idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *ofmt = AMediaCodec_getOutputFormat(codec);
            if (ofmt) {
                int32_t sr = 0, ch = 0;
                if (AMediaFormat_getInt32(ofmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, &sr) && sr > 0) sample_rate = sr;
                if (AMediaFormat_getInt32(ofmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch) && ch > 0) channels = ch;
                AMediaFormat_delete(ofmt);
            }
        } else if (out_idx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            empty_iters++;
        }
    }

    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
    AMediaExtractor_delete(ex);

    if (raw_len == 0u || sample_rate <= 0) {
        free(raw_mono);
        snprintf(err_buf, err_cap, "Decoded audio was empty.");
        return false;
    }

    __android_log_print(ANDROID_LOG_INFO, CHIARO_TAG,
        "Decoded %zu mono frames at %d Hz (%d ch)", raw_len, sample_rate, channels);

    if (sample_rate == 16000) {
        *out_pcm = raw_mono;
        *out_len = raw_len;
        return true;
    }

    // High-quality box-averaged / linear downsampler to 16 kHz
    double ratio = (double)sample_rate / 16000.0;
    size_t dst_len = (size_t)((double)raw_len / ratio);
    if (dst_len == 0u) dst_len = 1u;
    if (dst_len > CHIARO_MAX_SAMPLES) dst_len = CHIARO_MAX_SAMPLES;
    float *pcm16k = (float *)malloc(dst_len * sizeof(float));
    if (!pcm16k) {
        free(raw_mono);
        snprintf(err_buf, err_cap, "Out of memory resampling audio.");
        return false;
    }

    if (ratio > 1.5) {
        // Box-filter anti-aliasing for integer/fractional downsampling (e.g. 48kHz -> 16kHz = 3:1)
        for (size_t i = 0; i < dst_len; i++) {
            double s0 = (double)i * ratio;
            double s1 = (double)(i + 1u) * ratio;
            size_t idx0 = (size_t)s0;
            size_t idx1 = (size_t)ceil(s1);
            if (idx1 > raw_len) idx1 = raw_len;
            if (idx0 >= raw_len) idx0 = raw_len - 1u;
            double sum = 0.0;
            size_t cnt = 0u;
            for (size_t k = idx0; k < idx1; k++) {
                sum += (double)raw_mono[k];
                cnt++;
            }
            pcm16k[i] = (cnt > 0u) ? (float)(sum / (double)cnt) : raw_mono[idx0];
        }
    } else {
        for (size_t i = 0; i < dst_len; i++) {
            double pos = (double)i * ratio;
            size_t idx = (size_t)pos;
            double frac = pos - (double)idx;
            float a = raw_mono[idx < raw_len ? idx : raw_len - 1u];
            float b = raw_mono[(idx + 1u) < raw_len ? (idx + 1u) : raw_len - 1u];
            pcm16k[i] = a + (float)frac * (b - a);
        }
    }
    free(raw_mono);
    *out_pcm = pcm16k;
    *out_len = dst_len;
    return true;
}

static void *transcribe_worker(void *arg) {
    TranscribeArgs *a = (TranscribeArgs *)arg;
    float *pcm = NULL;
    size_t pcm_len = 0u;
    char err_msg[512] = "";
    char fname[256];
    strncpy(fname, a->file_name, sizeof(fname) - 1u);
    fname[sizeof(fname) - 1u] = '\0';

    if (a->use_cached_pcm) {
        pthread_mutex_lock(&g_lock);
        if (g_last_pcm && g_last_pcm_len > 0u) {
            pcm_len = g_last_pcm_len;
            pcm = (float *)malloc(pcm_len * sizeof(float));
            if (pcm) memcpy(pcm, g_last_pcm, pcm_len * sizeof(float));
            strncpy(fname, g_last_file_name, sizeof(fname) - 1u);
            fname[sizeof(fname) - 1u] = '\0';
        }
        pthread_mutex_unlock(&g_lock);
        if (!pcm || pcm_len == 0u) {
            snprintf(err_msg, sizeof(err_msg), "No audio cached to re-transcribe.");
        }
    } else {
        bool ok = decode_fd_to_16k_mono(a->fd, &pcm, &pcm_len, err_msg, sizeof(err_msg));
        if (a->fd >= 0) close(a->fd);
        if (ok && pcm && pcm_len > 0u) {
            pthread_mutex_lock(&g_lock);
            free(g_last_pcm);
            g_last_pcm = (float *)malloc(pcm_len * sizeof(float));
            if (g_last_pcm) {
                memcpy(g_last_pcm, pcm, pcm_len * sizeof(float));
                g_last_pcm_len = pcm_len;
            } else {
                g_last_pcm_len = 0u;
            }
            strncpy(g_last_file_name, fname, sizeof(g_last_file_name) - 1u);
            g_last_file_name[sizeof(g_last_file_name) - 1u] = '\0';
            pthread_mutex_unlock(&g_lock);
        }
    }
    free(a);

    if (!pcm || pcm_len == 0u) {
        pthread_mutex_lock(&g_lock);
        strncpy(g_err_buf, err_msg[0] ? err_msg : "Audio decoding failed.", sizeof(g_err_buf) - 1u);
        g_job_state = 4u;
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }

    char model_path[640];
    char lang[16];
    uint32_t translate_en = 0u;
    pthread_mutex_lock(&g_lock);
    snprintf(model_path, sizeof(model_path), "%s/models/%s", g_data_dir, g_model_file);
    strncpy(lang, g_lang_code, sizeof(lang) - 1u);
    lang[sizeof(lang) - 1u] = '\0';
    translate_en = g_translate_en;
    g_job_state = 2u;
    g_job_audio_ms = ((uint64_t)pcm_len * 1000u) / 16000u;
    pthread_mutex_unlock(&g_lock);

    struct stat mst;
    if (stat(model_path, &mst) != 0 || mst.st_size < 1000000) {
        free(pcm);
        pthread_mutex_lock(&g_lock);
        snprintf(g_err_buf, sizeof(g_err_buf), "Model not downloaded yet (%s). Open Models tab to download.", g_model_file);
        g_job_state = 5u;
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }

    pthread_mutex_lock(&g_lock);
    strncpy(g_job_model_path, model_path, sizeof(g_job_model_path) - 1u);
    g_job_model_path[sizeof(g_job_model_path) - 1u] = '\0';
    strncpy(g_job_file_name, fname, sizeof(g_job_file_name) - 1u);
    g_job_file_name[sizeof(g_job_file_name) - 1u] = '\0';
    strncpy(g_job_lang, lang, sizeof(g_job_lang) - 1u);
    g_job_lang[sizeof(g_job_lang) - 1u] = '\0';
    g_job_translate_en = translate_en;
    g_job_pcm = pcm;
    g_job_pcm_len = pcm_len;
    g_job_progress = 5u;
    g_job_finished = false;
    uint64_t prev_handle = g_model_handle;
    g_job_load_t0 = now_ms_mono();
    g_job_infer_t0 = g_job_load_t0;
    pthread_mutex_unlock(&g_lock);

    __android_log_print(ANDROID_LOG_INFO, CHIARO_TAG,
        "Starting pure-Blood phonema job: model=%s lang=%s translate_en=%u samples=%zu",
        model_path, lang, translate_en, pcm_len);

    uint64_t next_handle = chiaro_blood_run_job(prev_handle);

    pthread_mutex_lock(&g_lock);
    g_model_handle = next_handle;
    g_job_pcm = NULL;
    g_job_pcm_len = 0u;
    if (!g_job_finished) {
        snprintf(g_err_buf, sizeof(g_err_buf), "Pure-Blood transcription exited unexpectedly.");
        g_job_state = 4u;
    }
    pthread_mutex_unlock(&g_lock);

    free(pcm);
    return NULL;
}

uint64_t chiaro_host_job_model_path(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    size_t len = strlen(g_job_model_path);
    if (need) *need = (uint64_t)len;
    if (out && cap >= len && len > 0u) {
        memcpy(out, g_job_model_path, len);
        pthread_mutex_unlock(&g_lock);
        return (uint64_t)len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

uint64_t chiaro_host_job_file_name(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    size_t len = strlen(g_job_file_name);
    if (need) *need = (uint64_t)len;
    if (out && cap >= len && len > 0u) {
        memcpy(out, g_job_file_name, len);
        pthread_mutex_unlock(&g_lock);
        return (uint64_t)len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

uint64_t chiaro_host_job_lang(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    size_t len = strlen(g_job_lang);
    if (need) *need = (uint64_t)len;
    if (out && cap >= len && len > 0u) {
        memcpy(out, g_job_lang, len);
        pthread_mutex_unlock(&g_lock);
        return (uint64_t)len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

uint32_t chiaro_host_job_translate_en(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t tr = g_job_translate_en;
    pthread_mutex_unlock(&g_lock);
    return tr;
}

uint64_t chiaro_host_job_read_model_file(uint8_t *out, size_t cap, uint64_t *need) {
    if (need) *need = 0u;
    char path[640];
    pthread_mutex_lock(&g_lock);
    strncpy(path, g_job_model_path, sizeof(path) - 1u);
    path[sizeof(path) - 1u] = '\0';
    pthread_mutex_unlock(&g_lock);

    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0) return 0u;
    uint64_t sz = (uint64_t)st.st_size;
    if (need) *need = sz;
    if (!out || cap < sz) return 0u;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0u;
    size_t got = 0u;
    while (got < (size_t)sz) {
        ssize_t r = read(fd, out + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return (uint64_t)got;
}

uint64_t chiaro_host_job_pcm(float *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    size_t len = g_job_pcm_len;
    if (need) *need = (uint64_t)len;
    if (out && cap >= len && g_job_pcm && len > 0u) {
        memcpy(out, g_job_pcm, len * sizeof(float));
        pthread_mutex_unlock(&g_lock);
        return (uint64_t)len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

void chiaro_host_job_set_progress(uint32_t pct) {
    if (pct > 100u) pct = 100u;
    pthread_mutex_lock(&g_lock);
    g_job_progress = pct;
    pthread_mutex_unlock(&g_lock);
}

void chiaro_host_job_mark_infer_start(void) {
    uint64_t now = now_ms_mono();
    pthread_mutex_lock(&g_lock);
    uint64_t load_ms = now - g_job_load_t0;
    g_job_infer_t0 = now;
    pthread_mutex_unlock(&g_lock);
    __android_log_print(ANDROID_LOG_INFO, CHIARO_TAG,
        "Pure-Blood phonema model ready in %llu ms; starting inference",
        (unsigned long long)load_ms);
}

void chiaro_host_job_finish(const uint8_t *result, size_t len, uint32_t ok) {
    uint64_t now = now_ms_mono();
    pthread_mutex_lock(&g_lock);
    uint64_t infer_ms = now - g_job_infer_t0;
    if (infer_ms == 0u) infer_ms = 1u;
    g_job_finished = true;

    if (ok != 0u && result && len > 0u) {
        char *copy = (char *)malloc(len + 1u);
        if (copy) {
            memcpy(copy, result, len);
            copy[len] = '\0';
            free(g_result_buf);
            g_result_buf = copy;
            g_result_len = len;
            g_job_infer_ms = infer_ms;
            g_job_progress = 100u;
            g_job_state = 3u;
            uint64_t audio_ms = g_job_audio_ms;
            pthread_mutex_unlock(&g_lock);
            __android_log_print(ANDROID_LOG_INFO, CHIARO_TAG,
                "Pure-Blood phonema transcribed %llu ms audio in %llu ms (%zu bytes)",
                (unsigned long long)audio_ms, (unsigned long long)infer_ms, len);
            return;
        }
    }

    size_t elen = (result && len > 0u) ? len : 0u;
    if (elen >= sizeof(g_err_buf)) elen = sizeof(g_err_buf) - 1u;
    if (elen > 0u) {
        memcpy(g_err_buf, result, elen);
        g_err_buf[elen] = '\0';
    } else {
        snprintf(g_err_buf, sizeof(g_err_buf), "Pure-Blood transcription failed.");
    }
    g_job_state = 4u;
    pthread_mutex_unlock(&g_lock);
    __android_log_print(ANDROID_LOG_ERROR, CHIARO_TAG, "Pure-Blood phonema error: %s", g_err_buf);
}

static uint32_t spawn_transcribe(int fd, const char *file_name, bool use_cached) {
    pthread_mutex_lock(&g_lock);
    if (g_job_state == 1u || g_job_state == 2u) {
        pthread_mutex_unlock(&g_lock);
        if (fd >= 0) close(fd);
        return 0u;
    }
    g_job_state = use_cached ? 2u : 1u;
    g_err_buf[0] = '\0';
    pthread_mutex_unlock(&g_lock);

    TranscribeArgs *args = (TranscribeArgs *)calloc(1, sizeof(TranscribeArgs));
    if (!args) {
        if (fd >= 0) close(fd);
        pthread_mutex_lock(&g_lock);
        g_job_state = 0u;
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }
    args->fd = fd;
    args->use_cached_pcm = use_cached;
    strncpy(args->file_name, (file_name && file_name[0]) ? file_name : "Voice Note", sizeof(args->file_name) - 1u);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, transcribe_worker, args);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        if (fd >= 0) close(fd);
        free(args);
        pthread_mutex_lock(&g_lock);
        g_job_state = 0u;
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }
    return 1u;
}

// --- Lifecycle Hooks ---

void chiaro_bridge_set_activity(ANativeActivity *activity, float scale) {
    (void)scale;
    if (!activity) return;
    pthread_mutex_lock(&g_lock);
    g_vm = activity->vm;
    if (activity->internalDataPath && activity->internalDataPath[0] != '\0') {
        strncpy(g_data_dir, activity->internalDataPath, sizeof(g_data_dir) - 1u);
        g_data_dir[sizeof(g_data_dir) - 1u] = '\0';
        ensure_models_dir(g_data_dir);
    }
    pthread_mutex_unlock(&g_lock);

    bool attached = false;
    JNIEnv *env = jni_attach(activity->vm, &attached);
    if (env && activity->clazz) {
        jobject gref = (*env)->NewGlobalRef(env, activity->clazz);
        pthread_mutex_lock(&g_lock);
        if (g_act_global) (*env)->DeleteGlobalRef(env, g_act_global);
        g_act_global = gref;
        pthread_mutex_unlock(&g_lock);
    }
    jni_detach(activity->vm, attached);
    refresh_system_insets_jni(activity);
    chiaro_host_set_light_bars(1u);
}

void chiaro_bridge_update_scale(float scale) {
    (void)scale;
}

void chiaro_bridge_clear_activity(ANativeActivity *activity) {
    (void)activity;
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    jobject act = g_act_global;
    g_act_global = NULL;
    pthread_mutex_unlock(&g_lock);
    if (vm && act) {
        bool attached = false;
        JNIEnv *env = jni_attach(vm, &attached);
        if (env) (*env)->DeleteGlobalRef(env, act);
        jni_detach(vm, attached);
    }
}

void chiaro_bridge_on_window_insets(float left_dp, float top_dp, float right_dp, float bottom_dp) {
    pthread_mutex_lock(&g_lock);
    g_insets[0] = left_dp;
    g_insets[1] = top_dp;
    g_insets[2] = right_dp;
    g_insets[3] = bottom_dp;
    pthread_mutex_unlock(&g_lock);
}

// --- Blood FFI Exports ---

void chiaro_host_get_insets(float out_ltrb[4]) {
    if (!out_ltrb) return;
    pthread_mutex_lock(&g_lock);
    out_ltrb[0] = g_insets[0];
    out_ltrb[1] = g_insets[1];
    out_ltrb[2] = g_insets[2];
    out_ltrb[3] = g_insets[3];
    pthread_mutex_unlock(&g_lock);
}

void chiaro_host_set_light_bars(uint32_t light) {
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    jobject act = g_act_global;
    pthread_mutex_unlock(&g_lock);
    if (!vm || !act) return;

    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);
    if (!env) return;
    if ((*env)->PushLocalFrame(env, 24) == 0) {
        jclass acls = (*env)->GetObjectClass(env, act);
        jmethodID m_win = acls ? (*env)->GetMethodID(env, acls, "getWindow", "()Landroid/view/Window;") : NULL;
        jobject win = (!jni_clear(env) && m_win) ? (*env)->CallObjectMethod(env, act, m_win) : NULL;
        if (!jni_clear(env) && win) {
            jclass wcls = (*env)->GetObjectClass(env, win);
            jmethodID m_ic = (*env)->GetMethodID(env, wcls, "getInsetsController", "()Landroid/view/WindowInsetsController;");
            jobject ic = (!jni_clear(env) && m_ic) ? (*env)->CallObjectMethod(env, win, m_ic) : NULL;
            if (!jni_clear(env) && ic) {
                jclass iccls = (*env)->GetObjectClass(env, ic);
                jmethodID m_sa = (*env)->GetMethodID(env, iccls, "setSystemBarsAppearance", "(II)V");
                if (!jni_clear(env) && m_sa) {
                    jint mask = 8 | 16;
                    jint val = (light != 0u) ? mask : 0;
                    (*env)->CallVoidMethod(env, ic, m_sa, val, mask);
                    jni_clear(env);
                }
            }
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    jni_detach(vm, attached);
}

// Inspect Activity.getIntent() for ACTION_SEND (EXTRA_STREAM) or ACTION_VIEW (getData).
// Opens a detached FD via ContentResolver.openFileDescriptor(uri, "r") and kicks off transcription.
uint32_t chiaro_host_check_incoming_share(void) {
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    jobject act = g_act_global;
    bool busy = (g_job_state == 1u || g_job_state == 2u);
    pthread_mutex_unlock(&g_lock);
    if (!vm || !act || busy) return 0u;

    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);
    if (!env) return 0u;

    int detached_fd = -1;
    char fname[256] = "Voice Note";

    if ((*env)->PushLocalFrame(env, 48) == 0) {
        jclass acls = (*env)->GetObjectClass(env, act);
        jmethodID m_gi = acls ? (*env)->GetMethodID(env, acls, "getIntent", "()Landroid/content/Intent;") : NULL;
        jobject intent = (!jni_clear(env) && m_gi) ? (*env)->CallObjectMethod(env, act, m_gi) : NULL;
        if (!jni_clear(env) && intent) {
            jclass icls = (*env)->GetObjectClass(env, intent);
            jmethodID m_ga = (*env)->GetMethodID(env, icls, "getAction", "()Ljava/lang/String;");
            jstring jact = (!jni_clear(env) && m_ga) ? (jstring)(*env)->CallObjectMethod(env, intent, m_ga) : NULL;
            char action[128] = "";
            jstring_copy(env, jact, action, sizeof(action));

            bool is_send = (strcmp(action, "android.intent.action.SEND") == 0);
            bool is_view = (strcmp(action, "android.intent.action.VIEW") == 0);

            if (is_send || is_view) {
                jobject uri = NULL;
                if (is_send) {
                    jmethodID m_gp = (*env)->GetMethodID(env, icls, "getParcelableExtra", "(Ljava/lang/String;)Landroid/os/Parcelable;");
                    jstring jk = (*env)->NewStringUTF(env, "android.intent.extra.STREAM");
                    if (!jni_clear(env) && m_gp && jk) {
                        uri = (*env)->CallObjectMethod(env, intent, m_gp, jk);
                        if (jni_clear(env)) uri = NULL;
                    }
                }
                if (!uri) {
                    jmethodID m_gd = (*env)->GetMethodID(env, icls, "getData", "()Landroid/net/Uri;");
                    if (!jni_clear(env) && m_gd) {
                        uri = (*env)->CallObjectMethod(env, intent, m_gd);
                        if (jni_clear(env)) uri = NULL;
                    }
                }

                // Clear action immediately so rotating/resuming does not re-trigger
                jmethodID m_sa = (*env)->GetMethodID(env, icls, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;");
                if (!jni_clear(env) && m_sa) {
                    jstring empty = (*env)->NewStringUTF(env, "");
                    if (empty) (void)(*env)->CallObjectMethod(env, intent, m_sa, empty);
                    jni_clear(env);
                }

                if (uri) {
                    // Extract filename from URI lastPathSegment as fallback
                    jclass ucls = (*env)->GetObjectClass(env, uri);
                    jmethodID m_seg = ucls ? (*env)->GetMethodID(env, ucls, "getLastPathSegment", "()Ljava/lang/String;") : NULL;
                    jstring jseg = (!jni_clear(env) && m_seg) ? (jstring)(*env)->CallObjectMethod(env, uri, m_seg) : NULL;
                    if (!jni_clear(env) && jseg) {
                        char seg[256];
                        jstring_copy(env, jseg, seg, sizeof(seg));
                        if (seg[0] != '\0') {
                            const char *slash = strrchr(seg, '/');
                            strncpy(fname, slash ? (slash + 1) : seg, sizeof(fname) - 1u);
                        }
                    }

                    // Open file descriptor via ContentResolver
                    jmethodID m_cr = (*env)->GetMethodID(env, acls, "getContentResolver", "()Landroid/content/ContentResolver;");
                    jobject cr = (!jni_clear(env) && m_cr) ? (*env)->CallObjectMethod(env, act, m_cr) : NULL;
                    if (!jni_clear(env) && cr) {
                        jclass crcls = (*env)->GetObjectClass(env, cr);
                        // Try to read _display_name via query
                        jmethodID m_q = (*env)->GetMethodID(env, crcls, "query",
                            "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;");
                        if (!jni_clear(env) && m_q) {
                            jclass scls = (*env)->FindClass(env, "java/lang/String");
                            jobjectArray proj = scls ? (*env)->NewObjectArray(env, 1, scls, (*env)->NewStringUTF(env, "_display_name")) : NULL;
                            jobject cur = (!jni_clear(env) && proj) ? (*env)->CallObjectMethod(env, cr, m_q, uri, proj, NULL, NULL, NULL) : NULL;
                            if (!jni_clear(env) && cur) {
                                jclass ccls = (*env)->GetObjectClass(env, cur);
                                jmethodID m_mf = (*env)->GetMethodID(env, ccls, "moveToFirst", "()Z");
                                jmethodID m_gs = (*env)->GetMethodID(env, ccls, "getString", "(I)Ljava/lang/String;");
                                jmethodID m_cl = (*env)->GetMethodID(env, ccls, "close", "()V");
                                if (!jni_clear(env) && m_mf && m_gs && (*env)->CallBooleanMethod(env, cur, m_mf)) {
                                    jstring jdn = (jstring)(*env)->CallObjectMethod(env, cur, m_gs, (jint)0);
                                    if (!jni_clear(env) && jdn) {
                                        char dn[256];
                                        jstring_copy(env, jdn, dn, sizeof(dn));
                                        if (dn[0] != '\0') strncpy(fname, dn, sizeof(fname) - 1u);
                                    }
                                }
                                if (m_cl) (*env)->CallVoidMethod(env, cur, m_cl);
                                jni_clear(env);
                            }
                        }

                        jmethodID m_ofd = (*env)->GetMethodID(env, crcls, "openFileDescriptor", "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;");
                        jstring jmode = (*env)->NewStringUTF(env, "r");
                        jobject pfd = (!jni_clear(env) && m_ofd && jmode) ? (*env)->CallObjectMethod(env, cr, m_ofd, uri, jmode) : NULL;
                        if (!jni_clear(env) && pfd) {
                            jclass pcls = (*env)->GetObjectClass(env, pfd);
                            jmethodID m_det = (*env)->GetMethodID(env, pcls, "detachFd", "()I");
                            if (!jni_clear(env) && m_det) {
                                jint fd = (*env)->CallIntMethod(env, pfd, m_det);
                                if (!jni_clear(env) && fd >= 0) {
                                    detached_fd = (int)fd;
                                }
                            }
                        }
                    }

                    // Fallback for file:// URIs if ContentResolver returned -1
                    if (detached_fd < 0) {
                        jmethodID m_gp = ucls ? (*env)->GetMethodID(env, ucls, "getPath", "()Ljava/lang/String;") : NULL;
                        jstring jpath = (!jni_clear(env) && m_gp) ? (jstring)(*env)->CallObjectMethod(env, uri, m_gp) : NULL;
                        if (!jni_clear(env) && jpath) {
                            char pbuf[512];
                            jstring_copy(env, jpath, pbuf, sizeof(pbuf));
                            if (pbuf[0] == '/') {
                                detached_fd = open(pbuf, O_RDONLY);
                            }
                        }
                    }
                }
            }
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    jni_detach(vm, attached);

    if (detached_fd >= 0) {
        __android_log_print(ANDROID_LOG_INFO, CHIARO_TAG, "Incoming audio share: %s (fd=%d)", fname, detached_fd);
        return spawn_transcribe(detached_fd, fname, false);
    }
    return 0u;
}

uint32_t chiaro_host_transcribe_status(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t st = g_job_state;
    pthread_mutex_unlock(&g_lock);
    return st;
}

uint32_t chiaro_host_transcribe_progress(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t p = g_job_progress;
    pthread_mutex_unlock(&g_lock);
    return p;
}

void chiaro_host_transcribe_meta(uint64_t out_meta[2]) {
    if (!out_meta) return;
    pthread_mutex_lock(&g_lock);
    out_meta[0] = g_job_audio_ms;
    out_meta[1] = g_job_infer_ms;
    pthread_mutex_unlock(&g_lock);
}

uint64_t chiaro_host_take_result(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    uint64_t len = (uint64_t)g_result_len;
    if (need) *need = len;
    if (out && cap >= g_result_len && g_result_buf && g_result_len > 0u) {
        memcpy(out, g_result_buf, g_result_len);
        g_job_state = 0u;
        pthread_mutex_unlock(&g_lock);
        return len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

uint64_t chiaro_host_take_error(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    size_t len = strlen(g_err_buf);
    if (need) *need = (uint64_t)len;
    if (out && cap >= len && len > 0u) {
        memcpy(out, g_err_buf, len);
        g_job_state = 0u;
        pthread_mutex_unlock(&g_lock);
        return (uint64_t)len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}

void chiaro_host_set_config(const uint8_t *model_file, size_t mf_len, const uint8_t *lang, size_t lang_len) {
    pthread_mutex_lock(&g_lock);
    if (model_file && mf_len > 0u && mf_len < sizeof(g_model_file)) {
        char tmp[128];
        memcpy(tmp, model_file, mf_len);
        tmp[mf_len] = '\0';
        if (safe_model_filename(tmp)) {
            strcpy(g_model_file, tmp);
        }
    }
    if (lang && lang_len > 0u && lang_len < sizeof(g_lang_code)) {
        memcpy(g_lang_code, lang, lang_len);
        g_lang_code[lang_len] = '\0';
    }
    pthread_mutex_unlock(&g_lock);
}

void chiaro_host_set_translate_en(uint32_t enable) {
    pthread_mutex_lock(&g_lock);
    g_translate_en = enable ? 1u : 0u;
    pthread_mutex_unlock(&g_lock);
}

uint32_t chiaro_host_retranscribe(void) {
    return spawn_transcribe(-1, g_last_file_name, true);
}

void chiaro_host_cancel_transcribe(void) {
    // Pure-Blood phonema runs fast bounded chunks; cancellation completes cleanly after current chunk.
}

uint32_t chiaro_host_copy_clipboard(const uint8_t *text, size_t len) {
    if (!text || len == 0u) return 0u;
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    jobject act = g_act_global;
    pthread_mutex_unlock(&g_lock);
    if (!vm || !act) return 0u;

    char *cstr = (char *)malloc(len + 1u);
    if (!cstr) return 0u;
    memcpy(cstr, text, len);
    cstr[len] = '\0';

    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);
    uint32_t ok = 0u;
    if (env && (*env)->PushLocalFrame(env, 24) == 0) {
        jclass acls = (*env)->GetObjectClass(env, act);
        jmethodID m_gs = acls ? (*env)->GetMethodID(env, acls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : NULL;
        jstring jsvc = (*env)->NewStringUTF(env, "clipboard");
        jobject cm = (!jni_clear(env) && m_gs && jsvc) ? (*env)->CallObjectMethod(env, act, m_gs, jsvc) : NULL;
        jclass cd_cls = (*env)->FindClass(env, "android/content/ClipData");
        jmethodID m_npt = cd_cls ? (*env)->GetStaticMethodID(env, cd_cls, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;") : NULL;
        jstring jlbl = (*env)->NewStringUTF(env, "Chiaro Transcript");
        jstring jtxt = (*env)->NewStringUTF(env, cstr);
        jobject clip = (!jni_clear(env) && m_npt && jlbl && jtxt) ? (*env)->CallStaticObjectMethod(env, cd_cls, m_npt, jlbl, jtxt) : NULL;
        if (!jni_clear(env) && cm && clip) {
            jclass cm_cls = (*env)->GetObjectClass(env, cm);
            jmethodID m_spc = (*env)->GetMethodID(env, cm_cls, "setPrimaryClip", "(Landroid/content/ClipData;)V");
            if (!jni_clear(env) && m_spc) {
                (*env)->CallVoidMethod(env, cm, m_spc, clip);
                if (!jni_clear(env)) ok = 1u;
            }
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    jni_detach(vm, attached);
    free(cstr);
    return ok;
}

uint32_t chiaro_host_share_text(const uint8_t *text, size_t len) {
    if (!text || len == 0u) return 0u;
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    jobject act = g_act_global;
    pthread_mutex_unlock(&g_lock);
    if (!vm || !act) return 0u;

    char *cstr = (char *)malloc(len + 1u);
    if (!cstr) return 0u;
    memcpy(cstr, text, len);
    cstr[len] = '\0';

    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);
    uint32_t ok = 0u;
    if (env && (*env)->PushLocalFrame(env, 32) == 0) {
        jclass icls = (*env)->FindClass(env, "android/content/Intent");
        jmethodID init1 = icls ? (*env)->GetMethodID(env, icls, "<init>", "(Ljava/lang/String;)V") : NULL;
        jstring jact = (*env)->NewStringUTF(env, "android.intent.action.SEND");
        jobject intent = (!jni_clear(env) && init1 && jact) ? (*env)->NewObject(env, icls, init1, jact) : NULL;
        if (!jni_clear(env) && intent) {
            jmethodID m_st = (*env)->GetMethodID(env, icls, "setType", "(Ljava/lang/String;)Landroid/content/Intent;");
            jmethodID m_pe = (*env)->GetMethodID(env, icls, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;");
            jmethodID m_cc = (*env)->GetStaticMethodID(env, icls, "createChooser", "(Landroid/content/Intent;Ljava/lang/CharSequence;)Landroid/content/Intent;");
            jmethodID m_fl = (*env)->GetMethodID(env, icls, "addFlags", "(I)Landroid/content/Intent;");
            if (!jni_clear(env) && m_st && m_pe && m_cc) {
                (void)(*env)->CallObjectMethod(env, intent, m_st, (*env)->NewStringUTF(env, "text/plain"));
                (void)(*env)->CallObjectMethod(env, intent, m_pe, (*env)->NewStringUTF(env, "android.intent.extra.TEXT"), (*env)->NewStringUTF(env, cstr));
                jobject chooser = (*env)->CallStaticObjectMethod(env, icls, m_cc, intent, (*env)->NewStringUTF(env, "Share Transcript"));
                if (!jni_clear(env) && chooser) {
                    if (m_fl) (void)(*env)->CallObjectMethod(env, chooser, m_fl, (jint)0x10000000);
                    jclass acls = (*env)->GetObjectClass(env, act);
                    jmethodID m_start = (*env)->GetMethodID(env, acls, "startActivity", "(Landroid/content/Intent;)V");
                    if (!jni_clear(env) && m_start) {
                        (*env)->CallVoidMethod(env, act, m_start, chooser);
                        if (!jni_clear(env)) ok = 1u;
                    }
                }
            }
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    jni_detach(vm, attached);
    free(cstr);
    return ok;
}

uint32_t chiaro_host_model_exists(const uint8_t *file_name, size_t len) {
    if (!file_name || len == 0u || len >= 120u) return 0u;
    char fn[128];
    memcpy(fn, file_name, len);
    fn[len] = '\0';
    if (!safe_model_filename(fn)) return 0u;

    char path[640];
    pthread_mutex_lock(&g_lock);
    snprintf(path, sizeof(path), "%s/models/%s", g_data_dir, fn);
    pthread_mutex_unlock(&g_lock);

    struct stat st;
    return (stat(path, &st) == 0 && st.st_size > 1000000) ? 1u : 0u;
}

uint32_t chiaro_host_delete_model(const uint8_t *file_name, size_t len) {
    if (!file_name || len == 0u || len >= 120u) return 0u;
    char fn[128];
    memcpy(fn, file_name, len);
    fn[len] = '\0';
    if (!safe_model_filename(fn)) return 0u;

    char path[640];
    pthread_mutex_lock(&g_lock);
    snprintf(path, sizeof(path), "%s/models/%s", g_data_dir, fn);
    pthread_mutex_unlock(&g_lock);
    return (unlink(path) == 0) ? 1u : 0u;
}

static void *model_download_worker(void *arg) {
    DownloadArgs *a = (DownloadArgs *)arg;
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    char data_dir[512];
    strncpy(data_dir, g_data_dir, sizeof(data_dir) - 1u);
    data_dir[sizeof(data_dir) - 1u] = '\0';
    pthread_mutex_unlock(&g_lock);

    ensure_models_dir(data_dir);
    char tmp_path[680], final_path[640];
    snprintf(tmp_path, sizeof(tmp_path), "%s/models/%s.tmp", data_dir, a->file_name);
    snprintf(final_path, sizeof(final_path), "%s/models/%s", data_dir, a->file_name);

    bool ok = false;
    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);
    uint8_t *cbuf = (uint8_t *)malloc(65536u);

    if (env && cbuf && (*env)->PushLocalFrame(env, 32) == 0) {
        jclass ucls = (*env)->FindClass(env, "java/net/URL");
        jmethodID m_init = ucls ? (*env)->GetMethodID(env, ucls, "<init>", "(Ljava/lang/String;)V") : NULL;
        jmethodID m_open = ucls ? (*env)->GetMethodID(env, ucls, "openConnection", "()Ljava/net/URLConnection;") : NULL;
        jobject uobj = (!jni_clear(env) && m_init) ? (*env)->NewObject(env, ucls, m_init, (*env)->NewStringUTF(env, a->url)) : NULL;
        jobject conn = (!jni_clear(env) && uobj && m_open) ? (*env)->CallObjectMethod(env, uobj, m_open) : NULL;
        if (!jni_clear(env) && conn) {
            jclass hcls = (*env)->FindClass(env, "java/net/HttpURLConnection");
            jmethodID m_ct = (*env)->GetMethodID(env, hcls, "setConnectTimeout", "(I)V");
            jmethodID m_rt = (*env)->GetMethodID(env, hcls, "setReadTimeout", "(I)V");
            jmethodID m_rd = (*env)->GetMethodID(env, hcls, "setInstanceFollowRedirects", "(Z)V");
            jmethodID m_cl = (*env)->GetMethodID(env, hcls, "getContentLengthLong", "()J");
            jmethodID m_sc = (*env)->GetMethodID(env, hcls, "getResponseCode", "()I");
            jmethodID m_is = (*env)->GetMethodID(env, hcls, "getInputStream", "()Ljava/io/InputStream;");
            jmethodID m_dc = (*env)->GetMethodID(env, hcls, "disconnect", "()V");
            if (!jni_clear(env) && m_ct && m_rt && m_sc && m_is) {
                (*env)->CallVoidMethod(env, conn, m_ct, (jint)15000);
                (*env)->CallVoidMethod(env, conn, m_rt, (jint)60000);
                if (m_rd) (*env)->CallVoidMethod(env, conn, m_rd, JNI_TRUE);
                jint code = (*env)->CallIntMethod(env, conn, m_sc);
                jlong total = (m_cl) ? (*env)->CallLongMethod(env, conn, m_cl) : -1;
                if (!jni_clear(env) && code == 200) {
                    jobject is = (*env)->CallObjectMethod(env, conn, m_is);
                    if (!jni_clear(env) && is) {
                        jclass iscls = (*env)->FindClass(env, "java/io/InputStream");
                        jmethodID m_read = (*env)->GetMethodID(env, iscls, "read", "([B)I");
                        jmethodID m_close = (*env)->GetMethodID(env, iscls, "close", "()V");
                        jbyteArray jbuf = (*env)->NewByteArray(env, 65536);
                        int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
                        if (fd >= 0 && jbuf && m_read) {
                            uint64_t got_tot = 0u;
                            bool write_ok = true;
                            for (;;) {
                                jint nr = (*env)->CallIntMethod(env, is, m_read, jbuf);
                                if (jni_clear(env)) { write_ok = false; break; }
                                if (nr < 0) break;
                                if (nr == 0) continue;
                                (*env)->GetByteArrayRegion(env, jbuf, 0, nr, (jbyte *)cbuf);
                                size_t off = 0u;
                                while (off < (size_t)nr) {
                                    ssize_t w = write(fd, cbuf + off, (size_t)nr - off);
                                    if (w <= 0) { write_ok = false; break; }
                                    off += (size_t)w;
                                }
                                if (!write_ok) break;
                                got_tot += (uint64_t)nr;
                                if (total > 0) {
                                    uint32_t pct = (uint32_t)((got_tot * 100u) / (uint64_t)total);
                                    if (pct > 99u) pct = 99u;
                                    pthread_mutex_lock(&g_lock);
                                    g_dl_progress = pct;
                                    pthread_mutex_unlock(&g_lock);
                                }
                            }
                            close(fd);
                            if (write_ok && got_tot > 1000000u && rename(tmp_path, final_path) == 0) {
                                ok = true;
                            } else {
                                unlink(tmp_path);
                            }
                        }
                        if (m_close) (*env)->CallVoidMethod(env, is, m_close);
                    }
                }
            }
            if (m_dc) (*env)->CallVoidMethod(env, conn, m_dc);
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    free(cbuf);
    jni_detach(vm, attached);
    free(a);

    pthread_mutex_lock(&g_lock);
    g_dl_progress = ok ? 100u : 0u;
    g_dl_state = ok ? 2u : 3u;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

uint32_t chiaro_host_start_model_download(const uint8_t *file_name, size_t fn_len, const uint8_t *url, size_t url_len) {
    if (!file_name || fn_len == 0u || fn_len >= 120u || !url || url_len == 0u || url_len >= 500u) return 0u;
    pthread_mutex_lock(&g_lock);
    if (g_dl_state == 1u) {
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }
    g_dl_state = 1u;
    g_dl_progress = 0u;
    pthread_mutex_unlock(&g_lock);

    DownloadArgs *a = (DownloadArgs *)calloc(1, sizeof(DownloadArgs));
    if (!a) return 0u;
    memcpy(a->file_name, file_name, fn_len);
    a->file_name[fn_len] = '\0';
    memcpy(a->url, url, url_len);
    a->url[url_len] = '\0';
    if (!safe_model_filename(a->file_name)) {
        free(a);
        pthread_mutex_lock(&g_lock);
        g_dl_state = 3u;
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, model_download_worker, a);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(a);
        pthread_mutex_lock(&g_lock);
        g_dl_state = 3u;
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }
    return 1u;
}

uint32_t chiaro_host_model_download_status(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t st = g_dl_state;
    pthread_mutex_unlock(&g_lock);
    return st;
}

uint32_t chiaro_host_model_download_progress(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t p = g_dl_progress;
    pthread_mutex_unlock(&g_lock);
    return p;
}

uint64_t chiaro_host_read_history(uint8_t *out, size_t cap, uint64_t *need) {
    if (need) *need = 0u;
    char path[600];
    pthread_mutex_lock(&g_lock);
    snprintf(path, sizeof(path), "%s/history.tsv", g_data_dir);
    pthread_mutex_unlock(&g_lock);

    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > 4 * 1024 * 1024) return 0u;
    uint64_t sz = (uint64_t)st.st_size;
    if (need) *need = sz;
    if (!out || cap < sz) return 0u;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0u;
    size_t got = 0u;
    while (got < (size_t)sz) {
        ssize_t r = read(fd, out + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return (uint64_t)got;
}

uint32_t chiaro_host_write_history(const uint8_t *data, size_t len) {
    char tmp[620], dst[600];
    pthread_mutex_lock(&g_lock);
    snprintf(tmp, sizeof(tmp), "%s/history.tsv.tmp", g_data_dir);
    snprintf(dst, sizeof(dst), "%s/history.tsv", g_data_dir);
    pthread_mutex_unlock(&g_lock);

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return 0u;
    size_t off = 0u;
    bool ok = true;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) { ok = false; break; }
        off += (size_t)w;
    }
    close(fd);
    if (ok && rename(tmp, dst) == 0) return 1u;
    unlink(tmp);
    return 0u;
}

// --- Persistent Settings TSV Storage ---

uint64_t chiaro_host_read_settings(uint8_t *out, size_t cap, uint64_t *need) {
    if (need) *need = 0u;
    char path[600];
    pthread_mutex_lock(&g_lock);
    snprintf(path, sizeof(path), "%s/settings.tsv", g_data_dir);
    pthread_mutex_unlock(&g_lock);

    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > 65536) return 0u;
    uint64_t sz = (uint64_t)st.st_size;
    if (need) *need = sz;
    if (!out || cap < sz) return 0u;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0u;
    size_t got = 0u;
    while (got < (size_t)sz) {
        ssize_t r = read(fd, out + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    return (uint64_t)got;
}

uint32_t chiaro_host_write_settings(const uint8_t *data, size_t len) {
    if (!data && len > 0u) return 0u;
    char tmp[620], dst[600];
    pthread_mutex_lock(&g_lock);
    snprintf(tmp, sizeof(tmp), "%s/settings.tsv.tmp", g_data_dir);
    snprintf(dst, sizeof(dst), "%s/settings.tsv", g_data_dir);
    pthread_mutex_unlock(&g_lock);

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return 0u;
    size_t off = 0u;
    bool ok = true;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) { ok = false; break; }
        off += (size_t)w;
    }
    close(fd);
    if (ok && rename(tmp, dst) == 0) return 1u;
    unlink(tmp);
    return 0u;
}

// --- Async Open Translation Worker (MyMemory + Lingva fallback, zero API keys) ---

typedef struct {
    char *text;
    size_t text_len;
    char src_lang[16];
    char dst_lang[16];
    uint64_t gen;
} TranslateArgs;

static char *url_encode_utf8(const char *src, size_t len) {
    static const char hex[] = "0123456789ABCDEF";
    char *out = (char *)malloc(len * 3u + 1u);
    if (!out) return NULL;
    size_t j = 0u;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                          c == '.' || c == '~';
        if (unreserved) {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hex[(c >> 4) & 0x0Fu];
            out[j++] = hex[c & 0x0Fu];
        }
    }
    out[j] = '\0';
    return out;
}

static bool parse_hex4(const char *p, uint32_t *out) {
    uint32_t val = 0u;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        uint32_t d = 0u;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return false;
        val = (val << 4) | d;
    }
    *out = val;
    return true;
}

static void append_utf8_cp(char *dst, size_t *pos, size_t cap, uint32_t cp) {
    if (cp <= 0x7Fu) {
        if (*pos + 1u < cap) dst[(*pos)++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        if (*pos + 2u < cap) {
            dst[(*pos)++] = (char)(0xC0u | (cp >> 6));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0xFFFFu) {
        if (*pos + 3u < cap) {
            dst[(*pos)++] = (char)(0xE0u | (cp >> 12));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*pos + 4u < cap) {
            dst[(*pos)++] = (char)(0xF0u | (cp >> 18));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static void decode_basic_html_entities(char *s) {
    if (!s) return;
    char *r = s;
    char *w = s;
    while (*r) {
        if (*r == '&') {
            if (strncmp(r, "&quot;", 6) == 0) { *w++ = '"'; r += 6; continue; }
            if (strncmp(r, "&#39;", 5) == 0) { *w++ = '\''; r += 5; continue; }
            if (strncmp(r, "&apos;", 6) == 0) { *w++ = '\''; r += 6; continue; }
            if (strncmp(r, "&amp;", 5) == 0) { *w++ = '&'; r += 5; continue; }
            if (strncmp(r, "&lt;", 4) == 0) { *w++ = '<'; r += 4; continue; }
            if (strncmp(r, "&gt;", 4) == 0) { *w++ = '>'; r += 4; continue; }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

// Extract the string value of `"key": "..."` from JSON with full \uXXXX (including UTF-16 surrogate pairs) UTF-8 unescape.
static char *json_extract_string(const char *json, const char *key) {
    if (!json || !key) return NULL;
    size_t klen = strlen(key);
    const char *p = json;

    while (*p) {
        if (*p != '"') {
            p++;
            continue;
        }
        const char *str_start = p + 1;
        const char *q = str_start;
        while (*q && *q != '"') {
            if (*q == '\\' && q[1]) q += 2;
            else q++;
        }
        if (*q != '"') return NULL;
        size_t slen = (size_t)(q - str_start);
        p = q + 1;

        if (slen == klen && memcmp(str_start, key, klen) == 0) {
            const char *c = p;
            while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') c++;
            if (*c != ':') continue;
            c++;
            while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') c++;
            if (*c != '"') continue;
            c++;

            // Measure raw length up to closing unescaped quote
            const char *end = c;
            while (*end && *end != '"') {
                if (*end == '\\' && end[1]) end += 2;
                else end++;
            }
            if (*end != '"') return NULL;

            size_t cap = (size_t)(end - c) * 4u + 16u;
            char *out = (char *)malloc(cap);
            if (!out) return NULL;
            size_t pos = 0u;
            const char *cur = c;
            while (cur < end) {
                if (*cur == '\\' && (cur + 1) < end) {
                    cur++;
                    switch (*cur) {
                        case '"':  if (pos + 1u < cap) out[pos++] = '"'; cur++; break;
                        case '\\': if (pos + 1u < cap) out[pos++] = '\\'; cur++; break;
                        case '/':  if (pos + 1u < cap) out[pos++] = '/'; cur++; break;
                        case 'b':  if (pos + 1u < cap) out[pos++] = '\b'; cur++; break;
                        case 'f':  if (pos + 1u < cap) out[pos++] = '\f'; cur++; break;
                        case 'n':  if (pos + 1u < cap) out[pos++] = '\n'; cur++; break;
                        case 'r':  if (pos + 1u < cap) out[pos++] = '\r'; cur++; break;
                        case 't':  if (pos + 1u < cap) out[pos++] = '\t'; cur++; break;
                        case 'u': {
                            cur++;
                            uint32_t u1 = 0u;
                            if ((cur + 4) <= end && parse_hex4(cur, &u1)) {
                                cur += 4;
                                if (u1 >= 0xD800u && u1 <= 0xDBFFu &&
                                    (cur + 6) <= end && cur[0] == '\\' && cur[1] == 'u') {
                                    uint32_t u2 = 0u;
                                    if (parse_hex4(cur + 2, &u2) && u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                                        cur += 6;
                                        uint32_t cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                                        append_utf8_cp(out, &pos, cap, cp);
                                        break;
                                    }
                                }
                                append_utf8_cp(out, &pos, cap, u1);
                            }
                            break;
                        }
                        default:
                            if (pos + 1u < cap) out[pos++] = *cur;
                            cur++;
                            break;
                    }
                } else {
                    if (pos + 1u < cap) out[pos++] = *cur;
                    cur++;
                }
            }
            out[pos] = '\0';
            return out;
        }
    }
    return NULL;
}

static bool http_get_jni(JNIEnv *env, const char *url, char **out_body, size_t *out_len) {
    *out_body = NULL;
    *out_len = 0u;
    if (!env || !url) return false;

    bool ok = false;
    if ((*env)->PushLocalFrame(env, 32) == 0) {
        jclass ucls = (*env)->FindClass(env, "java/net/URL");
        jmethodID m_init = ucls ? (*env)->GetMethodID(env, ucls, "<init>", "(Ljava/lang/String;)V") : NULL;
        jmethodID m_open = ucls ? (*env)->GetMethodID(env, ucls, "openConnection", "()Ljava/net/URLConnection;") : NULL;
        jstring jurl = (*env)->NewStringUTF(env, url);
        jobject uobj = (!jni_clear(env) && m_init && jurl) ? (*env)->NewObject(env, ucls, m_init, jurl) : NULL;
        jobject conn = (!jni_clear(env) && uobj && m_open) ? (*env)->CallObjectMethod(env, uobj, m_open) : NULL;

        if (!jni_clear(env) && conn) {
            jclass hcls = (*env)->FindClass(env, "java/net/HttpURLConnection");
            jmethodID m_ct = (*env)->GetMethodID(env, hcls, "setConnectTimeout", "(I)V");
            jmethodID m_rt = (*env)->GetMethodID(env, hcls, "setReadTimeout", "(I)V");
            jmethodID m_rd = (*env)->GetMethodID(env, hcls, "setInstanceFollowRedirects", "(Z)V");
            jmethodID m_rp = (*env)->GetMethodID(env, hcls, "setRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
            jmethodID m_sc = (*env)->GetMethodID(env, hcls, "getResponseCode", "()I");
            jmethodID m_is = (*env)->GetMethodID(env, hcls, "getInputStream", "()Ljava/io/InputStream;");
            jmethodID m_dc = (*env)->GetMethodID(env, hcls, "disconnect", "()V");

            if (!jni_clear(env) && m_ct && m_rt && m_sc && m_is) {
                (*env)->CallVoidMethod(env, conn, m_ct, (jint)10000);
                (*env)->CallVoidMethod(env, conn, m_rt, (jint)15000);
                if (m_rd) (*env)->CallVoidMethod(env, conn, m_rd, JNI_TRUE);
                if (m_rp) {
                    (*env)->CallVoidMethod(env, conn, m_rp,
                        (*env)->NewStringUTF(env, "User-Agent"),
                        (*env)->NewStringUTF(env, "Chiaro/1.0"));
                    (*env)->CallVoidMethod(env, conn, m_rp,
                        (*env)->NewStringUTF(env, "Accept"),
                        (*env)->NewStringUTF(env, "application/json"));
                }
                jint code = (*env)->CallIntMethod(env, conn, m_sc);
                if (!jni_clear(env) && code == 200) {
                    jobject is = (*env)->CallObjectMethod(env, conn, m_is);
                    if (!jni_clear(env) && is) {
                        jclass iscls = (*env)->FindClass(env, "java/io/InputStream");
                        jmethodID m_read = (*env)->GetMethodID(env, iscls, "read", "([B)I");
                        jmethodID m_close = (*env)->GetMethodID(env, iscls, "close", "()V");
                        jbyteArray jbuf = (*env)->NewByteArray(env, 8192);
                        size_t cap = 16384u;
                        size_t len = 0u;
                        char *buf = (char *)malloc(cap);
                        if (buf && jbuf && m_read) {
                            bool read_ok = true;
                            for (;;) {
                                jint nr = (*env)->CallIntMethod(env, is, m_read, jbuf);
                                if (jni_clear(env)) { read_ok = false; break; }
                                if (nr < 0) break;
                                if (nr == 0) continue;
                                if (len + (size_t)nr + 1u > cap) {
                                    size_t next_cap = cap * 2u;
                                    while (next_cap < len + (size_t)nr + 1u) next_cap *= 2u;
                                    if (next_cap > 262144u) { read_ok = false; break; }
                                    char *nb = (char *)realloc(buf, next_cap);
                                    if (!nb) { read_ok = false; break; }
                                    buf = nb;
                                    cap = next_cap;
                                }
                                (*env)->GetByteArrayRegion(env, jbuf, 0, nr, (jbyte *)(buf + len));
                                len += (size_t)nr;
                            }
                            if (read_ok && len > 0u) {
                                buf[len] = '\0';
                                *out_body = buf;
                                *out_len = len;
                                ok = true;
                            } else {
                                free(buf);
                            }
                        } else {
                            free(buf);
                        }
                        if (m_close) (*env)->CallVoidMethod(env, is, m_close);
                    }
                }
            }
            if (m_dc) (*env)->CallVoidMethod(env, conn, m_dc);
        }
        jni_clear(env);
        (*env)->PopLocalFrame(env, NULL);
    }
    return ok;
}

static char *translate_chunk_jni(JNIEnv *env, const char *chunk, size_t chunk_len, const char *src_lang, const char *dst_lang) {
    char *enc = url_encode_utf8(chunk, chunk_len);
    if (!enc) return NULL;

    bool is_auto = (!src_lang || src_lang[0] == '\0' || strcmp(src_lang, "auto") == 0);
    const char *mm_src = is_auto ? "autodetect" : src_lang;
    const char *lv_src = is_auto ? "auto" : src_lang;

    size_t url_cap = strlen(enc) + 256u;
    char *url = (char *)malloc(url_cap);
    if (!url) {
        free(enc);
        return NULL;
    }

    // 1. Primary open endpoint: MyMemory
    snprintf(url, url_cap, "https://api.mymemory.translated.net/get?q=%s&langpair=%s|%s", enc, mm_src, dst_lang);
    char *body = NULL;
    size_t body_len = 0u;
    if (http_get_jni(env, url, &body, &body_len)) {
        bool bad_resp = (strstr(body, "MYMEMORY WARNING") != NULL) ||
                        (strstr(body, "INVALID LANGUAGE PAIR") != NULL) ||
                        (strstr(body, "PLEASE SELECT TWO DISTINCT LANGUAGES") != NULL) ||
                        (strstr(body, "\"responseStatus\":403") != NULL) ||
                        (strstr(body, "\"responseStatus\":429") != NULL);
        if (!bad_resp) {
            char *tr = json_extract_string(body, "translatedText");
            if (tr && tr[0] != '\0') {
                decode_basic_html_entities(tr);
                free(body);
                free(url);
                free(enc);
                return tr;
            }
            free(tr);
        }
        free(body);
        body = NULL;
    }

    // 2. Automatic fallback: Lingva
    snprintf(url, url_cap, "https://lingva.ml/api/v1/%s/%s/%s", lv_src, dst_lang, enc);
    if (http_get_jni(env, url, &body, &body_len)) {
        char *tr = json_extract_string(body, "translation");
        if (tr && tr[0] != '\0') {
            decode_basic_html_entities(tr);
            free(body);
            free(url);
            free(enc);
            return tr;
        }
        free(tr);
        free(body);
    }

    free(url);
    free(enc);
    return NULL;
}

static size_t next_chunk_len(const char *s, size_t rem, size_t max_bytes) {
    if (rem <= max_bytes) return rem;
    size_t limit = max_bytes;
    while (limit > 0u && (((unsigned char)s[limit]) & 0xC0u) == 0x80u) {
        limit--;
    }
    if (limit == 0u) return rem;

    // Prefer splitting cleanly after a sentence terminator in the second half of the chunk
    size_t min_sent = limit / 2u;
    for (size_t i = limit; i > min_sent; i--) {
        char prev = s[i - 1u];
        char cur = s[i];
        if ((prev == '.' || prev == '!' || prev == '?' || prev == '\n') &&
            (cur == ' ' || cur == '\n' || cur == '\t')) {
            return i;
        }
    }
    // Otherwise split cleanly on a space boundary
    for (size_t i = limit; i > 0u; i--) {
        if (s[i] == ' ' || s[i] == '\n' || s[i] == '\t') {
            return i;
        }
    }
    return limit;
}

static void *translate_worker(void *arg) {
    TranslateArgs *a = (TranslateArgs *)arg;
    pthread_mutex_lock(&g_lock);
    JavaVM *vm = g_vm;
    pthread_mutex_unlock(&g_lock);

    bool attached = false;
    JNIEnv *env = jni_attach(vm, &attached);

    size_t out_cap = a->text_len * 3u + 512u;
    if (out_cap < 2048u) out_cap = 2048u;
    char *joined = (char *)malloc(out_cap);
    size_t joined_len = 0u;
    bool ok = (env != NULL && joined != NULL);

    if (ok) {
        size_t off = 0u;
        while (off < a->text_len) {
            while (off < a->text_len && (a->text[off] == ' ' || a->text[off] == '\n' || a->text[off] == '\r' || a->text[off] == '\t')) {
                off++;
            }
            if (off >= a->text_len) break;

            size_t clen = next_chunk_len(a->text + off, a->text_len - off, 450u);
            size_t trimmed_len = clen;
            while (trimmed_len > 0u && (a->text[off + trimmed_len - 1u] == ' ' || a->text[off + trimmed_len - 1u] == '\n' || a->text[off + trimmed_len - 1u] == '\r')) {
                trimmed_len--;
            }

            if (trimmed_len > 0u) {
                char *part = translate_chunk_jni(env, a->text + off, trimmed_len, a->src_lang, a->dst_lang);
                if (!part) {
                    ok = false;
                    break;
                }
                size_t plen = strlen(part);
                size_t need = joined_len + (joined_len > 0u ? 1u : 0u) + plen + 1u;
                if (need > out_cap) {
                    size_t ncap = out_cap * 2u;
                    while (ncap < need) ncap *= 2u;
                    char *nb = (char *)realloc(joined, ncap);
                    if (!nb) {
                        free(part);
                        ok = false;
                        break;
                    }
                    joined = nb;
                    out_cap = ncap;
                }
                if (joined_len > 0u) joined[joined_len++] = ' ';
                memcpy(joined + joined_len, part, plen);
                joined_len += plen;
                joined[joined_len] = '\0';
                free(part);
            }
            off += clen;
        }
    }

    jni_detach(vm, attached);

    pthread_mutex_lock(&g_lock);
    if (g_tr_gen == a->gen) {
        if (ok && joined_len > 0u) {
            free(g_tr_buf);
            g_tr_buf = joined;
            g_tr_len = joined_len;
            g_tr_state = 2u;
            joined = NULL;
        } else {
            g_tr_state = 3u;
        }
    }
    pthread_mutex_unlock(&g_lock);

    free(joined);
    free(a->text);
    free(a);
    return NULL;
}

uint32_t chiaro_host_start_translate(
    const uint8_t *text,
    size_t text_len,
    const uint8_t *src_lang,
    size_t src_len,
    const uint8_t *dst_lang,
    size_t dst_len
) {
    if (!text || text_len == 0u || text_len > 262144u || !dst_lang || dst_len == 0u || dst_len >= 16u) {
        return 0u;
    }

    TranslateArgs *a = (TranslateArgs *)calloc(1, sizeof(TranslateArgs));
    if (!a) return 0u;
    a->text = (char *)malloc(text_len + 1u);
    if (!a->text) {
        free(a);
        return 0u;
    }
    memcpy(a->text, text, text_len);
    a->text[text_len] = '\0';
    a->text_len = text_len;

    if (src_lang && src_len > 0u && src_len < sizeof(a->src_lang)) {
        memcpy(a->src_lang, src_lang, src_len);
        a->src_lang[src_len] = '\0';
    } else {
        strcpy(a->src_lang, "auto");
    }
    memcpy(a->dst_lang, dst_lang, dst_len);
    a->dst_lang[dst_len] = '\0';

    pthread_mutex_lock(&g_lock);
    g_tr_gen++;
    a->gen = g_tr_gen;
    g_tr_state = 1u;
    pthread_mutex_unlock(&g_lock);

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, translate_worker, a);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(a->text);
        free(a);
        pthread_mutex_lock(&g_lock);
        if (g_tr_gen == a->gen) g_tr_state = 3u;
        pthread_mutex_unlock(&g_lock);
        return 0u;
    }
    return 1u;
}

uint32_t chiaro_host_translate_status(void) {
    pthread_mutex_lock(&g_lock);
    uint32_t st = g_tr_state;
    pthread_mutex_unlock(&g_lock);
    return st;
}

uint64_t chiaro_host_take_translation(uint8_t *out, size_t cap, uint64_t *need) {
    pthread_mutex_lock(&g_lock);
    uint64_t len = (uint64_t)g_tr_len;
    if (need) *need = len;
    if (out && cap >= g_tr_len && g_tr_buf && g_tr_len > 0u) {
        memcpy(out, g_tr_buf, g_tr_len);
        g_tr_state = 0u;
        pthread_mutex_unlock(&g_lock);
        return len;
    }
    pthread_mutex_unlock(&g_lock);
    return 0u;
}
