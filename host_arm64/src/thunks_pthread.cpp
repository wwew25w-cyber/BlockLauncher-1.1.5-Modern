#include "thunks_pthread.h"
#include "bl_log.h"

#include <chrono>
#include <ctime>
#include <exception>

namespace blhost {

namespace {
thread_local uint32_t g_current_guest_tid = 0;

uint32_t CurrentGuestTid(GuestCpu& cpu) {
    return g_current_guest_tid ? g_current_guest_tid : (cpu.TlsAddr() + 0x400u);
}
}  // namespace

PthreadManager::PthreadManager(GuestMemory& memory,
                               ThunkRegistry& thunks,
                               std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_monitor)
    : memory_(memory), thunks_(thunks), shared_monitor_(std::move(shared_monitor)) {}

PthreadManager::~PthreadManager() {
    Shutdown();
}

void PthreadManager::Shutdown() {
    shutting_down_.store(true);
    std::vector<std::shared_ptr<WorkerThread>> to_cleanup;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (auto& kv : conds_) {
            if (kv.second) {
                std::lock_guard<std::mutex> clk(kv.second->mtx);
                kv.second->seq++;
                kv.second->cv.notify_all();
            }
        }
        for (auto& kv : mutexes_) {
            if (kv.second) kv.second->cv.notify_all();
        }
        for (auto& kv : threads_) {
            to_cleanup.push_back(kv.second);
        }
        threads_.clear();
    }
    for (auto& wt : to_cleanup) {
        std::unique_lock<std::mutex> lk(wt->done_mutex);
        wt->done_cv.wait_for(lk, std::chrono::milliseconds(150),
                             [&]() { return wt->finished; });
    }
}

void PthreadManager::InvalidateAllWorkerCaches(uint32_t vaddr, size_t size) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (auto& kv : threads_) {
        if (kv.second && kv.second->cpu) {
            kv.second->cpu->InvalidateCacheRange(vaddr, size);
        }
    }
}

PthreadManager::GuestMutex* PthreadManager::GetOrCreateMutex(uint32_t guest_addr, bool force_init, bool recursive) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = mutexes_.find(guest_addr);
    if (it != mutexes_.end()) {
        if (force_init) {
            std::lock_guard<std::mutex> mlk(it->second->internal_mtx);
            it->second->is_recursive = recursive;
            it->second->owner_tls = 0;
            it->second->owner_lr = 0;
            it->second->lock_count = 0;
        }
        return it->second.get();
    }
    auto m = std::make_unique<GuestMutex>();
    if (force_init) {
        m->is_recursive = recursive;
    } else if (memory_.IsMapped(guest_addr)) {
        // Android Bionic PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP == 0x4000
        uint32_t raw = memory_.Read32(guest_addr);
        if ((raw & 0xC000u) == 0x4000u) {
            m->is_recursive = true;
        }
    }
    auto* ptr = m.get();
    mutexes_[guest_addr] = std::move(m);
    return ptr;
}

PthreadManager::GuestCond* PthreadManager::GetOrCreateCond(uint32_t guest_addr) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = conds_.find(guest_addr);
    if (it != conds_.end()) return it->second.get();
    auto cv = std::make_unique<GuestCond>();
    auto* ptr = cv.get();
    conds_[guest_addr] = std::move(cv);
    return ptr;
}

void PthreadManager::LogWatchdogSnapshot() {
    std::lock_guard<std::mutex> slk(state_mutex_);
    for (const auto& kv : threads_) {
        auto& wt = kv.second;
        if (wt && wt->cpu && !wt->finished) {
            uint32_t swi = wt->cpu->LastSvcSwi();
            std::string sname = thunks_.GetThunkName(swi);
            LogWarn("[WATCHDOG]   Worker tid=0x%08x svcs=%llu last_svc='%s' PC=0x%08x LR=0x%08x SP=0x%08x",
                    wt->tid,
                    static_cast<unsigned long long>(wt->cpu->TotalSvcCalls()),
                    sname.c_str(),
                    wt->cpu->LastSvcPc(),
                    wt->cpu->LastSvcLr(),
                    wt->cpu->LastSvcSp());
        }
    }
}

void PthreadManager::RegisterThunks() {
    auto ret_zero = [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; };

    // ===== Mutexes =====
    thunks_.RegisterThunk("pthread_mutex_init", [this](GuestCpu& cpu) {
        uint32_t mtx_addr = cpu.Regs()[0];
        uint32_t attr_addr = cpu.Regs()[1];
        bool rec = false;
        if (attr_addr && cpu.Memory().IsMapped(attr_addr)) {
            uint32_t attr_val = cpu.Memory().Read32(attr_addr);
            // Android Bionic PTHREAD_MUTEX_RECURSIVE == 1
            rec = (attr_val == 1u);
        }
        if (mtx_addr) GetOrCreateMutex(mtx_addr, true, rec);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_destroy", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        mutexes_.erase(cpu.Regs()[0]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_lock", [this](GuestCpu& cpu) {
        uint32_t mtx_addr = cpu.Regs()[0];
        if (!mtx_addr) { cpu.Regs()[0] = 0; return true; }
        GuestMutex* gm = GetOrCreateMutex(mtx_addr);
        uint32_t my_tls = cpu.TlsAddr();
        uint32_t my_lr = cpu.Regs()[14];

        std::unique_lock<std::mutex> lk(gm->internal_mtx);
        if (gm->lock_count > 0 && gm->owner_tls == my_tls && gm->is_recursive) {
            gm->lock_count++;
            cpu.Regs()[0] = 0;
            return true;
        }
        int waited = 0;
        while (gm->lock_count > 0 && !shutting_down_.load()) {
            auto st = gm->cv.wait_for(lk, std::chrono::milliseconds(1000));
            if (st == std::cv_status::timeout && gm->lock_count > 0) {
                waited++;
                if (waited <= 3) {
                    LogWarn("[WATCHDOG] pthread_mutex_lock(mtx=0x%08x) on tls=0x%08x (LR=0x%08x) BLOCKED %dms! "
                            "Owned by tls=0x%08x (owner_LR=0x%08x count=%d rec=%d)",
                            mtx_addr, my_tls, my_lr, waited * 1000,
                            gm->owner_tls, gm->owner_lr, gm->lock_count, gm->is_recursive ? 1 : 0);
                }
            }
        }
        gm->owner_tls = my_tls;
        gm->owner_lr = my_lr;
        gm->lock_count = 1;
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_trylock", [this](GuestCpu& cpu) {
        uint32_t mtx_addr = cpu.Regs()[0];
        if (!mtx_addr) { cpu.Regs()[0] = 0; return true; }
        GuestMutex* gm = GetOrCreateMutex(mtx_addr);
        uint32_t my_tls = cpu.TlsAddr();
        std::lock_guard<std::mutex> lk(gm->internal_mtx);
        if (gm->lock_count == 0) {
            gm->owner_tls = my_tls;
            gm->owner_lr = cpu.Regs()[14];
            gm->lock_count = 1;
            cpu.Regs()[0] = 0;
        } else if (gm->owner_tls == my_tls && gm->is_recursive) {
            gm->lock_count++;
            cpu.Regs()[0] = 0;
        } else {
            cpu.Regs()[0] = 16u;  // EBUSY
        }
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_unlock", [this](GuestCpu& cpu) {
        uint32_t mtx_addr = cpu.Regs()[0];
        if (!mtx_addr) { cpu.Regs()[0] = 0; return true; }
        GuestMutex* gm = GetOrCreateMutex(mtx_addr);
        std::lock_guard<std::mutex> lk(gm->internal_mtx);
        if (gm->lock_count > 0) {
            if (gm->owner_tls != cpu.TlsAddr()) {
                LogWarn("[pthread] Cross-thread unlock(mtx=0x%08x) by tls=0x%08x (owner=0x%08x owner_LR=0x%08x)",
                        mtx_addr, cpu.TlsAddr(), gm->owner_tls, gm->owner_lr);
            }
            gm->lock_count--;
            if (gm->lock_count == 0) {
                gm->owner_tls = 0;
                gm->owner_lr = 0;
                gm->cv.notify_one();
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutexattr_init", [](GuestCpu& cpu) {
        if (cpu.Regs()[0]) cpu.Memory().Write32(cpu.Regs()[0], 0);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutexattr_destroy", ret_zero);
    thunks_.RegisterThunk("pthread_mutexattr_settype", [](GuestCpu& cpu) {
        if (cpu.Regs()[0]) cpu.Memory().Write32(cpu.Regs()[0], cpu.Regs()[1]);
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== Condition Variables =====
    thunks_.RegisterThunk("pthread_cond_init", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) GetOrCreateCond(cpu.Regs()[0]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_destroy", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        conds_.erase(cpu.Regs()[0]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_signal", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) {
            GuestCond* gc = GetOrCreateCond(cpu.Regs()[0]);
            {
                std::lock_guard<std::mutex> clk(gc->mtx);
                gc->seq++;
            }
            gc->cv.notify_one();
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_broadcast", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) {
            GuestCond* gc = GetOrCreateCond(cpu.Regs()[0]);
            {
                std::lock_guard<std::mutex> clk(gc->mtx);
                gc->seq++;
            }
            gc->cv.notify_all();
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_wait", [this](GuestCpu& cpu) {
        uint32_t cond_addr = cpu.Regs()[0];
        uint32_t mtx_addr = cpu.Regs()[1];
        GuestCond* gc = GetOrCreateCond(cond_addr);
        GuestMutex* gm = GetOrCreateMutex(mtx_addr);
        uint32_t my_tls = cpu.TlsAddr();
        uint32_t my_lr = cpu.Regs()[14];

        uint64_t start_seq = 0;
        int saved_count = 1;
        uint32_t saved_lr = my_lr;
        {
            std::lock_guard<std::mutex> clk(gc->mtx);
            start_seq = gc->seq;
            // Release guest mutex completely while holding gc->mtx so signal cannot be missed!
            std::lock_guard<std::mutex> mlk(gm->internal_mtx);
            if (gm->lock_count > 0) {
                saved_count = gm->lock_count;
                saved_lr = gm->owner_lr;
            }
            gm->lock_count = 0;
            gm->owner_tls = 0;
            gm->owner_lr = 0;
            gm->cv.notify_one();
        }

        {
            std::unique_lock<std::mutex> clk(gc->mtx);
            if (my_tls == GuestMemory::kMainTlsAddr) {
                int wait_cycles = 0;
                while (gc->seq == start_seq && !shutting_down_.load()) {
                    auto st = gc->cv.wait_for(clk, std::chrono::milliseconds(3000));
                    if (st == std::cv_status::timeout && gc->seq == start_seq) {
                        wait_cycles++;
                        if (wait_cycles <= 2) {
                            LogWarn("[WATCHDOG] UI thread pthread_cond_wait(cond=0x%08x mtx=0x%08x) waited %dms (LR=0x%08x)",
                                    cond_addr, mtx_addr, wait_cycles * 3000, my_lr);
                            LogWatchdogSnapshot();
                        }
                    }
                }
            } else {
                gc->cv.wait(clk, [&]() { return gc->seq != start_seq || shutting_down_.load(); });
            }
        }

        // Re-acquire guest mutex before returning
        {
            std::unique_lock<std::mutex> mlk(gm->internal_mtx);
            gm->cv.wait(mlk, [&]() { return gm->lock_count == 0 || shutting_down_.load(); });
            gm->owner_tls = my_tls;
            gm->owner_lr = saved_lr;
            gm->lock_count = saved_count;
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_timedwait", [this](GuestCpu& cpu) {
        GuestCond* gc = GetOrCreateCond(cpu.Regs()[0]);
        GuestMutex* gm = GetOrCreateMutex(cpu.Regs()[1]);
        uint32_t ts_addr = cpu.Regs()[2];
        int64_t sec = ts_addr ? static_cast<int32_t>(cpu.Memory().Read32(ts_addr)) : 0;
        int64_t nsec = ts_addr ? static_cast<int32_t>(cpu.Memory().Read32(ts_addr + 4)) : 0;
        auto dur = std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::seconds(sec) + std::chrono::nanoseconds(nsec));
        auto target = std::chrono::system_clock::time_point(dur);
        uint32_t my_tls = cpu.TlsAddr();

        uint64_t start_seq = 0;
        int saved_count = 1;
        uint32_t saved_lr = cpu.Regs()[14];
        {
            std::lock_guard<std::mutex> clk(gc->mtx);
            start_seq = gc->seq;
            std::lock_guard<std::mutex> mlk(gm->internal_mtx);
            if (gm->lock_count > 0) {
                saved_count = gm->lock_count;
                saved_lr = gm->owner_lr;
            }
            gm->lock_count = 0;
            gm->owner_tls = 0;
            gm->owner_lr = 0;
            gm->cv.notify_one();
        }

        bool timed_out = false;
        {
            std::unique_lock<std::mutex> clk(gc->mtx);
            bool woken = gc->cv.wait_until(clk, target, [&]() {
                return gc->seq != start_seq || shutting_down_.load();
            });
            timed_out = !woken;
        }

        {
            std::unique_lock<std::mutex> mlk(gm->internal_mtx);
            gm->cv.wait(mlk, [&]() { return gm->lock_count == 0 || shutting_down_.load(); });
            gm->owner_tls = my_tls;
            gm->owner_lr = saved_lr;
            gm->lock_count = saved_count;
        }
        cpu.Regs()[0] = timed_out ? 110u : 0u;  // ETIMEDOUT = 110
        return true;
    });

    // ===== Attributes & RWLock =====
    thunks_.RegisterThunk("pthread_attr_init", [](GuestCpu& cpu) {
        if (cpu.Regs()[0]) cpu.Memory().Write32(cpu.Regs()[0], 0);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_attr_destroy", ret_zero);
    thunks_.RegisterThunk("pthread_attr_setdetachstate", [](GuestCpu& cpu) {
        if (cpu.Regs()[0]) cpu.Memory().Write32(cpu.Regs()[0], cpu.Regs()[1]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_attr_getdetachstate", [](GuestCpu& cpu) {
        uint32_t st = cpu.Regs()[0] ? cpu.Memory().Read32(cpu.Regs()[0]) : 0;
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], st);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_attr_setstacksize", ret_zero);
    thunks_.RegisterThunk("pthread_attr_setschedparam", ret_zero);
    thunks_.RegisterThunk("pthread_rwlock_init", ret_zero);
    thunks_.RegisterThunk("pthread_rwlock_destroy", ret_zero);
    thunks_.RegisterThunk("pthread_rwlock_rdlock", ret_zero);
    thunks_.RegisterThunk("pthread_rwlock_wrlock", ret_zero);
    thunks_.RegisterThunk("pthread_rwlock_unlock", ret_zero);

    // ===== Identity, Once, Keys, Cleanup =====
    thunks_.RegisterThunk("pthread_self", [](GuestCpu& cpu) {
        cpu.Regs()[0] = CurrentGuestTid(cpu);
        return true;
    });
    thunks_.RegisterThunk("pthread_equal", [](GuestCpu& cpu) {
        cpu.Regs()[0] = (cpu.Regs()[0] == cpu.Regs()[1]) ? 1u : 0u;
        return true;
    });
    thunks_.RegisterThunk("pthread_once", [](GuestCpu& cpu) {
        uint32_t once_ctrl = cpu.Regs()[0];
        uint32_t init_fn = cpu.Regs()[1];
        static std::recursive_mutex once_mtx;
        std::lock_guard<std::recursive_mutex> lk(once_mtx);
        if (cpu.Memory().Read32(once_ctrl) == 0) {
            cpu.Memory().Write32(once_ctrl, 1u);
            if (init_fn != 0) {
                auto res = cpu.CallGuestFunction(init_fn);
                if (!res.ok) return false;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_key_create", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        uint32_t key = next_key_++;
        if (cpu.Regs()[0]) cpu.Memory().Write32(cpu.Regs()[0], key);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_key_delete", ret_zero);
    thunks_.RegisterThunk("pthread_getspecific", [this](GuestCpu& cpu) {
        uint64_t composite = (static_cast<uint64_t>(CurrentGuestTid(cpu)) << 32) | cpu.Regs()[0];
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = tls_values_.find(composite);
        cpu.Regs()[0] = (it != tls_values_.end()) ? it->second : 0u;
        return true;
    });
    thunks_.RegisterThunk("pthread_setspecific", [this](GuestCpu& cpu) {
        uint64_t composite = (static_cast<uint64_t>(CurrentGuestTid(cpu)) << 32) | cpu.Regs()[0];
        std::lock_guard<std::mutex> lock(state_mutex_);
        tls_values_[composite] = cpu.Regs()[1];
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("__pthread_cleanup_push", ret_zero);
    thunks_.RegisterThunk("__pthread_cleanup_pop", ret_zero);
    thunks_.RegisterThunk("pthread_kill", ret_zero);

    // ===== Real Worker Threads: pthread_create / pthread_join / pthread_detach =====
    thunks_.RegisterThunk("pthread_create", [this](GuestCpu& cpu) {
        uint32_t tid_out = cpu.Regs()[0];
        uint32_t attr_addr = cpu.Regs()[1];
        uint32_t start_routine = cpu.Regs()[2];
        uint32_t arg = cpu.Regs()[3];

        bool create_detached = false;
        if (attr_addr && memory_.IsMapped(attr_addr)) {
            if (memory_.Read32(attr_addr) == 1u) {  // PTHREAD_CREATE_DETACHED
                create_detached = true;
            }
        }

        auto region = memory_.AllocThreadRegion();
        if (!region.valid) {
            cpu.Regs()[0] = 11u;  // EAGAIN
            return true;
        }

        uint32_t tid = next_tid_.fetch_add(1);
        if (tid_out) memory_.Write32(tid_out, tid);

        auto wt = std::make_shared<WorkerThread>();
        wt->tid = tid;
        wt->detached = create_detached;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            threads_[tid] = wt;
        }
        size_t total_spawned = spawned_count_.fetch_add(1) + 1;
        if (total_spawned <= 12) {
            LogInfo("pthread_create: tid=0x%08x fn=0x%08x arg=0x%08x (slot=%zu, detached=%d)",
                    tid, start_routine, arg, region.slot_index, create_detached ? 1 : 0);
        }

        size_t proc_base = 4 + region.slot_index * 4;
        std::thread([this, wt, region, proc_base, start_routine, arg]() {
            g_current_guest_tid = wt->tid;
            GuestCallResult res{};
            try {
                GuestCpu worker_cpu(
                    memory_,
                    [this](GuestCpu& c, uint32_t swi) { return thunks_.DispatchSvc(c, swi); },
                    shared_monitor_,
                    proc_base,
                    region.stack_top,
                    region.tls_addr,
                    region.errno_addr);
                worker_cpu.SetMaxSvcCalls(worker_max_svc_calls_.load());
                {
                    std::lock_guard<std::mutex> slk(state_mutex_);
                    wt->cpu = &worker_cpu;
                }

                res = worker_cpu.CallGuestFunction(start_routine, arg);
                if (!res.ok) {
                    LogError("Worker thread tid=0x%08x ended with error: %s", wt->tid, res.error.c_str());
                }
                {
                    std::lock_guard<std::mutex> slk(state_mutex_);
                    wt->cpu = nullptr;
                }
            } catch (const std::exception& e) {
                LogError("Worker thread tid=0x%08x C++ EXCEPTION: %s", wt->tid, e.what());
                std::lock_guard<std::mutex> slk(state_mutex_);
                wt->cpu = nullptr;
            } catch (...) {
                LogError("Worker thread tid=0x%08x UNKNOWN C++ EXCEPTION!", wt->tid);
                std::lock_guard<std::mutex> slk(state_mutex_);
                wt->cpu = nullptr;
            }
            // GuestCpu is fully destroyed here — safe to recycle the guest stack slot.
            memory_.FreeThreadRegion(region.slot_index);
            {
                std::lock_guard<std::mutex> lk(wt->done_mutex);
                wt->retval = res.r0;
                wt->finished = true;
            }
            wt->done_cv.notify_all();
            {
                std::lock_guard<std::mutex> slk(state_mutex_);
                if (wt->detached || wt->joined) {
                    threads_.erase(wt->tid);
                }
            }
            g_current_guest_tid = 0;
        }).detach();

        cpu.Regs()[0] = 0;
        return true;
    });

    thunks_.RegisterThunk("pthread_join", [this](GuestCpu& cpu) {
        uint32_t tid = cpu.Regs()[0];
        uint32_t retval_out = cpu.Regs()[1];
        uint32_t my_tid = CurrentGuestTid(cpu);
        if (tid == my_tid) {
            LogWarn("pthread_join(self 0x%08x) -> EDEADLK (LR=0x%08x)", tid, cpu.Regs()[14]);
            cpu.Regs()[0] = 35u;  // EDEADLK
            return true;
        }
        std::shared_ptr<WorkerThread> wt;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto it = threads_.find(tid);
            if (it == threads_.end()) {
                cpu.Regs()[0] = 3u;  // ESRCH
                return true;
            }
            wt = it->second;
            if (wt->detached || wt->joined) {
                cpu.Regs()[0] = 22u;  // EINVAL
                return true;
            }
            wt->joined = true;
            threads_.erase(it);
        }
        {
            std::unique_lock<std::mutex> lk(wt->done_mutex);
            wt->done_cv.wait(lk, [&]() { return wt->finished || shutting_down_.load(); });
        }
        if (retval_out) {
            cpu.Memory().Write32(retval_out, wt->retval);
        }
        cpu.Regs()[0] = 0;
        return true;
    });

    thunks_.RegisterThunk("pthread_detach", [this](GuestCpu& cpu) {
        uint32_t tid = cpu.Regs()[0];
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = threads_.find(tid);
        if (it != threads_.end()) {
            auto wt = it->second;
            wt->detached = true;
            bool done = false;
            {
                std::lock_guard<std::mutex> lk(wt->done_mutex);
                done = wt->finished;
            }
            if (done) {
                threads_.erase(it);
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
}

}  // namespace blhost
