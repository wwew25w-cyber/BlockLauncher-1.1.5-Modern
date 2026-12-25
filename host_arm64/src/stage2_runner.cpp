#include "bl_log.h"
#include "elf32_loader.h"
#include "guest_cpu.h"
#include "guest_memory.h"
#include "thunk_registry.h"

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace blhost {

namespace {

void PrintModuleStats(std::ostringstream& out, const Elf32Module& mod) {
    out << "  Base: 0x" << std::hex << mod.base_addr
        << " (size " << std::dec << (mod.image_size / 1024) << " KiB)\n";
    out << "  Exports: " << mod.exports.size()
        << ", InitArray: " << mod.init_array.size()
        << ", PackedAPS2: " << (mod.used_android_packed_rel ? "yes" : "no") << "\n";
    out << "  Relocs: total=" << mod.reloc_total
        << " (relative=" << mod.reloc_relative
        << ", guest=" << mod.reloc_resolved_guest
        << ", thunk=" << mod.reloc_resolved_thunk
        << ", weak0=" << mod.reloc_weak_undef
        << ", unresolved=" << mod.reloc_unresolved << ")\n";
}

}  // namespace

std::string RunStage2ElfAndFmodTest(const std::string& mcpe_lib_dir,
                                    const std::string& bl_arm32_dir) {
    std::ostringstream out;
    out << "=== BlockLauncher ARM64 Host — Stage 2 (ELF32 + FMOD + MCPE Audit) ===\n";

    if (mcpe_lib_dir.empty()) {
        out << "ERROR: Сначала выбери APK MCPE 1.1.5 кнопкой 'Выбрать APK 1.1.5'!\n";
        return out.str();
    }

    try {
        GuestMemory mem;
        ThunkRegistry thunks(mem);
        thunks.RegisterCoreAndroidThunks();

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

        GuestCpu cpu(mem, [&](GuestCpu& c, uint32_t swi) -> bool {
            return thunks.DispatchSvc(c, swi);
        });
        cpu.SetMaxSvcCalls(200000);

        out << "Core Android thunks registered: " << thunks.RegisteredCount() << "\n\n";

        // ===== TEST 1: Load & Execute REAL libfmod.so =====
        out << "[1] Loading & Running REAL libfmod.so (MCPE 1.1.5):\n";
        std::string err;
        Elf32Module* fmod = loader.LoadModule(mcpe_lib_dir + "/libfmod.so", &err);
        if (!fmod) {
            out << "  LOAD FAIL: " << err << "\n";
            return out.str();
        }
        PrintModuleStats(out, *fmod);
        if (!fmod->unresolved_symbols.empty()) {
            out << "  libfmod unresolved (" << fmod->unresolved_symbols.size() << "):";
            for (const auto& s : fmod->unresolved_symbols) out << " " << s;
            out << "\n";
        }

        // Run libfmod.so .init_array constructors through Dynarmic!
        if (loader.RunConstructors(*fmod, cpu, &err)) {
            out << "  .init_array execution: PASS (" << fmod->init_array.size()
                << " ctors, svc_calls=" << cpu.TotalSvcCalls() << ")\n";
        } else {
            out << "  .init_array execution: FAIL — " << err << "\n";
        }

        // Try invoking FMOD_System_Create + FMOD_System_GetVersion + FMOD_System_Release
        uint32_t fn_create = loader.FindSymbolInModule(fmod->handle, "FMOD_System_Create");
        uint32_t fn_getver = loader.FindSymbolInModule(fmod->handle, "FMOD_System_GetVersion");
        uint32_t fn_release = loader.FindSymbolInModule(fmod->handle, "FMOD_System_Release");
        uint32_t fn_cpp_create = loader.FindSymbolInModule(fmod->handle, "_ZN4FMOD12System_CreateEPPNS_6SystemE");
        uint32_t fn_cpp_ver = loader.FindSymbolInModule(fmod->handle, "_ZN4FMOD6System10getVersionEPj");
        uint32_t fn_cpp_rel = loader.FindSymbolInModule(fmod->handle, "_ZN4FMOD6System7releaseEv");

        if (fn_create == 0 && fn_cpp_create != 0) fn_create = fn_cpp_create;
        if (fn_getver == 0 && fn_cpp_ver != 0) fn_getver = fn_cpp_ver;
        if (fn_release == 0 && fn_cpp_rel != 0) fn_release = fn_cpp_rel;

        if (fn_create != 0 && fn_getver != 0) {
            uint32_t sys_ptr_slot = mem.GuestMalloc(16, 8);
            uint32_t ver_slot = mem.GuestMalloc(16, 8);
            mem.Write32(sys_ptr_slot, 0);
            mem.Write32(ver_slot, 0);

            auto r_create = cpu.CallGuestFunction(fn_create, sys_ptr_slot);
            uint32_t fmod_sys = mem.Read32(sys_ptr_slot);
            out << "  FMOD_System_Create: " << (r_create.ok ? "CALL_OK" : "CALL_ERR")
                << " ret=" << r_create.r0 << " sys=0x" << std::hex << fmod_sys << std::dec;
            if (!r_create.ok) out << " err=" << r_create.error;
            out << "\n";

            if (r_create.ok && r_create.r0 == 0 && fmod_sys != 0) {
                auto r_ver = cpu.CallGuestFunction(fn_getver, fmod_sys, ver_slot);
                uint32_t version = mem.Read32(ver_slot);
                char vbuf[64];
                snprintf(vbuf, sizeof(vbuf), "%u.%02u.%02u (0x%08x)",
                         (version >> 16) & 0xFFFFu, (version >> 8) & 0xFFu, version & 0xFFu, version);
                out << "  FMOD_System_GetVersion: " << (r_ver.ok ? "PASS" : "FAIL")
                    << " ret=" << r_ver.r0 << " version=" << vbuf << "\n";
                LogInfo("LIVE ARM32 FMOD VERSION = %s", vbuf);

                if (fn_release != 0) {
                    auto r_rel = cpu.CallGuestFunction(fn_release, fmod_sys);
                    out << "  FMOD_System_Release: " << (r_rel.ok ? "PASS" : "FAIL")
                        << " ret=" << r_rel.r0 << "\n";
                }
            }
            mem.GuestFree(sys_ptr_slot);
            mem.GuestFree(ver_slot);
        } else {
            out << "  FMOD_System_Create/GetVersion not found by standard name. Sample FMOD exports:\n";
            int shown = 0;
            for (const auto& kv : fmod->exports) {
                if (kv.first.find("System") != std::string::npos && shown < 12) {
                    out << "    " << kv.first << " @ 0x" << std::hex << kv.second << std::dec << "\n";
                    shown++;
                }
            }
        }

        // ===== TEST 2: Load BlockLauncher's libgnustl_shared.so (from assets/bl_arm32) =====
        out << "\n[2] Loading BlockLauncher libgnustl_shared.so:\n";
        if (!bl_arm32_dir.empty()) {
            std::string gnustl_err;
            Elf32Module* gnustl = loader.LoadModule(bl_arm32_dir + "/libgnustl_shared.so", &gnustl_err);
            if (gnustl) {
                PrintModuleStats(out, *gnustl);
            } else {
                out << "  SKIP/WARN: " << gnustl_err << "\n";
            }
        } else {
            out << "  bl_arm32_dir not extracted yet\n";
        }

        // ===== TEST 3: Load & Relocate FULL 38 MB libminecraftpe.so + Import Audit =====
        out << "\n[3] Loading & Relocating REAL libminecraftpe.so (38 MB) + Import Audit:\n";
        std::string mcpe_err;
        Elf32Module* mcpe = loader.LoadModule(mcpe_lib_dir + "/libminecraftpe.so", &mcpe_err);
        if (!mcpe) {
            out << "  LOAD FAIL: " << mcpe_err << "\n";
        } else {
            PrintModuleStats(out, *mcpe);
            uint32_t jni_onload = loader.FindSymbolInModule(mcpe->handle, "JNI_OnLoad");
            uint32_t native_act = loader.FindSymbolInModule(mcpe->handle, "ANativeActivity_onCreate");
            out << "  Key entrypoints: JNI_OnLoad=0x" << std::hex << jni_onload
                << ", ANativeActivity_onCreate=0x" << native_act << std::dec << "\n";

            // Categorize all unresolved imports for Stage 3 planning!
            std::vector<std::string> cat_egl, cat_gles, cat_android, cat_sl, cat_pthread, cat_other;
            for (const auto& sym : mcpe->unresolved_symbols) {
                if (sym.rfind("egl", 0) == 0) cat_egl.push_back(sym);
                else if (sym.rfind("gl", 0) == 0) cat_gles.push_back(sym);
                else if (sym.rfind("A", 0) == 0 && sym.size() > 2 && isupper(static_cast<unsigned char>(sym[1]))) cat_android.push_back(sym);
                else if (sym.rfind("sl", 0) == 0 || sym.rfind("SL_", 0) == 0) cat_sl.push_back(sym);
                else if (sym.rfind("pthread_", 0) == 0 || sym.rfind("sem_", 0) == 0) cat_pthread.push_back(sym);
                else cat_other.push_back(sym);
            }

            auto print_cat = [&](const char* title, const std::vector<std::string>& syms) {
                out << "  Unresolved [" << title << "] (" << syms.size() << "):";
                for (const auto& s : syms) out << " " << s;
                out << "\n";
            };
            print_cat("EGL", cat_egl);
            print_cat("GLES", cat_gles);
            print_cat("libandroid", cat_android);
            print_cat("OpenSLES", cat_sl);
            print_cat("pthread/sem", cat_pthread);
            print_cat("libc/other", cat_other);
        }

        out << "\nTotal GuestMemory mapped: " << (mem.MappedBytes() / (1024 * 1024)) << " MiB\n";
        out << "=== Stage 2 Test Complete ===\n";
    } catch (const std::exception& ex) {
        out << "Stage 2 C++ exception: " << ex.what() << "\n";
        LogError("Stage 2 exception: %s", ex.what());
    } catch (...) {
        out << "Stage 2 unknown C++ exception!\n";
        LogError("Stage 2 unknown exception");
    }
    return out.str();
}

}  // namespace blhost
