#pragma once

#include "guest_cpu.h"
#include "guest_memory.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

// Reads variadic arguments following ARM32 AAPCS rules (either from R0..R3+stack or from guest va_list pointer).
class GuestVarArgs {
public:
    GuestVarArgs(GuestCpu& cpu, uint32_t first_reg_index);
    GuestVarArgs(GuestCpu& cpu, uint32_t va_list_ptr, bool is_va);

    uint32_t NextU32();
    uint64_t NextU64();
    double NextDouble();

private:
    GuestCpu& cpu_;
    bool from_va_list_;
    uint32_t reg_idx_;
    uint32_t va_ptr_;
};

std::string FormatGuestPrintf(GuestMemory& mem, const std::string& fmt, GuestVarArgs& va);

class ThunkRegistry {
public:
    using ThunkFn = std::function<bool(GuestCpu&)>;
    using DlOpenFn = std::function<uint32_t(const std::string& filename, int flags)>;
    using DlSymFn = std::function<uint32_t(uint32_t handle, const std::string& symbol)>;

    explicit ThunkRegistry(GuestMemory& memory);

    // Registers core libc/libm/liblog/libstdc++/libdl thunks.
    void RegisterCoreAndroidThunks();

    void SetDlCallbacks(DlOpenFn dlopen_cb, DlSymFn dlsym_cb) {
        dlopen_cb_ = std::move(dlopen_cb);
        dlsym_cb_ = std::move(dlsym_cb);
    }

    // Registers a named host thunk and returns its guest ARM32 trampoline address.
    uint32_t RegisterThunk(const std::string& name, ThunkFn fn);

    // Registers a global data symbol pointing directly to guest RAM (e.g. _ctype_, __sF, __stack_chk_guard).
    void RegisterDataSymbol(const std::string& name, uint32_t guest_addr);

    // Allocates an SVC trampoline without adding it to the ELF symbol table (used by JNIEnv32/JavaVM32).
    uint32_t RegisterAnonymousThunk(const std::string& debug_name, ThunkFn fn);

    // Returns guest address (trampoline or data symbol) if registered, else 0.
    uint32_t Resolve(const std::string& name) const;

    // Returns existing thunk/data or allocates a diagnostic stub that logs the missing symbol name.
    uint32_t GetOrCreateMissingStub(const std::string& name);

    // Thread-safe SVC dispatch invoked by any GuestCpu thread.
    bool DispatchSvc(GuestCpu& cpu, uint32_t swi);

    size_t RegisteredCount() const;
    size_t MissingStubCount() const;
    std::vector<std::string> CalledMissingSymbols() const;
    std::string GetThunkName(uint32_t swi) const;

    GuestMemory& Memory() { return memory_; }

private:
    struct ThunkEntry {
        std::string name;
        ThunkFn fn;
        bool is_missing_stub = false;
    };

    uint32_t AllocateSlotLocked(const std::string& name, ThunkFn fn, bool is_missing_stub);

    GuestMemory& memory_;
    mutable std::mutex registry_mutex_;
    std::vector<ThunkEntry> entries_;  // indexed by swi id (1-based; 0 unused)
    std::unordered_map<std::string, uint32_t> name_to_addr_;
    std::unordered_map<std::string, uint32_t> missing_stubs_;
    std::vector<std::string> called_missing_;

    // Basic pthread_key fallback (overridden by PthreadManager in Stage 3)
    std::mutex pthread_mutex_;
    uint32_t next_pthread_key_ = 1;
    std::unordered_map<uint32_t, uint32_t> pthread_key_values_;

    DlOpenFn dlopen_cb_;
    DlSymFn dlsym_cb_;
};

// Stage 3 modular thunk registrations
void RegisterPosixThunks(ThunkRegistry& thunks);

}  // namespace blhost
