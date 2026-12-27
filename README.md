# Chiaro

**Private, offline voice note transcription for Android — built 100% in Blood.**

[![Latest Release](https://img.shields.io/github/v/release/tedin7/chiaro?style=flat-square&label=Download%20APK)](https://github.com/tedin7/chiaro/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg?style=flat-square)](LICENSE)
[![Obtainium](https://img.shields.io/badge/Obtainium-Auto--Updates-blue?style=flat-square)](https://apps.obtainium.imranr.dev/redirect?r=obtainium://add/https://github.com/tedin7/chiaro)

Chiaro turns WhatsApp, Telegram, and audio voice notes into clean, readable text directly on your phone. Speech recognition runs 100% offline on-device using [Phonema](https://github.com/tedin7/phonema), a pure-Blood Whisper GGML inference engine — with zero Java bytecode (`classes.dex`), zero C++ inference libraries, zero cloud audio uploads, and zero trackers.

## Download & Install

- **Direct APK (Android 12+, arm64-v8a):** Download `chiaro-arm64-release.apk` (~1.8 MiB) from [GitHub Releases](https://github.com/tedin7/chiaro/releases/latest).
- **Automatic updates via [Obtainium](https://obtainium.imranr.dev/):** Tap the Obtainium badge above or add `https://github.com/tedin7/chiaro`.
- **Recommended Model:** Open **Models** inside Chiaro and download **Small 2.5-bit QAT · Compact (87 MB)** (-52% smaller than standard Small Q5_1, full 12×12 layers & 99 languages).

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
