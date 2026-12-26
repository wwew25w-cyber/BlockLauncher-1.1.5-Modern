#pragma once

#include "apk_asset_reader.h"
#include "guest_memory.h"
#include "thunk_registry.h"

#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/input.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

/**
 * Bridges all 41 libandroid NDK functions imported by MCPE 1.1.5:
 * - AAssetManager / AAsset / AAssetDir (backed by ApkAssetReader + host fallback + WEW UI overlay)
 * - AConfiguration
 * - ALooper
 * - AInputQueue / AInputEvent / AKeyEvent / AMotionEvent (with Anti-Jump touch guard)
 * - ANativeWindow / ANativeActivity
 */
class AndroidBridge {
public:
    static constexpr uint32_t kDefaultAssetMgrHandle = 0x67000001u;

    AndroidBridge(GuestMemory& memory, ThunkRegistry& thunks);
    ~AndroidBridge();

    AndroidBridge(const AndroidBridge&) = delete;
    AndroidBridge& operator=(const AndroidBridge&) = delete;

    void RegisterThunks();

    bool OpenMcpeApk(const std::string& apk_path);

    void SetHostActivity(ANativeActivity* activity64, uint32_t activity32_addr);
    ANativeActivity* HostActivity() const { return host_activity_; }

    // WEW CLIENT native telemetry, synthetic input, UI override & Anti-Jump camera guard
    int LiveCps() const;
    int PeakCps() const;
    void ResetPeakCps();
    void QueueSyntheticKey(int32_t key_code, bool down);
    void SetWewMcpeUiEnabled(bool enabled) { wew_ui_enabled_.store(enabled, std::memory_order_relaxed); }
    void SetWewUiCacheDir(const std::string& dir) {
        std::lock_guard<std::mutex> lk(mutex_);
        wew_ui_cache_dir_ = dir;
    }
    void SetCameraAntiJumpEnabled(bool enabled) { anti_jump_enabled_.store(enabled, std::memory_order_relaxed); }

    // 32-bit handle wrapping/unwrapping shared with EglGlesBridge and McpeRuntime
    uint32_t WrapWindow(ANativeWindow* win);
    ANativeWindow* UnwrapWindow(uint32_t handle) const;
    void RemoveWindow(ANativeWindow* win);

    uint32_t WrapInputQueue(AInputQueue* q);
    AInputQueue* UnwrapInputQueue(uint32_t handle) const;
    void RemoveInputQueue(AInputQueue* q);

    uint32_t WrapAssetManager(AAssetManager* mgr);
    AAssetManager* UnwrapAssetManager(uint32_t handle) const;

    uint32_t WrapInputEvent(AInputEvent* ev);
    AInputEvent* UnwrapInputEvent(uint32_t handle) const;
    void RemoveInputEvent(uint32_t handle);

    uint32_t WrapLooper(ALooper* looper);
    ALooper* UnwrapLooper(uint32_t handle) const;

    uint32_t WrapConfig(AConfiguration* cfg);
    AConfiguration* UnwrapConfig(uint32_t handle) const;
    void RemoveConfig(uint32_t handle);

private:
    struct GuestAsset {
        std::vector<uint8_t> data;
        size_t pos = 0;
        uint32_t guest_buf = 0;       // lazily allocated in GuestMemory for AAsset_getBuffer
        AAsset* host_asset = nullptr; // fallback if loaded from host AAssetManager
    };

    struct GuestAssetDir {
        std::vector<std::string> files;
        size_t index = 0;
        uint32_t guest_name_buf = 0;
        AAssetDir* host_dir = nullptr;
    };

    struct LooperCbCtx {
        uint32_t guest_cb = 0;
        uint32_t guest_data = 0;
    };

    struct SyntheticKey {
        int32_t key_code = 0;
        int32_t action = 0;
    };

    struct TouchPointerState {
        float x = 0.0f;
        float y = 0.0f;
        int64_t ts_ms = 0;
        int consecutive_spikes = 0;
        bool active = false;
    };

    struct SanitizedCoord {
        float x = 0.0f;
        float y = 0.0f;
        bool overridden = false;
    };

    static int HostLooperCallback(int fd, int events, void* raw_ctx);
    void RecordTapNow();
    bool FindSyntheticEvent(uint32_t handle, SyntheticKey* out) const;
    void ProcessMotionForAntiJump(uint32_t ev_handle, AInputEvent* ev);
    bool LookupSanitizedCoord(uint32_t ev_handle, size_t idx, float* out_x, float* out_y) const;

    GuestMemory& memory_;
    ThunkRegistry& thunks_;
    ApkAssetReader apk_reader_;

    ANativeActivity* host_activity_ = nullptr;
    uint32_t guest_activity_addr_ = 0;

    mutable std::mutex mutex_;
    uint32_t next_win_ = 0x61000001u;
    uint32_t next_asset_ = 0x62000001u;
    uint32_t next_dir_ = 0x62800001u;
    uint32_t next_event_ = 0x63000001u;
    uint32_t next_synth_event_ = 0x63800001u;
    uint32_t next_queue_ = 0x64000001u;
    uint32_t next_looper_ = 0x65000001u;
    uint32_t next_cfg_ = 0x66000001u;
    uint32_t next_amgr_ = 0x67000002u;

    std::unordered_map<uint32_t, ANativeWindow*> windows_;
    std::unordered_map<ANativeWindow*, uint32_t> window_rev_;

    std::unordered_map<uint32_t, std::unique_ptr<GuestAsset>> assets_;
    std::unordered_map<uint32_t, std::unique_ptr<GuestAssetDir>> dirs_;

    std::unordered_map<uint32_t, AInputEvent*> events_;
    std::unordered_map<uint32_t, AInputQueue*> queues_;
    std::unordered_map<AInputQueue*, uint32_t> queue_rev_;

    std::unordered_map<uint32_t, ALooper*> loopers_;
    std::unordered_map<ALooper*, uint32_t> looper_rev_;

    std::unordered_map<uint32_t, AConfiguration*> configs_;
    std::unordered_map<uint32_t, AAssetManager*> asset_mgrs_;
    std::vector<std::unique_ptr<LooperCbCtx>> looper_cbs_;

    // Live CPS, synthetic key injection & Anti-Jump camera filter state
    mutable std::mutex telemetry_mutex_;
    mutable std::deque<int64_t> tap_times_ms_;
    int peak_cps_ = 0;
    ALooper* input_looper_ = nullptr;
    int input_ident_ = -1;
    uint32_t input_guest_data_ = 0;
    std::deque<SyntheticKey> synth_keys_;
    std::unordered_map<uint32_t, SyntheticKey> active_synth_events_;
    std::unordered_map<int32_t, TouchPointerState> touch_pointers_;
    std::unordered_map<uint32_t, std::vector<SanitizedCoord>> sanitized_events_;

    std::string wew_ui_cache_dir_;
    std::atomic<bool> wew_ui_enabled_{true};
    std::atomic<bool> anti_jump_enabled_{true};
};

}  // namespace blhost
