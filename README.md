<p align="center">
  <a href="https://tedin7.github.io/chiaro/">
    <img src="site/headline.png" alt="Chiaro — Private, Offline Voice Note Transcription for Android in Pure Blood" width="838">
  </a>
</p>

<p align="center">
  <a href="https://tedin7.github.io/chiaro/">Live Site</a> ·
  <a href="skills/chiaro/SKILL.md">Agent Skill</a> ·
  <a href="docs/ROADMAP.md">Roadmap</a> ·
  <a href="JOIN.md">Join with an agent</a> ·
  <a href="CONTRIBUTING.md">Contributing</a> ·
  <a href="llms.txt">llms.txt</a>
</p>

<p align="center">
  <a href="https://github.com/tedin7/chiaro/actions/workflows/ci.yml"><img src="https://github.com/tedin7/chiaro/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
</p>

<p align="center">
  <a href="https://tedin7.github.io/chiaro/">
    <picture>
      <source srcset="site/demo.webp" type="image/webp">
      <img src="site/headline.png" width="800" alt="chiaro live demo preview">
    </picture>
  </a>
</p>

**Private, offline voice note transcription for Android — built 100% in Blood.**

[![Download APK v1.1.0](https://img.shields.io/badge/Download%20APK-v1.1.0%20(1.8%20MB)-047857?style=for-the-badge&logo=android&logoColor=white)](https://github.com/tedin7/chiaro/releases/download/v1.1.0/chiaro-arm64-release.apk)
[![Install with Obtainium](https://img.shields.io/badge/Obtainium-Auto--Updates-2E6BE6?style=for-the-badge&logo=github&logoColor=white)](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/tedin7/chiaro)
[![HuggingFace Model](https://img.shields.io/badge/HuggingFace-Small%202.5--bit%20QAT%20(87%20MB)-FFD21E?style=for-the-badge&logo=huggingface&logoColor=black)](https://huggingface.co/Tomd7/whisper-small-phonema-hnf2-qat)
[![License: MIT](https://img.shields.io/badge/License-MIT-2ea043?style=for-the-badge)](LICENSE)

Chiaro turns WhatsApp, Telegram, and audio voice notes into clean, readable text directly on your phone. Speech recognition runs 100% offline on-device using [Phonema](https://github.com/tedin7/phonema), a pure-Blood Whisper GGML inference engine — with zero Java bytecode (`classes.dex`), zero C++ inference libraries, zero cloud audio uploads, and zero trackers.

## Download & Install

- **Direct APK (1-click, Android 12+, arm64-v8a):** [**Download `chiaro-arm64-release.apk` (v1.1.0, 1.8 MiB)**](https://github.com/tedin7/chiaro/releases/download/v1.1.0/chiaro-arm64-release.apk)
- **Automatic updates via [Obtainium](https://obtainium.imranr.dev/):** Tap [**Install with Obtainium**](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/tedin7/chiaro) or paste `https://github.com/tedin7/chiaro`.
- **Recommended 87 MB Model:** Open **Models** inside Chiaro and download **Small 2.5-bit QAT · Compact (87 MB)** (-52% smaller than standard Small Q5_1, full 12×12 layers & 99 languages — also published on [HuggingFace](https://huggingface.co/Tomd7/whisper-small-phonema-hnf2-qat)).

## You need | You write (`chiaro_core`, `caps: []`)

| You need | You write |
| --- | --- |
| Offline extractive TL;DR summary | `let summary = chiaro_core.summarize_offline(text)` |
| Parse Whisper `LANG` / `SEG` output | `let tr = chiaro_core.decode_whisper_output(raw, id, file_name, audio_ms, infer_ms, model_id, ...)` |
| Persist / reload local history TSV | `let tsv = chiaro_core.encode_history_tsv(items)`<br>`let back = chiaro_core.decode_history_tsv(tsv)` |
| Build unsigned APK for F-Droid | `./scripts/build-apk.sh --unsigned` |

## Agent Skill

```sh
npx skills add tedin7/chiaro
```

See [`skills/chiaro/SKILL.md`](skills/chiaro/SKILL.md) and [`AGENTS.md`](AGENTS.md).

## Features

- **Share directly from WhatsApp, Telegram, or Files:** Long-press any voice message (`.opus`, `.ogg`, `.m4a`, `.mp3`, `.wav`), tap **Share → Chiaro**, and read it in seconds.
- **100% Offline 99-Language Whisper:** Powered by a pure-Blood Whisper engine (`phonema v0.2.0`) running quantized GGML models (`Tiny`, `Base`, **`Small 2.5-bit QAT · Compact 87 MB`** (-52% vs `Small Q5_1`), `Small`, `Large v3 Turbo`) privately in app storage.
- **Automatic & On-Demand Translation:** Automatically translates voice notes spoken in another language into your preferred language, plus a 100% offline translate-to-English mode.
- **Quick Offline Summary:** Long voice messages get an instant on-device summary alongside timestamped and prose views.
- **Local History & Themes:** Saves recent transcripts locally with Paper White and Granite Dark themes.
- **Ultra-Lightweight Native APK:** Single `arm64-v8a` Vulkan native library (`libchiaro.so`), 16 KiB page-aligned, no `classes.dex`.

## Architecture

- [`chiaro_core/`](chiaro_core/) — Pure-Blood (`caps: []`) models, 99-language catalog, offline extractive summarizer, and TSV wire/persistence codecs.
- [`tedin7/phonema`](https://github.com/tedin7/phonema) (`v0.2.0`, `caps: [.Scheduler]`) — Pure-Blood Whisper GGML inference engine (mel spectrogram, quantized Q4_0 / Q4_1 / Q5_0 / Q5_1 / Q8_0 / F16 / F32 + sub-4-bit Walsh-Hadamard `NF3_32` / `HNF2_32` / `HNF3_32` + transparent `"PHNZS01\0"` Zstd archives, multi-threaded encoder/decoder).
- [`chiaro_android/`](chiaro_android/) — NativeActivity Vulkan UI (`ui.android`) + minimal NDK bridge (`chiaro_bridge.c`) for `AMediaExtractor`/`AMediaCodec` audio decoding, Android share intents, clipboard, and optional model downloads.

## Help build it

Paste this into your coding agent (core issues need zero Android SDK — check the [live site](https://tedin7.github.io/chiaro/#issues)):

```text
Clone https://github.com/tedin7/chiaro, read AGENTS.md, JOIN.md, and docs/ROADMAP.md, pick an open issue, keep chiaro_core at caps: [], run blood check --all-errors chiaro_core && blood lint chiaro_core && BLOOD_NO_VERDICT_CACHE=1 blood test chiaro_core, and open a PR.
```

## Building from Source

Requirements:
- Blood toolchain `v0.0.23` (`blood`)
- Android SDK (API 36, `build-tools/36.1.0`) and Android NDK `27.2.12479018`
- Python 3

```bash
# Type-check, lint, and run unit tests
blood check --all-errors
blood test --release chiaro_core
blood lint chiaro_core chiaro_android

# Build signed release APK (dist/chiaro-arm64-release.apk)
./scripts/build-apk.sh

# Build unsigned APK for F-Droid CI (dist/chiaro-arm64-unsigned.apk)
./scripts/build-apk.sh --unsigned
```

## License

MIT License — see [LICENSE](LICENSE).
