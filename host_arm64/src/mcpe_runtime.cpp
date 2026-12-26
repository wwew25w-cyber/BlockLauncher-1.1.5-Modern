#include "mcpe_runtime.h"
#include "bl_log.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace blhost {

namespace {

// ===== 64-bit ANativeActivityCallbacks proxies -> 32-bit guest ANativeActivityCallbacks32 =====
void ProxyOnStart(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onStart");
    McpeRuntime::Instance().CallActivityCallback(0);
}

void ProxyOnResume(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onResume");
    McpeRuntime::Instance().CallActivityCallback(4);
}

void* ProxyOnSaveInstanceState(ANativeActivity* /*act*/, size_t* out_size) {
    LogInfo("[NativeActivity] onSaveInstanceState");
    if (out_size) *out_size = 0;
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted() || !rt.Memory()) return nullptr;
    uint32_t sz_scratch = GuestMemory::kActivityRegionBase + 0x200u;
    rt.Memory()->Write32(sz_scratch, 0);
    auto r = rt.CallActivityCallback(8, sz_scratch);
    if (!r.ok || r.r0 == 0) return nullptr;
    uint32_t sz32 = rt.Memory()->Read32(sz_scratch);
    if (sz32 == 0 || sz32 > 4 * 1024 * 1024) {
        rt.Memory()->GuestFree(r.r0);
        return nullptr;
    }
    void* host_buf = std::malloc(sz32);
    if (host_buf) {
        rt.Memory()->ReadBytes(r.r0, host_buf, sz32);
        if (out_size) *out_size = sz32;
    }
    rt.Memory()->GuestFree(r.r0);
    return host_buf;
}

void ProxyOnPause(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onPause");
    McpeRuntime::Instance().CallActivityCallback(12);
}

void ProxyOnStop(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onStop");
    McpeRuntime::Instance().CallActivityCallback(16);
}

void ProxyOnDestroy(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onDestroy");
    McpeRuntime::Instance().CallActivityCallback(20);
}

void ProxyOnWindowFocusChanged(ANativeActivity* /*act*/, int has_focus) {
    LogInfo("[NativeActivity] onWindowFocusChanged(%d)", has_focus);
    McpeRuntime::Instance().CallActivityCallback(24, static_cast<uint32_t>(has_focus));
}

void ProxyOnNativeWindowCreated(ANativeActivity* /*act*/, ANativeWindow* win) {
    auto& rt = McpeRuntime::Instance();
    uint32_t wh = rt.Android() ? rt.Android()->WrapWindow(win) : 0;
    LogInfo("[NativeActivity] onNativeWindowCreated(win=%p -> 0x%08x)", win, wh);
    rt.CallActivityCallback(28, wh);
}

void ProxyOnNativeWindowResized(ANativeActivity* /*act*/, ANativeWindow* win) {
    auto& rt = McpeRuntime::Instance();
    uint32_t wh = rt.Android() ? rt.Android()->WrapWindow(win) : 0;
    LogInfo("[NativeActivity] onNativeWindowResized(win=%p -> 0x%08x)", win, wh);
    rt.CallActivityCallback(32, wh);
}

void ProxyOnNativeWindowRedrawNeeded(ANativeActivity* /*act*/, ANativeWindow* win) {
    auto& rt = McpeRuntime::Instance();
    uint32_t wh = rt.Android() ? rt.Android()->WrapWindow(win) : 0;
    rt.CallActivityCallback(36, wh);
}

void ProxyOnNativeWindowDestroyed(ANativeActivity* /*act*/, ANativeWindow* win) {
    auto& rt = McpeRuntime::Instance();
    uint32_t wh = rt.Android() ? rt.Android()->WrapWindow(win) : 0;
    LogInfo("[NativeActivity] onNativeWindowDestroyed(win=%p -> 0x%08x)", win, wh);
    rt.CallActivityCallback(40, wh);
    if (rt.Android()) rt.Android()->RemoveWindow(win);
}

void ProxyOnInputQueueCreated(ANativeActivity* /*act*/, AInputQueue* queue) {
    auto& rt = McpeRuntime::Instance();
    uint32_t qh = rt.Android() ? rt.Android()->WrapInputQueue(queue) : 0;
    LogInfo("[NativeActivity] onInputQueueCreated(q=%p -> 0x%08x)", queue, qh);
    rt.CallActivityCallback(44, qh);
}

void ProxyOnInputQueueDestroyed(ANativeActivity* /*act*/, AInputQueue* queue) {
    auto& rt = McpeRuntime::Instance();
    uint32_t qh = rt.Android() ? rt.Android()->WrapInputQueue(queue) : 0;
    LogInfo("[NativeActivity] onInputQueueDestroyed(q=%p -> 0x%08x)", queue, qh);
    rt.CallActivityCallback(48, qh);
    if (rt.Android()) rt.Android()->RemoveInputQueue(queue);
}

void ProxyOnContentRectChanged(ANativeActivity* /*act*/, const ARect* rect) {
    auto& rt = McpeRuntime::Instance();
    if (!rect || !rt.Memory()) return;
    uint32_t rect_addr = GuestMemory::kActivityRegionBase + 0x220u;
    rt.Memory()->Write32(rect_addr + 0, static_cast<uint32_t>(rect->left));
    rt.Memory()->Write32(rect_addr + 4, static_cast<uint32_t>(rect->top));
    rt.Memory()->Write32(rect_addr + 8, static_cast<uint32_t>(rect->right));
    rt.Memory()->Write32(rect_addr + 12, static_cast<uint32_t>(rect->bottom));
    rt.CallActivityCallback(52, rect_addr);
}

void ProxyOnConfigurationChanged(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onConfigurationChanged");
    McpeRuntime::Instance().CallActivityCallback(56);
}

void ProxyOnLowMemory(ANativeActivity* /*act*/) {
    LogInfo("[NativeActivity] onLowMemory");
    McpeRuntime::Instance().CallActivityCallback(60);
}

// ===== 64->32 JNI Trampolines for com.mojang.minecraftpe.MainActivity.native* =====
void JNICALL Trampoline_nativeRegisterThis(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    LogInfo("[JNI64->32] MainActivity.nativeRegisterThis(thiz=0x%08x)", thiz32);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeRegisterThis",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeUnregisterThis(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    LogInfo("[JNI64->32] MainActivity.nativeUnregisterThis");
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeUnregisterThis",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeStopThis(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeStopThis",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeSuspend(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeSuspend",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeBackPressed(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeBackPressed",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeBackSpacePressed(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeBackSpacePressed",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeReturnKeyPressed(JNIEnv* env, jobject thiz) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeReturnKeyPressed",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32});
}

void JNICALL Trampoline_nativeTypeCharacter(JNIEnv* env, jobject thiz, jstring ch) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    uint32_t ch32 = rt.Jni32()->WrapObject(env, ch);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeTypeCharacter",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32, ch32});
}

void JNICALL Trampoline_nativeSetTextboxText(JNIEnv* env, jobject thiz, jstring text) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    uint32_t text32 = rt.Jni32()->WrapObject(env, text);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeSetTextboxText",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32, text32});
}

void JNICALL Trampoline_nativeKeyHandler(JNIEnv* env, jobject thiz, jint keyCode, jboolean keyDown) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeKeyHandler",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32,
                    static_cast<uint32_t>(keyCode), keyDown ? 1u : 0u});
}

void JNICALL Trampoline_nativeProcessIntentUriQuery(JNIEnv* env, jobject thiz, jstring a, jstring b) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    uint32_t a32 = rt.Jni32()->WrapObject(env, a);
    uint32_t b32 = rt.Jni32()->WrapObject(env, b);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeProcessIntentUriQuery",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32, a32, b32});
}

void JNICALL Trampoline_nativeLoginData(JNIEnv* env, jobject thiz, jstring s, jstring p2, jstring rt_str, jstring u) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeLoginData",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32,
                    rt.Jni32()->WrapObject(env, s),
                    rt.Jni32()->WrapObject(env, p2),
                    rt.Jni32()->WrapObject(env, rt_str),
                    rt.Jni32()->WrapObject(env, u)});
}

void JNICALL Trampoline_nativeWebRequestCompleted(JNIEnv* env, jobject thiz, jint reqId, jlong p2, jint p3, jstring p4) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint32_t thiz32 = rt.Jni32()->WrapObject(env, thiz);
    uint64_t u2 = static_cast<uint64_t>(p2);
    // ARM32 AAPCS: R0=env, R1=thiz, R2=reqId, R3=pad, [SP+0]=p2_lo, [SP+4]=p2_hi, [SP+8]=p3, [SP+12]=p4
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeWebRequestCompleted",
                   {rt.Jni32()->GuestJniEnvAddr(), thiz32,
                    static_cast<uint32_t>(reqId), 0u,
                    static_cast<uint32_t>(u2 & 0xFFFFFFFFu),
                    static_cast<uint32_t>(u2 >> 32),
                    static_cast<uint32_t>(p3),
                    rt.Jni32()->WrapObject(env, p4)});
}

void JNICALL Trampoline_nativeOnPickImageSuccess(JNIEnv* env, jclass cls, jlong cb, jstring url) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint64_t u = static_cast<uint64_t>(cb);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeOnPickImageSuccess",
                   {rt.Jni32()->GuestJniEnvAddr(),
                    rt.Jni32()->WrapObject(env, cls),
                    static_cast<uint32_t>(u & 0xFFFFFFFFu),
                    static_cast<uint32_t>(u >> 32),
                    rt.Jni32()->WrapObject(env, url)});
}

void JNICALL Trampoline_nativeOnPickImageCanceled(JNIEnv* env, jclass cls, jlong cb) {
    auto& rt = McpeRuntime::Instance();
    if (!rt.IsBooted()) return;
    uint64_t u = static_cast<uint64_t>(cb);
    rt.CallMcpeJni("Java_com_mojang_minecraftpe_MainActivity_nativeOnPickImageCanceled",
                   {rt.Jni32()->GuestJniEnvAddr(),
                    rt.Jni32()->WrapObject(env, cls),
                    static_cast<uint32_t>(u & 0xFFFFFFFFu),
                    static_cast<uint32_t>(u >> 32)});
}

}  // namespace

McpeRuntime& McpeRuntime::Instance() {
    static McpeRuntime inst;
    return inst;
}

bool McpeRuntime::RegisterHostMainActivityNatives(JNIEnv* env64) {
    if (natives_registered_) return true;
    if (!env64) return false;
    jclass cls = env64->FindClass("com/mojang/minecraftpe/MainActivity");
    if (!cls) {
        if (env64->ExceptionCheck()) env64->ExceptionClear();
        LogError("[McpeRuntime] Failed to FindClass(com/mojang/minecraftpe/MainActivity)");
        return false;
    }

    static const JNINativeMethod kMethods[] = {
        {"nativeRegisterThis", "()V", reinterpret_cast<void*>(&Trampoline_nativeRegisterThis)},
        {"nativeUnregisterThis", "()V", reinterpret_cast<void*>(&Trampoline_nativeUnregisterThis)},
        {"nativeStopThis", "()V", reinterpret_cast<void*>(&Trampoline_nativeStopThis)},
        {"nativeSuspend", "()V", reinterpret_cast<void*>(&Trampoline_nativeSuspend)},
        {"nativeBackPressed", "()V", reinterpret_cast<void*>(&Trampoline_nativeBackPressed)},
        {"nativeBackSpacePressed", "()V", reinterpret_cast<void*>(&Trampoline_nativeBackSpacePressed)},
        {"nativeReturnKeyPressed", "()V", reinterpret_cast<void*>(&Trampoline_nativeReturnKeyPressed)},
        {"nativeTypeCharacter", "(Ljava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeTypeCharacter)},
        {"nativeSetTextboxText", "(Ljava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeSetTextboxText)},
        {"nativeKeyHandler", "(IZ)V", reinterpret_cast<void*>(&Trampoline_nativeKeyHandler)},
        {"nativeProcessIntentUriQuery", "(Ljava/lang/String;Ljava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeProcessIntentUriQuery)},
        {"nativeLoginData", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeLoginData)},
        {"nativeWebRequestCompleted", "(IJILjava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeWebRequestCompleted)},
        {"nativeOnPickImageSuccess", "(JLjava/lang/String;)V", reinterpret_cast<void*>(&Trampoline_nativeOnPickImageSuccess)},
        {"nativeOnPickImageCanceled", "(J)V", reinterpret_cast<void*>(&Trampoline_nativeOnPickImageCanceled)},
    };

    jint rc = env64->RegisterNatives(cls, kMethods, static_cast<jint>(sizeof(kMethods) / sizeof(kMethods[0])));
    env64->DeleteLocalRef(cls);
    if (rc != JNI_OK) {
        if (env64->ExceptionCheck()) env64->ExceptionClear();
        LogError("[McpeRuntime] RegisterNatives(MainActivity) failed: %d", rc);
        return false;
    }
    natives_registered_ = true;
    LogInfo("[McpeRuntime] Bound all 15 MainActivity.native* 64->32 JNI trampolines");
    return true;
}

bool McpeRuntime::Boot(JavaVM* vm64,
                       JNIEnv* env64,
                       jobject /*activity_obj*/,
                       const std::string& mcpe_lib_dir,
                       const std::string& mcpe_apk_path,
                       const std::string& mcpe_so_override,
                       const std::string& bl_lib_dir,
                       bool enable_bl_mods,
                       std::string* out_error) {
    std::lock_guard<std::recursive_mutex> lk(ui_cpu_mutex_);
    if (booted_) {
        LogInfo("[McpeRuntime] Already booted — reusing live 32-bit MCPE instance (bl=%d)",
                bl_mod_ ? 1 : 0);
        RegisterHostMainActivityNatives(env64);
        if (bl_mod_ && !bl_natives_registered_) {
            bl_natives_registered_ = RegisterBlockLauncherNatives(env64);
        }
        return true;
    }

    auto t0 = std::chrono::steady_clock::now();
    LogInfo("[McpeRuntime] Booting live MCPE 1.1.5 ARM32 runtime (bl_mods=%d)...",
            enable_bl_mods ? 1 : 0);
    GuestCpu::SetGlobalSigIllHandler(0);

    mem_ = std::make_unique<GuestMemory>();
    thunks_ = std::make_unique<ThunkRegistry>(*mem_);
    thunks_->RegisterCoreAndroidThunks();
    RegisterPosixThunks(*thunks_);

    shared_mon_ = std::make_shared<Dynarmic::ExclusiveMonitor>(GuestCpu::kTotalMonitorProcs);
    pthreads_ = std::make_unique<PthreadManager>(*mem_, *thunks_, shared_mon_);
    pthreads_->SetWorkerMaxSvcCalls(0);  // Unlimited for live 60 FPS gameplay
    pthreads_->RegisterThunks();

    jni32_ = std::make_unique<JniBridge32>(vm64, env64, *mem_, *thunks_);

    android_ = std::make_unique<AndroidBridge>(*mem_, *thunks_);
    android_->OpenMcpeApk(mcpe_apk_path);
    android_->RegisterThunks();

    egl_gles_ = std::make_unique<EglGlesBridge>(*mem_, *thunks_, *android_);
    egl_gles_->RegisterThunks();

    loader_ = std::make_unique<Elf32Loader>(*mem_, *thunks_);
    thunks_->SetDlCallbacks(
        [this](const std::string& name, int /*flags*/) -> uint32_t {
            if (name.find("GLES") != std::string::npos || name.find("EGL") != std::string::npos) {
                return kVirtualGlesHandle;
            }
            if (auto* m = loader_->FindModuleByName(name)) return m->handle;
            return 0;
        },
        [this](uint32_t handle, const std::string& sym) -> uint32_t {
            if (handle == kVirtualGlesHandle) {
                return egl_gles_->FindProcAddress(sym);
            }
            // Android Bionic ARM32: RTLD_DEFAULT = (void*)-1 (0xFFFFFFFF), RTLD_NEXT = (void*)-2 (0xFFFFFFFE)
            bool is_global = (handle == 0u || handle == 0xFFFFFFFFu || handle == 0xFFFFFFFEu);
            if (!is_global) {
                uint32_t addr = loader_->FindSymbolInModule(handle, sym);
                if (addr) return addr;
            } else {
                uint32_t addr = loader_->FindGlobalSymbol(sym);
                if (addr) return addr;
                uint32_t gl = egl_gles_->FindProcAddress(sym);
                if (gl) return gl;
                return thunks_->Resolve(sym);
            }
            return 0;
        });

    // Register dladdr(const void* addr, Dl_info* info) for BlockLauncher vtable inspection
    thunks_->RegisterThunk("dladdr", [this](GuestCpu& cpu) {
        uint32_t addr = cpu.Regs()[0];
        uint32_t info_ptr = cpu.Regs()[1];
        if (!info_ptr || !loader_) {
            cpu.Regs()[0] = 0;
            return true;
        }
        std::string mod_name, sym_name;
        uint32_t mod_base = 0, sym_addr = 0;
        if (!loader_->FindSymbolByAddress(addr, &mod_name, &mod_base, &sym_name, &sym_addr)) {
            cpu.Regs()[0] = 0;
            return true;
        }
        uint32_t fn32 = mod_name.empty() ? 0 : cpu.Memory().WriteCStringToHeap(mod_name);
        uint32_t sn32 = sym_name.empty() ? 0 : cpu.Memory().WriteCStringToHeap(sym_name);
        cpu.Memory().Write32(info_ptr + 0, fn32);
        cpu.Memory().Write32(info_ptr + 4, mod_base);
        cpu.Memory().Write32(info_ptr + 8, sn32);
        cpu.Memory().Write32(info_ptr + 12, sym_addr);
        cpu.Regs()[0] = 1;
        return true;
    });

    main_cpu_ = std::make_unique<GuestCpu>(
        *mem_,
        [this](GuestCpu& c, uint32_t swi) -> bool { return thunks_->DispatchSvc(c, swi); },
        shared_mon_, 0);
    main_cpu_->SetMaxSvcCalls(0);  // Unlimited for live gameplay

    GuestCpu::SetGlobalCacheFlushCallback([this](uint32_t vaddr, size_t size) {
        InvalidateAllCpuCaches(vaddr, size);
    });

    LogInfo("[McpeRuntime] Registered %zu total thunks & data symbols", thunks_->RegisteredCount());

    // 1. Load & init libfmod.so
    std::string err;
    fmod_mod_ = loader_->LoadModule(mcpe_lib_dir + "/libfmod.so", &err);
    if (!fmod_mod_) {
        if (out_error) *out_error = "Failed to load libfmod.so: " + err;
        LogError("[McpeRuntime] %s", err.c_str());
        return false;
    }
    if (!loader_->RunConstructors(*fmod_mod_, *main_cpu_, &err)) {
        if (out_error) *out_error = "libfmod.so ctors failed: " + err;
        LogError("[McpeRuntime] %s", err.c_str());
        return false;
    }
    if (uint32_t fmod_onload = loader_->FindSymbolInModule(fmod_mod_->handle, "JNI_OnLoad")) {
        auto r = main_cpu_->CallGuestFunction(fmod_onload, jni32_->GuestJavaVmAddr(), 0);
        LogInfo("[McpeRuntime] libfmod JNI_OnLoad -> ok=%d ret=0x%08x", r.ok ? 1 : 0, r.r0);
    }

    // 2. Load & init libminecraftpe.so (original or .ptpatch-patched copy)
    const std::string mcpe_path = !mcpe_so_override.empty()
        ? mcpe_so_override
        : (mcpe_lib_dir + "/libminecraftpe.so");
    LogInfo("[McpeRuntime] Loading libminecraftpe.so from: %s", mcpe_path.c_str());
    mcpe_mod_ = loader_->LoadModule(mcpe_path, &err);
    if (!mcpe_mod_) {
        if (out_error) *out_error = "Failed to load libminecraftpe.so: " + err;
        LogError("[McpeRuntime] %s", err.c_str());
        return false;
    }
    LogInfo("[McpeRuntime] libminecraftpe.so loaded @ 0x%08x (soinfo=0x%08x, unresolved=%zu)",
            mcpe_mod_->base_addr, mcpe_mod_->handle, mcpe_mod_->unresolved_symbols.size());
    for (const auto& s : mcpe_mod_->unresolved_symbols) {
        LogWarn("[McpeRuntime] STILL UNRESOLVED (mcpe): %s", s.c_str());
    }
    {
        static const char* const kNeedles[] = {
            "bobHurt", "getGamma", "NightVision", "ScreenEffect", "OnFire", "FireRenderer",
            "getTimeOfDay", "getRainLevel", "getLightningLevel"
        };
        int found = 0;
        for (const auto& kv : mcpe_mod_->exports) {
            for (const char* needle : kNeedles) {
                if (kv.first.find(needle) != std::string::npos) {
                    LogInfo("[WEW-SYM] %s @ 0x%08x", kv.first.c_str(), kv.second);
                    if (++found >= 36) break;
                }
            }
            if (found >= 36) break;
        }
    }

    if (!loader_->RunConstructors(*mcpe_mod_, *main_cpu_, &err)) {
        if (out_error) *out_error = "libminecraftpe.so ctors failed: " + err;
        LogError("[McpeRuntime] %s", err.c_str());
        return false;
    }

    if (uint32_t mcpe_onload = loader_->FindSymbolInModule(mcpe_mod_->handle, "JNI_OnLoad")) {
        auto r = main_cpu_->CallGuestFunction(mcpe_onload, jni32_->GuestJavaVmAddr(), 0);
        LogInfo("[McpeRuntime] libminecraftpe JNI_OnLoad -> ok=%d ret=0x%08x", r.ok ? 1 : 0, r.r0);
        if (!r.ok) {
            if (out_error) *out_error = "libminecraftpe JNI_OnLoad failed: " + r.error;
            return false;
        }
    }

    // 3. Stage 5: Load 32-bit BlockLauncher native modding stack (gnustl + tinysubstrate + libmcpelauncher)
    if (enable_bl_mods && !bl_lib_dir.empty()) {
        LogInfo("[McpeRuntime] Stage 5: Loading BlockLauncher 32-bit stack from %s...", bl_lib_dir.c_str());
        gnustl_mod_ = loader_->LoadModule(bl_lib_dir + "/libgnustl_shared.so", &err);
        if (gnustl_mod_) {
            if (!loader_->RunConstructors(*gnustl_mod_, *main_cpu_, &err)) {
                LogWarn("[McpeRuntime] libgnustl_shared.so ctors warning: %s", err.c_str());
            }
        } else {
            LogWarn("[McpeRuntime] Could not load libgnustl_shared.so: %s", err.c_str());
        }

        substrate_mod_ = loader_->LoadModule(bl_lib_dir + "/libmcpelauncher_tinysubstrate.so", &err);
        if (!substrate_mod_) {
            LogError("[McpeRuntime] Failed to load libmcpelauncher_tinysubstrate.so: %s", err.c_str());
        } else {
            for (const auto& s : substrate_mod_->unresolved_symbols) {
                LogWarn("[McpeRuntime] UNRESOLVED (tinysubstrate): %s", s.c_str());
            }
            if (!loader_->RunConstructors(*substrate_mod_, *main_cpu_, &err)) {
                LogError("[McpeRuntime] tinysubstrate ctors failed: %s", err.c_str());
            }
        }

        bl_mod_ = loader_->LoadModule(bl_lib_dir + "/libmcpelauncher.so", &err);
        if (!bl_mod_) {
            LogError("[McpeRuntime] Failed to load libmcpelauncher.so: %s", err.c_str());
        } else {
            LogInfo("[McpeRuntime] libmcpelauncher.so loaded @ 0x%08x (exports=%zu, unresolved=%zu)",
                    bl_mod_->base_addr, bl_mod_->exports.size(), bl_mod_->unresolved_symbols.size());
            int shown = 0;
            for (const auto& s : bl_mod_->unresolved_symbols) {
                if (shown++ < 25) {
                    LogWarn("[McpeRuntime] UNRESOLVED (libmcpelauncher): %s", s.c_str());
                }
            }
            if (!loader_->RunConstructors(*bl_mod_, *main_cpu_, &err)) {
                LogError("[McpeRuntime] libmcpelauncher.so ctors failed: %s", err.c_str());
            }
            if (uint32_t bl_onload = loader_->FindSymbolInModule(bl_mod_->handle, "JNI_OnLoad")) {
                auto r = main_cpu_->CallGuestFunction(bl_onload, jni32_->GuestJavaVmAddr(), 0);
                LogInfo("[McpeRuntime] libmcpelauncher JNI_OnLoad -> ok=%d ret=0x%08x", r.ok ? 1 : 0, r.r0);
            }
            bl_natives_registered_ = RegisterBlockLauncherNatives(env64);
        }
    }

    if (!RegisterHostMainActivityNatives(env64)) {
        if (out_error) *out_error = "RegisterNatives(MainActivity) failed";
        return false;
    }

    booted_ = true;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - t0).count();
    LogInfo("[McpeRuntime] Boot COMPLETE in %lld ms (mapped=%zu MiB, bl_mods=%d)",
            static_cast<long long>(ms), mem_->MappedBytes() / (1024 * 1024), bl_mod_ ? 1 : 0);
    return true;
}

void McpeRuntime::InstallHostActivityCallbacks(ANativeActivity* activity64) {
    auto* cb = activity64->callbacks;
    cb->onStart = &ProxyOnStart;
    cb->onResume = &ProxyOnResume;
    cb->onSaveInstanceState = &ProxyOnSaveInstanceState;
    cb->onPause = &ProxyOnPause;
    cb->onStop = &ProxyOnStop;
    cb->onDestroy = &ProxyOnDestroy;
    cb->onWindowFocusChanged = &ProxyOnWindowFocusChanged;
    cb->onNativeWindowCreated = &ProxyOnNativeWindowCreated;
    cb->onNativeWindowResized = &ProxyOnNativeWindowResized;
    cb->onNativeWindowRedrawNeeded = &ProxyOnNativeWindowRedrawNeeded;
    cb->onNativeWindowDestroyed = &ProxyOnNativeWindowDestroyed;
    cb->onInputQueueCreated = &ProxyOnInputQueueCreated;
    cb->onInputQueueDestroyed = &ProxyOnInputQueueDestroyed;
    cb->onContentRectChanged = &ProxyOnContentRectChanged;
    cb->onConfigurationChanged = &ProxyOnConfigurationChanged;
    cb->onLowMemory = &ProxyOnLowMemory;
}

void McpeRuntime::OnNativeActivityCreate(ANativeActivity* activity64, void* saved_state, size_t saved_state_size) {
    std::lock_guard<std::recursive_mutex> lk(ui_cpu_mutex_);
    LogInfo("[McpeRuntime] 64-bit ANativeActivity_onCreate(act=%p, saved=%zu)", activity64, saved_state_size);
    if (!booted_ || !mcpe_mod_) {
        LogError("[McpeRuntime] ANativeActivity_onCreate called before Boot()!");
        return;
    }

    host_activity_ = activity64;
    activity32_addr_ = GuestMemory::kActivityRegionBase + 0x000u;
    callbacks32_addr_ = GuestMemory::kActivityRegionBase + 0x100u;
    save_size_scratch_addr_ = GuestMemory::kActivityRegionBase + 0x200u;
    rect_scratch_addr_ = GuestMemory::kActivityRegionBase + 0x220u;

    // Zero both structs first
    uint8_t zeros[128] = {0};
    mem_->WriteBytes(activity32_addr_, zeros, 64);
    mem_->WriteBytes(callbacks32_addr_, zeros, 64);

    android_->SetHostActivity(activity64, activity32_addr_);

    uint32_t clazz32 = jni32_->WrapObject(activity64->env, activity64->clazz);
    uint32_t internal_path32 = activity64->internalDataPath
        ? mem_->WriteCStringToHeap(activity64->internalDataPath) : 0;
    uint32_t external_path32 = activity64->externalDataPath
        ? mem_->WriteCStringToHeap(activity64->externalDataPath) : 0;
    uint32_t obb_path32 = activity64->obbPath
        ? mem_->WriteCStringToHeap(activity64->obbPath) : 0;
    uint32_t amgr32 = android_->WrapAssetManager(activity64->assetManager);

    // Populate 32-bit ANativeActivity (strict Android ARM32 ABI layout, 40 bytes)
    mem_->Write32(activity32_addr_ + 0, callbacks32_addr_);
    mem_->Write32(activity32_addr_ + 4, jni32_->GuestJavaVmAddr());
    mem_->Write32(activity32_addr_ + 8, jni32_->GuestJniEnvAddr());
    mem_->Write32(activity32_addr_ + 12, clazz32);
    mem_->Write32(activity32_addr_ + 16, internal_path32);
    mem_->Write32(activity32_addr_ + 20, external_path32);
    mem_->Write32(activity32_addr_ + 24, static_cast<uint32_t>(activity64->sdkVersion));
    mem_->Write32(activity32_addr_ + 28, 0);  // instance (filled by MCPE)
    mem_->Write32(activity32_addr_ + 32, amgr32);
    mem_->Write32(activity32_addr_ + 36, obb_path32);

    uint32_t saved32 = 0;
    if (saved_state && saved_state_size > 0) {
        saved32 = mem_->GuestMalloc(saved_state_size, 8);
        if (saved32) mem_->WriteBytes(saved32, saved_state, saved_state_size);
    }

    // Install host proxy callbacks BEFORE calling guest onCreate
    InstallHostActivityCallbacks(activity64);

    uint32_t guest_oncreate = loader_->FindSymbolInModule(mcpe_mod_->handle, "ANativeActivity_onCreate");
    if (!guest_oncreate) {
        LogError("[McpeRuntime] ANativeActivity_onCreate symbol missing in libminecraftpe.so!");
        if (saved32) mem_->GuestFree(saved32);
        return;
    }

    LogInfo("[McpeRuntime] Calling 32-bit ANativeActivity_onCreate @ 0x%08x (act32=0x%08x, sdk=%d)",
            guest_oncreate, activity32_addr_, activity64->sdkVersion);
    auto r = main_cpu_->CallGuestFunction(guest_oncreate, activity32_addr_, saved32,
                                          static_cast<uint32_t>(saved_state_size));
    if (saved32) mem_->GuestFree(saved32);

    if (!r.ok) {
        LogError("[McpeRuntime] 32-bit ANativeActivity_onCreate FAILED: %s", r.error.c_str());
    } else {
        uint32_t inst32 = mem_->Read32(activity32_addr_ + 28);
        uint32_t cb_win = mem_->Read32(callbacks32_addr_ + 28);
        LogInfo("[McpeRuntime] 32-bit ANativeActivity_onCreate PASS! instance=0x%08x onWinCreated=0x%08x pthreads=%zu",
                inst32, cb_win, pthreads_->SpawnedThreadCount());
    }
}

GuestCallResult McpeRuntime::CallActivityCallback(uint32_t callback_offset, uint32_t arg1, uint32_t arg2) {
    std::lock_guard<std::recursive_mutex> lk(ui_cpu_mutex_);
    GuestCallResult r{};
    if (!booted_ || !main_cpu_ || !callbacks32_addr_) return r;
    uint32_t fn = mem_->Read32(callbacks32_addr_ + callback_offset);
    if (!fn) {
        r.ok = true;
        return r;
    }
    r = main_cpu_->CallGuestFunction(fn, activity32_addr_, arg1, arg2);
    if (!r.ok) {
        LogError("[McpeRuntime] Activity callback +0x%x (0x%08x) FAILED: %s",
                 callback_offset, fn, r.error.c_str());
    }
    return r;
}

GuestCallResult McpeRuntime::CallMcpeJni(const std::string& symbol_name, const std::vector<uint32_t>& args) {
    GuestCallResult r{};
    if (!booted_ || !mcpe_mod_) return r;
    uint32_t fn = loader_->FindSymbolInModule(mcpe_mod_->handle, symbol_name);
    if (!fn) {
        LogWarn("[JNI64->32] Symbol not found in libminecraftpe.so: %s", symbol_name.c_str());
        r.ok = true;
        return r;
    }
    if (GuestCpu* active = GuestCpu::CurrentThreadCpu()) {
        r = active->CallGuestFunctionArgs(fn, args);
    } else {
        std::lock_guard<std::recursive_mutex> lk(ui_cpu_mutex_);
        if (!main_cpu_) return r;
        r = main_cpu_->CallGuestFunctionArgs(fn, args);
    }
    if (!r.ok) {
        LogError("[JNI64->32] %s (0x%08x) FAILED: %s", symbol_name.c_str(), fn, r.error.c_str());
    }
    return r;
}

GuestCallResult McpeRuntime::CallBlJni(const std::string& symbol_name, const std::vector<uint32_t>& args) {
    GuestCallResult r{};
    if (!booted_ || !bl_mod_) return r;
    uint32_t fn = loader_->FindSymbolInModule(bl_mod_->handle, symbol_name);
    if (!fn) {
        static std::atomic<int> miss_cnt{0};
        if (miss_cnt.fetch_add(1) < 25) {
            LogWarn("[BL-JNI] Symbol not found in libmcpelauncher.so: %s", symbol_name.c_str());
        }
        r.ok = true;
        return r;
    }
    static std::atomic<int> valid_item_logs{0};
    const bool trace_call =
        (symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativePrePatch" ||
         symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeSetupHooks" ||
         symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeRequestFrameCallback" ||
         symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeDefinePlaceholderBlocks" ||
         symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeGetItemIdCount" ||
         (symbol_name == "Java_net_zhuoweizhang_mcpelauncher_ScriptManager_nativeIsValidItem" &&
          valid_item_logs.fetch_add(1) < 3));
    if (trace_call) {
        LogInfo("[BL-JNI] Calling %s @ 0x%08x (args=%zu)...", symbol_name.c_str(), fn, args.size());
    }
    if (GuestCpu* active = GuestCpu::CurrentThreadCpu()) {
        r = active->CallGuestFunctionArgs(fn, args);
    } else {
        std::lock_guard<std::recursive_mutex> lk(ui_cpu_mutex_);
        if (!main_cpu_) return r;
        r = main_cpu_->CallGuestFunctionArgs(fn, args);
    }
    if (!r.ok) {
        LogError("[BL-JNI] %s (0x%08x) FAILED: %s", symbol_name.c_str(), fn, r.error.c_str());
    } else if (trace_call) {
        LogInfo("[BL-JNI] %s -> OK r0=0x%08x", symbol_name.c_str(), r.r0);
    }
    return r;
}

void McpeRuntime::InvalidateAllCpuCaches(uint32_t vaddr, size_t size) {
    if (size == 0) size = 0x1000u;
    if (main_cpu_) {
        main_cpu_->InvalidateCacheRange(vaddr, size);
    }
    if (pthreads_) {
        pthreads_->InvalidateAllWorkerCaches(vaddr, size);
    }
}

}  // namespace blhost

// Exported 64-bit entry point loaded by Android's NativeActivity (android.app.lib_name = "blhost")
extern "C" JNIEXPORT void ANativeActivity_onCreate(ANativeActivity* activity,
                                                   void* savedState,
                                                   size_t savedStateSize) {
    blhost::McpeRuntime::Instance().OnNativeActivityCreate(activity, savedState, savedStateSize);
}
