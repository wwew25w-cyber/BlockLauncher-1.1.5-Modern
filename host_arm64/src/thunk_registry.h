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

class ThunkRegistry {
public:
    using ThunkFn = std::function<bool(GuestCpu&)>;
    using DlOpenFn = std::function<uint32_t(const std::string& filename, int flags)>;
    using DlSymFn = std::function<uint32_t(uint32_t handle, const std::string& symbol)>;

    explicit ThunkRegistry(GuestMemory& memory);

    // Registers all core Stage 2 Android thunks (libc, libm, liblog, libstdc++, pthread, libdl).
    void RegisterCoreAndroidThunks();

    void SetDlCallbacks(DlOpenFn dlopen_cb, DlSymFn dlsym_cb) {
        dlopen_cb_ = std::move(dlopen_cb);
        dlsym_cb_ = std::move(dlsym_cb);
    }

    // Registers a named host thunk and returns its guest ARM32 trampoline address.
    uint32_t RegisterThunk(const std::string& name, ThunkFn fn);

    // Returns guest trampoline address if symbol is implemented, else 0.
    uint32_t Resolve(const std::string& name) const;

    // Returns existing thunk or allocates a diagnostic stub that logs the missing symbol name.
    uint32_t GetOrCreateMissingStub(const std::string& name);

    // Dispatches an SVC #swi raised by GuestCpu.
    bool DispatchSvc(GuestCpu& cpu, uint32_t swi);

    size_t RegisteredCount() const { return name_to_addr_.size(); }
    size_t MissingStubCount() const { return missing_stubs_.size(); }
    const std::vector<std::string>& CalledMissingSymbols() const { return called_missing_; }

private:
    struct ThunkEntry {
        std::string name;
        ThunkFn fn;
        bool is_missing_stub = false;
    };

    uint32_t AllocateSlot(const std::string& name, ThunkFn fn, bool is_missing_stub);

    GuestMemory& memory_;
    std::vector<ThunkEntry> entries_;  // indexed by swi id (1-based; 0 unused)
    std::unordered_map<std::string, uint32_t> name_to_addr_;
    std::unordered_map<std::string, uint32_t> missing_stubs_;
    std::vector<std::string> called_missing_;

    // Basic pthread_key storage (single-threaded Stage 2)
    std::mutex pthread_mutex_;
    uint32_t next_pthread_key_ = 1;
    std::unordered_map<uint32_t, uint32_t> pthread_key_values_;

    // Dynamic linker hooks
    DlOpenFn dlopen_cb_;
    DlSymFn dlsym_cb_;
};

}  // namespace blhost
