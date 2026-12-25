#pragma once

#include "elf32_loader.h"
#include "guest_cpu.h"
#include "guest_memory.h"
#include "jni_bridge_32.h"
#include "thunk_registry.h"
#include "thunks_android.h"
#include "thunks_egl_gles.h"
#include "thunks_pthread.h"

#include <android/native_activity.h>
#include <jni.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace blhost {

/**
 * Persistent singleton runtime hosting live 32-bit Minecraft PE 1.1.5 inside
 * our 64-bit arm64-v8a Android NativeActivity process.
 */
class McpeRuntime {
public:
    static McpeRuntime& Instance();

    // Boots GuestMemory, registers all thunks (libc/POSIX/pthread/JNI/EGL/GLES/libandroid),
    // loads libfmod.so + libminecraftpe.so (optionally .ptpatch-patched), and when
    // enable_bl_mods=true loads libgnustl_shared.so + libmcpelauncher_tinysubstrate.so +
    // libmcpelauncher.so and binds all 218 BlockLauncher + 15 MainActivity 64->32 JNI trampolines.
    bool Boot(JavaVM* vm64,
              JNIEnv* env64,
              jobject activity_obj,
              const std::string& mcpe_lib_dir,
              const std::string& mcpe_apk_path,
              const std::string& mcpe_so_override = "",
              const std::string& bl_lib_dir = "",
              bool enable_bl_mods = false,
              std::string* out_error = nullptr);

    bool IsBooted() const { return booted_; }
    bool IsBlLoaded() const { return bl_mod_ != nullptr; }

    // Called from exported 64-bit ANativeActivity_onCreate
    void OnNativeActivityCreate(ANativeActivity* activity64, void* saved_state, size_t saved_state_size);

    // Invokes a 32-bit exported Java_com_mojang_minecraftpe_MainActivity_* function safely
    GuestCallResult CallMcpeJni(const std::string& symbol_name, const std::vector<uint32_t>& args);

    // Invokes a 32-bit exported Java_net_zhuoweizhang_* function in libmcpelauncher.so (re-entrant safe!)
    GuestCallResult CallBlJni(const std::string& symbol_name, const std::vector<uint32_t>& args);

    // Flushes Dynarmic JIT caches across main_cpu_ and all worker threads (TinySubstrate hooks)
    void InvalidateAllCpuCaches(uint32_t vaddr, size_t size);

    JniBridge32* Jni32() { return jni32_.get(); }
    GuestMemory* Memory() { return mem_.get(); }
    AndroidBridge* Android() { return android_.get(); }
    EglGlesBridge* EglGles() { return egl_gles_.get(); }

    // Invokes a 32-bit callback from ANativeActivityCallbacks32
    GuestCallResult CallActivityCallback(uint32_t callback_offset,
                                         uint32_t arg1 = 0,
                                         uint32_t arg2 = 0);

    uint32_t GuestActivityAddr() const { return activity32_addr_; }
    uint32_t GuestCallbacksAddr() const { return callbacks32_addr_; }

private:
    McpeRuntime() = default;
    ~McpeRuntime() = default;

    bool RegisterHostMainActivityNatives(JNIEnv* env64);
    bool RegisterBlockLauncherNatives(JNIEnv* env64);
    void InstallHostActivityCallbacks(ANativeActivity* activity64);

    static constexpr uint32_t kVirtualGlesHandle = 0x6F000001u;

    std::recursive_mutex ui_cpu_mutex_;
    bool booted_ = false;
    bool natives_registered_ = false;
    bool bl_natives_registered_ = false;

    std::unique_ptr<GuestMemory> mem_;
    std::unique_ptr<ThunkRegistry> thunks_;
    std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_mon_;
    std::unique_ptr<PthreadManager> pthreads_;
    std::unique_ptr<JniBridge32> jni32_;
    std::unique_ptr<AndroidBridge> android_;
    std::unique_ptr<EglGlesBridge> egl_gles_;
    std::unique_ptr<Elf32Loader> loader_;
    std::unique_ptr<GuestCpu> main_cpu_;

    Elf32Module* fmod_mod_ = nullptr;
    Elf32Module* mcpe_mod_ = nullptr;
    Elf32Module* gnustl_mod_ = nullptr;
    Elf32Module* substrate_mod_ = nullptr;
    Elf32Module* bl_mod_ = nullptr;

    ANativeActivity* host_activity_ = nullptr;
    uint32_t activity32_addr_ = 0;
    uint32_t callbacks32_addr_ = 0;
    uint32_t save_size_scratch_addr_ = 0;
    uint32_t rect_scratch_addr_ = 0;
};

}  // namespace blhost
