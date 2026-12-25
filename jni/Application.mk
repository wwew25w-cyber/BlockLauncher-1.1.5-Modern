
APP_ABI := armeabi-v7a
APP_PLATFORM := android-14
APP_CFLAGS := -O2 -std=gnu99 -Wall
APP_CPPFLAGS += -std=c++11 -Wno-invalid-offsetof -Wno-pmf-conversions

APP_STL := gnustl_shared
APP_DEPRECATED_HEADERS := true

NDK_TOOLCHAIN_VERSION=4.9
