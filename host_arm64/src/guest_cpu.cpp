#include "guest_cpu.h"
#include "bl_log.h"

#include <atomic>
#include <chrono>
#include <cstdio>

namespace blhost {

namespace {

std::atomic<uint32_t> g_sigill_handler{0};

uint64_t HostMonotonicTicks() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

}  // namespace

void GuestCpu::SetGlobalSigIllHandler(uint32_t handler_addr) {
    g_sigill_handler.store(handler_addr);
}

uint32_t GuestCpu::GetGlobalSigIllHandler() {
    return g_sigill_handler.load();
}

class GuestCpu::AndroidCp15 final : public Dynarmic::A32::Coprocessor {
public:
    AndroidCp15(uint32_t* tpidruro, uint32_t* tpidrurw)
        : tpidruro_(tpidruro), tpidrurw_(tpidrurw) {}

    std::optional<Callback> CompileInternalOperation(
            bool /*two*/, unsigned /*opc1*/, Dynarmic::A32::CoprocReg /*CRd*/,
            Dynarmic::A32::CoprocReg /*CRn*/, Dynarmic::A32::CoprocReg /*CRm*/,
            unsigned /*opc2*/) override {
        return std::nullopt;
    }

    CallbackOrAccessOneWord CompileSendOneWord(
            bool two, unsigned opc1, Dynarmic::A32::CoprocReg CRn,
            Dynarmic::A32::CoprocReg CRm, unsigned opc2) override {
        if (!two && opc1 == 0 && CRn == Dynarmic::A32::CoprocReg::C13 &&
            CRm == Dynarmic::A32::CoprocReg::C0 && opc2 == 2) {
            return tpidrurw_;
        }
        // Legacy ARMv6/v7 CP15 barrier ops (DSB/DMB/ISB via c7)
        if (!two && opc1 == 0 && CRn == Dynarmic::A32::CoprocReg::C7) {
            return Callback{&NoOpWrite, std::nullopt};
        }
        LogWarn("CP15 unhandled MCR(two=%d opc1=%u CRn=%d CRm=%d opc2=%u)",
                two ? 1 : 0, opc1, static_cast<int>(CRn), static_cast<int>(CRm), opc2);
        return std::monostate{};
    }

    CallbackOrAccessTwoWords CompileSendTwoWords(
            bool /*two*/, unsigned /*opc*/, Dynarmic::A32::CoprocReg /*CRm*/) override {
        return std::monostate{};
    }

    CallbackOrAccessOneWord CompileGetOneWord(
            bool two, unsigned opc1, Dynarmic::A32::CoprocReg CRn,
            Dynarmic::A32::CoprocReg CRm, unsigned opc2) override {
        if (!two && opc1 == 0) {
            if (CRn == Dynarmic::A32::CoprocReg::C13 && CRm == Dynarmic::A32::CoprocReg::C0) {
                if (opc2 == 3) return tpidruro_;  // TPIDRURO (Android Bionic TLS)
                if (opc2 == 2) return tpidrurw_;  // TPIDRURW
            }
            // MIDR (Main ID Register)
            if (CRn == Dynarmic::A32::CoprocReg::C0 && CRm == Dynarmic::A32::CoprocReg::C0 && opc2 == 0) {
                return Callback{&ReadMidr, std::nullopt};
            }
            // PMCCNTR (Cycle Counter — probed by OpenSSL _armv7_tick!)
            if (CRn == Dynarmic::A32::CoprocReg::C9 && CRm == Dynarmic::A32::CoprocReg::C13 && opc2 == 0) {
                return Callback{&ReadCycleCounter, std::nullopt};
            }
        }
        LogWarn("CP15 unhandled MRC(two=%d opc1=%u CRn=%d CRm=%d opc2=%u)",
                two ? 1 : 0, opc1, static_cast<int>(CRn), static_cast<int>(CRm), opc2);
        return std::monostate{};
    }

    CallbackOrAccessTwoWords CompileGetTwoWords(
            bool two, unsigned opc, Dynarmic::A32::CoprocReg CRm) override {
        // CNTPCT (opc=0, C14) / CNTVCT (opc=1, C14) 64-bit architectural timer
        if (!two && CRm == Dynarmic::A32::CoprocReg::C14 && (opc == 0 || opc == 1)) {
            return Callback{&ReadCycleCounter, std::nullopt};
        }
        LogWarn("CP15 unhandled MRRC(two=%d opc=%u CRm=%d)",
                two ? 1 : 0, opc, static_cast<int>(CRm));
        return std::monostate{};
    }

    std::optional<Callback> CompileLoadWords(
            bool /*two*/, bool /*long_transfer*/, Dynarmic::A32::CoprocReg /*CRd*/,
            std::optional<uint8_t> /*option*/) override {
        return std::nullopt;
    }

    std::optional<Callback> CompileStoreWords(
            bool /*two*/, bool /*long_transfer*/, Dynarmic::A32::CoprocReg /*CRd*/,
            std::optional<uint8_t> /*option*/) override {
        return std::nullopt;
    }

private:
    static uint64_t NoOpWrite(void*, uint32_t, uint32_t) { return 0; }
    static uint64_t ReadMidr(void*, uint32_t, uint32_t) { return 0x410FC075ull; }
    static uint64_t ReadCycleCounter(void*, uint32_t, uint32_t) { return HostMonotonicTicks(); }

    uint32_t* tpidruro_;
    uint32_t* tpidrurw_;
};

class GuestCpu::Callbacks final : public Dynarmic::A32::UserCallbacks {
public:
    Callbacks(GuestCpu& cpu, JitSlot& slot) : cpu_(cpu), slot_(slot) {}

    std::optional<uint32_t> MemoryReadCode(uint32_t vaddr) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("EXEC", vaddr);
            return std::nullopt;
        }
        return cpu_.memory_.Read32(vaddr);
    }

    uint8_t MemoryRead8(uint32_t vaddr) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("READ8", vaddr);
            return 0;
        }
        return cpu_.memory_.Read8(vaddr);
    }

    uint16_t MemoryRead16(uint32_t vaddr) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("READ16", vaddr);
            return 0;
        }
        return cpu_.memory_.Read16(vaddr);
    }

    uint32_t MemoryRead32(uint32_t vaddr) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("READ32", vaddr);
            return 0;
        }
        return cpu_.memory_.Read32(vaddr);
    }

    uint64_t MemoryRead64(uint32_t vaddr) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("READ64", vaddr);
            return 0;
        }
        return cpu_.memory_.Read64(vaddr);
    }

    void MemoryWrite8(uint32_t vaddr, uint8_t value) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("WRITE8", vaddr);
            return;
        }
        cpu_.memory_.Write8(vaddr, value);
    }

    void MemoryWrite16(uint32_t vaddr, uint16_t value) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("WRITE16", vaddr);
            return;
        }
        cpu_.memory_.Write16(vaddr, value);
    }

    void MemoryWrite32(uint32_t vaddr, uint32_t value) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("WRITE32", vaddr);
            return;
        }
        cpu_.memory_.Write32(vaddr, value);
    }

    void MemoryWrite64(uint32_t vaddr, uint64_t value) override {
        if (!cpu_.memory_.IsMapped(vaddr)) {
            ReportMemoryFault("WRITE64", vaddr);
            return;
        }
        cpu_.memory_.Write64(vaddr, value);
    }

    bool MemoryWriteExclusive8(uint32_t vaddr, uint8_t value, uint8_t expected) override {
        return cpu_.memory_.CompareExchange8(vaddr, expected, value);
    }

    bool MemoryWriteExclusive16(uint32_t vaddr, uint16_t value, uint16_t expected) override {
        return cpu_.memory_.CompareExchange16(vaddr, expected, value);
    }

    bool MemoryWriteExclusive32(uint32_t vaddr, uint32_t value, uint32_t expected) override {
        return cpu_.memory_.CompareExchange32(vaddr, expected, value);
    }

    bool MemoryWriteExclusive64(uint32_t vaddr, uint64_t value, uint64_t expected) override {
        return cpu_.memory_.CompareExchange64(vaddr, expected, value);
    }

    void InterpreterFallback(uint32_t pc, size_t num_instructions) override {
        uint32_t opcode = cpu_.memory_.IsMapped(pc) ? cpu_.memory_.Read32(pc) : 0;
        char buf[192];
        snprintf(buf, sizeof(buf), "InterpreterFallback at PC=0x%08x op=0x%08x (count=%zu)",
                 pc, opcode, num_instructions);
        cpu_.HaltWithError(buf);
    }

    void CallSVC(uint32_t swi) override {
        if (swi == GuestMemory::kSvcReturnToHost) {
            cpu_.HaltReturn();
            return;
        }
        if (swi == GuestMemory::kSvcKuserCmpxchg64) {
            auto& regs = slot_.jit->Regs();
            uint64_t oldval = cpu_.memory_.Read64(regs[0]);
            uint64_t newval = cpu_.memory_.Read64(regs[1]);
            bool swapped = cpu_.memory_.CompareExchange64(regs[2], oldval, newval);
            regs[0] = swapped ? 0u : 1u;
            uint32_t cpsr = slot_.jit->Cpsr();
            if (swapped) cpsr |= (1u << 29);
            else cpsr &= ~(1u << 29);
            slot_.jit->SetCpsr(cpsr);
            return;
        }
        if (swi == 0) {
            auto& regs = slot_.jit->Regs();
            uint32_t nr = regs[7];
            if (nr == 0x000f0002u) {
                // __ARM_NR_cacheflush(begin=r0, end=r1, flags=r2) — used by TinySubstrate __clear_cache
                uint32_t begin = regs[0];
                uint32_t end = regs[1];
                size_t len = (end > begin) ? static_cast<size_t>(end - begin) : 0x1000u;
                cpu_.InvalidateCacheRange(begin, len);
                GuestCpu::NotifyGlobalCacheFlush(begin, len);
                regs[0] = 0;
                return;
            }
        }
        uint64_t cnt = cpu_.total_svc_calls_.fetch_add(1, std::memory_order_relaxed) + 1;
        cpu_.last_svc_swi_.store(swi, std::memory_order_relaxed);
        cpu_.last_svc_pc_.store(slot_.jit->Regs()[15], std::memory_order_relaxed);
        cpu_.last_svc_lr_.store(slot_.jit->Regs()[14], std::memory_order_relaxed);
        cpu_.last_svc_sp_.store(slot_.jit->Regs()[13], std::memory_order_relaxed);
        if (cpu_.max_svc_calls_ > 0 && cnt > cpu_.max_svc_calls_) {
            char buf[160];
            snprintf(buf, sizeof(buf), "Watchdog: exceeded %llu SVC calls (last swi=%u, LR=0x%08x)",
                     static_cast<unsigned long long>(cpu_.max_svc_calls_),
                     swi, slot_.jit->Regs()[14]);
            cpu_.HaltWithError(buf);
            return;
        }
        if (cpu_.svc_handler_) {
            if (!cpu_.svc_handler_(cpu_, swi)) {
                if (cpu_.last_error_.empty()) {
                    char buf[128];
                    snprintf(buf, sizeof(buf), "SVC #%u halted execution (LR=0x%08x)",
                             swi, slot_.jit->Regs()[14]);
                    cpu_.HaltWithError(buf);
                } else {
                    slot_.jit->HaltExecution();
                }
            }
        } else {
            cpu_.HaltWithError("No SVC handler registered");
        }
    }

    void ExceptionRaised(uint32_t pc, Dynarmic::A32::Exception exception) override {
        uint32_t opcode = cpu_.memory_.IsMapped(pc) ? cpu_.memory_.Read32(pc) : 0;
        uint32_t cpsr = slot_.jit ? slot_.jit->Cpsr() : 0;
        uint32_t lr = slot_.jit ? slot_.jit->Regs()[14] : 0;
        uint32_t sp = slot_.jit ? slot_.jit->Regs()[13] : 0;

        // Deliver SIGILL to guest handler if registered (e.g. OpenSSL OPENSSL_cpuid_setup!)
        if (exception == Dynarmic::A32::Exception::UndefinedInstruction ||
            exception == Dynarmic::A32::Exception::DecodeError ||
            exception == Dynarmic::A32::Exception::UnpredictableInstruction) {
            uint32_t sigill_fn = GuestCpu::GetGlobalSigIllHandler();
            if (sigill_fn > 1u) {
                LogInfo("Delivering SIGILL (ex=%d, PC=0x%08x op=0x%08x) to guest handler 0x%08x",
                        static_cast<int>(exception), pc, opcode, sigill_fn);
                cpu_.pending_sigill_handler_ = sigill_fn;
                slot_.jit->HaltExecution(Dynarmic::HaltReason::UserDefined2);
                return;
            }
        }

        char buf[256];
        snprintf(buf, sizeof(buf),
                 "Guest Exception %d at PC=0x%08x op=0x%08x CPSR=0x%08x(T=%u) LR=0x%08x SP=0x%08x",
                 static_cast<int>(exception), pc, opcode, cpsr, (cpsr >> 5) & 1u, lr, sp);
        cpu_.HaltWithError(buf);
    }

    void AddTicks(uint64_t /*ticks*/) override {}
    uint64_t GetTicksRemaining() override { return 10000000; }

private:
    void ReportMemoryFault(const char* op, uint32_t vaddr) {
        uint32_t pc = slot_.jit ? slot_.jit->Regs()[15] : 0;
        uint32_t lr = slot_.jit ? slot_.jit->Regs()[14] : 0;
        uint32_t sp = slot_.jit ? slot_.jit->Regs()[13] : 0;
        char buf[220];
        snprintf(buf, sizeof(buf), "Unmapped guest memory %s at 0x%08x (PC=0x%08x LR=0x%08x SP=0x%08x)",
                 op, vaddr, pc, lr, sp);
        cpu_.HaltWithError(buf);
    }

    GuestCpu& cpu_;
    JitSlot& slot_;
};

namespace {
thread_local GuestCpu* tl_current_cpu = nullptr;
}  // namespace

GuestCpu* GuestCpu::CurrentThreadCpu() {
    return tl_current_cpu;
}

GuestCpu::GuestCpu(GuestMemory& memory,
                   SvcHandler svc_handler,
                   std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_monitor,
                   size_t processor_id_base,
                   uint32_t initial_sp,
                   uint32_t initial_tls,
                   uint32_t errno_addr)
    : memory_(memory),
      svc_handler_(std::move(svc_handler)),
      monitor_(shared_monitor ? std::move(shared_monitor)
                              : std::make_shared<Dynarmic::ExclusiveMonitor>(kTotalMonitorProcs)),
      processor_id_base_(processor_id_base),
      cp15_(std::make_shared<AndroidCp15>(&tpidruro_, &tpidrurw_)),
      tpidruro_(initial_tls),
      errno_addr_(errno_addr),
      current_sp_(initial_sp) {}

GuestCpu::~GuestCpu() = default;

void GuestCpu::InvalidateCacheRange(uint32_t vaddr, size_t size) {
    {
        std::lock_guard<std::mutex> lk(cache_inv_mtx_);
        pending_inv_.emplace_back(vaddr, size ? size : 0x1000u);
    }
    for (auto& s : slots_) {
        if (s.in_use.load(std::memory_order_acquire) && s.jit) {
            s.jit->HaltExecution(Dynarmic::HaltReason::UserDefined3);
        }
    }
}

bool GuestCpu::HasPendingCacheInvalidations() {
    std::lock_guard<std::mutex> lk(cache_inv_mtx_);
    return !pending_inv_.empty();
}

void GuestCpu::FlushPendingCacheInvalidations() {
    std::vector<std::pair<uint32_t, size_t>> items;
    {
        std::lock_guard<std::mutex> lk(cache_inv_mtx_);
        items.swap(pending_inv_);
    }
    if (items.empty()) return;
    for (auto& s : slots_) {
        if (s.jit) {
            for (const auto& entry : items) {
                s.jit->InvalidateCacheRange(entry.first, entry.second);
            }
            s.jit->ClearHalt(Dynarmic::HaltReason::CacheInvalidation);
            s.jit->ClearHalt(Dynarmic::HaltReason::UserDefined3);
        }
    }
}

GuestCpu::JitSlot* GuestCpu::AcquireSlot() {
    for (size_t i = 0; i < kMaxNestingDepth; ++i) {
        if (!slots_[i].in_use.load(std::memory_order_acquire)) {
            if (!slots_[i].jit) {
                slots_[i].callbacks = std::make_unique<Callbacks>(*this, slots_[i]);
                Dynarmic::A32::UserConfig cfg{};
                cfg.callbacks = slots_[i].callbacks.get();
                cfg.processor_id = (processor_id_base_ + i) % monitor_->GetProcessorCount();
                cfg.global_monitor = monitor_.get();
                // ArchVersion::v8 enables full ARMv7 + ARMv8-A32 instructions (SDIV/UDIV/AES/SHA/PMULL/VRINT)
                cfg.arch_version = Dynarmic::A32::ArchVersion::v8;
                cfg.page_table = &memory_.PageTable();
                cfg.absolute_offset_page_table = false;
                cfg.coprocessors[15] = cp15_;
                cfg.enable_cycle_counting = false;
                cfg.always_little_endian = true;
                cfg.define_unpredictable_behaviour = true;
                if (i == 0 && processor_id_base_ == 0) {
                    cfg.code_cache_size = 48 * 1024 * 1024;
                } else if (i == 0 && processor_id_base_ < 32) {
                    // Main MCPE render/game thread runs in an early worker pthread
                    cfg.code_cache_size = 32 * 1024 * 1024;
                } else {
                    cfg.code_cache_size = 8 * 1024 * 1024;
                }
                slots_[i].jit = std::make_unique<Dynarmic::A32::Jit>(cfg);
            }
            slots_[i].in_use.store(true, std::memory_order_release);
            return &slots_[i];
        }
    }
    return nullptr;
}

GuestCallResult GuestCpu::CallGuestFunction(uint32_t fn_addr,
                                            uint32_t r0,
                                            uint32_t r1,
                                            uint32_t r2,
                                            uint32_t r3) {
    return CallGuestFunctionArgs(fn_addr, {r0, r1, r2, r3});
}

GuestCallResult GuestCpu::CallGuestFunctionArgs(uint32_t fn_addr,
                                                const std::vector<uint32_t>& args) {
    GuestCallResult res{};
    if (fn_addr == 0) {
        res.error = "Attempted to call NULL guest function";
        return res;
    }

    JitSlot* slot = AcquireSlot();
    if (!slot) {
        res.error = "Exceeded max nested guest call depth";
        return res;
    }

    JitSlot* prev_slot = active_slot_;
    uint32_t prev_sp = current_sp_;
    std::string prev_err = last_error_;
    bool prev_returned = returned_cleanly_;
    GuestCpu* prev_tl = tl_current_cpu;
    tl_current_cpu = this;

    uint32_t call_sp = prev_slot ? ((prev_slot->jit->Regs()[13] - 128u) & ~7u) : current_sp_;
    if (args.size() > 4) {
        size_t stack_words = args.size() - 4;
        uint32_t stack_bytes = static_cast<uint32_t>((stack_words * 4u + 7u) & ~7u);
        call_sp -= stack_bytes;
        for (size_t i = 0; i < stack_words; ++i) {
            memory_.Write32(call_sp + static_cast<uint32_t>(i * 4u), args[4 + i]);
        }
    }

    active_slot_ = slot;
    current_sp_ = call_sp;
    last_error_.clear();
    returned_cleanly_ = false;
    pending_sigill_handler_ = 0;

    // Flush any cache invalidations queued while this CPU was idle before entering Run()
    FlushPendingCacheInvalidations();

    auto& jit = *slot->jit;
    jit.Reset();
    jit.ClearHalt(static_cast<Dynarmic::HaltReason>(0xFFFFFFFFu));
    const bool is_thumb = (fn_addr & 1u) != 0;
    jit.SetCpsr(is_thumb ? 0x00000030u : 0x00000010u);
    jit.SetFpscr(0);
    auto& regs = jit.Regs();
    regs.fill(0);
    for (size_t i = 0; i < 4 && i < args.size(); ++i) {
        regs[i] = args[i];
    }
    regs[13] = call_sp;
    regs[14] = GuestMemory::kReturnSentinelAddr;
    regs[15] = fn_addr & ~1u;

    while (true) {
        Dynarmic::HaltReason hr = jit.Run();
        if (returned_cleanly_ || !last_error_.empty()) {
            break;
        }
        if (pending_sigill_handler_ != 0) {
            uint32_t handler = pending_sigill_handler_;
            pending_sigill_handler_ = 0;
            jit.ClearHalt(Dynarmic::HaltReason::UserDefined2);
            // Jump into guest SIGILL handler(int sig=4) — typically invokes siglongjmp()
            jit.Regs()[0] = 4u;  // SIGILL
            jit.Regs()[14] = GuestMemory::kReturnSentinelAddr;
            jit.Regs()[15] = handler & ~1u;
            jit.SetCpsr((handler & 1u) ? 0x00000030u : 0x00000010u);
            continue;
        }
        uint32_t hr_bits = static_cast<uint32_t>(hr);
        const bool cache_inv_halt =
            HasPendingCacheInvalidations() ||
            (hr_bits & static_cast<uint32_t>(Dynarmic::HaltReason::UserDefined3)) != 0 ||
            (hr_bits & static_cast<uint32_t>(Dynarmic::HaltReason::CacheInvalidation)) != 0;
        if (cache_inv_halt) {
            FlushPendingCacheInvalidations();
            jit.ClearHalt(hr);
            continue;
        }
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "Unexpected Dynarmic HaltReason=0x%08x at PC=0x%08x LR=0x%08x SP=0x%08x",
                 hr_bits, jit.Regs()[15], jit.Regs()[14], jit.Regs()[13]);
        last_error_ = buf;
        LogError("GuestCpu HALT: %s", buf);
        break;
    }

    res.r0 = jit.Regs()[0];
    res.r1 = jit.Regs()[1];
    res.ok = returned_cleanly_ && last_error_.empty();
    res.error = last_error_;

    slot->in_use.store(false, std::memory_order_release);
    active_slot_ = prev_slot;
    current_sp_ = prev_sp;
    tl_current_cpu = prev_tl;
    if (prev_slot) {
        last_error_ = prev_err;
        returned_cleanly_ = prev_returned;
    }
    return res;
}

std::array<uint32_t, 16>& GuestCpu::Regs() {
    return active_slot_->jit->Regs();
}

std::array<uint32_t, 64>& GuestCpu::ExtRegs() {
    return active_slot_->jit->ExtRegs();
}

uint32_t GuestCpu::Cpsr() const {
    return active_slot_->jit->Cpsr();
}

void GuestCpu::HaltWithError(const std::string& err) {
    if (last_error_.empty()) {
        last_error_ = err;
        LogError("GuestCpu HALT: %s", err.c_str());
    }
    if (active_slot_ && active_slot_->jit) {
        active_slot_->jit->HaltExecution();
    }
}

void GuestCpu::HaltReturn() {
    returned_cleanly_ = true;
    if (active_slot_ && active_slot_->jit) {
        active_slot_->jit->HaltExecution();
    }
}

namespace {
std::mutex g_cache_flush_mtx;
GuestCpu::CacheFlushCallback g_cache_flush_cb;
}  // namespace

void GuestCpu::SetGlobalCacheFlushCallback(CacheFlushCallback cb) {
    std::lock_guard<std::mutex> lk(g_cache_flush_mtx);
    g_cache_flush_cb = std::move(cb);
}

void GuestCpu::NotifyGlobalCacheFlush(uint32_t vaddr, size_t size) {
    CacheFlushCallback cb;
    {
        std::lock_guard<std::mutex> lk(g_cache_flush_mtx);
        cb = g_cache_flush_cb;
    }
    if (cb) {
        cb(vaddr, size);
    }
}

}  // namespace blhost
