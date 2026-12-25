#include "bl_log.h"

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A32/config.h"

namespace blhost {

namespace {

constexpr uint32_t kGuestMemSize = 256 * 1024;  // 256 KiB test guest RAM
constexpr uint32_t kSvcThunkAddAndWrite = 1;
constexpr uint32_t kSvcHalt = 0xFF;

class SelfTestEnv final : public Dynarmic::A32::UserCallbacks {
public:
    std::vector<uint8_t> ram;
    Dynarmic::A32::Jit* jit = nullptr;
    uint32_t svc_count = 0;
    std::string last_error;

    SelfTestEnv() : ram(kGuestMemSize, 0) {}

    bool InRange(uint32_t addr, size_t size) const {
        return static_cast<uint64_t>(addr) + size <= ram.size();
    }

    uint8_t MemoryRead8(uint32_t vaddr) override {
        return InRange(vaddr, 1) ? ram[vaddr] : 0;
    }

    uint16_t MemoryRead16(uint32_t vaddr) override {
        uint16_t v = 0;
        if (InRange(vaddr, 2)) {
            std::memcpy(&v, &ram[vaddr], 2);
        }
        return v;
    }

    uint32_t MemoryRead32(uint32_t vaddr) override {
        uint32_t v = 0;
        if (InRange(vaddr, 4)) {
            std::memcpy(&v, &ram[vaddr], 4);
        }
        return v;
    }

    uint64_t MemoryRead64(uint32_t vaddr) override {
        uint64_t v = 0;
        if (InRange(vaddr, 8)) {
            std::memcpy(&v, &ram[vaddr], 8);
        }
        return v;
    }

    void MemoryWrite8(uint32_t vaddr, uint8_t value) override {
        if (InRange(vaddr, 1)) ram[vaddr] = value;
    }

    void MemoryWrite16(uint32_t vaddr, uint16_t value) override {
        if (InRange(vaddr, 2)) std::memcpy(&ram[vaddr], &value, 2);
    }

    void MemoryWrite32(uint32_t vaddr, uint32_t value) override {
        if (InRange(vaddr, 4)) std::memcpy(&ram[vaddr], &value, 4);
    }

    void MemoryWrite64(uint32_t vaddr, uint64_t value) override {
        if (InRange(vaddr, 8)) std::memcpy(&ram[vaddr], &value, 8);
    }

    void InterpreterFallback(uint32_t pc, size_t num_instructions) override {
        char buf[128];
        snprintf(buf, sizeof(buf), "InterpreterFallback at PC=0x%08x count=%zu", pc, num_instructions);
        last_error = buf;
        LogWarn("%s", buf);
        if (jit) jit->HaltExecution();
    }

    void CallSVC(uint32_t swi) override {
        svc_count++;
        if (swi == kSvcHalt) {
            if (jit) jit->HaltExecution();
            return;
        }
        if (swi == kSvcThunkAddAndWrite && jit) {
            auto& regs = jit->Regs();
            uint32_t a = regs[0];
            uint32_t b = regs[1];
            uint32_t dst = regs[2];
            regs[0] = a + b;
            const char* tag = "THUNK_OK";
            const size_t len = strlen(tag) + 1;
            if (InRange(dst, len)) {
                std::memcpy(&ram[dst], tag, len);
            }
            LogInfo("Host CallSVC(%u): %u + %u = %u, wrote '%s' to guest 0x%08x",
                    swi, a, b, regs[0], tag, dst);
            return;
        }
        char buf[96];
        snprintf(buf, sizeof(buf), "Unexpected SVC #%u", swi);
        last_error = buf;
        LogError("%s", buf);
        if (jit) jit->HaltExecution();
    }

    void ExceptionRaised(uint32_t pc, Dynarmic::A32::Exception exception) override {
        char buf[128];
        snprintf(buf, sizeof(buf), "Guest Exception %d at PC=0x%08x", static_cast<int>(exception), pc);
        last_error = buf;
        LogError("%s", buf);
        if (jit) jit->HaltExecution();
    }

    void AddTicks(uint64_t /*ticks*/) override {}
    uint64_t GetTicksRemaining() override { return 1000000; }
};

void WriteU32(std::vector<uint8_t>& ram, uint32_t addr, uint32_t val) {
    std::memcpy(&ram[addr], &val, sizeof(val));
}

void WriteU16(std::vector<uint8_t>& ram, uint32_t addr, uint16_t val) {
    std::memcpy(&ram[addr], &val, sizeof(val));
}

std::string InspectElf32(const std::string& so_path) {
    std::ostringstream ss;
    std::ifstream f(so_path, std::ios::binary);
    if (!f) {
        ss << "ELF32: file not found (" << so_path << ")\n";
        return ss.str();
    }
    f.seekg(0, std::ios::end);
    const std::streamoff fsize = f.tellg();
    f.seekg(0, std::ios::beg);

    Elf32_Ehdr ehdr{};
    f.read(reinterpret_cast<char*>(&ehdr), sizeof(ehdr));
    if (!f || memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0) {
        ss << "ELF32: invalid ELF magic\n";
        return ss.str();
    }

    ss << "ELF32 file: " << so_path << " (" << fsize << " bytes)\n";
    ss << "  class=" << static_cast<int>(ehdr.e_ident[EI_CLASS])
       << " (1=ELF32), machine=" << ehdr.e_machine
       << " (40=EM_ARM), phnum=" << ehdr.e_phnum
       << ", entry=0x" << std::hex << ehdr.e_entry << std::dec << "\n";

    std::vector<Elf32_Phdr> phdrs(ehdr.e_phnum);
    f.seekg(ehdr.e_phoff, std::ios::beg);
    f.read(reinterpret_cast<char*>(phdrs.data()), static_cast<std::streamsize>(phdrs.size() * sizeof(Elf32_Phdr)));

    uint32_t min_vaddr = 0xFFFFFFFFu;
    uint32_t max_vaddr = 0;
    int load_count = 0;
    Elf32_Phdr dyn_phdr{};
    bool has_dyn = false;

    for (const auto& ph : phdrs) {
        if (ph.p_type == PT_LOAD) {
            load_count++;
            if (ph.p_vaddr < min_vaddr) min_vaddr = ph.p_vaddr;
            if (ph.p_vaddr + ph.p_memsz > max_vaddr) max_vaddr = ph.p_vaddr + ph.p_memsz;
        } else if (ph.p_type == PT_DYNAMIC) {
            dyn_phdr = ph;
            has_dyn = true;
        }
    }

    ss << "  PT_LOAD segments=" << load_count
       << ", image span=0x" << std::hex << min_vaddr << "..0x" << max_vaddr
       << " (" << std::dec << ((max_vaddr > min_vaddr ? (max_vaddr - min_vaddr) : 0) / 1024) << " KiB)\n";

    // Parse DT_NEEDED entries via PT_DYNAMIC + virtual-to-file mapping
    if (has_dyn && dyn_phdr.p_filesz >= sizeof(Elf32_Dyn)) {
        auto vaddr_to_offset = [&](uint32_t va) -> int64_t {
            for (const auto& ph : phdrs) {
                if (ph.p_type == PT_LOAD && va >= ph.p_vaddr && va < ph.p_vaddr + ph.p_filesz) {
                    return static_cast<int64_t>(ph.p_offset + (va - ph.p_vaddr));
                }
            }
            return -1;
        };

        std::vector<Elf32_Dyn> dyns(dyn_phdr.p_filesz / sizeof(Elf32_Dyn));
        f.seekg(dyn_phdr.p_offset, std::ios::beg);
        f.read(reinterpret_cast<char*>(dyns.data()), static_cast<std::streamsize>(dyns.size() * sizeof(Elf32_Dyn)));

        uint32_t strtab_va = 0;
        uint32_t strsz = 0;
        std::vector<uint32_t> needed_offsets;

        for (const auto& d : dyns) {
            if (d.d_tag == DT_NULL) break;
            if (d.d_tag == DT_STRTAB) strtab_va = d.d_un.d_ptr;
            if (d.d_tag == DT_STRSZ) strsz = d.d_un.d_val;
            if (d.d_tag == DT_NEEDED) needed_offsets.push_back(d.d_un.d_val);
        }

        int64_t strtab_off = vaddr_to_offset(strtab_va);
        if (strtab_off >= 0 && strsz > 0 && strsz < 16 * 1024 * 1024) {
            std::vector<char> strtab(strsz + 1, 0);
            f.seekg(strtab_off, std::ios::beg);
            f.read(strtab.data(), strsz);
            ss << "  DT_NEEDED (" << needed_offsets.size() << "):";
            for (uint32_t off : needed_offsets) {
                if (off < strsz) {
                    ss << " " << &strtab[off];
                }
            }
            ss << "\n";
        }
    }
    return ss.str();
}

}  // namespace

std::string RunStage1SelfTest(const std::string& mcpe_lib_dir) {
    std::ostringstream out;
    out << "=== BlockLauncher ARM64 Host — Stage 1 Self-Test ===\n";

    // 1. Kernel & memory diagnostics
    long page_size = sysconf(_SC_PAGESIZE);
    out << "[1] Kernel & Memory Diagnostics:\n";
    out << "  Host pointer size: " << (sizeof(void*) * 8) << "-bit\n";
    out << "  System page size:  " << page_size << " bytes (" << (page_size / 1024) << " KiB)\n";
    LogInfo("Page size = %ld bytes, host = %zu-bit", page_size, sizeof(void*) * 8);

    void* rwx_probe = mmap(nullptr, static_cast<size_t>(page_size),
                           PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (rwx_probe != MAP_FAILED) {
        out << "  mmap(RWX) JIT probe: PASS (addr=" << rwx_probe << ")\n";
        munmap(rwx_probe, static_cast<size_t>(page_size));
        LogInfo("mmap(RWX) probe PASSED");
    } else {
        out << "  mmap(RWX) JIT probe: FAIL (errno=" << errno << " " << strerror(errno) << ")\n";
        LogWarn("mmap(RWX) probe FAILED: %s", strerror(errno));
    }

    // Probe reserving 512 MiB contiguous guest virtual arena (for Stage 2 fastmem/guest space)
    constexpr size_t kArenaSize = 512ULL * 1024ULL * 1024ULL;
    void* arena = mmap(nullptr, kArenaSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (arena != MAP_FAILED) {
        out << "  512 MiB guest arena reserve: PASS (base=" << arena << ")\n";
        munmap(arena, kArenaSize);
    } else {
        out << "  512 MiB guest arena reserve: FAIL (errno=" << errno << ")\n";
    }

    // 2. Dynarmic A32 JIT Tests
    out << "\n[2] Dynarmic A32 JIT Execution Tests:\n";
    try {
        SelfTestEnv env;
        Dynarmic::A32::UserConfig cfg{};
        cfg.callbacks = &env;
        cfg.arch_version = Dynarmic::A32::ArchVersion::v7;
        cfg.enable_cycle_counting = false;
        cfg.always_little_endian = true;
        cfg.code_cache_size = 16 * 1024 * 1024;  // 16 MiB for self-test

        Dynarmic::A32::Jit jit(cfg);
        env.jit = &jit;

        // Test 2A: ARM32 loop summing 1..100 -> expected 5050
        constexpr uint32_t kArmCodeAddr = 0x10000;
        WriteU32(env.ram, kArmCodeAddr + 0x00, 0xE0800001u);  // ADD R0, R0, R1
        WriteU32(env.ram, kArmCodeAddr + 0x04, 0xE2811001u);  // ADD R1, R1, #1
        WriteU32(env.ram, kArmCodeAddr + 0x08, 0xE1510002u);  // CMP R1, R2
        WriteU32(env.ram, kArmCodeAddr + 0x0C, 0xDAFFFFFBu);  // BLE 0x10000
        WriteU32(env.ram, kArmCodeAddr + 0x10, 0xEF0000FFu);  // SVC #0xFF (halt)

        jit.Reset();
        jit.SetCpsr(0x00000010u);  // User mode, ARM state
        jit.Regs()[0] = 0;         // sum = 0
        jit.Regs()[1] = 1;         // i = 1
        jit.Regs()[2] = 100;       // limit = 100
        jit.Regs()[13] = 0x3F000;  // SP
        jit.Regs()[15] = kArmCodeAddr;

        jit.Run();
        const uint32_t arm_sum = jit.Regs()[0];
        const bool arm_ok = (arm_sum == 5050u) && env.last_error.empty();
        out << "  Test 2A (ARMv7 loop 1..100): " << (arm_ok ? "PASS" : "FAIL")
            << " (R0=" << arm_sum << ", expected=5050)\n";
        LogInfo("Test 2A ARM32 loop result: R0=%u (%s)", arm_sum, arm_ok ? "PASS" : "FAIL");

        // Test 2B: Thumb-2 -> SVC #1 host thunk -> resume Thumb-2 -> SVC #0xFF halt
        constexpr uint32_t kThumbCodeAddr = 0x10100;
        constexpr uint32_t kGuestBufAddr = 0x20000;
        WriteU16(env.ram, kThumbCodeAddr + 0x00, 0xDF01u);  // SVC #1 (host thunk: R0 = R0 + R1, write "THUNK_OK")
        WriteU16(env.ram, kThumbCodeAddr + 0x02, 0x3064u);  // ADDS R0, R0, #100
        WriteU16(env.ram, kThumbCodeAddr + 0x04, 0xDFFFu);  // SVC #0xFF (halt)

        env.last_error.clear();
        jit.Reset();
        jit.SetCpsr(0x00000030u);  // User mode + Thumb (T=1)
        jit.Regs()[0] = 40;
        jit.Regs()[1] = 2;
        jit.Regs()[2] = kGuestBufAddr;
        jit.Regs()[13] = 0x3F000;
        jit.Regs()[15] = kThumbCodeAddr;

        jit.Run();
        const uint32_t thumb_res = jit.Regs()[0];
        const std::string guest_str(reinterpret_cast<const char*>(&env.ram[kGuestBufAddr]));
        const bool thumb_ok = (thumb_res == 142u) && (guest_str == "THUNK_OK") && env.last_error.empty();
        out << "  Test 2B (Thumb-2 + SVC thunk): " << (thumb_ok ? "PASS" : "FAIL")
            << " (R0=" << thumb_res << ", expected=142, guest_mem='" << guest_str << "')\n";
        LogInfo("Test 2B Thumb-2+SVC result: R0=%u mem='%s' (%s)",
                thumb_res, guest_str.c_str(), thumb_ok ? "PASS" : "FAIL");

        if (!env.last_error.empty()) {
            out << "  Last guest error: " << env.last_error << "\n";
        }
    } catch (const std::exception& ex) {
        out << "  Dynarmic exception: " << ex.what() << "\n";
        LogError("Dynarmic self-test exception: %s", ex.what());
    } catch (...) {
        out << "  Dynarmic unknown C++ exception!\n";
        LogError("Dynarmic self-test unknown exception");
    }

    // 3. ELF32 inspection of imported MCPE 1.1.5 libs (if user already imported APK)
    out << "\n[3] Imported MCPE 1.1.5 ELF32 Inspection:\n";
    if (mcpe_lib_dir.empty()) {
        out << "  No MCPE 1.1.5 APK imported yet. Tap 'Выбрать APK (MCPE 1.1.5)' first.\n";
    } else {
        out << InspectElf32(mcpe_lib_dir + "/libminecraftpe.so");
        out << InspectElf32(mcpe_lib_dir + "/libfmod.so");
    }

    out << "\n=== Stage 1 Self-Test Complete ===\n";
    return out.str();
}

}  // namespace blhost
