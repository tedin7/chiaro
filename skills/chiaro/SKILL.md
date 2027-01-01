---
name: chiaro
description: Use when working on Chiaro, the 100% pure-Blood offline Android voice-note transcription app (chiaro_core summarizer, TSV codecs, language catalog, or chiaro_android Vulkan NativeActivity UI and APK build).
---

# chiaro (Offline Android Voice Note App in Pure Blood)

Private, 100% offline 99-language voice note transcription for Android (`v1.1.0`, 1.8 MiB `arm64-v8a` APK, zero `classes.dex`, 16 KiB aligned, MIT), powered by `tedin7/phonema`.

## Workspace Layout

- `chiaro_core/` (`caps: []`) — host-testable pure-Blood models (`model.blood`), offline extractive summarizer (`tldr.blood`), TSV persistence codecs (`wire.blood`), and unit tests (`core_tests.blood`). No Android SDK needed!
- `chiaro_android/` — Vulkan NativeActivity UI (`ui.blood`, `theme.blood`, `main.blood`) + minimal NDK bridge (`chiaro_bridge.c`) depending on `phonema` (`v0.2.0`, `caps: [.Scheduler]`).
- `scripts/build-apk.sh` — builds signed release APK or `--unsigned` APK for F-Droid CI (requires Android SDK 36 + NDK `27.2.12479018`).

## Key `chiaro_core` API

- `chiaro_core.summarize_offline(text: str) -> str`
- `chiaro_core.decode_whisper_output(raw, id, file_name, audio_ms, infer_ms, model_id, ...)`
- `chiaro_core.encode_history_tsv(items)` / `decode_history_tsv(raw)`
- `chiaro_core.encode_settings_tsv(s)` / `decode_settings_tsv(raw)`
- `chiaro_core.available_models()` (`tiny` 31 MB, `base` 60 MB, `small_compact` 87 MB recommended, `small` 190 MB, `turbo` 574 MB)
- `chiaro_core.format_transcript_with_timestamps(t)`, `format_ts_ms`, `count_words`, `language_name`

## Common Pitfalls

- Most contributor PRs only touch `chiaro_core/`; keep it strictly `caps: []` with zero FFI and zero Android dependencies.
- CI checks `chiaro_core` on Linux (`blood check`, `blood lint`, `blood test`).
- When modifying APK scripts, preserve `--unsigned` compatibility for `fdroid/io.github.tedin7.chiaro.yml`.

## Inspect & Verify

```sh
blood map --sig
blood check --all-errors chiaro_core && blood lint chiaro_core && BLOOD_NO_VERDICT_CACHE=1 blood test chiaro_core
```
