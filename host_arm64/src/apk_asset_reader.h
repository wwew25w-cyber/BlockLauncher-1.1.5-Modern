#pragma once

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

/**
 * Lightweight thread-safe ZIP reader for reading assets/ directly out of the
 * user-imported MCPE 1.1.5 APK (files/mcpe/base.apk) using Android's system zlib.
 * Avoids Android 17 hidden-API restrictions on AssetManager.addAssetPath().
 */
class ApkAssetReader {
public:
    ApkAssetReader() = default;
    ~ApkAssetReader();

    ApkAssetReader(const ApkAssetReader&) = delete;
    ApkAssetReader& operator=(const ApkAssetReader&) = delete;

    bool OpenApk(const std::string& apk_path);
    void Close();
    bool IsOpen() const { return fp_ != nullptr; }

    bool HasAsset(const std::string& asset_path) const;
    bool ReadAsset(const std::string& asset_path, std::vector<uint8_t>& out) const;
    std::vector<std::string> ListDir(const std::string& dir_path) const;

    size_t AssetCount() const { return entries_.size(); }

private:
    struct ZipEntry {
        uint64_t local_header_offset = 0;
        uint32_t comp_size = 0;
        uint32_t uncomp_size = 0;
        uint16_t method = 0;
    };

    static std::string NormalizePath(const std::string& p);

    mutable std::mutex io_mutex_;
    FILE* fp_ = nullptr;
    std::unordered_map<std::string, ZipEntry> entries_;
    std::unordered_map<std::string, std::vector<std::string>> dir_files_;
};

}  // namespace blhost
