# AGENTS.md — `chiaro`

Guidelines for AI coding agents working in `tedin7/chiaro`.

## Mission & Invariants

- Private, 100% offline 99-language voice-note transcription app for Android built in Blood (MIT), powered by `tedin7/phonema`.
- Keep `chiaro_core/` strictly pure Blood (`caps: []`, zero FFI, zero Android SDK dependency) so CI and contributors can verify it on Linux.
- Keep `chiaro_android/scripts/build-apk.sh --unsigned` working for F-Droid (`fdroid/io.github.tedin7.chiaro.yml`).
- Never introduce cloud audio upload, analytics, or trackers.

## Repository Map

- `workspace.blood` — workspace members: `chiaro_core`, `chiaro_android`
- `chiaro_core/model.blood` — `LanguageOption`, `AppSettings`, `Segment`, `Transcript`, `ModelSpec`, `available_models`, formatting helpers
- `chiaro_core/tldr.blood` — offline extractive summarizer (`summarize_offline`)
- `chiaro_core/wire.blood` — Whisper output parser and TSV persistence codecs
- `chiaro_core/core_tests.blood` — host-runnable unit tests
- `chiaro_android/` — Vulkan NativeActivity UI (`ui.blood`, `theme.blood`, `main.blood`) + minimal NDK bridge
- `scripts/build-apk.sh` — signed release and `--unsigned` F-Droid APK builds
- `skills/chiaro/SKILL.md` — agent skill reference

## Verification

```sh
blood map --sig
blood check --all-errors chiaro_core && blood lint chiaro_core && BLOOD_NO_VERDICT_CACHE=1 blood test chiaro_core
```

## Contributing Rules

- Do not commit signing keystores, APKs, or model weights.
- Scope pure-logic changes to `chiaro_core/` with matching tests in `chiaro_core/core_tests.blood`.
