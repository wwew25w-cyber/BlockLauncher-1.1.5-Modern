#include "thunks_pthread.h"
#include "bl_log.h"

#include <chrono>
#include <ctime>

namespace blhost {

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
            if (kv.second) kv.second->notify_all();
        }
        for (auto& kv : threads_) {
            to_cleanup.push_back(kv.second);
        }
        threads_.clear();
    }
    for (auto& wt : to_cleanup) {
        if (!wt->thread.joinable()) continue;
        // Wait briefly for worker to finish cleanly, otherwise detach so we never hang shutdown
        std::unique_lock<std::mutex> lk(wt->done_mutex);
        bool done = wt->done_cv.wait_for(lk, std::chrono::milliseconds(200),
                                         [&]() { return wt->finished; });
        lk.unlock();
        if (done) {
            wt->thread.join();
        } else {
            wt->thread.detach();
        }
    }
}

std::recursive_mutex* PthreadManager::GetOrCreateMutex(uint32_t guest_addr) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = mutexes_.find(guest_addr);
    if (it != mutexes_.end()) return it->second.get();
    auto m = std::make_unique<std::recursive_mutex>();
    auto* ptr = m.get();
    mutexes_[guest_addr] = std::move(m);
    return ptr;
}

std::condition_variable_any* PthreadManager::GetOrCreateCond(uint32_t guest_addr) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = conds_.find(guest_addr);
    if (it != conds_.end()) return it->second.get();
    auto cv = std::make_unique<std::condition_variable_any>();
    auto* ptr = cv.get();
    conds_[guest_addr] = std::move(cv);
    return ptr;
}

void PthreadManager::RegisterThunks() {
    auto ret_zero = [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; };

    // ===== Mutexes =====
    thunks_.RegisterThunk("pthread_mutex_init", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) GetOrCreateMutex(cpu.Regs()[0]);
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
        if (cpu.Regs()[0]) GetOrCreateMutex(cpu.Regs()[0])->lock();
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_trylock", [this](GuestCpu& cpu) {
        if (!cpu.Regs()[0]) { cpu.Regs()[0] = 0; return true; }
        bool locked = GetOrCreateMutex(cpu.Regs()[0])->try_lock();
        cpu.Regs()[0] = locked ? 0u : 16u;  // EBUSY = 16
        return true;
    });
    thunks_.RegisterThunk("pthread_mutex_unlock", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) GetOrCreateMutex(cpu.Regs()[0])->unlock();
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_mutexattr_init", ret_zero);
    thunks_.RegisterThunk("pthread_mutexattr_destroy", ret_zero);
    thunks_.RegisterThunk("pthread_mutexattr_settype", ret_zero);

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
        if (cpu.Regs()[0]) GetOrCreateCond(cpu.Regs()[0])->notify_one();
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_broadcast", [this](GuestCpu& cpu) {
        if (cpu.Regs()[0]) GetOrCreateCond(cpu.Regs()[0])->notify_all();
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_wait", [this](GuestCpu& cpu) {
        uint32_t cond_addr = cpu.Regs()[0];
        uint32_t mtx_addr = cpu.Regs()[1];
        auto* cv = GetOrCreateCond(cond_addr);
        auto* mtx = GetOrCreateMutex(mtx_addr);
        std::unique_lock<std::recursive_mutex> lk(*mtx, std::adopt_lock);
        int wait_cycles = 0;
        while (!shutting_down_.load()) {
            auto st = cv->wait_for(lk, std::chrono::milliseconds(1500));
            if (st != std::cv_status::timeout) break;
            wait_cycles++;
            if (wait_cycles <= 3) {
                LogWarn("[WATCHDOG] pthread_cond_wait(cond=0x%08x mtx=0x%08x) on tls=0x%08x waited %dms (LR=0x%08x)",
                        cond_addr, mtx_addr, cpu.TlsAddr(), wait_cycles * 1500, cpu.Regs()[14]);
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
        }
        lk.release();
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks_.RegisterThunk("pthread_cond_timedwait", [this](GuestCpu& cpu) {
        auto* cv = GetOrCreateCond(cpu.Regs()[0]);
        auto* mtx = GetOrCreateMutex(cpu.Regs()[1]);
        uint32_t ts_addr = cpu.Regs()[2];
        int64_t sec = ts_addr ? static_cast<int32_t>(cpu.Memory().Read32(ts_addr)) : 0;
        int64_t nsec = ts_addr ? static_cast<int32_t>(cpu.Memory().Read32(ts_addr + 4)) : 0;
        auto dur = std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::seconds(sec) + std::chrono::nanoseconds(nsec));
        auto target = std::chrono::system_clock::time_point(dur);

        std::unique_lock<std::recursive_mutex> lk(*mtx, std::adopt_lock);
        auto st = cv->wait_until(lk, target);
        lk.release();
        cpu.Regs()[0] = (st == std::cv_status::timeout) ? 110u : 0u;  // ETIMEDOUT = 110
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
        cpu.Regs()[0] = cpu.TlsAddr() + 0x400u;
        return true;
    });
    thunks_.RegisterThunk("pthread_equal", [](GuestCpu& cpu) {
        cpu.Regs()[0] = (cpu.Regs()[0] == cpu.Regs()[1]) ? 1u : 0u;
        return true;
    });
    thunks_.RegisterThunk("pthread_once", [this](GuestCpu& cpu) {
        uint32_t once_ctrl = cpu.Regs()[0];
        uint32_t init_fn = cpu.Regs()[1];
        auto* mtx = GetOrCreateMutex(once_ctrl ^ 0x5A5A5A5Au);
        std::lock_guard<std::recursive_mutex> lk(*mtx);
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
        uint64_t composite = (static_cast<uint64_t>(cpu.TlsAddr()) << 32) | cpu.Regs()[0];
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = tls_values_.find(composite);
        cpu.Regs()[0] = (it != tls_values_.end()) ? it->second : 0u;
        return true;
    });
    thunks_.RegisterThunk("pthread_setspecific", [this](GuestCpu& cpu) {
        uint64_t composite = (static_cast<uint64_t>(cpu.TlsAddr()) << 32) | cpu.Regs()[0];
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
        uint32_t start_routine = cpu.Regs()[2];
        uint32_t arg = cpu.Regs()[3];

        auto region = memory_.AllocThreadRegion();
        if (!region.valid) {
            cpu.Regs()[0] = 11u;  // EAGAIN
            return true;
        }

        uint32_t tid = region.tls_addr + 0x400u;
        if (tid_out) memory_.Write32(tid_out, tid);

        auto wt = std::make_shared<WorkerThread>();
        wt->tid = tid;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            threads_[tid] = wt;
        }
        spawned_count_.fetch_add(1);
        LogInfo("pthread_create: tid=0x%08x fn=0x%08x arg=0x%08x (slot=%zu)",
                tid, start_routine, arg, region.slot_index);

        size_t proc_base = 4 + region.slot_index * 4;
        wt->thread = std::thread([this, wt, region, proc_base, start_routine, arg]() {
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

            auto res = worker_cpu.CallGuestFunction(start_routine, arg);
            if (!res.ok) {
                LogWarn("Worker thread tid=0x%08x ended with error: %s", wt->tid, res.error.c_str());
            }
            {
                std::lock_guard<std::mutex> slk(state_mutex_);
                wt->cpu = nullptr;
            }
            {
                std::lock_guard<std::mutex> lk(wt->done_mutex);
                wt->retval = res.r0;
                wt->finished = true;
            }
            wt->done_cv.notify_all();
            memory_.FreeThreadRegion(region.slot_index);
        });

        cpu.Regs()[0] = 0;
        return true;
    });

    thunks_.RegisterThunk("pthread_join", [this](GuestCpu& cpu) {
        uint32_t tid = cpu.Regs()[0];
        uint32_t retval_out = cpu.Regs()[1];
        std::shared_ptr<WorkerThread> wt;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto it = threads_.find(tid);
            if (it != threads_.end()) {
                wt = it->second;
                threads_.erase(it);
            }
        }
        if (!wt) {
            cpu.Regs()[0] = 3u;  // ESRCH
            return true;
        }
        if (wt->thread.joinable()) {
            wt->thread.join();
        }
        if (retval_out) {
            cpu.Memory().Write32(retval_out, wt->retval);
        }
        cpu.Regs()[0] = 0;
        return true;
    });

    thunks_.RegisterThunk("pthread_detach", [this](GuestCpu& cpu) {
        uint32_t tid = cpu.Regs()[0];
        std::shared_ptr<WorkerThread> wt;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto it = threads_.find(tid);
            if (it != threads_.end()) {
                wt = it->second;
                wt->detached = true;
                threads_.erase(it);
            }
        }
        if (wt && wt->thread.joinable()) {
            wt->thread.detach();
        }
        cpu.Regs()[0] = 0;
        return true;
    });
}

}  // namespace blhost
