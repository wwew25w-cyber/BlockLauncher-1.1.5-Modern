#pragma once

#include "guest_memory.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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

    static constexpr size_t kMaxNestingDepth = 6;
    static constexpr size_t kTotalMonitorProcs = 256;

    GuestCpu(GuestMemory& memory,
             SvcHandler svc_handler,
             std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_monitor = nullptr,
             size_t processor_id_base = 0,
             uint32_t initial_sp = GuestMemory::kMainStackTop,
             uint32_t initial_tls = GuestMemory::kMainTlsAddr,
             uint32_t errno_addr = GuestMemory::kMainErrnoAddr);
    ~GuestCpu();

    GuestCpu(const GuestCpu&) = delete;
    GuestCpu& operator=(const GuestCpu&) = delete;

    // Invokes an ARM or Thumb-2 function at fn_addr (bit 0 = Thumb flag).
    // Supports re-entrant nested calls (e.g. from qsort, pthread_once, or ALooper callbacks).
    GuestCallResult CallGuestFunction(uint32_t fn_addr,
                                      uint32_t r0 = 0,
                                      uint32_t r1 = 0,
                                      uint32_t r2 = 0,
                                      uint32_t r3 = 0);

    // Invokes an ARM or Thumb-2 function with arbitrary 32-bit AAPCS register + stack args.
    GuestCallResult CallGuestFunctionArgs(uint32_t fn_addr,
                                          const std::vector<uint32_t>& args);

    void InvalidateCacheRange(uint32_t vaddr, size_t size);

    std::array<uint32_t, 16>& Regs();
    std::array<uint32_t, 64>& ExtRegs();
    uint32_t Cpsr() const;

    void HaltWithError(const std::string& err);
    void HaltReturn();

    GuestMemory& Memory() { return memory_; }
    const GuestMemory& Memory() const { return memory_; }

    uint32_t TlsAddr() const { return tpidruro_; }
    void SetTlsAddr(uint32_t addr) { tpidruro_ = addr; }
    uint32_t ErrnoAddr() const { return errno_addr_; }

    std::shared_ptr<Dynarmic::ExclusiveMonitor> SharedMonitor() const { return monitor_; }
    const SvcHandler& GetSvcHandler() const { return svc_handler_; }

    uint64_t TotalSvcCalls() const { return total_svc_calls_.load(std::memory_order_relaxed); }
    void ResetSvcCounter() { total_svc_calls_.store(0, std::memory_order_relaxed); }
    void SetMaxSvcCalls(uint64_t limit) { max_svc_calls_ = limit; }

    uint32_t LastSvcSwi() const { return last_svc_swi_.load(std::memory_order_relaxed); }
    uint32_t LastSvcPc() const { return last_svc_pc_.load(std::memory_order_relaxed); }
    uint32_t LastSvcLr() const { return last_svc_lr_.load(std::memory_order_relaxed); }
    uint32_t LastSvcSp() const { return last_svc_sp_.load(std::memory_order_relaxed); }

    static GuestCpu* CurrentThreadCpu();

    // Shared guest SIGILL handler (for OpenSSL/BoringSSL CPU feature probing via sigaction + sigsetjmp)
    static void SetGlobalSigIllHandler(uint32_t handler_addr);
    static uint32_t GetGlobalSigIllHandler();

    // Global JIT cache-flush callback invoked on ARM __ARM_NR_cacheflush (svc #0, r7=0xf0002) and mprotect
    using CacheFlushCallback = std::function<void(uint32_t vaddr, size_t size)>;
    static void SetGlobalCacheFlushCallback(CacheFlushCallback cb);
    static void NotifyGlobalCacheFlush(uint32_t vaddr, size_t size);

private:
    class AndroidCp15;
    class Callbacks;

    struct JitSlot {
        std::unique_ptr<Callbacks> callbacks;
        std::unique_ptr<Dynarmic::A32::Jit> jit;
        std::atomic<bool> in_use{false};
    };

    JitSlot* AcquireSlot();
    void FlushPendingCacheInvalidations();
    bool HasPendingCacheInvalidations();

    GuestMemory& memory_;
    SvcHandler svc_handler_;
    std::shared_ptr<Dynarmic::ExclusiveMonitor> monitor_;
    size_t processor_id_base_ = 0;
    std::shared_ptr<AndroidCp15> cp15_;
    uint32_t tpidruro_ = GuestMemory::kMainTlsAddr;
    uint32_t tpidrurw_ = 0;
    uint32_t errno_addr_ = GuestMemory::kMainErrnoAddr;

    std::array<JitSlot, kMaxNestingDepth> slots_;
    JitSlot* active_slot_ = nullptr;
    uint32_t current_sp_ = GuestMemory::kMainStackTop;

    std::string last_error_;
    bool returned_cleanly_ = false;
    uint32_t pending_sigill_handler_ = 0;
    std::mutex cache_inv_mtx_;
    std::vector<std::pair<uint32_t, size_t>> pending_inv_;
    std::atomic<uint64_t> total_svc_calls_{0};
    std::atomic<uint32_t> last_svc_swi_{0};
    std::atomic<uint32_t> last_svc_pc_{0};
    std::atomic<uint32_t> last_svc_lr_{0};
    std::atomic<uint32_t> last_svc_sp_{0};
    uint64_t max_svc_calls_ = 5000000;
};

}  // namespace blhost
