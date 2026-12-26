#include "thunks_egl_gles.h"
#include "bl_log.h"
#include "guest_cpu.h"

#include <GLES2/gl2ext.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <vector>

namespace blhost {

namespace {

inline uint32_t ArgU32(GuestCpu& cpu, uint32_t idx) {
    if (idx < 4) return cpu.Regs()[idx];
    return cpu.Memory().Read32(cpu.Regs()[13] + (idx - 4u) * 4u);
}

inline int32_t ArgI32(GuestCpu& cpu, uint32_t idx) {
    return static_cast<int32_t>(ArgU32(cpu, idx));
}

inline float ArgF32(GuestCpu& cpu, uint32_t idx) {
    uint32_t u = ArgU32(cpu, idx);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline void* GuestPtr(GuestCpu& cpu, uint32_t addr) {
    return addr ? static_cast<void*>(cpu.Memory().GuestToHost(addr)) : nullptr;
}

inline const void* ConstGuestPtr(GuestCpu& cpu, uint32_t addr) {
    return addr ? static_cast<const void*>(cpu.Memory().GuestToHost(addr)) : nullptr;
}

inline const char* GuestCStrPtr(GuestCpu& cpu, uint32_t addr) {
    return addr ? reinterpret_cast<const char*>(cpu.Memory().GuestToHost(addr)) : nullptr;
}

std::vector<EGLint> ReadEglAttribs(GuestMemory& mem, uint32_t guest_ptr) {
    std::vector<EGLint> attribs;
    if (!guest_ptr) return attribs;
    for (uint32_t i = 0; i < 128; ++i) {
        EGLint v = static_cast<EGLint>(mem.Read32(guest_ptr + i * 4u));
        attribs.push_back(v);
        if (v == EGL_NONE) break;
    }
    if (attribs.empty() || attribs.back() != EGL_NONE) attribs.push_back(EGL_NONE);
    return attribs;
}

}  // namespace

EglGlesBridge::EglGlesBridge(GuestMemory& memory, ThunkRegistry& thunks, AndroidBridge& android_bridge)
    : memory_(memory), thunks_(thunks), android_(android_bridge) {}

uint32_t EglGlesBridge::WrapEglPtr(void* p) {
    if (!p) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = ptr_to_handle_.find(p);
    if (it != ptr_to_handle_.end()) return it->second;
    uint32_t h = next_egl_handle_++;
    handle_to_ptr_[h] = p;
    ptr_to_handle_[p] = h;
    return h;
}

void* EglGlesBridge::UnwrapEglPtr(uint32_t h) const {
    if (!h) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = handle_to_ptr_.find(h);
    return it != handle_to_ptr_.end() ? it->second : nullptr;
}

uint32_t EglGlesBridge::InternGuestString(const char* s) {
    if (!s) return 0;
    std::string key(s);
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = string_cache_.find(key);
    if (it != string_cache_.end()) return it->second;
    uint32_t addr = memory_.WriteCStringToHeap(key);
    string_cache_[key] = addr;
    return addr;
}

void EglGlesBridge::RegisterGlThunk(const char* name, ThunkRegistry::ThunkFn fn) {
    uint32_t addr = thunks_.RegisterThunk(name, std::move(fn));
    std::lock_guard<std::mutex> lk(mutex_);
    gl_trampolines_[name] = addr;
}

uint32_t EglGlesBridge::FindProcAddress(const std::string& name) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = gl_trampolines_.find(name);
        if (it != gl_trampolines_.end()) return it->second;
    }
    uint32_t sym = thunks_.Resolve(name);
    if (sym) return sym;
    static std::atomic<int> unk_gl_cnt{0};
    int n = unk_gl_cnt.fetch_add(1);
    if (n < 5) {
        LogWarn("[EGL/GLES] Unknown eglGetProcAddress('%s') -> 0", name.c_str());
    } else if (n == 5) {
        LogInfo("[EGL/GLES] Suppressing further optional extension eglGetProcAddress warnings");
    }
    return 0;
}

void EglGlesBridge::RegisterThunks() {
    // ===== 1. EGL (15 imported + auxiliary EGL functions) =====
    thunks_.RegisterThunk("eglGetDisplay", [this](GuestCpu& cpu) {
        uint32_t native_dpy = cpu.Regs()[0];
        EGLNativeDisplayType host_dpy = (native_dpy == 0)
            ? EGL_DEFAULT_DISPLAY
            : reinterpret_cast<EGLNativeDisplayType>(UnwrapEglPtr(native_dpy));
        EGLDisplay dpy = ::eglGetDisplay(host_dpy);
        uint32_t h = WrapEglPtr(dpy);
        LogInfo("[EGL] eglGetDisplay(%u) -> host=%p handle=0x%08x", native_dpy, dpy, h);
        cpu.Regs()[0] = h;
        return true;
    });

    thunks_.RegisterThunk("eglInitialize", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        uint32_t maj_ptr = cpu.Regs()[1];
        uint32_t min_ptr = cpu.Regs()[2];
        EGLint maj = 0, min = 0;
        EGLBoolean ok = ::eglInitialize(dpy, &maj, &min);
        if (maj_ptr) memory_.Write32(maj_ptr, static_cast<uint32_t>(maj));
        if (min_ptr) memory_.Write32(min_ptr, static_cast<uint32_t>(min));
        LogInfo("[EGL] eglInitialize(dpy=%p) -> ok=%u ver=%d.%d", dpy, ok, maj, min);
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglTerminate", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLBoolean ok = ::eglTerminate(dpy);
        LogInfo("[EGL] eglTerminate(dpy=%p) -> %u", dpy, ok);
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglQueryString", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLint name = static_cast<EGLint>(cpu.Regs()[1]);
        const char* s = ::eglQueryString(dpy, name);
        cpu.Regs()[0] = InternGuestString(s);
        return true;
    });

    thunks_.RegisterThunk("eglGetError", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::eglGetError());
        return true;
    });

    thunks_.RegisterThunk("eglChooseConfig", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        uint32_t attrib_ptr = cpu.Regs()[1];
        uint32_t configs_out = cpu.Regs()[2];
        EGLint config_size = static_cast<EGLint>(cpu.Regs()[3]);
        uint32_t num_config_ptr = ArgU32(cpu, 4);

        auto attribs = ReadEglAttribs(memory_, attrib_ptr);
        std::vector<EGLConfig> host_configs(configs_out && config_size > 0 ? static_cast<size_t>(config_size) : 0);
        EGLint num_cfg = 0;
        EGLBoolean ok = ::eglChooseConfig(
            dpy,
            attrib_ptr ? attribs.data() : nullptr,
            host_configs.empty() ? nullptr : host_configs.data(),
            config_size,
            &num_cfg);
        if (ok && configs_out && !host_configs.empty()) {
            EGLint n = std::min(num_cfg, config_size);
            for (EGLint i = 0; i < n; ++i) {
                memory_.Write32(configs_out + static_cast<uint32_t>(i) * 4u, WrapEglPtr(host_configs[i]));
            }
        }
        if (num_config_ptr) memory_.Write32(num_config_ptr, static_cast<uint32_t>(num_cfg));
        LogInfo("[EGL] eglChooseConfig -> ok=%u num=%d", ok, num_cfg);
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglGetConfigs", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        uint32_t configs_out = cpu.Regs()[1];
        EGLint config_size = static_cast<EGLint>(cpu.Regs()[2]);
        uint32_t num_config_ptr = cpu.Regs()[3];
        std::vector<EGLConfig> host_configs(configs_out && config_size > 0 ? static_cast<size_t>(config_size) : 0);
        EGLint num_cfg = 0;
        EGLBoolean ok = ::eglGetConfigs(
            dpy,
            host_configs.empty() ? nullptr : host_configs.data(),
            config_size,
            &num_cfg);
        if (ok && configs_out && !host_configs.empty()) {
            EGLint n = std::min(num_cfg, config_size);
            for (EGLint i = 0; i < n; ++i) {
                memory_.Write32(configs_out + static_cast<uint32_t>(i) * 4u, WrapEglPtr(host_configs[i]));
            }
        }
        if (num_config_ptr) memory_.Write32(num_config_ptr, static_cast<uint32_t>(num_cfg));
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglGetConfigAttrib", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLConfig cfg = UnwrapEglPtr(cpu.Regs()[1]);
        EGLint attr = static_cast<EGLint>(cpu.Regs()[2]);
        uint32_t val_ptr = cpu.Regs()[3];
        EGLint val = 0;
        EGLBoolean ok = ::eglGetConfigAttrib(dpy, cfg, attr, &val);
        if (ok && val_ptr) memory_.Write32(val_ptr, static_cast<uint32_t>(val));
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglCreateWindowSurface", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLConfig cfg = UnwrapEglPtr(cpu.Regs()[1]);
        ANativeWindow* win = android_.UnwrapWindow(cpu.Regs()[2]);
        uint32_t attrib_ptr = cpu.Regs()[3];
        auto attribs = ReadEglAttribs(memory_, attrib_ptr);
        EGLSurface surf = ::eglCreateWindowSurface(dpy, cfg, win, attrib_ptr ? attribs.data() : nullptr);
        uint32_t h = WrapEglPtr(surf);
        LogInfo("[EGL] eglCreateWindowSurface(win=%p) -> surf=%p handle=0x%08x (err=0x%x)",
                win, surf, h, ::eglGetError());
        cpu.Regs()[0] = h;
        return true;
    });

    thunks_.RegisterThunk("eglCreatePbufferSurface", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLConfig cfg = UnwrapEglPtr(cpu.Regs()[1]);
        uint32_t attrib_ptr = cpu.Regs()[2];
        auto attribs = ReadEglAttribs(memory_, attrib_ptr);
        EGLSurface surf = ::eglCreatePbufferSurface(dpy, cfg, attrib_ptr ? attribs.data() : nullptr);
        cpu.Regs()[0] = WrapEglPtr(surf);
        return true;
    });

    thunks_.RegisterThunk("eglDestroySurface", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLSurface surf = UnwrapEglPtr(cpu.Regs()[1]);
        cpu.Regs()[0] = static_cast<uint32_t>(::eglDestroySurface(dpy, surf));
        return true;
    });

    thunks_.RegisterThunk("eglQuerySurface", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLSurface surf = UnwrapEglPtr(cpu.Regs()[1]);
        EGLint attr = static_cast<EGLint>(cpu.Regs()[2]);
        uint32_t val_ptr = cpu.Regs()[3];
        EGLint val = 0;
        EGLBoolean ok = ::eglQuerySurface(dpy, surf, attr, &val);
        if (ok && val_ptr) memory_.Write32(val_ptr, static_cast<uint32_t>(val));
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglCreateContext", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLConfig cfg = UnwrapEglPtr(cpu.Regs()[1]);
        EGLContext share = UnwrapEglPtr(cpu.Regs()[2]);
        uint32_t attrib_ptr = cpu.Regs()[3];
        auto attribs = ReadEglAttribs(memory_, attrib_ptr);
        EGLContext ctx = ::eglCreateContext(dpy, cfg, share, attrib_ptr ? attribs.data() : nullptr);
        uint32_t h = WrapEglPtr(ctx);
        LogInfo("[EGL] eglCreateContext -> ctx=%p handle=0x%08x", ctx, h);
        cpu.Regs()[0] = h;
        return true;
    });

    thunks_.RegisterThunk("eglDestroyContext", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLContext ctx = UnwrapEglPtr(cpu.Regs()[1]);
        cpu.Regs()[0] = static_cast<uint32_t>(::eglDestroyContext(dpy, ctx));
        return true;
    });

    thunks_.RegisterThunk("eglMakeCurrent", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLSurface draw = UnwrapEglPtr(cpu.Regs()[1]);
        EGLSurface read = UnwrapEglPtr(cpu.Regs()[2]);
        EGLContext ctx = UnwrapEglPtr(cpu.Regs()[3]);
        EGLBoolean ok = ::eglMakeCurrent(dpy, draw, read, ctx);
        LogInfo("[EGL] eglMakeCurrent(draw=%p, ctx=%p) -> ok=%u", draw, ctx, ok);
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglSwapBuffers", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLSurface surf = UnwrapEglPtr(cpu.Regs()[1]);
        EGLBoolean ok = ::eglSwapBuffers(dpy, surf);
        swap_count_++;
        struct timespec ts {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_ns = static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL +
                          static_cast<uint64_t>(ts.tv_nsec);
        if (fps_window_start_ns_ == 0) {
            fps_window_start_ns_ = now_ns;
            fps_window_frames_ = 0;
        }
        fps_window_frames_++;
        uint64_t elapsed_ns = now_ns - fps_window_start_ns_;
        if (elapsed_ns >= 500000000ULL) {
            int fps = static_cast<int>((static_cast<uint64_t>(fps_window_frames_) * 1000000000ULL +
                                        elapsed_ns / 2ULL) / elapsed_ns);
            live_fps_.store(fps, std::memory_order_relaxed);
            fps_window_start_ns_ = now_ns;
            fps_window_frames_ = 0;
        }
        if (swap_count_ == 1 || swap_count_ == 10 || swap_count_ == 60 || (swap_count_ % 300) == 0) {
            LogInfo("[EGL] eglSwapBuffers frame #%llu ok=%u fps=%d",
                    static_cast<unsigned long long>(swap_count_), ok,
                    live_fps_.load(std::memory_order_relaxed));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglSwapInterval", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLint interval = static_cast<EGLint>(cpu.Regs()[1]);
        cpu.Regs()[0] = static_cast<uint32_t>(::eglSwapInterval(dpy, interval));
        return true;
    });

    thunks_.RegisterThunk("eglBindAPI", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::eglBindAPI(cpu.Regs()[0]));
        return true;
    });

    thunks_.RegisterThunk("eglQueryContext", [this](GuestCpu& cpu) {
        EGLDisplay dpy = UnwrapEglPtr(cpu.Regs()[0]);
        EGLContext ctx = UnwrapEglPtr(cpu.Regs()[1]);
        EGLint attr = static_cast<EGLint>(cpu.Regs()[2]);
        uint32_t val_ptr = cpu.Regs()[3];
        EGLint val = 0;
        EGLBoolean ok = ::eglQueryContext(dpy, ctx, attr, &val);
        if (ok && val_ptr) memory_.Write32(val_ptr, static_cast<uint32_t>(val));
        cpu.Regs()[0] = static_cast<uint32_t>(ok);
        return true;
    });

    thunks_.RegisterThunk("eglGetCurrentDisplay", [this](GuestCpu& cpu) {
        cpu.Regs()[0] = WrapEglPtr(::eglGetCurrentDisplay());
        return true;
    });
    thunks_.RegisterThunk("eglGetCurrentContext", [this](GuestCpu& cpu) {
        cpu.Regs()[0] = WrapEglPtr(::eglGetCurrentContext());
        return true;
    });
    thunks_.RegisterThunk("eglGetCurrentSurface", [this](GuestCpu& cpu) {
        cpu.Regs()[0] = WrapEglPtr(::eglGetCurrentSurface(static_cast<EGLint>(cpu.Regs()[0])));
        return true;
    });

    thunks_.RegisterThunk("eglGetProcAddress", [this](GuestCpu& cpu) {
        std::string name = memory_.ReadCString(cpu.Regs()[0], 256);
        cpu.Regs()[0] = FindProcAddress(name);
        return true;
    });

    // ===== 2. OpenGL ES 2.0 + 3.0 + OES/EXT thunks =====
    RegisterGlesThunks();
}

void EglGlesBridge::RegisterGlesThunks() {
    // --- State & Pipeline ---
    RegisterGlThunk("glActiveTexture", [](GuestCpu& c) { ::glActiveTexture(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glBindBuffer", [](GuestCpu& c) { ::glBindBuffer(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBindFramebuffer", [](GuestCpu& c) { ::glBindFramebuffer(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBindRenderbuffer", [](GuestCpu& c) { ::glBindRenderbuffer(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBindTexture", [](GuestCpu& c) { ::glBindTexture(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBlendColor", [](GuestCpu& c) { ::glBlendColor(ArgF32(c, 0), ArgF32(c, 1), ArgF32(c, 2), ArgF32(c, 3)); return true; });
    RegisterGlThunk("glBlendEquation", [](GuestCpu& c) { ::glBlendEquation(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glBlendEquationSeparate", [](GuestCpu& c) { ::glBlendEquationSeparate(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBlendFunc", [](GuestCpu& c) { ::glBlendFunc(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glBlendFuncSeparate", [](GuestCpu& c) { ::glBlendFuncSeparate(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2), ArgU32(c, 3)); return true; });
    RegisterGlThunk("glClear", [](GuestCpu& c) { ::glClear(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glClearColor", [](GuestCpu& c) { ::glClearColor(ArgF32(c, 0), ArgF32(c, 1), ArgF32(c, 2), ArgF32(c, 3)); return true; });
    RegisterGlThunk("glClearDepthf", [](GuestCpu& c) { ::glClearDepthf(ArgF32(c, 0)); return true; });
    RegisterGlThunk("glClearStencil", [](GuestCpu& c) { ::glClearStencil(ArgI32(c, 0)); return true; });
    RegisterGlThunk("glColorMask", [](GuestCpu& c) {
        ::glColorMask(ArgU32(c, 0) != 0, ArgU32(c, 1) != 0, ArgU32(c, 2) != 0, ArgU32(c, 3) != 0);
        return true;
    });
    RegisterGlThunk("glCullFace", [](GuestCpu& c) { ::glCullFace(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glDepthFunc", [](GuestCpu& c) { ::glDepthFunc(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glDepthMask", [](GuestCpu& c) { ::glDepthMask(ArgU32(c, 0) != 0); return true; });
    RegisterGlThunk("glDepthRangef", [](GuestCpu& c) { ::glDepthRangef(ArgF32(c, 0), ArgF32(c, 1)); return true; });
    RegisterGlThunk("glDisable", [](GuestCpu& c) { ::glDisable(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glDisableVertexAttribArray", [](GuestCpu& c) { ::glDisableVertexAttribArray(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glEnable", [](GuestCpu& c) { ::glEnable(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glEnableVertexAttribArray", [](GuestCpu& c) { ::glEnableVertexAttribArray(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glFinish", [](GuestCpu&) { ::glFinish(); return true; });
    RegisterGlThunk("glFlush", [](GuestCpu&) { ::glFlush(); return true; });
    RegisterGlThunk("glFrontFace", [](GuestCpu& c) { ::glFrontFace(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glHint", [](GuestCpu& c) { ::glHint(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glLineWidth", [](GuestCpu& c) { ::glLineWidth(ArgF32(c, 0)); return true; });
    RegisterGlThunk("glPixelStorei", [](GuestCpu& c) { ::glPixelStorei(ArgU32(c, 0), ArgI32(c, 1)); return true; });
    RegisterGlThunk("glPolygonOffset", [](GuestCpu& c) { ::glPolygonOffset(ArgF32(c, 0), ArgF32(c, 1)); return true; });
    RegisterGlThunk("glSampleCoverage", [](GuestCpu& c) { ::glSampleCoverage(ArgF32(c, 0), ArgU32(c, 1) != 0); return true; });
    RegisterGlThunk("glScissor", [](GuestCpu& c) { ::glScissor(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3)); return true; });
    RegisterGlThunk("glStencilFunc", [](GuestCpu& c) { ::glStencilFunc(ArgU32(c, 0), ArgI32(c, 1), ArgU32(c, 2)); return true; });
    RegisterGlThunk("glStencilFuncSeparate", [](GuestCpu& c) { ::glStencilFuncSeparate(ArgU32(c, 0), ArgU32(c, 1), ArgI32(c, 2), ArgU32(c, 3)); return true; });
    RegisterGlThunk("glStencilMask", [](GuestCpu& c) { ::glStencilMask(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glStencilMaskSeparate", [](GuestCpu& c) { ::glStencilMaskSeparate(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glStencilOp", [](GuestCpu& c) { ::glStencilOp(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2)); return true; });
    RegisterGlThunk("glStencilOpSeparate", [](GuestCpu& c) { ::glStencilOpSeparate(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2), ArgU32(c, 3)); return true; });
    RegisterGlThunk("glViewport", [](GuestCpu& c) { ::glViewport(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3)); return true; });

    // --- Buffers & Objects ---
    RegisterGlThunk("glBufferData", [](GuestCpu& c) {
        ::glBufferData(ArgU32(c, 0), static_cast<GLsizeiptr>(ArgI32(c, 1)), ConstGuestPtr(c, ArgU32(c, 2)), ArgU32(c, 3));
        return true;
    });
    RegisterGlThunk("glBufferSubData", [](GuestCpu& c) {
        ::glBufferSubData(ArgU32(c, 0), static_cast<GLintptr>(ArgI32(c, 1)), static_cast<GLsizeiptr>(ArgI32(c, 2)), ConstGuestPtr(c, ArgU32(c, 3)));
        return true;
    });
    RegisterGlThunk("glGenBuffers", [](GuestCpu& c) { ::glGenBuffers(ArgI32(c, 0), static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glDeleteBuffers", [](GuestCpu& c) { ::glDeleteBuffers(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGenFramebuffers", [](GuestCpu& c) { ::glGenFramebuffers(ArgI32(c, 0), static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glDeleteFramebuffers", [](GuestCpu& c) { ::glDeleteFramebuffers(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGenRenderbuffers", [](GuestCpu& c) { ::glGenRenderbuffers(ArgI32(c, 0), static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glDeleteRenderbuffers", [](GuestCpu& c) { ::glDeleteRenderbuffers(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGenTextures", [](GuestCpu& c) { ::glGenTextures(ArgI32(c, 0), static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glDeleteTextures", [](GuestCpu& c) { ::glDeleteTextures(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGenerateMipmap", [](GuestCpu& c) { ::glGenerateMipmap(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glCheckFramebufferStatus", [](GuestCpu& c) { c.Regs()[0] = ::glCheckFramebufferStatus(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glFramebufferRenderbuffer", [](GuestCpu& c) {
        ::glFramebufferRenderbuffer(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2), ArgU32(c, 3));
        return true;
    });
    RegisterGlThunk("glFramebufferTexture2D", [](GuestCpu& c) {
        ::glFramebufferTexture2D(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2), ArgU32(c, 3), ArgI32(c, 4));
        return true;
    });
    RegisterGlThunk("glRenderbufferStorage", [](GuestCpu& c) {
        ::glRenderbufferStorage(ArgU32(c, 0), ArgU32(c, 1), ArgI32(c, 2), ArgI32(c, 3));
        return true;
    });

    // --- Textures ---
    RegisterGlThunk("glTexImage2D", [](GuestCpu& c) {
        ::glTexImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                       ArgI32(c, 4), ArgI32(c, 5), ArgU32(c, 6), ArgU32(c, 7),
                       ConstGuestPtr(c, ArgU32(c, 8)));
        return true;
    });
    RegisterGlThunk("glTexSubImage2D", [](GuestCpu& c) {
        ::glTexSubImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                          ArgI32(c, 4), ArgI32(c, 5), ArgU32(c, 6), ArgU32(c, 7),
                          ConstGuestPtr(c, ArgU32(c, 8)));
        return true;
    });
    RegisterGlThunk("glCompressedTexImage2D", [](GuestCpu& c) {
        ::glCompressedTexImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgU32(c, 2), ArgI32(c, 3),
                                 ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6),
                                 ConstGuestPtr(c, ArgU32(c, 7)));
        return true;
    });
    RegisterGlThunk("glCompressedTexSubImage2D", [](GuestCpu& c) {
        ::glCompressedTexSubImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                                    ArgI32(c, 4), ArgI32(c, 5), ArgU32(c, 6), ArgI32(c, 7),
                                    ConstGuestPtr(c, ArgU32(c, 8)));
        return true;
    });
    RegisterGlThunk("glCopyTexImage2D", [](GuestCpu& c) {
        ::glCopyTexImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgU32(c, 2), ArgI32(c, 3),
                           ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6), ArgI32(c, 7));
        return true;
    });
    RegisterGlThunk("glCopyTexSubImage2D", [](GuestCpu& c) {
        ::glCopyTexSubImage2D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                              ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6), ArgI32(c, 7));
        return true;
    });
    RegisterGlThunk("glTexParameterf", [](GuestCpu& c) { ::glTexParameterf(ArgU32(c, 0), ArgU32(c, 1), ArgF32(c, 2)); return true; });
    RegisterGlThunk("glTexParameterfv", [](GuestCpu& c) { ::glTexParameterfv(ArgU32(c, 0), ArgU32(c, 1), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glTexParameteri", [](GuestCpu& c) { ::glTexParameteri(ArgU32(c, 0), ArgU32(c, 1), ArgI32(c, 2)); return true; });
    RegisterGlThunk("glTexParameteriv", [](GuestCpu& c) { ::glTexParameteriv(ArgU32(c, 0), ArgU32(c, 1), static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glReadPixels", [](GuestCpu& c) {
        ::glReadPixels(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                       ArgU32(c, 4), ArgU32(c, 5), GuestPtr(c, ArgU32(c, 6)));
        return true;
    });

    // --- Shaders & Programs ---
    RegisterGlThunk("glCreateProgram", [](GuestCpu& c) { c.Regs()[0] = ::glCreateProgram(); return true; });
    RegisterGlThunk("glCreateShader", [](GuestCpu& c) { c.Regs()[0] = ::glCreateShader(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glAttachShader", [](GuestCpu& c) { ::glAttachShader(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glDetachShader", [](GuestCpu& c) { ::glDetachShader(ArgU32(c, 0), ArgU32(c, 1)); return true; });
    RegisterGlThunk("glCompileShader", [](GuestCpu& c) { ::glCompileShader(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glDeleteProgram", [this](GuestCpu& c) {
        GLuint prog = ArgU32(c, 0);
        {
            std::lock_guard<std::mutex> lk(mutex_);
            overlay_color_locs_.erase(prog);
            if (current_program_ == prog) {
                current_program_ = 0;
                current_overlay_loc_ = -1;
            }
        }
        ::glDeleteProgram(prog);
        return true;
    });
    RegisterGlThunk("glDeleteShader", [](GuestCpu& c) { ::glDeleteShader(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glLinkProgram", [](GuestCpu& c) { ::glLinkProgram(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glUseProgram", [this](GuestCpu& c) {
        GLuint prog = ArgU32(c, 0);
        ::glUseProgram(prog);
        {
            std::lock_guard<std::mutex> lk(mutex_);
            current_program_ = prog;
            auto it = overlay_color_locs_.find(prog);
            current_overlay_loc_ = (it != overlay_color_locs_.end()) ? it->second : -1;
        }
        return true;
    });
    RegisterGlThunk("glValidateProgram", [](GuestCpu& c) { ::glValidateProgram(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glReleaseShaderCompiler", [](GuestCpu&) { ::glReleaseShaderCompiler(); return true; });
    RegisterGlThunk("glBindAttribLocation", [](GuestCpu& c) {
        ::glBindAttribLocation(ArgU32(c, 0), ArgU32(c, 1), GuestCStrPtr(c, ArgU32(c, 2)));
        return true;
    });
    RegisterGlThunk("glShaderSource", [](GuestCpu& c) {
        GLuint shader = ArgU32(c, 0);
        GLsizei count = ArgI32(c, 1);
        uint32_t strings_arr = ArgU32(c, 2);
        const GLint* lengths = static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 3)));
        if (count <= 0 || !strings_arr) return true;
        std::vector<const GLchar*> host_strs(static_cast<size_t>(count), nullptr);
        for (GLsizei i = 0; i < count; ++i) {
            uint32_t sp = c.Memory().Read32(strings_arr + static_cast<uint32_t>(i) * 4u);
            host_strs[i] = GuestCStrPtr(c, sp);
        }
        ::glShaderSource(shader, count, host_strs.data(), lengths);
        return true;
    });
    RegisterGlThunk("glShaderBinary", [](GuestCpu& c) {
        ::glShaderBinary(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1))),
                         ArgU32(c, 2), ConstGuestPtr(c, ArgU32(c, 3)), ArgI32(c, 4));
        return true;
    });

    // --- Uniforms ---
    RegisterGlThunk("glGetAttribLocation", [](GuestCpu& c) {
        c.Regs()[0] = static_cast<uint32_t>(::glGetAttribLocation(ArgU32(c, 0), GuestCStrPtr(c, ArgU32(c, 1))));
        return true;
    });
    RegisterGlThunk("glGetUniformLocation", [this](GuestCpu& c) {
        GLuint prog = ArgU32(c, 0);
        const char* name = GuestCStrPtr(c, ArgU32(c, 1));
        GLint loc = ::glGetUniformLocation(prog, name);
        if (loc >= 0 && name && std::strstr(name, "OVERLAY_COLOR") != nullptr) {
            std::lock_guard<std::mutex> lk(mutex_);
            overlay_color_locs_[prog] = loc;
            if (current_program_ == prog) {
                current_overlay_loc_ = loc;
            }
            static int logged_count = 0;
            if (logged_count < 8) {
                ++logged_count;
                LogInfo("[WEW-GL] Tracked uniform '%s' prog=%u loc=%d", name, prog, loc);
            }
        }
        c.Regs()[0] = static_cast<uint32_t>(loc);
        return true;
    });
    RegisterGlThunk("glUniform1f", [](GuestCpu& c) { ::glUniform1f(ArgI32(c, 0), ArgF32(c, 1)); return true; });
    RegisterGlThunk("glUniform2f", [](GuestCpu& c) { ::glUniform2f(ArgI32(c, 0), ArgF32(c, 1), ArgF32(c, 2)); return true; });
    RegisterGlThunk("glUniform3f", [](GuestCpu& c) { ::glUniform3f(ArgI32(c, 0), ArgF32(c, 1), ArgF32(c, 2), ArgF32(c, 3)); return true; });
    RegisterGlThunk("glUniform4f", [this](GuestCpu& c) {
        GLint loc = ArgI32(c, 0);
        GLfloat r = ArgF32(c, 1), g = ArgF32(c, 2), b = ArgF32(c, 3), a = ArgF32(c, 4);
        if (loc >= 0 && loc == current_overlay_loc_ && hit_color_enabled_.load(std::memory_order_relaxed)) {
            if (r > 0.50f && g < 0.25f && b < 0.25f && a > 0.05f) {
                uint32_t col = hit_color_argb_.load(std::memory_order_relaxed);
                r = static_cast<float>((col >> 16) & 0xFFu) / 255.0f;
                g = static_cast<float>((col >> 8) & 0xFFu) / 255.0f;
                b = static_cast<float>(col & 0xFFu) / 255.0f;
                static std::atomic<bool> logged_4f{false};
                if (!logged_4f.exchange(true, std::memory_order_relaxed)) {
                    LogInfo("[WEW-GL] Custom Hit Color applied via glUniform4f (argb=0x%08x, a=%.2f)", col, a);
                }
            }
        }
        ::glUniform4f(loc, r, g, b, a);
        return true;
    });
    RegisterGlThunk("glUniform1i", [](GuestCpu& c) { ::glUniform1i(ArgI32(c, 0), ArgI32(c, 1)); return true; });
    RegisterGlThunk("glUniform2i", [](GuestCpu& c) { ::glUniform2i(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2)); return true; });
    RegisterGlThunk("glUniform3i", [](GuestCpu& c) { ::glUniform3i(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3)); return true; });
    RegisterGlThunk("glUniform4i", [](GuestCpu& c) { ::glUniform4i(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3), ArgI32(c, 4)); return true; });
    RegisterGlThunk("glUniform1fv", [](GuestCpu& c) { ::glUniform1fv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform2fv", [](GuestCpu& c) { ::glUniform2fv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform3fv", [](GuestCpu& c) { ::glUniform3fv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform4fv", [this](GuestCpu& c) {
        GLint loc = ArgI32(c, 0);
        GLsizei count = ArgI32(c, 1);
        const GLfloat* ptr = static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 2)));
        if (loc >= 0 && loc == current_overlay_loc_ && count == 1 && ptr &&
            hit_color_enabled_.load(std::memory_order_relaxed)) {
            GLfloat v[4] = {ptr[0], ptr[1], ptr[2], ptr[3]};
            if (v[0] > 0.50f && v[1] < 0.25f && v[2] < 0.25f && v[3] > 0.05f) {
                uint32_t col = hit_color_argb_.load(std::memory_order_relaxed);
                v[0] = static_cast<float>((col >> 16) & 0xFFu) / 255.0f;
                v[1] = static_cast<float>((col >> 8) & 0xFFu) / 255.0f;
                v[2] = static_cast<float>(col & 0xFFu) / 255.0f;
                static std::atomic<bool> logged_4fv{false};
                if (!logged_4fv.exchange(true, std::memory_order_relaxed)) {
                    LogInfo("[WEW-GL] Custom Hit Color applied via glUniform4fv (argb=0x%08x, a=%.2f)", col, v[3]);
                }
                ::glUniform4fv(loc, 1, v);
                return true;
            }
        }
        ::glUniform4fv(loc, count, ptr);
        return true;
    });
    RegisterGlThunk("glUniform1iv", [](GuestCpu& c) { ::glUniform1iv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform2iv", [](GuestCpu& c) { ::glUniform2iv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform3iv", [](GuestCpu& c) { ::glUniform3iv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniform4iv", [](GuestCpu& c) { ::glUniform4iv(ArgI32(c, 0), ArgI32(c, 1), static_cast<const GLint*>(ConstGuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glUniformMatrix2fv", [](GuestCpu& c) {
        ::glUniformMatrix2fv(ArgI32(c, 0), ArgI32(c, 1), ArgU32(c, 2) != 0, static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glUniformMatrix3fv", [](GuestCpu& c) {
        ::glUniformMatrix3fv(ArgI32(c, 0), ArgI32(c, 1), ArgU32(c, 2) != 0, static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glUniformMatrix4fv", [](GuestCpu& c) {
        ::glUniformMatrix4fv(ArgI32(c, 0), ArgI32(c, 1), ArgU32(c, 2) != 0, static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 3))));
        return true;
    });

    // --- Vertex Attribs & Drawing (CRITICAL VBO offset vs client pointer handling!) ---
    RegisterGlThunk("glVertexAttrib1f", [](GuestCpu& c) { ::glVertexAttrib1f(ArgU32(c, 0), ArgF32(c, 1)); return true; });
    RegisterGlThunk("glVertexAttrib2f", [](GuestCpu& c) { ::glVertexAttrib2f(ArgU32(c, 0), ArgF32(c, 1), ArgF32(c, 2)); return true; });
    RegisterGlThunk("glVertexAttrib3f", [](GuestCpu& c) { ::glVertexAttrib3f(ArgU32(c, 0), ArgF32(c, 1), ArgF32(c, 2), ArgF32(c, 3)); return true; });
    RegisterGlThunk("glVertexAttrib4f", [](GuestCpu& c) { ::glVertexAttrib4f(ArgU32(c, 0), ArgF32(c, 1), ArgF32(c, 2), ArgF32(c, 3), ArgF32(c, 4)); return true; });
    RegisterGlThunk("glVertexAttrib1fv", [](GuestCpu& c) { ::glVertexAttrib1fv(ArgU32(c, 0), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glVertexAttrib2fv", [](GuestCpu& c) { ::glVertexAttrib2fv(ArgU32(c, 0), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glVertexAttrib3fv", [](GuestCpu& c) { ::glVertexAttrib3fv(ArgU32(c, 0), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glVertexAttrib4fv", [](GuestCpu& c) { ::glVertexAttrib4fv(ArgU32(c, 0), static_cast<const GLfloat*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });

    RegisterGlThunk("glVertexAttribPointer", [](GuestCpu& c) {
        GLuint idx = ArgU32(c, 0);
        GLint size = ArgI32(c, 1);
        GLenum type = ArgU32(c, 2);
        GLboolean norm = ArgU32(c, 3) != 0;
        GLsizei stride = ArgI32(c, 4);
        uint32_t ptr32 = ArgU32(c, 5);
        GLint vbo = 0;
        ::glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
        const void* ptr = (vbo != 0)
            ? reinterpret_cast<const void*>(static_cast<uintptr_t>(ptr32))
            : ConstGuestPtr(c, ptr32);
        ::glVertexAttribPointer(idx, size, type, norm, stride, ptr);
        return true;
    });

    RegisterGlThunk("glDrawArrays", [](GuestCpu& c) {
        ::glDrawArrays(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2));
        return true;
    });

    RegisterGlThunk("glDrawElements", [](GuestCpu& c) {
        GLenum mode = ArgU32(c, 0);
        GLsizei count = ArgI32(c, 1);
        GLenum type = ArgU32(c, 2);
        uint32_t idx32 = ArgU32(c, 3);
        GLint ibo = 0;
        ::glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ibo);
        const void* indices = (ibo != 0)
            ? reinterpret_cast<const void*>(static_cast<uintptr_t>(idx32))
            : ConstGuestPtr(c, idx32);
        ::glDrawElements(mode, count, type, indices);
        return true;
    });

    // --- Queries & Reflection ---
    RegisterGlThunk("glGetError", [](GuestCpu& c) { c.Regs()[0] = ::glGetError(); return true; });
    RegisterGlThunk("glGetString", [this](GuestCpu& c) {
        const GLubyte* s = ::glGetString(ArgU32(c, 0));
        c.Regs()[0] = InternGuestString(reinterpret_cast<const char*>(s));
        return true;
    });
    RegisterGlThunk("glGetStringi", [this](GuestCpu& c) {
        const GLubyte* s = ::glGetStringi(ArgU32(c, 0), ArgU32(c, 1));
        c.Regs()[0] = InternGuestString(reinterpret_cast<const char*>(s));
        return true;
    });
    RegisterGlThunk("glGetBooleanv", [](GuestCpu& c) { ::glGetBooleanv(ArgU32(c, 0), static_cast<GLboolean*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGetFloatv", [](GuestCpu& c) { ::glGetFloatv(ArgU32(c, 0), static_cast<GLfloat*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGetIntegerv", [](GuestCpu& c) { ::glGetIntegerv(ArgU32(c, 0), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glGetBufferParameteriv", [](GuestCpu& c) { ::glGetBufferParameteriv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetFramebufferAttachmentParameteriv", [](GuestCpu& c) {
        ::glGetFramebufferAttachmentParameteriv(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetRenderbufferParameteriv", [](GuestCpu& c) {
        ::glGetRenderbufferParameteriv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2))));
        return true;
    });
    RegisterGlThunk("glGetProgramiv", [](GuestCpu& c) { ::glGetProgramiv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetProgramInfoLog", [](GuestCpu& c) {
        ::glGetProgramInfoLog(ArgU32(c, 0), ArgI32(c, 1), static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 2))), static_cast<GLchar*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetShaderiv", [](GuestCpu& c) { ::glGetShaderiv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetShaderInfoLog", [](GuestCpu& c) {
        ::glGetShaderInfoLog(ArgU32(c, 0), ArgI32(c, 1), static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 2))), static_cast<GLchar*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetShaderPrecisionFormat", [](GuestCpu& c) {
        ::glGetShaderPrecisionFormat(ArgU32(c, 0), ArgU32(c, 1),
                                     static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2))),
                                     static_cast<GLint*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetShaderSource", [](GuestCpu& c) {
        ::glGetShaderSource(ArgU32(c, 0), ArgI32(c, 1), static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 2))), static_cast<GLchar*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetActiveAttrib", [](GuestCpu& c) {
        ::glGetActiveAttrib(ArgU32(c, 0), ArgU32(c, 1), ArgI32(c, 2),
                            static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 3))),
                            static_cast<GLint*>(GuestPtr(c, ArgU32(c, 4))),
                            static_cast<GLenum*>(GuestPtr(c, ArgU32(c, 5))),
                            static_cast<GLchar*>(GuestPtr(c, ArgU32(c, 6))));
        return true;
    });
    RegisterGlThunk("glGetActiveUniform", [](GuestCpu& c) {
        ::glGetActiveUniform(ArgU32(c, 0), ArgU32(c, 1), ArgI32(c, 2),
                             static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 3))),
                             static_cast<GLint*>(GuestPtr(c, ArgU32(c, 4))),
                             static_cast<GLenum*>(GuestPtr(c, ArgU32(c, 5))),
                             static_cast<GLchar*>(GuestPtr(c, ArgU32(c, 6))));
        return true;
    });
    RegisterGlThunk("glGetAttachedShaders", [](GuestCpu& c) {
        ::glGetAttachedShaders(ArgU32(c, 0), ArgI32(c, 1),
                               static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 2))),
                               static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 3))));
        return true;
    });
    RegisterGlThunk("glGetTexParameterfv", [](GuestCpu& c) { ::glGetTexParameterfv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLfloat*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetTexParameteriv", [](GuestCpu& c) { ::glGetTexParameteriv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetUniformfv", [](GuestCpu& c) { ::glGetUniformfv(ArgU32(c, 0), ArgI32(c, 1), static_cast<GLfloat*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetUniformiv", [](GuestCpu& c) { ::glGetUniformiv(ArgU32(c, 0), ArgI32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetVertexAttribfv", [](GuestCpu& c) { ::glGetVertexAttribfv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLfloat*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetVertexAttribiv", [](GuestCpu& c) { ::glGetVertexAttribiv(ArgU32(c, 0), ArgU32(c, 1), static_cast<GLint*>(GuestPtr(c, ArgU32(c, 2)))); return true; });
    RegisterGlThunk("glGetVertexAttribPointerv", [](GuestCpu& c) {
        void* p = nullptr;
        ::glGetVertexAttribPointerv(ArgU32(c, 0), ArgU32(c, 1), &p);
        uint32_t out_ptr = ArgU32(c, 2);
        if (out_ptr) c.Memory().Write32(out_ptr, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)));
        return true;
    });
    RegisterGlThunk("glIsBuffer", [](GuestCpu& c) { c.Regs()[0] = ::glIsBuffer(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsEnabled", [](GuestCpu& c) { c.Regs()[0] = ::glIsEnabled(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsFramebuffer", [](GuestCpu& c) { c.Regs()[0] = ::glIsFramebuffer(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsProgram", [](GuestCpu& c) { c.Regs()[0] = ::glIsProgram(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsRenderbuffer", [](GuestCpu& c) { c.Regs()[0] = ::glIsRenderbuffer(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsShader", [](GuestCpu& c) { c.Regs()[0] = ::glIsShader(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glIsTexture", [](GuestCpu& c) { c.Regs()[0] = ::glIsTexture(ArgU32(c, 0)); return true; });

    // --- Common GLES 3.0 & OES/EXT Extensions used by MCPE 1.1.5 ---
    auto gen_vao = [](GuestCpu& c) { ::glGenVertexArrays(ArgI32(c, 0), static_cast<GLuint*>(GuestPtr(c, ArgU32(c, 1)))); return true; };
    auto bind_vao = [](GuestCpu& c) { ::glBindVertexArray(ArgU32(c, 0)); return true; };
    auto del_vao = [](GuestCpu& c) { ::glDeleteVertexArrays(ArgI32(c, 0), static_cast<const GLuint*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; };
    auto is_vao = [](GuestCpu& c) { c.Regs()[0] = ::glIsVertexArray(ArgU32(c, 0)); return true; };
    RegisterGlThunk("glGenVertexArrays", gen_vao);
    RegisterGlThunk("glGenVertexArraysOES", gen_vao);
    RegisterGlThunk("glBindVertexArray", bind_vao);
    RegisterGlThunk("glBindVertexArrayOES", bind_vao);
    RegisterGlThunk("glDeleteVertexArrays", del_vao);
    RegisterGlThunk("glDeleteVertexArraysOES", del_vao);
    RegisterGlThunk("glIsVertexArray", is_vao);
    RegisterGlThunk("glIsVertexArrayOES", is_vao);

    auto draw_arr_inst = [](GuestCpu& c) {
        ::glDrawArraysInstanced(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3));
        return true;
    };
    auto draw_elem_inst = [](GuestCpu& c) {
        GLenum mode = ArgU32(c, 0);
        GLsizei count = ArgI32(c, 1);
        GLenum type = ArgU32(c, 2);
        uint32_t idx32 = ArgU32(c, 3);
        GLsizei primcount = ArgI32(c, 4);
        GLint ibo = 0;
        ::glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ibo);
        const void* indices = (ibo != 0)
            ? reinterpret_cast<const void*>(static_cast<uintptr_t>(idx32))
            : ConstGuestPtr(c, idx32);
        ::glDrawElementsInstanced(mode, count, type, indices, primcount);
        return true;
    };
    auto attrib_div = [](GuestCpu& c) { ::glVertexAttribDivisor(ArgU32(c, 0), ArgU32(c, 1)); return true; };
    RegisterGlThunk("glDrawArraysInstanced", draw_arr_inst);
    RegisterGlThunk("glDrawArraysInstancedEXT", draw_arr_inst);
    RegisterGlThunk("glDrawArraysInstancedNV", draw_arr_inst);
    RegisterGlThunk("glDrawElementsInstanced", draw_elem_inst);
    RegisterGlThunk("glDrawElementsInstancedEXT", draw_elem_inst);
    RegisterGlThunk("glDrawElementsInstancedNV", draw_elem_inst);
    RegisterGlThunk("glVertexAttribDivisor", attrib_div);
    RegisterGlThunk("glVertexAttribDivisorEXT", attrib_div);
    RegisterGlThunk("glVertexAttribDivisorNV", attrib_div);

    auto invalidate_fb = [](GuestCpu& c) {
        ::glInvalidateFramebuffer(ArgU32(c, 0), ArgI32(c, 1), static_cast<const GLenum*>(ConstGuestPtr(c, ArgU32(c, 2))));
        return true;
    };
    RegisterGlThunk("glInvalidateFramebuffer", invalidate_fb);
    RegisterGlThunk("glDiscardFramebufferEXT", invalidate_fb);

    auto blit_fb = [](GuestCpu& c) {
        ::glBlitFramebuffer(ArgI32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                            ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6), ArgI32(c, 7),
                            ArgU32(c, 8), ArgU32(c, 9));
        return true;
    };
    RegisterGlThunk("glBlitFramebuffer", blit_fb);
    RegisterGlThunk("glBlitFramebufferANGLE", blit_fb);
    RegisterGlThunk("glBlitFramebufferNV", blit_fb);

    auto rb_msaa = [](GuestCpu& c) {
        ::glRenderbufferStorageMultisample(ArgU32(c, 0), ArgI32(c, 1), ArgU32(c, 2), ArgI32(c, 3), ArgI32(c, 4));
        return true;
    };
    RegisterGlThunk("glRenderbufferStorageMultisample", rb_msaa);
    RegisterGlThunk("glRenderbufferStorageMultisampleEXT", rb_msaa);

    auto tex_storage2d = [](GuestCpu& c) {
        ::glTexStorage2D(ArgU32(c, 0), ArgI32(c, 1), ArgU32(c, 2), ArgI32(c, 3), ArgI32(c, 4));
        return true;
    };
    RegisterGlThunk("glTexStorage2D", tex_storage2d);
    RegisterGlThunk("glTexStorage2DEXT", tex_storage2d);
    RegisterGlThunk("glTexImage3D", [](GuestCpu& c) {
        ::glTexImage3D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                       ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6), ArgU32(c, 7),
                       ArgU32(c, 8), ConstGuestPtr(c, ArgU32(c, 9)));
        return true;
    });
    RegisterGlThunk("glTexSubImage3D", [](GuestCpu& c) {
        ::glTexSubImage3D(ArgU32(c, 0), ArgI32(c, 1), ArgI32(c, 2), ArgI32(c, 3),
                          ArgI32(c, 4), ArgI32(c, 5), ArgI32(c, 6), ArgI32(c, 7),
                          ArgU32(c, 8), ArgU32(c, 9), ConstGuestPtr(c, ArgU32(c, 10)));
        return true;
    });
    RegisterGlThunk("glDrawBuffers", [](GuestCpu& c) { ::glDrawBuffers(ArgI32(c, 0), static_cast<const GLenum*>(ConstGuestPtr(c, ArgU32(c, 1)))); return true; });
    RegisterGlThunk("glReadBuffer", [](GuestCpu& c) { ::glReadBuffer(ArgU32(c, 0)); return true; });
    RegisterGlThunk("glBindBufferBase", [](GuestCpu& c) { ::glBindBufferBase(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2)); return true; });
    RegisterGlThunk("glBindBufferRange", [](GuestCpu& c) {
        ::glBindBufferRange(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2),
                            static_cast<GLintptr>(ArgI32(c, 3)), static_cast<GLsizeiptr>(ArgI32(c, 4)));
        return true;
    });
    RegisterGlThunk("glGetUniformBlockIndex", [](GuestCpu& c) {
        c.Regs()[0] = ::glGetUniformBlockIndex(ArgU32(c, 0), GuestCStrPtr(c, ArgU32(c, 1)));
        return true;
    });
    RegisterGlThunk("glUniformBlockBinding", [](GuestCpu& c) { ::glUniformBlockBinding(ArgU32(c, 0), ArgU32(c, 1), ArgU32(c, 2)); return true; });

    auto get_prog_bin = [](GuestCpu& c) {
        ::glGetProgramBinary(ArgU32(c, 0), ArgI32(c, 1),
                             static_cast<GLsizei*>(GuestPtr(c, ArgU32(c, 2))),
                             static_cast<GLenum*>(GuestPtr(c, ArgU32(c, 3))),
                             GuestPtr(c, ArgU32(c, 4)));
        return true;
    };
    auto prog_bin = [](GuestCpu& c) {
        ::glProgramBinary(ArgU32(c, 0), ArgU32(c, 1), ConstGuestPtr(c, ArgU32(c, 2)), ArgI32(c, 3));
        return true;
    };
    RegisterGlThunk("glGetProgramBinary", get_prog_bin);
    RegisterGlThunk("glGetProgramBinaryOES", get_prog_bin);
    RegisterGlThunk("glProgramBinary", prog_bin);
    RegisterGlThunk("glProgramBinaryOES", prog_bin);

    // Shadow-buffered glMapBufferRange / glMapBufferOES / glUnmapBuffer (64-bit GPU ptr -> 32-bit guest shadow)
    auto map_buf_range = [this](GuestCpu& c) {
        GLenum target = ArgU32(c, 0);
        GLintptr offset = static_cast<GLintptr>(ArgI32(c, 1));
        GLsizeiptr length = static_cast<GLsizeiptr>(ArgI32(c, 2));
        GLbitfield access = ArgU32(c, 3);
        void* host_ptr = ::glMapBufferRange(target, offset, length, access);
        if (!host_ptr || length <= 0) {
            c.Regs()[0] = 0;
            return true;
        }
        uint32_t gptr = memory_.GuestMalloc(static_cast<size_t>(length), 16);
        if (!gptr) {
            ::glUnmapBuffer(target);
            c.Regs()[0] = 0;
            return true;
        }
        if ((access & GL_MAP_READ_BIT) || !(access & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT))) {
            memory_.WriteBytes(gptr, host_ptr, static_cast<size_t>(length));
        }
        {
            std::lock_guard<std::mutex> lk(mutex_);
            mapped_buffers_[target] = MappedBufferInfo{
                gptr, host_ptr, static_cast<size_t>(length), (access & GL_MAP_WRITE_BIT) != 0
            };
        }
        c.Regs()[0] = gptr;
        return true;
    };
    auto unmap_buf = [this](GuestCpu& c) {
        GLenum target = ArgU32(c, 0);
        MappedBufferInfo info{};
        bool found = false;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = mapped_buffers_.find(target);
            if (it != mapped_buffers_.end()) {
                info = it->second;
                mapped_buffers_.erase(it);
                found = true;
            }
        }
        if (found) {
            if (info.writable && info.host_ptr && info.guest_ptr && info.length > 0) {
                memory_.ReadBytes(info.guest_ptr, info.host_ptr, info.length);
            }
            if (info.guest_ptr) memory_.GuestFree(info.guest_ptr);
        }
        c.Regs()[0] = ::glUnmapBuffer(target);
        return true;
    };
    RegisterGlThunk("glMapBufferRange", map_buf_range);
    RegisterGlThunk("glMapBufferRangeEXT", map_buf_range);
    RegisterGlThunk("glUnmapBuffer", unmap_buf);
    RegisterGlThunk("glUnmapBufferOES", unmap_buf);
    RegisterGlThunk("glFlushMappedBufferRange", [this](GuestCpu& c) {
        GLenum target = ArgU32(c, 0);
        GLintptr off = static_cast<GLintptr>(ArgI32(c, 1));
        GLsizeiptr len = static_cast<GLsizeiptr>(ArgI32(c, 2));
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = mapped_buffers_.find(target);
            if (it != mapped_buffers_.end() && it->second.writable && len > 0) {
                memory_.ReadBytes(it->second.guest_ptr + static_cast<uint32_t>(off),
                                  static_cast<uint8_t*>(it->second.host_ptr) + off,
                                  static_cast<size_t>(len));
            }
        }
        ::glFlushMappedBufferRange(target, off, len);
        return true;
    });

    // Debug marker no-ops
    auto noop = [](GuestCpu&) { return true; };
    RegisterGlThunk("glInsertEventMarkerEXT", noop);
    RegisterGlThunk("glPushGroupMarkerEXT", noop);
    RegisterGlThunk("glPopGroupMarkerEXT", noop);

    // Sync objects (wrapped via EGL/GL handle table)
    RegisterGlThunk("glFenceSync", [this](GuestCpu& c) {
        GLsync s = ::glFenceSync(ArgU32(c, 0), ArgU32(c, 1));
        c.Regs()[0] = WrapEglPtr(s);
        return true;
    });
    RegisterGlThunk("glDeleteSync", [this](GuestCpu& c) {
        ::glDeleteSync(static_cast<GLsync>(UnwrapEglPtr(ArgU32(c, 0))));
        return true;
    });
    RegisterGlThunk("glClientWaitSync", [this](GuestCpu& c) {
        GLsync s = static_cast<GLsync>(UnwrapEglPtr(ArgU32(c, 0)));
        GLbitfield flags = ArgU32(c, 1);
        // ARM32 AAPCS: R0=sync, R1=flags, R2:R3=timeout(uint64)
        GLuint64 timeout = static_cast<GLuint64>(ArgU32(c, 2)) | (static_cast<GLuint64>(ArgU32(c, 3)) << 32);
        c.Regs()[0] = ::glClientWaitSync(s, flags, timeout);
        return true;
    });
    RegisterGlThunk("glWaitSync", [this](GuestCpu& c) {
        GLsync s = static_cast<GLsync>(UnwrapEglPtr(ArgU32(c, 0)));
        GLbitfield flags = ArgU32(c, 1);
        GLuint64 timeout = static_cast<GLuint64>(ArgU32(c, 2)) | (static_cast<GLuint64>(ArgU32(c, 3)) << 32);
        ::glWaitSync(s, flags, timeout);
        return true;
    });
}

}  // namespace blhost
