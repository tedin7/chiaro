#ifndef CHIARO_BRIDGE_H
#define CHIARO_BRIDGE_H

#include <android/native_activity.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Lifecycle hooks called from native_activity.c
void chiaro_bridge_set_activity(ANativeActivity *activity, float scale);
void chiaro_bridge_update_scale(float scale);
void chiaro_bridge_clear_activity(ANativeActivity *activity);
void chiaro_bridge_on_window_insets(float left_dp, float top_dp, float right_dp, float bottom_dp);

// Blood FFI host functions
void chiaro_host_get_insets(float out_ltrb[4]);
void chiaro_host_set_light_bars(uint32_t light);
uint32_t chiaro_host_check_incoming_share(void);
uint32_t chiaro_host_transcribe_status(void);
uint32_t chiaro_host_transcribe_progress(void);
void chiaro_host_transcribe_meta(uint64_t out_meta[2]);
uint64_t chiaro_host_take_result(uint8_t *out, size_t cap, uint64_t *need);
uint64_t chiaro_host_take_error(uint8_t *out, size_t cap, uint64_t *need);
void chiaro_host_set_config(const uint8_t *model_file, size_t mf_len, const uint8_t *lang, size_t lang_len);
void chiaro_host_set_translate_en(uint32_t enable);
uint32_t chiaro_host_retranscribe(void);
void chiaro_host_cancel_transcribe(void);
uint32_t chiaro_host_copy_clipboard(const uint8_t *text, size_t len);
uint32_t chiaro_host_share_text(const uint8_t *text, size_t len);
uint32_t chiaro_host_model_exists(const uint8_t *file_name, size_t len);
uint32_t chiaro_host_start_model_download(const uint8_t *file_name, size_t fn_len, const uint8_t *url, size_t url_len);
uint32_t chiaro_host_model_download_status(void);
uint32_t chiaro_host_model_download_progress(void);
uint32_t chiaro_host_delete_model(const uint8_t *file_name, size_t len);
uint64_t chiaro_host_read_history(uint8_t *out, size_t cap, uint64_t *need);
uint32_t chiaro_host_write_history(const uint8_t *data, size_t len);
uint64_t chiaro_host_read_settings(uint8_t *out, size_t cap, uint64_t *need);
uint32_t chiaro_host_write_settings(const uint8_t *data, size_t len);
uint32_t chiaro_host_start_translate(
    const uint8_t *text,
    size_t text_len,
    const uint8_t *src_lang,
    size_t src_len,
    const uint8_t *dst_lang,
    size_t dst_len
);
uint32_t chiaro_host_translate_status(void);
uint64_t chiaro_host_take_translation(uint8_t *out, size_t cap, uint64_t *need);

// Pure-Blood phonema transcription worker job bridge
uint64_t chiaro_host_job_model_path(uint8_t *out, size_t cap, uint64_t *need);
uint64_t chiaro_host_job_file_name(uint8_t *out, size_t cap, uint64_t *need);
uint64_t chiaro_host_job_lang(uint8_t *out, size_t cap, uint64_t *need);
uint32_t chiaro_host_job_translate_en(void);
uint64_t chiaro_host_job_read_model_file(uint8_t *out, size_t cap, uint64_t *need);
uint64_t chiaro_host_job_pcm(float *out, size_t cap, uint64_t *need);
void chiaro_host_job_set_progress(uint32_t pct);
void chiaro_host_job_mark_infer_start(void);
void chiaro_host_job_finish(const uint8_t *result, size_t len, uint32_t ok);

// Exported from Blood (chiaro_android/main.blood)
extern uint64_t chiaro_blood_run_job(uint64_t cached_handle);

#ifdef __cplusplus
}
#endif

#endif
