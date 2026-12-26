#include "thunks_android.h"
#include "bl_log.h"
#include "guest_cpu.h"

#include <algorithm>
#include <cstring>
#include <ctime>

namespace blhost {

namespace {

inline int64_t MonotonicMs() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000LL + static_cast<int64_t>(ts.tv_nsec) / 1000000LL;
}

inline uint32_t FloatToBits(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

inline uint32_t ReadStackArg(GuestCpu& cpu, uint32_t idx) {
    return cpu.Memory().Read32(cpu.Regs()[13] + idx * 4u);
}

}  // namespace

AndroidBridge::AndroidBridge(GuestMemory& memory, ThunkRegistry& thunks)
    : memory_(memory), thunks_(thunks) {}

void AndroidBridge::RecordTapNow() {
    int64_t now = MonotonicMs();
    std::lock_guard<std::mutex> lk(telemetry_mutex_);
    tap_times_ms_.push_back(now);
    while (!tap_times_ms_.empty() && (now - tap_times_ms_.front()) > 1000LL) {
        tap_times_ms_.pop_front();
    }
    int cur = static_cast<int>(tap_times_ms_.size());
    if (cur > peak_cps_) peak_cps_ = cur;
}

int AndroidBridge::LiveCps() const {
    int64_t now = MonotonicMs();
    std::lock_guard<std::mutex> lk(telemetry_mutex_);
    while (!tap_times_ms_.empty() && (now - tap_times_ms_.front()) > 1000LL) {
        tap_times_ms_.pop_front();
    }
    return static_cast<int>(tap_times_ms_.size());
}

int AndroidBridge::PeakCps() const {
    std::lock_guard<std::mutex> lk(telemetry_mutex_);
    return peak_cps_;
}

void AndroidBridge::ResetPeakCps() {
    std::lock_guard<std::mutex> lk(telemetry_mutex_);
    peak_cps_ = 0;
}

void AndroidBridge::QueueSyntheticKey(int32_t key_code, bool down) {
    ALooper* looper_to_wake = nullptr;
    {
        std::lock_guard<std::mutex> lk(telemetry_mutex_);
        synth_keys_.push_back(SyntheticKey{
            key_code,
            down ? AKEY_EVENT_ACTION_DOWN : AKEY_EVENT_ACTION_UP
        });
        looper_to_wake = input_looper_;
    }
    if (looper_to_wake) {
        ::ALooper_wake(looper_to_wake);
    }
}

bool AndroidBridge::FindSyntheticEvent(uint32_t handle, SyntheticKey* out) const {
    if (handle < 0x63800000u || handle >= 0x64000000u) return false;
    std::lock_guard<std::mutex> lk(telemetry_mutex_);
    auto it = active_synth_events_.find(handle);
    if (it == active_synth_events_.end()) return false;
    if (out) *out = it->second;
    return true;
}

AndroidBridge::~AndroidBridge() {
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto& kv : assets_) {
        if (kv.second->host_asset) AAsset_close(kv.second->host_asset);
        if (kv.second->guest_buf) memory_.GuestFree(kv.second->guest_buf);
    }
    assets_.clear();
    for (auto& kv : dirs_) {
        if (kv.second->host_dir) AAssetDir_close(kv.second->host_dir);
        if (kv.second->guest_name_buf) memory_.GuestFree(kv.second->guest_name_buf);
    }
    dirs_.clear();
    for (auto& kv : configs_) {
        if (kv.second) AConfiguration_delete(kv.second);
    }
    configs_.clear();
}

bool AndroidBridge::OpenMcpeApk(const std::string& apk_path) {
    return apk_reader_.OpenApk(apk_path);
}

void AndroidBridge::SetHostActivity(ANativeActivity* activity64, uint32_t activity32_addr) {
    std::lock_guard<std::mutex> lk(mutex_);
    host_activity_ = activity64;
    guest_activity_addr_ = activity32_addr;
    if (activity64 && activity64->assetManager) {
        asset_mgrs_[kDefaultAssetMgrHandle] = activity64->assetManager;
    }
}

uint32_t AndroidBridge::WrapWindow(ANativeWindow* win) {
    if (!win) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = window_rev_.find(win);
    if (it != window_rev_.end()) return it->second;
    uint32_t h = next_win_++;
    windows_[h] = win;
    window_rev_[win] = h;
    return h;
}

ANativeWindow* AndroidBridge::UnwrapWindow(uint32_t handle) const {
    if (!handle) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = windows_.find(handle);
    return it != windows_.end() ? it->second : nullptr;
}

void AndroidBridge::RemoveWindow(ANativeWindow* win) {
    if (!win) return;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = window_rev_.find(win);
    if (it != window_rev_.end()) {
        windows_.erase(it->second);
        window_rev_.erase(it);
    }
}

uint32_t AndroidBridge::WrapInputQueue(AInputQueue* q) {
    if (!q) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = queue_rev_.find(q);
    if (it != queue_rev_.end()) return it->second;
    uint32_t h = next_queue_++;
    queues_[h] = q;
    queue_rev_[q] = h;
    return h;
}

AInputQueue* AndroidBridge::UnwrapInputQueue(uint32_t handle) const {
    if (!handle) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = queues_.find(handle);
    return it != queues_.end() ? it->second : nullptr;
}

void AndroidBridge::RemoveInputQueue(AInputQueue* q) {
    if (!q) return;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = queue_rev_.find(q);
    if (it != queue_rev_.end()) {
        queues_.erase(it->second);
        queue_rev_.erase(it);
    }
}

uint32_t AndroidBridge::WrapAssetManager(AAssetManager* mgr) {
    if (!mgr) return kDefaultAssetMgrHandle;
    std::lock_guard<std::mutex> lk(mutex_);
    if (host_activity_ && host_activity_->assetManager == mgr) {
        asset_mgrs_[kDefaultAssetMgrHandle] = mgr;
        return kDefaultAssetMgrHandle;
    }
    uint32_t h = next_amgr_++;
    asset_mgrs_[h] = mgr;
    return h;
}

AAssetManager* AndroidBridge::UnwrapAssetManager(uint32_t handle) const {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = asset_mgrs_.find(handle);
    if (it != asset_mgrs_.end()) return it->second;
    return host_activity_ ? host_activity_->assetManager : nullptr;
}

uint32_t AndroidBridge::WrapInputEvent(AInputEvent* ev) {
    if (!ev) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    uint32_t h = next_event_++;
    if (next_event_ >= 0x63FFFFFFu) next_event_ = 0x63000001u;
    events_[h] = ev;
    return h;
}

AInputEvent* AndroidBridge::UnwrapInputEvent(uint32_t handle) const {
    if (!handle) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = events_.find(handle);
    return it != events_.end() ? it->second : nullptr;
}

void AndroidBridge::RemoveInputEvent(uint32_t handle) {
    std::lock_guard<std::mutex> lk(mutex_);
    events_.erase(handle);
}

uint32_t AndroidBridge::WrapLooper(ALooper* looper) {
    if (!looper) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = looper_rev_.find(looper);
    if (it != looper_rev_.end()) return it->second;
    uint32_t h = next_looper_++;
    loopers_[h] = looper;
    looper_rev_[looper] = h;
    return h;
}

ALooper* AndroidBridge::UnwrapLooper(uint32_t handle) const {
    if (!handle) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = loopers_.find(handle);
    return it != loopers_.end() ? it->second : nullptr;
}

uint32_t AndroidBridge::WrapConfig(AConfiguration* cfg) {
    if (!cfg) return 0;
    std::lock_guard<std::mutex> lk(mutex_);
    uint32_t h = next_cfg_++;
    configs_[h] = cfg;
    return h;
}

AConfiguration* AndroidBridge::UnwrapConfig(uint32_t handle) const {
    if (!handle) return nullptr;
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = configs_.find(handle);
    return it != configs_.end() ? it->second : nullptr;
}

void AndroidBridge::RemoveConfig(uint32_t handle) {
    std::lock_guard<std::mutex> lk(mutex_);
    configs_.erase(handle);
}

int AndroidBridge::HostLooperCallback(int fd, int events, void* raw_ctx) {
    auto* ctx = static_cast<LooperCbCtx*>(raw_ctx);
    if (!ctx || ctx->guest_cb == 0) return 0;
    GuestCpu* cpu = GuestCpu::CurrentThreadCpu();
    if (!cpu) {
        LogWarn("HostLooperCallback called with no active GuestCpu on thread");
        return 0;
    }
    auto res = cpu->CallGuestFunction(ctx->guest_cb,
                                      static_cast<uint32_t>(fd),
                                      static_cast<uint32_t>(events),
                                      ctx->guest_data);
    return res.ok ? static_cast<int>(res.r0) : 0;
}

void AndroidBridge::RegisterThunks() {
    // ===== 1. AAssetManager / AAsset / AAssetDir (11+ functions) =====
    thunks_.RegisterThunk("AAssetManager_open", [this](GuestCpu& cpu) {
        uint32_t mgr_h = cpu.Regs()[0];
        std::string filename = cpu.Memory().ReadCString(cpu.Regs()[1], 2048);
        int mode = static_cast<int>(cpu.Regs()[2]);

        auto ga = std::make_unique<GuestAsset>();
        if (apk_reader_.IsOpen() && apk_reader_.ReadAsset(filename, ga->data)) {
            std::lock_guard<std::mutex> lk(mutex_);
            uint32_t h = next_asset_++;
            assets_[h] = std::move(ga);
            cpu.Regs()[0] = h;
            return true;
        }

        // Fallback to host AAssetManager (for launcher's own assets)
        AAssetManager* mgr = UnwrapAssetManager(mgr_h);
        if (mgr) {
            AAsset* a = ::AAssetManager_open(mgr, filename.c_str(), mode);
            if (a) {
                off64_t len = ::AAsset_getLength64(a);
                if (len > 0) {
                    ga->data.resize(static_cast<size_t>(len));
                    int got = ::AAsset_read(a, ga->data.data(), static_cast<size_t>(len));
                    if (got >= 0) ga->data.resize(static_cast<size_t>(got));
                }
                ::AAsset_close(a);
                std::lock_guard<std::mutex> lk(mutex_);
                uint32_t h = next_asset_++;
                assets_[h] = std::move(ga);
                cpu.Regs()[0] = h;
                return true;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });

    thunks_.RegisterThunk("AAsset_close", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        std::unique_ptr<GuestAsset> ga;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = assets_.find(h);
            if (it != assets_.end()) {
                ga = std::move(it->second);
                assets_.erase(it);
            }
        }
        if (ga) {
            if (ga->host_asset) ::AAsset_close(ga->host_asset);
            if (ga->guest_buf) memory_.GuestFree(ga->guest_buf);
        }
        return true;
    });

    thunks_.RegisterThunk("AAsset_read", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        uint32_t dst = cpu.Regs()[1];
        size_t count = cpu.Regs()[2];
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(h);
        if (it == assets_.end()) {
            cpu.Regs()[0] = static_cast<uint32_t>(-1);
            return true;
        }
        auto& ga = *it->second;
        size_t avail = (ga.pos < ga.data.size()) ? (ga.data.size() - ga.pos) : 0;
        size_t to_read = std::min(count, avail);
        if (to_read > 0 && dst) {
            memory_.WriteBytes(dst, ga.data.data() + ga.pos, to_read);
            ga.pos += to_read;
        }
        cpu.Regs()[0] = static_cast<uint32_t>(to_read);
        return true;
    });

    thunks_.RegisterThunk("AAsset_seek", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        int32_t off = static_cast<int32_t>(cpu.Regs()[1]);
        int whence = static_cast<int>(cpu.Regs()[2]);
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(h);
        if (it == assets_.end()) {
            cpu.Regs()[0] = static_cast<uint32_t>(-1);
            return true;
        }
        auto& ga = *it->second;
        int64_t np = 0;
        if (whence == SEEK_SET) np = off;
        else if (whence == SEEK_CUR) np = static_cast<int64_t>(ga.pos) + off;
        else if (whence == SEEK_END) np = static_cast<int64_t>(ga.data.size()) + off;
        else { cpu.Regs()[0] = static_cast<uint32_t>(-1); return true; }
        if (np < 0) np = 0;
        if (np > static_cast<int64_t>(ga.data.size())) np = static_cast<int64_t>(ga.data.size());
        ga.pos = static_cast<size_t>(np);
        cpu.Regs()[0] = static_cast<uint32_t>(ga.pos);
        return true;
    });

    // off64_t AAsset_seek64(AAsset* asset, off64_t offset, int whence)
    // ARM32 AAPCS: R0=asset, R1=pad, R2:R3=offset(int64), [SP+0]=whence; returns R0:R1=off64_t
    thunks_.RegisterThunk("AAsset_seek64", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        int64_t off = static_cast<int64_t>(
            static_cast<uint64_t>(cpu.Regs()[2]) | (static_cast<uint64_t>(cpu.Regs()[3]) << 32));
        int whence = static_cast<int>(ReadStackArg(cpu, 0));
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(h);
        if (it == assets_.end()) {
            cpu.Regs()[0] = 0xFFFFFFFFu;
            cpu.Regs()[1] = 0xFFFFFFFFu;
            return true;
        }
        auto& ga = *it->second;
        int64_t np = 0;
        if (whence == SEEK_SET) np = off;
        else if (whence == SEEK_CUR) np = static_cast<int64_t>(ga.pos) + off;
        else if (whence == SEEK_END) np = static_cast<int64_t>(ga.data.size()) + off;
        else {
            cpu.Regs()[0] = 0xFFFFFFFFu;
            cpu.Regs()[1] = 0xFFFFFFFFu;
            return true;
        }
        if (np < 0) np = 0;
        if (np > static_cast<int64_t>(ga.data.size())) np = static_cast<int64_t>(ga.data.size());
        ga.pos = static_cast<size_t>(np);
        uint64_t u = static_cast<uint64_t>(ga.pos);
        cpu.Regs()[0] = static_cast<uint32_t>(u & 0xFFFFFFFFu);
        cpu.Regs()[1] = static_cast<uint32_t>(u >> 32);
        return true;
    });

    thunks_.RegisterThunk("AAsset_getLength", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(cpu.Regs()[0]);
        cpu.Regs()[0] = (it != assets_.end()) ? static_cast<uint32_t>(it->second->data.size()) : 0u;
        return true;
    });

    thunks_.RegisterThunk("AAsset_getLength64", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(cpu.Regs()[0]);
        uint64_t len = (it != assets_.end()) ? static_cast<uint64_t>(it->second->data.size()) : 0ull;
        cpu.Regs()[0] = static_cast<uint32_t>(len & 0xFFFFFFFFu);
        cpu.Regs()[1] = static_cast<uint32_t>(len >> 32);
        return true;
    });

    thunks_.RegisterThunk("AAsset_getRemainingLength", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(cpu.Regs()[0]);
        if (it == assets_.end()) { cpu.Regs()[0] = 0; return true; }
        auto& ga = *it->second;
        cpu.Regs()[0] = static_cast<uint32_t>(ga.pos < ga.data.size() ? ga.data.size() - ga.pos : 0);
        return true;
    });

    thunks_.RegisterThunk("AAsset_getRemainingLength64", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(cpu.Regs()[0]);
        uint64_t rem = 0;
        if (it != assets_.end()) {
            auto& ga = *it->second;
            rem = (ga.pos < ga.data.size()) ? static_cast<uint64_t>(ga.data.size() - ga.pos) : 0ull;
        }
        cpu.Regs()[0] = static_cast<uint32_t>(rem & 0xFFFFFFFFu);
        cpu.Regs()[1] = static_cast<uint32_t>(rem >> 32);
        return true;
    });

    thunks_.RegisterThunk("AAsset_getBuffer", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = assets_.find(cpu.Regs()[0]);
        if (it == assets_.end()) {
            cpu.Regs()[0] = 0;
            return true;
        }
        auto& ga = *it->second;
        if (ga.guest_buf == 0) {
            size_t sz = std::max<size_t>(ga.data.size(), 1);
            ga.guest_buf = memory_.GuestMalloc(sz, 8);
            if (ga.guest_buf && !ga.data.empty()) {
                memory_.WriteBytes(ga.guest_buf, ga.data.data(), ga.data.size());
            }
        }
        cpu.Regs()[0] = ga.guest_buf;
        return true;
    });

    thunks_.RegisterThunk("AAssetManager_openDir", [this](GuestCpu& cpu) {
        uint32_t mgr_h = cpu.Regs()[0];
        std::string dir_name = cpu.Memory().ReadCString(cpu.Regs()[1], 2048);

        auto gd = std::make_unique<GuestAssetDir>();
        if (apk_reader_.IsOpen()) {
            gd->files = apk_reader_.ListDir(dir_name);
        }
        if (gd->files.empty()) {
            AAssetManager* mgr = UnwrapAssetManager(mgr_h);
            if (mgr) {
                AAssetDir* hd = ::AAssetManager_openDir(mgr, dir_name.c_str());
                if (hd) {
                    const char* fname = nullptr;
                    while ((fname = ::AAssetDir_getNextFileName(hd)) != nullptr) {
                        gd->files.emplace_back(fname);
                    }
                    ::AAssetDir_close(hd);
                }
            }
        }
        std::lock_guard<std::mutex> lk(mutex_);
        uint32_t h = next_dir_++;
        dirs_[h] = std::move(gd);
        cpu.Regs()[0] = h;
        return true;
    });

    thunks_.RegisterThunk("AAssetDir_getNextFileName", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = dirs_.find(cpu.Regs()[0]);
        if (it == dirs_.end()) {
            cpu.Regs()[0] = 0;
            return true;
        }
        auto& gd = *it->second;
        if (gd.index >= gd.files.size()) {
            cpu.Regs()[0] = 0;
            return true;
        }
        const std::string& name = gd.files[gd.index++];
        if (gd.guest_name_buf) memory_.GuestFree(gd.guest_name_buf);
        gd.guest_name_buf = memory_.WriteCStringToHeap(name);
        cpu.Regs()[0] = gd.guest_name_buf;
        return true;
    });

    thunks_.RegisterThunk("AAssetDir_rewind", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = dirs_.find(cpu.Regs()[0]);
        if (it != dirs_.end()) it->second->index = 0;
        return true;
    });

    thunks_.RegisterThunk("AAssetDir_close", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        std::unique_ptr<GuestAssetDir> gd;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = dirs_.find(h);
            if (it != dirs_.end()) {
                gd = std::move(it->second);
                dirs_.erase(it);
            }
        }
        if (gd) {
            if (gd->host_dir) ::AAssetDir_close(gd->host_dir);
            if (gd->guest_name_buf) memory_.GuestFree(gd->guest_name_buf);
        }
        return true;
    });

    // ===== 2. AConfiguration (5+ functions) =====
    thunks_.RegisterThunk("AConfiguration_new", [this](GuestCpu& cpu) {
        AConfiguration* cfg = ::AConfiguration_new();
        cpu.Regs()[0] = WrapConfig(cfg);
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_delete", [this](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        AConfiguration* cfg = UnwrapConfig(h);
        if (cfg) {
            RemoveConfig(h);
            ::AConfiguration_delete(cfg);
        }
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_fromAssetManager", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        AAssetManager* mgr = UnwrapAssetManager(cpu.Regs()[1]);
        if (cfg && mgr) {
            ::AConfiguration_fromAssetManager(cfg, mgr);
        }
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getLanguage", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        uint32_t out_ptr = cpu.Regs()[1];
        char lang[2] = {'e', 'n'};
        if (cfg) ::AConfiguration_getLanguage(cfg, lang);
        if (out_ptr) memory_.WriteBytes(out_ptr, lang, 2);
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getCountry", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        uint32_t out_ptr = cpu.Regs()[1];
        char country[2] = {'U', 'S'};
        if (cfg) ::AConfiguration_getCountry(cfg, country);
        if (out_ptr) memory_.WriteBytes(out_ptr, country, 2);
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getOrientation", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        cpu.Regs()[0] = cfg ? static_cast<uint32_t>(::AConfiguration_getOrientation(cfg)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getDensity", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        cpu.Regs()[0] = cfg ? static_cast<uint32_t>(::AConfiguration_getDensity(cfg)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getScreenSize", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        cpu.Regs()[0] = cfg ? static_cast<uint32_t>(::AConfiguration_getScreenSize(cfg)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AConfiguration_getSdkVersion", [this](GuestCpu& cpu) {
        AConfiguration* cfg = UnwrapConfig(cpu.Regs()[0]);
        cpu.Regs()[0] = cfg ? static_cast<uint32_t>(::AConfiguration_getSdkVersion(cfg)) : 0u;
        return true;
    });

    // ===== 3. ALooper (3+ functions) =====
    thunks_.RegisterThunk("ALooper_prepare", [this](GuestCpu& cpu) {
        ALooper* looper = ::ALooper_prepare(static_cast<int>(cpu.Regs()[0]));
        uint32_t h = WrapLooper(looper);
        LogInfo("[ALooper] prepare(opts=%u) -> %p (0x%08x)", cpu.Regs()[0], looper, h);
        cpu.Regs()[0] = h;
        return true;
    });
    thunks_.RegisterThunk("ALooper_forThread", [this](GuestCpu& cpu) {
        ALooper* looper = ::ALooper_forThread();
        cpu.Regs()[0] = WrapLooper(looper);
        return true;
    });
    thunks_.RegisterThunk("ALooper_wake", [this](GuestCpu& cpu) {
        ALooper* looper = UnwrapLooper(cpu.Regs()[0]);
        if (looper) ::ALooper_wake(looper);
        return true;
    });
    thunks_.RegisterThunk("ALooper_removeFd", [this](GuestCpu& cpu) {
        ALooper* looper = UnwrapLooper(cpu.Regs()[0]);
        int fd = static_cast<int>(cpu.Regs()[1]);
        cpu.Regs()[0] = looper ? static_cast<uint32_t>(::ALooper_removeFd(looper, fd)) : static_cast<uint32_t>(-1);
        return true;
    });
    // int ALooper_addFd(ALooper* looper, int fd, int ident, int events, ALooper_callbackFunc cb, void* data)
    thunks_.RegisterThunk("ALooper_addFd", [this](GuestCpu& cpu) {
        ALooper* looper = UnwrapLooper(cpu.Regs()[0]);
        int fd = static_cast<int>(cpu.Regs()[1]);
        int ident = static_cast<int>(cpu.Regs()[2]);
        int events = static_cast<int>(cpu.Regs()[3]);
        uint32_t guest_cb = ReadStackArg(cpu, 0);
        uint32_t guest_data = ReadStackArg(cpu, 1);
        if (!looper) {
            LogWarn("[ALooper] addFd(looper=NULL, fd=%d)", fd);
            cpu.Regs()[0] = static_cast<uint32_t>(-1);
            return true;
        }
        int r = -1;
        if (guest_cb == 0) {
            void* packed = reinterpret_cast<void*>(static_cast<uintptr_t>(guest_data));
            r = ::ALooper_addFd(looper, fd, ident, events, nullptr, packed);
        } else {
            auto ctx = std::make_unique<LooperCbCtx>(LooperCbCtx{guest_cb, guest_data});
            LooperCbCtx* raw = ctx.get();
            {
                std::lock_guard<std::mutex> lk(mutex_);
                looper_cbs_.push_back(std::move(ctx));
            }
            r = ::ALooper_addFd(looper, fd, ident, events, &HostLooperCallback, raw);
        }
        LogInfo("[ALooper] addFd(fd=%d ident=%d ev=%d cb=0x%08x data=0x%08x) -> %d",
                fd, ident, events, guest_cb, guest_data, r);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    // int ALooper_pollAll(int timeoutMillis, int* outFd, int* outEvents, void** outData)
    thunks_.RegisterThunk("ALooper_pollAll", [this](GuestCpu& cpu) {
        static std::atomic<int> poll_log_cnt{0};
        int timeout = static_cast<int>(cpu.Regs()[0]);
        uint32_t out_fd_ptr = cpu.Regs()[1];
        uint32_t out_ev_ptr = cpu.Regs()[2];
        uint32_t out_data_ptr = cpu.Regs()[3];
        {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            if (!synth_keys_.empty() && input_ident_ >= 0) {
                if (out_fd_ptr) memory_.Write32(out_fd_ptr, static_cast<uint32_t>(-1));
                if (out_ev_ptr) memory_.Write32(out_ev_ptr, ALOOPER_EVENT_INPUT);
                if (out_data_ptr) memory_.Write32(out_data_ptr, input_guest_data_);
                cpu.Regs()[0] = static_cast<uint32_t>(input_ident_);
                return true;
            }
        }
        int fd = -1;
        int events = 0;
        void* data64 = nullptr;
        int log_i = poll_log_cnt.fetch_add(1);
        if (log_i < 15) {
            LogInfo("[ALooper] pollAll#%d(timeout=%d) entering...", log_i, timeout);
        }
        int ident = ALOOPER_POLL_TIMEOUT;
        do {
            ident = ::ALooper_pollOnce(timeout,
                                       out_fd_ptr ? &fd : nullptr,
                                       out_ev_ptr ? &events : nullptr,
                                       out_data_ptr ? &data64 : nullptr);
        } while (ident == ALOOPER_POLL_CALLBACK);
        if (ident == ALOOPER_POLL_WAKE || ident == ALOOPER_POLL_TIMEOUT) {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            if (!synth_keys_.empty() && input_ident_ >= 0) {
                if (out_fd_ptr) memory_.Write32(out_fd_ptr, static_cast<uint32_t>(-1));
                if (out_ev_ptr) memory_.Write32(out_ev_ptr, ALOOPER_EVENT_INPUT);
                if (out_data_ptr) memory_.Write32(out_data_ptr, input_guest_data_);
                cpu.Regs()[0] = static_cast<uint32_t>(input_ident_);
                return true;
            }
        }
        uint32_t data32 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data64));
        if (out_fd_ptr) memory_.Write32(out_fd_ptr, static_cast<uint32_t>(fd));
        if (out_ev_ptr) memory_.Write32(out_ev_ptr, static_cast<uint32_t>(events));
        if (out_data_ptr) memory_.Write32(out_data_ptr, data32);
        if (log_i < 15) {
            LogInfo("[ALooper] pollAll#%d -> ident=%d fd=%d ev=%d data=0x%08x",
                    log_i, ident, fd, events, data32);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(ident);
        return true;
    });

    // ===== 4. AInputQueue / AInputEvent / AKeyEvent / AMotionEvent (20 functions) =====
    // void AInputQueue_attachLooper(AInputQueue* queue, ALooper* looper, int ident, ALooper_callbackFunc cb, void* data)
    thunks_.RegisterThunk("AInputQueue_attachLooper", [this](GuestCpu& cpu) {
        AInputQueue* q = UnwrapInputQueue(cpu.Regs()[0]);
        ALooper* looper = UnwrapLooper(cpu.Regs()[1]);
        int ident = static_cast<int>(cpu.Regs()[2]);
        uint32_t guest_cb = cpu.Regs()[3];
        uint32_t guest_data = ReadStackArg(cpu, 0);
        if (!q || !looper) return true;
        {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            input_looper_ = looper;
            input_ident_ = ident;
            input_guest_data_ = guest_data;
        }
        if (guest_cb == 0) {
            void* packed = reinterpret_cast<void*>(static_cast<uintptr_t>(guest_data));
            ::AInputQueue_attachLooper(q, looper, ident, nullptr, packed);
        } else {
            auto ctx = std::make_unique<LooperCbCtx>(LooperCbCtx{guest_cb, guest_data});
            LooperCbCtx* raw = ctx.get();
            {
                std::lock_guard<std::mutex> lk(mutex_);
                looper_cbs_.push_back(std::move(ctx));
            }
            ::AInputQueue_attachLooper(q, looper, ident, &HostLooperCallback, raw);
        }
        return true;
    });
    thunks_.RegisterThunk("AInputQueue_detachLooper", [this](GuestCpu& cpu) {
        AInputQueue* q = UnwrapInputQueue(cpu.Regs()[0]);
        {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            input_looper_ = nullptr;
            input_ident_ = -1;
            input_guest_data_ = 0;
        }
        if (q) ::AInputQueue_detachLooper(q);
        return true;
    });
    thunks_.RegisterThunk("AInputQueue_getEvent", [this](GuestCpu& cpu) {
        AInputQueue* q = UnwrapInputQueue(cpu.Regs()[0]);
        uint32_t out_ev_ptr = cpu.Regs()[1];
        {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            if (!synth_keys_.empty()) {
                SyntheticKey sk = synth_keys_.front();
                synth_keys_.pop_front();
                uint32_t h = next_synth_event_++;
                if (next_synth_event_ >= 0x63FFFF00u) next_synth_event_ = 0x63800001u;
                active_synth_events_[h] = sk;
                if (out_ev_ptr) memory_.Write32(out_ev_ptr, h);
                cpu.Regs()[0] = 0u;
                return true;
            }
        }
        if (!q) {
            cpu.Regs()[0] = static_cast<uint32_t>(-1);
            return true;
        }
        AInputEvent* ev = nullptr;
        int32_t r = ::AInputQueue_getEvent(q, &ev);
        if (r >= 0 && ev && out_ev_ptr) {
            if (::AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_MOTION) {
                int action = ::AMotionEvent_getAction(ev) & AMOTION_EVENT_ACTION_MASK;
                if (action == AMOTION_EVENT_ACTION_DOWN || action == AMOTION_EVENT_ACTION_POINTER_DOWN) {
                    RecordTapNow();
                }
            }
            memory_.Write32(out_ev_ptr, WrapInputEvent(ev));
        } else if (out_ev_ptr) {
            memory_.Write32(out_ev_ptr, 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks_.RegisterThunk("AInputQueue_preDispatchEvent", [this](GuestCpu& cpu) {
        uint32_t ev_h = cpu.Regs()[1];
        if (FindSyntheticEvent(ev_h, nullptr)) {
            cpu.Regs()[0] = 0u;
            return true;
        }
        AInputQueue* q = UnwrapInputQueue(cpu.Regs()[0]);
        AInputEvent* ev = UnwrapInputEvent(ev_h);
        cpu.Regs()[0] = (q && ev) ? static_cast<uint32_t>(::AInputQueue_preDispatchEvent(q, ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AInputQueue_finishEvent", [this](GuestCpu& cpu) {
        AInputQueue* q = UnwrapInputQueue(cpu.Regs()[0]);
        uint32_t ev_h = cpu.Regs()[1];
        int handled = static_cast<int>(cpu.Regs()[2]);
        if (ev_h >= 0x63800000u && ev_h < 0x64000000u) {
            std::lock_guard<std::mutex> lk(telemetry_mutex_);
            active_synth_events_.erase(ev_h);
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(ev_h);
        if (q && ev) {
            ::AInputQueue_finishEvent(q, ev, handled);
        }
        RemoveInputEvent(ev_h);
        return true;
    });

    thunks_.RegisterThunk("AInputEvent_getType", [this](GuestCpu& cpu) {
        uint32_t ev_h = cpu.Regs()[0];
        if (FindSyntheticEvent(ev_h, nullptr)) {
            cpu.Regs()[0] = static_cast<uint32_t>(AINPUT_EVENT_TYPE_KEY);
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(ev_h);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AInputEvent_getType(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AInputEvent_getDeviceId", [this](GuestCpu& cpu) {
        uint32_t ev_h = cpu.Regs()[0];
        if (FindSyntheticEvent(ev_h, nullptr)) {
            cpu.Regs()[0] = 1u;
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(ev_h);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AInputEvent_getDeviceId(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AInputEvent_getSource", [this](GuestCpu& cpu) {
        uint32_t ev_h = cpu.Regs()[0];
        if (FindSyntheticEvent(ev_h, nullptr)) {
            cpu.Regs()[0] = static_cast<uint32_t>(AINPUT_SOURCE_KEYBOARD);
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(ev_h);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AInputEvent_getSource(ev)) : 0u;
        return true;
    });

    thunks_.RegisterThunk("AKeyEvent_getAction", [this](GuestCpu& cpu) {
        SyntheticKey sk{};
        if (FindSyntheticEvent(cpu.Regs()[0], &sk)) {
            cpu.Regs()[0] = static_cast<uint32_t>(sk.action);
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AKeyEvent_getAction(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AKeyEvent_getKeyCode", [this](GuestCpu& cpu) {
        SyntheticKey sk{};
        if (FindSyntheticEvent(cpu.Regs()[0], &sk)) {
            cpu.Regs()[0] = static_cast<uint32_t>(sk.key_code);
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AKeyEvent_getKeyCode(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AKeyEvent_getMetaState", [this](GuestCpu& cpu) {
        if (FindSyntheticEvent(cpu.Regs()[0], nullptr)) {
            cpu.Regs()[0] = 0u;
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AKeyEvent_getMetaState(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AKeyEvent_getRepeatCount", [this](GuestCpu& cpu) {
        if (FindSyntheticEvent(cpu.Regs()[0], nullptr)) {
            cpu.Regs()[0] = 0u;
            return true;
        }
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AKeyEvent_getRepeatCount(ev)) : 0u;
        return true;
    });

    thunks_.RegisterThunk("AMotionEvent_getAction", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AMotionEvent_getAction(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getPointerCount", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AMotionEvent_getPointerCount(ev)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getPointerId", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        size_t idx = cpu.Regs()[1];
        cpu.Regs()[0] = ev ? static_cast<uint32_t>(::AMotionEvent_getPointerId(ev, idx)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getX", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        float v = ev ? ::AMotionEvent_getX(ev, cpu.Regs()[1]) : 0.0f;
        cpu.Regs()[0] = FloatToBits(v);
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getY", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        float v = ev ? ::AMotionEvent_getY(ev, cpu.Regs()[1]) : 0.0f;
        cpu.Regs()[0] = FloatToBits(v);
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getRawX", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        float v = ev ? ::AMotionEvent_getRawX(ev, cpu.Regs()[1]) : 0.0f;
        cpu.Regs()[0] = FloatToBits(v);
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getRawY", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        float v = ev ? ::AMotionEvent_getRawY(ev, cpu.Regs()[1]) : 0.0f;
        cpu.Regs()[0] = FloatToBits(v);
        return true;
    });
    thunks_.RegisterThunk("AMotionEvent_getAxisValue", [this](GuestCpu& cpu) {
        AInputEvent* ev = UnwrapInputEvent(cpu.Regs()[0]);
        int32_t axis = static_cast<int32_t>(cpu.Regs()[1]);
        size_t idx = cpu.Regs()[2];
        float v = ev ? ::AMotionEvent_getAxisValue(ev, axis, idx) : 0.0f;
        cpu.Regs()[0] = FloatToBits(v);
        return true;
    });

    // ===== 5. ANativeActivity / ANativeWindow (2+ functions) =====
    thunks_.RegisterThunk("ANativeActivity_finish", [this](GuestCpu&) {
        LogInfo("[libandroid] ANativeActivity_finish called by guest");
        if (host_activity_) {
            ::ANativeActivity_finish(host_activity_);
        }
        return true;
    });
    thunks_.RegisterThunk("ANativeWindow_setBuffersGeometry", [this](GuestCpu& cpu) {
        ANativeWindow* win = UnwrapWindow(cpu.Regs()[0]);
        int32_t w = static_cast<int32_t>(cpu.Regs()[1]);
        int32_t h = static_cast<int32_t>(cpu.Regs()[2]);
        int32_t fmt = static_cast<int32_t>(cpu.Regs()[3]);
        int32_t r = win ? ::ANativeWindow_setBuffersGeometry(win, w, h, fmt) : -1;
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks_.RegisterThunk("ANativeWindow_getWidth", [this](GuestCpu& cpu) {
        ANativeWindow* win = UnwrapWindow(cpu.Regs()[0]);
        cpu.Regs()[0] = win ? static_cast<uint32_t>(::ANativeWindow_getWidth(win)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("ANativeWindow_getHeight", [this](GuestCpu& cpu) {
        ANativeWindow* win = UnwrapWindow(cpu.Regs()[0]);
        cpu.Regs()[0] = win ? static_cast<uint32_t>(::ANativeWindow_getHeight(win)) : 0u;
        return true;
    });
    thunks_.RegisterThunk("ANativeWindow_getFormat", [this](GuestCpu& cpu) {
        ANativeWindow* win = UnwrapWindow(cpu.Regs()[0]);
        cpu.Regs()[0] = win ? static_cast<uint32_t>(::ANativeWindow_getFormat(win)) : 0u;
        return true;
    });
}

}  // namespace blhost
