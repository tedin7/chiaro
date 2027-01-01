# Security Policy

## Reporting a Vulnerability

Please report security issues privately via GitHub Security Advisories at:
<https://github.com/tedin7/chiaro/security/advisories/new>

## Security Model

- Speech recognition runs 100% offline on-device via `tedin7/phonema` with zero cloud audio uploads, zero trackers, and zero Java bytecode (`classes.dex`).
- `chiaro_core` declares `caps: []` with zero FFI.
- Local history and settings are stored only in app-private storage.
- Optional network access is used strictly when the user explicitly downloads a Whisper model inside the **Models** screen.

## Supported Versions

The latest Android release (`v1.1.x`) receives security fixes.
