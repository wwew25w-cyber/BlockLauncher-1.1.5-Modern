#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
DYNARMIC_DIR="${DYNARMIC_DIR:-$HOME/dynarmic}"
BUILD_DIR="$ROOT_DIR/build_host_arm64"

# Locate a modern Android NDK (r25+ with Clang C++20)
NDK_DIR="${ANDROID_NDK_ARM64_HOME:-}"
if [ -z "$NDK_DIR" ] && [ -n "${ANDROID_NDK_LATEST_HOME:-}" ] && [ -d "${ANDROID_NDK_LATEST_HOME}" ]; then
    NDK_DIR="$ANDROID_NDK_LATEST_HOME"
fi
if [ -z "$NDK_DIR" ] && [ -n "${ANDROID_HOME:-}" ] && [ -d "$ANDROID_HOME/ndk" ]; then
    NDK_DIR="$(ls -d "$ANDROID_HOME"/ndk/* 2>/dev/null | sort -V | tail -n 1 || true)"
fi
if [ -z "$NDK_DIR" ] || [ ! -f "$NDK_DIR/build/cmake/android.toolchain.cmake" ]; then
    echo "ERROR: Could not locate modern Android NDK (with android.toolchain.cmake)."
    exit 1
fi

echo "Using modern Android NDK: $NDK_DIR"
echo "Using Dynarmic directory: $DYNARMIC_DIR"

if [ ! -d "$DYNARMIC_DIR/.git" ]; then
    echo "=== Cloning azahar-emu/dynarmic ==="
    git clone --depth 1 https://github.com/azahar-emu/dynarmic.git "$DYNARMIC_DIR"
fi

echo "=== Ensuring Dynarmic arm64 submodules (fmt, mcl, oaknut, robin-map) ==="
git -C "$DYNARMIC_DIR" submodule update --init --depth 1 externals/fmt externals/mcl externals/oaknut externals/robin-map

# Stage ONLY header-only Boost into an isolated directory so host /usr/include NEVER leaks into NDK Clang!
BOOST_STAGE="$BUILD_DIR/boost_isolated"
rm -rf "$BOOST_STAGE"
mkdir -p "$BOOST_STAGE/include" "$BOOST_STAGE/cmake"
ln -s /usr/include/boost "$BOOST_STAGE/include/boost"

cat > "$BOOST_STAGE/cmake/BoostConfig.cmake" << EOF
set(Boost_FOUND TRUE)
set(Boost_VERSION "1.83.0")
set(Boost_INCLUDE_DIRS "${BOOST_STAGE}/include")
if(NOT TARGET Boost::headers)
    add_library(Boost::headers INTERFACE IMPORTED)
    set_target_properties(Boost::headers PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${BOOST_STAGE}/include"
    )
endif()
if(NOT TARGET Boost::boost)
    add_library(Boost::boost INTERFACE IMPORTED)
    target_link_libraries(Boost::boost INTERFACE Boost::headers)
endif()
EOF

cat > "$BOOST_STAGE/cmake/BoostConfigVersion.cmake" << 'EOF'
set(PACKAGE_VERSION "1.83.0")
set(PACKAGE_VERSION_COMPATIBLE TRUE)
set(PACKAGE_VERSION_EXACT FALSE)
EOF

echo "=== Configuring CMake for libblhost.so (arm64-v8a, C++20, 16KB page aligned) ==="
cmake -S "$ROOT_DIR/host_arm64" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$NDK_DIR/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-26 \
    -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release \
    -DDYNARMIC_DIR="$DYNARMIC_DIR" \
    -DBoost_DIR="$BOOST_STAGE/cmake" \
    -DBoost_NO_BOOST_CMAKE=OFF \
    -DCMAKE_CXX_FLAGS="-include stdlib.h" \
    -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384"

echo "=== Building libblhost.so ==="
cmake --build "$BUILD_DIR" --target blhost -j"$(nproc)"

echo "=== Staging libblhost.so into jniLibs/arm64-v8a ==="
mkdir -p "$ROOT_DIR/jniLibs/arm64-v8a"
cp -v "$BUILD_DIR/libblhost.so" "$ROOT_DIR/jniLibs/arm64-v8a/libblhost.so"
ls -lh "$ROOT_DIR/jniLibs/arm64-v8a/libblhost.so"
