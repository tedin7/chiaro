# Roadmap — `chiaro`

> Private, offline 99-language voice note transcription for Android built 100% in Blood (powered by Phonema Whisper GGML).

## What It Does Today

- 100% offline arm64-v8a Android APK (`v1.1.0`, 1.8 MiB) with zero `classes.dex`, zero trackers, and 16 KiB page alignment.
- Share-sheet ingestion from WhatsApp, Telegram, and Files (`.opus`, `.ogg`, `.m4a`, `.mp3`, `.wav`).
- 99-language Whisper transcription, auto-translation to preferred language, offline translate-to-English, quick extractive summary, and Paper White / Granite Dark themes.
- CI covers host-only `chiaro_core` (`blood check`, `blood lint`, `blood test`).

**Capabilities & safety:** chiaro_core: caps: [] (pure Blood models, summarizer, codecs); chiaro_android: Android NativeActivity Vulkan UI + NDK bridge

### Repository Layout

| Path | Responsibility |
| :--- | :--- |
| `chiaro_core/model.blood` | Core transcript/history models and 99-language catalog (`caps: []`). |
| `chiaro_core/tldr.blood` | Offline extractive summarizer for long voice notes. |
| `chiaro_core/wire.blood` | TSV wire/persistence codecs for local transcript history. |
| `chiaro_core/core_tests.blood` | Host-runnable unit tests for `chiaro_core` (no Android SDK required). |
| `chiaro_android/` | NativeActivity Vulkan UI (`ui.android`), Paper White / Granite Dark themes, and minimal `chiaro_bridge.c` NDK bridge. |

## How We're Expanding It

### Core Summarizer & History Robustness (`chiaro_core`)

- Improve sentence boundary detection and multilingual stopword handling in `chiaro_core/tldr.blood`.
- Add TSV escaping/truncation fuzz tests and schema versioning in `chiaro_core/wire.blood`.

### Export & Accessibility

- Add SRT / VTT / plain-text export formatters inside `chiaro_core` (pure Blood, fully unit-testable on Linux).
- Improve long-transcript navigation and timestamp seek affordances in `chiaro_android/ui.blood`.

### Reproducible Builds & F-Droid Readiness

- Keep `./scripts/build-apk.sh --unsigned` aligned with the pinned Blood toolchain and document reproducible APK verification steps.
- Evaluate newer Phonema quantization models and streaming segment progress updates.

## Contributing to This Roadmap

- Pick a scoped task from [open issues](https://github.com/tedin7/chiaro/issues) or start a thread in [Discussions](https://github.com/tedin7/chiaro/discussions).
- Coding agents can start immediately via [`JOIN.md`](../JOIN.md).
- See [`CONTRIBUTING.md`](../CONTRIBUTING.md) for local check, lint, and test steps.
