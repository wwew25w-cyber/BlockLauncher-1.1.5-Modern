cmake_minimum_required(VERSION 3.22)
project(blhost LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT DEFINED DYNARMIC_DIR)
    message(FATAL_ERROR "DYNARMIC_DIR must be set to the cloned azahar-emu/dynarmic directory")
endif()

# Configure Dynarmic for Android arm64-v8a executing ARMv7 (A32) guest code
set(DYNARMIC_FRONTENDS "A32" CACHE STRING "" FORCE)
set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_USE_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_FATAL_ERRORS OFF CACHE BOOL "" FORCE)
set(DYNARMIC_ENABLE_NO_EXECUTE_SUPPORT OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

add_subdirectory("${DYNARMIC_DIR}" "${CMAKE_BINARY_DIR}/dynarmic")

add_library(blhost SHARED
    src/bl_log.cpp
    src/dynarmic_selftest.cpp
    src/guest_memory.cpp
    src/guest_cpu.cpp
    src/thunk_registry.cpp
    src/thunks_posix.cpp
    src/thunks_pthread.cpp
    src/jni_bridge_32.cpp
    src/apk_asset_reader.cpp
    src/thunks_android.cpp
    src/thunks_egl_gles.cpp
    src/elf32_loader.cpp
    src/mcpe_runtime.cpp
    src/bl_jni_trampolines_gen.cpp
    src/stage2_runner.cpp
    src/stage3_runner.cpp
    src/jni_bridge.cpp
)

target_include_directories(blhost PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(blhost PRIVATE
    dynarmic
    log
    android
    EGL
    GLESv3
    z
)

target_compile_options(blhost PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
)

target_link_options(blhost PRIVATE
    -Wl,-z,max-page-size=16384
)
