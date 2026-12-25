#pragma once

#include "guest_cpu.h"
#include "guest_memory.h"
#include "thunk_registry.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace blhost {

class PthreadManager {
public:
    PthreadManager(GuestMemory& memory,
                   ThunkRegistry& thunks,
                   std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_monitor);
    ~PthreadManager();

    // Registers all real multithreaded pthread_* thunks into ThunkRegistry.
    void RegisterThunks();

    // Returns total number of worker threads spawned via pthread_create.
    size_t SpawnedThreadCount() const { return spawned_count_.load(); }

    // Sets per-worker SVC watchdog limit (0 = unlimited, used in live Stage 4 gameplay).
    void SetWorkerMaxSvcCalls(uint64_t limit) { worker_max_svc_calls_.store(limit); }

    // Joins or cleanly detaches remaining worker threads before VM teardown.
    void Shutdown();

    // Invalidates Dynarmic JIT caches on all active worker threads after code patching (TinySubstrate).
    void InvalidateAllWorkerCaches(uint32_t vaddr, size_t size);

private:
    struct GuestMutex {
        std::mutex internal_mtx;
        std::condition_variable cv;
        bool is_recursive = false;
        uint32_t owner_tls = 0;
        uint32_t owner_lr = 0;
        int lock_count = 0;
    };

    struct GuestCond {
        std::mutex mtx;
        std::condition_variable cv;
        uint64_t seq = 0;
    };

    struct WorkerThread {
        uint32_t tid = 0;
        std::mutex done_mutex;
        std::condition_variable done_cv;
        bool finished = false;
        bool detached = false;
        bool joined = false;
        uint32_t retval = 0;
        GuestCpu* cpu = nullptr;
    };

    GuestMutex* GetOrCreateMutex(uint32_t guest_addr, bool force_init = false, bool recursive = false);
    GuestCond* GetOrCreateCond(uint32_t guest_addr);
    void LogWatchdogSnapshot();

    GuestMemory& memory_;
    ThunkRegistry& thunks_;
    std::shared_ptr<Dynarmic::ExclusiveMonitor> shared_monitor_;

    std::mutex state_mutex_;
    std::unordered_map<uint32_t, std::unique_ptr<GuestMutex>> mutexes_;
    std::unordered_map<uint32_t, std::unique_ptr<GuestCond>> conds_;
    std::unordered_map<uint32_t, std::shared_ptr<WorkerThread>> threads_;

    // Per-thread pthread_key_t values keyed by (tls_addr, key)
    uint32_t next_key_ = 1;
    std::unordered_map<uint64_t, uint32_t> tls_values_;
    std::atomic<uint32_t> next_tid_{0x30000001u};
    std::atomic<size_t> spawned_count_{0};
    std::atomic<uint64_t> worker_max_svc_calls_{0};
    std::atomic<bool> shutting_down_{false};
};

}  // namespace blhost
