#include "bl_log.h"
#include "elf32_loader.h"
#include "guest_cpu.h"
#include "guest_memory.h"
#include "jni_bridge_32.h"
#include "thunk_registry.h"
#include "thunks_pthread.h"

#include <chrono>
#include <cstdio>
#include <jni.h>
#include <sstream>
#include <string>
#include <vector>

namespace blhost {

std::string RunStage3McpeInitAndJniTest(JavaVM* vm64,
                                        JNIEnv* env64,
                                        const std::string& mcpe_lib_dir) {
    std::ostringstream out;
    out << "=== BlockLauncher ARM64 Host — Stage 3 (MCPE 1.1.5 Init + JNI_OnLoad) ===\n";

    if (mcpe_lib_dir.empty()) {
        out << "ERROR: Сначала выбери APK MCPE 1.1.5 кнопкой 'Выбрать APK 1.1.5'!\n";
        return out.str();
    }

    try {
        auto t0 = std::chrono::steady_clock::now();
        GuestCpu::SetGlobalSigIllHandler(0);

        GuestMemory mem;
        ThunkRegistry thunks(mem);
        thunks.RegisterCoreAndroidThunks();
        RegisterPosixThunks(thunks);

        auto shared_mon = std::make_shared<Dynarmic::ExclusiveMonitor>(GuestCpu::kTotalMonitorProcs);
        PthreadManager pthreads(mem, thunks, shared_mon);
        pthreads.RegisterThunks();

        JniBridge32 jni32(vm64, env64, mem, thunks);

        Elf32Loader loader(mem, thunks);
        thunks.SetDlCallbacks(
            [&](const std::string& name, int /*flags*/) -> uint32_t {
                if (auto* m = loader.FindModuleByName(name)) return m->handle;
                return 0;
            },
            [&](uint32_t handle, const std::string& sym) -> uint32_t {
                return loader.FindSymbolInModule(handle, sym);
            }
        );

        GuestCpu cpu(mem,
                     [&](GuestCpu& c, uint32_t swi) -> bool { return thunks.DispatchSvc(c, swi); },
                     shared_mon, 0);
        cpu.SetMaxSvcCalls(5000000);

        out << "Registered thunks & data symbols: " << thunks.RegisteredCount() << "\n";
        out << "JavaVM32=0x" << std::hex << jni32.GuestJavaVmAddr()
            << ", JNIEnv32=0x" << jni32.GuestJniEnvAddr() << std::dec << "\n\n";

        // ===== 1. Load & init libfmod.so =====
        std::string err;
        out << "[1] libfmod.so:\n";
        Elf32Module* fmod = loader.LoadModule(mcpe_lib_dir + "/libfmod.so", &err);
        if (!fmod) {
            out << "  LOAD FAIL: " << err << "\n";
            return out.str();
        }
        out << "  Loaded @ 0x" << std::hex << fmod->base_addr << std::dec
            << ", unresolved=" << fmod->unresolved_symbols.size() << "\n";
        if (!fmod->unresolved_symbols.empty()) {
            out << "  Missing:";
            for (const auto& s : fmod->unresolved_symbols) out << " " << s;
            out << "\n";
        }
        if (loader.RunConstructors(*fmod, cpu, &err)) {
            out << "  .init_array (" << fmod->init_array.size() << "): PASS\n";
        } else {
            out << "  .init_array: FAIL — " << err << "\n";
        }
        uint32_t fmod_onload = loader.FindSymbolInModule(fmod->handle, "JNI_OnLoad");
        if (fmod_onload) {
            auto r = cpu.CallGuestFunction(fmod_onload, jni32.GuestJavaVmAddr(), 0);
            out << "  libfmod JNI_OnLoad: " << (r.ok ? "PASS" : "FAIL")
                << " ret=0x" << std::hex << r.r0 << std::dec;
            if (!r.ok) out << " err=" << r.error;
            out << "\n";
        }

        // ===== 2. Load libminecraftpe.so =====
        out << "\n[2] libminecraftpe.so (38 MB):\n";
        Elf32Module* mcpe = loader.LoadModule(mcpe_lib_dir + "/libminecraftpe.so", &err);
        if (!mcpe) {
            out << "  LOAD FAIL: " << err << "\n";
            return out.str();
        }
        size_t non_gui_unresolved = 0;
        std::vector<std::string> leftover_libc;
        for (const auto& sym : mcpe->unresolved_symbols) {
            bool is_egl = (sym.rfind("egl", 0) == 0);
            bool is_android = (sym.rfind("A", 0) == 0 && sym.size() > 2 && isupper(static_cast<unsigned char>(sym[1])));
            if (!is_egl && !is_android) {
                non_gui_unresolved++;
                leftover_libc.push_back(sym);
            }
        }
        out << "  Loaded @ 0x" << std::hex << mcpe->base_addr << std::dec
            << ", relocs=" << mcpe->reloc_total
            << ", total_unresolved=" << mcpe->unresolved_symbols.size()
            << " (libc/pthread leftover=" << non_gui_unresolved << ")\n";
        if (!leftover_libc.empty()) {
            out << "  Leftover non-EGL/libandroid:";
            for (const auto& s : leftover_libc) out << " " << s;
            out << "\n";
        }

        // ===== 3. Execute ALL 2,046 DT_INIT_ARRAY constructors of libminecraftpe.so! =====
        out << "\n[3] Running " << mcpe->init_array.size() << " C++ constructors (.init_array) of libminecraftpe.so...\n";
        auto t_ctor0 = std::chrono::steady_clock::now();
        uint64_t svc_before = cpu.TotalSvcCalls();
        bool ctors_ok = loader.RunConstructors(*mcpe, cpu, &err);
        auto t_ctor1 = std::chrono::steady_clock::now();
        auto ctor_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_ctor1 - t_ctor0).count();
        if (ctors_ok) {
            out << "  .init_array (" << mcpe->init_array.size() << " ctors): PASS in "
                << ctor_ms << " ms (svc_calls=" << (cpu.TotalSvcCalls() - svc_before) << ")\n";
            LogInfo("ALL %zu libminecraftpe.so constructors PASSED in %lld ms!",
                    mcpe->init_array.size(), static_cast<long long>(ctor_ms));
        } else {
            out << "  .init_array: FAIL after " << ctor_ms << " ms — " << err << "\n";
        }

        // ===== 4. Call libminecraftpe.so JNI_OnLoad(vm32, 0) =====
        if (ctors_ok) {
            out << "\n[4] Calling libminecraftpe.so JNI_OnLoad(JavaVM32, nullptr)...\n";
            uint32_t jni_onload = loader.FindSymbolInModule(mcpe->handle, "JNI_OnLoad");
            if (jni_onload == 0) {
                out << "  JNI_OnLoad symbol not found!\n";
            } else {
                auto t_jni0 = std::chrono::steady_clock::now();
                auto r = cpu.CallGuestFunction(jni_onload, jni32.GuestJavaVmAddr(), 0);
                auto t_jni1 = std::chrono::steady_clock::now();
                auto jni_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_jni1 - t_jni0).count();
                out << "  JNI_OnLoad(0x" << std::hex << jni_onload << "): "
                    << (r.ok ? "PASS" : "FAIL")
                    << " ret=0x" << r.r0 << std::dec << " (" << jni_ms << " ms)";
                if (!r.ok) out << " err=" << r.error;
                out << "\n";
                LogInfo("libminecraftpe.so JNI_OnLoad -> ok=%d ret=0x%08x (%lld ms)",
                        r.ok ? 1 : 0, r.r0, static_cast<long long>(jni_ms));
            }
        }

        // ===== 5. Summary =====
        auto found = jni32.FoundClasses();
        auto natives = jni32.RegisteredNatives();
        out << "\n[5] Runtime Summary:\n";
        out << "  Total JNI calls: " << jni32.TotalJniCalls()
            << ", Spawned pthreads: " << pthreads.SpawnedThreadCount() << "\n";
        out << "  FindClass resolved (" << found.size() << "):";
        for (const auto& c : found) out << " " << c;
        out << "\n";
        out << "  RegisterNatives count: " << natives.size() << "\n";
        for (size_t i = 0; i < natives.size() && i < 20; ++i) {
            out << "    " << natives[i].class_name << "." << natives[i].method_name
                << natives[i].signature << " -> 0x" << std::hex << natives[i].guest_fn_ptr << std::dec << "\n";
        }

        auto t1 = std::chrono::steady_clock::now();
        auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        out << "  Total elapsed: " << total_ms << " ms, GuestMemory mapped: "
            << (mem.MappedBytes() / (1024 * 1024)) << " MiB\n";

        pthreads.Shutdown();
        out << "=== Stage 3 Test Complete ===\n";
    } catch (const std::exception& ex) {
        out << "Stage 3 C++ exception: " << ex.what() << "\n";
        LogError("Stage 3 exception: %s", ex.what());
    } catch (...) {
        out << "Stage 3 unknown C++ exception!\n";
        LogError("Stage 3 unknown exception");
    }
    return out.str();
}

}  // namespace blhost
