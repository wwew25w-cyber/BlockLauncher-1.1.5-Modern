#pragma once

#include "guest_memory.h"
#include "thunk_registry.h"
#include "thunks_android.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace blhost {

/**
 * Bridges all 15 EGL functions imported by MCPE 1.1.5 plus ~180 OpenGL ES 2.0/3.0/OES/EXT
 * functions returned dynamically via eglGetProcAddress() or dlsym("libGLESv2.so").
 */
class EglGlesBridge {
public:
    EglGlesBridge(GuestMemory& memory, ThunkRegistry& thunks, AndroidBridge& android_bridge);
    ~EglGlesBridge() = default;

    EglGlesBridge(const EglGlesBridge&) = delete;
    EglGlesBridge& operator=(const EglGlesBridge&) = delete;

    void RegisterThunks();

    // Looks up an EGL or GLESv2/3 symbol and returns its 32-bit guest trampoline address (0 if unknown).
    uint32_t FindProcAddress(const std::string& name);

    uint64_t SwapCount() const { return swap_count_; }
    int LiveFps() const { return live_fps_.load(std::memory_order_relaxed); }

    void SetCustomHitColor(bool enabled, uint32_t argb) {
        hit_color_argb_.store(argb, std::memory_order_relaxed);
        hit_color_enabled_.store(enabled, std::memory_order_relaxed);
    }

private:
    struct MappedBufferInfo {
        uint32_t guest_ptr = 0;
        void* host_ptr = nullptr;
        size_t length = 0;
        bool writable = true;
    };

    uint32_t WrapEglPtr(void* p);
    void* UnwrapEglPtr(uint32_t h) const;
    uint32_t InternGuestString(const char* s);
    void RegisterGlesThunks();
    void RegisterGlThunk(const char* name, ThunkRegistry::ThunkFn fn);

    GuestMemory& memory_;
    ThunkRegistry& thunks_;
    AndroidBridge& android_;

    mutable std::mutex mutex_;
    uint32_t next_egl_handle_ = 0x60000001u;
    std::unordered_map<uint32_t, void*> handle_to_ptr_;
    std::unordered_map<void*, uint32_t> ptr_to_handle_;
    std::unordered_map<std::string, uint32_t> string_cache_;
    std::unordered_map<std::string, uint32_t> gl_trampolines_;
    std::unordered_map<uint32_t, MappedBufferInfo> mapped_buffers_;
    uint64_t swap_count_ = 0;
    uint64_t fps_window_start_ns_ = 0;
    uint32_t fps_window_frames_ = 0;
    std::atomic<int> live_fps_{0};

    // GPU-level Custom Hit Color (intercepts MCPE entity shader OVERLAY_COLOR uniform)
    std::unordered_map<GLuint, GLint> overlay_color_locs_;
    GLuint current_program_ = 0;
    GLint current_overlay_loc_ = -1;
    std::atomic<bool> hit_color_enabled_{false};
    std::atomic<uint32_t> hit_color_argb_{0xFF38BDF8u};
};

}  // namespace blhost
