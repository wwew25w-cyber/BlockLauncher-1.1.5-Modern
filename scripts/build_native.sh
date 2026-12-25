#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
NDK_DIR="${ANDROID_NDK_HOME:?ANDROID_NDK_HOME must point to Android NDK r16b}"

cd "$ROOT_DIR"

echo "=== Step 1: Preparing placeholder link-time stubs ==="
TOOLCHAIN_BIN=$(echo "$NDK_DIR"/toolchains/arm-linux-androideabi-4.9/prebuilt/linux-*/bin)
GCC="$TOOLCHAIN_BIN/arm-linux-androideabi-gcc"

mkdir -p jni/armeabi-v7a
echo "" | "$GCC" -x c -shared -nostdlib -Wl,-soname,libminecraftpe.so -o jni/armeabi-v7a/libminecraftpe.so -
echo "" | "$GCC" -x c -shared -nostdlib -Wl,-soname,libfmod.so -o jni/armeabi-v7a/libfmod.so -

echo "=== Step 2: Compiling object files (first pass) ==="
"$NDK_DIR/ndk-build" -k APP_ABI=armeabi-v7a -j"$(nproc)" || true

echo "=== Step 3: Generating exact link-time symbol stubs ==="
python3 scripts/gen_link_stubs.py \
    "$NDK_DIR" \
    "$ROOT_DIR/obj/local/armeabi-v7a" \
    "$ROOT_DIR/jni/armeabi-v7a" \
    "$ROOT_DIR/prebuilts/tinysubstrate-bin/armeabi-v7a/libmcpelauncher_tinysubstrate.so"

echo "=== Step 4: Linking libmcpelauncher.so and libmcpelauncher_lite.so ==="
"$NDK_DIR/ndk-build" APP_ABI=armeabi-v7a -j"$(nproc)"

echo "=== Step 5: Copying built native libraries to jniLibs/armeabi-v7a ==="
mkdir -p jniLibs/armeabi-v7a
cp -v libs/armeabi-v7a/libmcpelauncher.so jniLibs/armeabi-v7a/
cp -v libs/armeabi-v7a/libmcpelauncher_lite.so jniLibs/armeabi-v7a/
cp -v libs/armeabi-v7a/libmcpelauncher_tinysubstrate.so jniLibs/armeabi-v7a/
cp -v libs/armeabi-v7a/libgnustl_shared.so jniLibs/armeabi-v7a/

echo "=== Step 6: Cleaning temporary link-time stubs ==="
rm -rf jni/armeabi-v7a

echo "=== Native build complete! ==="
ls -lh jniLibs/armeabi-v7a/
