#pragma once

#include "guest_memory.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A32/coprocessor.h"
#include "dynarmic/interface/exclusive_monitor.h"

namespace blhost {

struct GuestCallResult {
    bool ok = false;
    uint32_t r0 = 0;
    uint32_t r1 = 0;
    std::string error;
};

class GuestCpu {
public:
    using SvcHandler = std::function<bool(GuestCpu&, uint32_t swi)>;

    static constexpr size_t kMaxNestingDepth = 4;

    GuestCpu(GuestMemory& memory, SvcHandler svc_handler);
    ~GuestCpu();

    GuestCpu(const GuestCpu&) = delete;
    GuestCpu& operator=(const GuestCpu&) = delete;

    // Invokes an ARM or Thumb-2 function at fn_addr (bit 0 = Thumb flag).
    // Supports re-entrant nested calls (e.g. from qsort or pthread_once thunks).
    GuestCallResult CallGuestFunction(uint32_t fn_addr,
                                      uint32_t r0 = 0,
                                      uint32_t r1 = 0,
                                      uint32_t r2 = 0,
                                      uint32_t r3 = 0);

    // Access currently active JIT registers (valid inside SVC handlers).
    std::array<uint32_t, 16>& Regs();
    std::array<uint32_t, 64>& ExtRegs();
    uint32_t Cpsr() const;

    void HaltWithError(const std::string& err);
    void HaltReturn();

    GuestMemory& Memory() { return memory_; }
    const GuestMemory& Memory() const { return memory_; }

    uint32_t TlsAddr() const { return tpidruro_; }
    void SetTlsAddr(uint32_t addr) { tpidruro_ = addr; }

    uint64_t TotalSvcCalls() const { return total_svc_calls_; }
    void ResetSvcCounter() { total_svc_calls_ = 0; }
    void SetMaxSvcCalls(uint64_t limit) { max_svc_calls_ = limit; }

private:
    class AndroidCp15;
    class Callbacks;

    struct JitSlot {
        std::unique_ptr<Callbacks> callbacks;
        std::unique_ptr<Dynarmic::A32::Jit> jit;
        bool in_use = false;
    };

    JitSlot* AcquireSlot();

    GuestMemory& memory_;
    SvcHandler svc_handler_;
    Dynarmic::ExclusiveMonitor monitor_;
    std::shared_ptr<AndroidCp15> cp15_;
    uint32_t tpidruro_ = GuestMemory::kMainTlsAddr;
    uint32_t tpidrurw_ = 0;

    std::array<JitSlot, kMaxNestingDepth> slots_;
    JitSlot* active_slot_ = nullptr;
    uint32_t current_sp_ = GuestMemory::kMainStackTop;

    std::string last_error_;
    bool returned_cleanly_ = false;
    uint64_t total_svc_calls_ = 0;
    uint64_t max_svc_calls_ = 500000;
};

}  // namespace blhost
