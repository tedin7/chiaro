#!/usr/bin/env bash
# Build and sign the zero-Java, 100% pure-Blood Chiaro Android arm64-v8a APK (16 KiB aligned).
# Usage:
#   ./scripts/build-apk.sh             # builds & signs dist/chiaro-arm64-release.apk
#   ./scripts/build-apk.sh --unsigned  # builds unsigned dist/chiaro-arm64-unsigned.apk (for F-Droid CI)
set -euo pipefail

UNSIGNED=0
for arg in "$@"; do
    case "$arg" in
        --unsigned) UNSIGNED=1 ;;
        *)
            echo "Unknown argument: $arg" >&2
            echo "Usage: $0 [--unsigned]" >&2
            exit 2
            ;;
    esac
done

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-$HOME/android-sdk}"
NDK="${ANDROID_NDK_HOME:-$SDK/ndk/27.2.12479018}"
BUILD_TOOLS="${ANDROID_BUILD_TOOLS:-$SDK/build-tools/36.1.0}"
ANDROID_JAR="${ANDROID_JAR:-$SDK/platforms/android-36/android.jar}"
BLOOD_BIN="${BLOOD_BIN:-$(command -v blood || echo "$HOME/.blood/toolchains/v0.0.23/blood")}"

export ANDROID_HOME="$SDK"
export ANDROID_NDK_HOME="$NDK"
export PATH="$(dirname "$BLOOD_BIN"):$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"

OUT_DIR="$ROOT/dist"
BUILD_DIR="$ROOT/build-apk"
mkdir -p "$OUT_DIR" "$BUILD_DIR"

echo "==> 1/5 Compiling libchiaro.so (100% pure-Blood + phonema -> android-arm64 cdylib, --release)"
cd "$ROOT"
"$BLOOD_BIN" build chiaro_android.main --release --emit cdylib --target android-arm64 -o "$BUILD_DIR/libchiaro.so"

echo "==> 2/5 Stripping debug symbols & verifying 16 KiB ELF LOAD alignment"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip" "$BUILD_DIR/libchiaro.so"
readelf -l -W "$BUILD_DIR/libchiaro.so" | grep LOAD || true

echo "==> 3/5 Generating Terracotta waveform icon & linking AndroidManifest.xml with aapt2"
UNALIGNED="$BUILD_DIR/chiaro-unaligned.apk"
ALIGNED="$BUILD_DIR/chiaro-aligned.apk"

ICON_DIR="$ROOT/chiaro_android/res/mipmap-xxxhdpi"
mkdir -p "$ICON_DIR" "$BUILD_DIR/res-flat"
python3 - "$ICON_DIR/ic_launcher.png" 192 << 'PY'
import math, struct, sys, zlib

out_path = sys.argv[1]
W = H = int(sys.argv[2])
rows = bytearray()
cx, cy = W * 0.5, H * 0.5
bars = [(-0.46, 0.16), (-0.23, 0.34), (0.0, 0.50), (0.23, 0.30), (0.46, 0.18)]

for y in range(H):
    rows.append(0)
    for x in range(W):
        dx = (x - cx) / (W * 0.5)
        dy = (y - cy) / (H * 0.5)
        sd = (abs(dx) ** 4.2 + abs(dy) ** 4.2) ** (1.0 / 4.2)
        if sd > 0.96:
            rows.extend((0, 0, 0, 0))
            continue
        alpha = max(0.0, min(1.0, (0.96 - sd) * 28.0))
        t = y / H
        r = 249.0 - t * 9.0
        g = 247.0 - t * 11.0
        b = 242.0 - t * 13.0
        glow = math.exp(-(dx * dx + dy * dy) * 3.4)
        r = r * (1.0 - glow * 0.08) + 198.0 * (glow * 0.08)
        g = g * (1.0 - glow * 0.08) + 113.0 * (glow * 0.08)
        b = b * (1.0 - glow * 0.08) + 57.0 * (glow * 0.08)
        for bx, bh in bars:
            adx = abs(dx - bx)
            ady = max(0.0, abs(dy) - (bh - 0.075))
            d_pill = math.hypot(adx, ady)
            if d_pill < 0.075:
                cov = max(0.0, min(1.0, (0.075 - d_pill) * 45.0))
                if abs(bx) < 0.01:
                    br, bg, bb = 198.0, 113.0, 57.0
                else:
                    br, bg, bb = 38.0, 34.0, 31.0
                r = r * (1.0 - cov) + br * cov
                g = g * (1.0 - cov) + bg * cov
                b = b * (1.0 - cov) + bb * cov
        if sd > 0.90:
            rim = (sd - 0.90) / 0.06
            r = r * (1.0 - rim * 0.12) + 198.0 * (rim * 0.12)
            g = g * (1.0 - rim * 0.12) + 185.0 * (rim * 0.12)
            b = b * (1.0 - rim * 0.12) + 170.0 * (rim * 0.12)
        rows.extend((int(max(0, min(255, r))), int(max(0, min(255, g))), int(max(0, min(255, b))), int(alpha * 255)))

def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

ihdr = struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b"")
open(out_path, "wb").write(png)
PY

"$BUILD_TOOLS/aapt2" compile "$ICON_DIR/ic_launcher.png" -o "$BUILD_DIR/res-flat/"
"$BUILD_TOOLS/aapt2" link \
    --manifest "$ROOT/chiaro_android/AndroidManifest.xml" \
    -I "$ANDROID_JAR" \
    "$BUILD_DIR/res-flat/mipmap-xxxhdpi_ic_launcher.png.flat" \
    -o "$UNALIGNED"

echo "==> 4/5 Packing ONLY libchiaro.so uncompressed (ZIP_STORED) and aligning to 16 KiB"
python3 - "$UNALIGNED" "$BUILD_DIR/libchiaro.so" << 'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], 'a') as z:
    z.write(sys.argv[2], 'lib/arm64-v8a/libchiaro.so', compress_type=zipfile.ZIP_STORED)
PY

"$BUILD_TOOLS/zipalign" -P 16 -f 4 "$UNALIGNED" "$ALIGNED"
"$BUILD_TOOLS/zipalign" -c -P 16 4 "$ALIGNED"

if [ "$UNSIGNED" -eq 1 ]; then
    APK_OUT="$OUT_DIR/chiaro-arm64-unsigned.apk"
    cp "$ALIGNED" "$APK_OUT"
    echo "==> 5/5 Unsigned F-Droid APK ready: $APK_OUT"
    ls -lh "$BUILD_DIR/libchiaro.so" "$APK_OUT"
    exit 0
fi

APK_OUT="$OUT_DIR/chiaro-arm64-release.apk"
echo "==> 5/5 Signing APK (v3) and verifying"
DEFAULT_KS="$BUILD_DIR/chiaro-dev.keystore"
if [ -f "$HOME/.config/chiaro-signing/chiaro-release.keystore" ]; then
    DEFAULT_KS="$HOME/.config/chiaro-signing/chiaro-release.keystore"
fi
KEYSTORE="${CHIARO_KEYSTORE:-$DEFAULT_KS}"
KS_PASS="${CHIARO_KEYSTORE_PASS:-chiaro-blood-dev-2026}"
KS_ALIAS="${CHIARO_KEYSTORE_ALIAS:-chiaro}"

if [ ! -f "$KEYSTORE" ]; then
    keytool -genkeypair -v -keystore "$KEYSTORE" -alias "$KS_ALIAS" \
        -keyalg RSA -keysize 2048 -validity 10000 \
        -storepass "$KS_PASS" -keypass "$KS_PASS" \
        -dname "CN=Chiaro, OU=Blood, O=Chiaro, C=IT"
fi

"$BUILD_TOOLS/apksigner" sign \
    --ks "$KEYSTORE" \
    --ks-key-alias "$KS_ALIAS" \
    --ks-pass "pass:$KS_PASS" \
    --key-pass "pass:$KS_PASS" \
    --out "$APK_OUT" \
    "$ALIGNED"

"$BUILD_TOOLS/apksigner" verify --verbose "$APK_OUT"
ls -lh "$BUILD_DIR/libchiaro.so" "$APK_OUT"
