# Contributing to `chiaro`

Thanks for contributing to `chiaro`! Contributions from both humans and coding agents are welcome. For a fast agent-ready prompt, see [`JOIN.md`](JOIN.md).

## Requirements

- [Blood](https://github.com/anomalyco/blood) toolchain `0.0.28` (verified in CI)

## Project Layout

| Path | What Lives Here |
| :--- | :--- |
| `chiaro_core/model.blood` | Core transcript/history models and 99-language catalog (`caps: []`). |
| `chiaro_core/tldr.blood` | Offline extractive summarizer for long voice notes. |
| `chiaro_core/wire.blood` | TSV wire/persistence codecs for local transcript history. |
| `chiaro_core/core_tests.blood` | Host-runnable unit tests for `chiaro_core` (no Android SDK required). |
| `chiaro_android/` | NativeActivity Vulkan UI (`ui.android`), Paper White / Granite Dark themes, and minimal `chiaro_bridge.c` NDK bridge. |

## Local Checks

Use the fast dev loop while iterating, then run the full CI gate before opening a PR:

```sh
# Fast inner loop
blood check --all-errors chiaro_core
blood test --dev chiaro_core

# Full verification gate (matches CI)
blood check --all-errors chiaro_core
blood lint chiaro_core
BLOOD_NO_VERDICT_CACHE=1 blood test chiaro_core
```

## Guidelines

1. **Preserve capability boundaries:** chiaro_core: caps: [] (pure Blood models, summarizer, codecs); chiaro_android: Android NativeActivity Vulkan UI + NDK bridge. Do not add unnecessary capabilities, `unsafe`, or third-party dependencies.
2. **One focused change per PR:** Keep diffs minimal and add deterministic unit tests for behavior changes.
3. **Public hygiene:** Use a noreply Git commit email; never commit secrets, tokens, private paths, or personal data.
4. **Honest verification:** List the exact commands you ran in your PR description. If you did not run optional checks (root-only kernel tests, Android device builds, or WASM smoke tests), say so clearly.

## PR Checklist

- [ ] Focused diff addressing a single issue or feature
- [ ] `blood check --all-errors chiaro_core` passes
- [ ] `blood lint chiaro_core` reports 0 findings
- [ ] `BLOOD_NO_VERDICT_CACHE=1 blood test chiaro_core` passes
- [ ] Tests added/updated for new behavior or bug fixes
- [ ] Documentation (`README.md`, `docs/ROADMAP.md`, `llms.txt`) updated if public API or limits changed
- [ ] Contributions are licensed under MIT (see [`LICENSE`](LICENSE))
