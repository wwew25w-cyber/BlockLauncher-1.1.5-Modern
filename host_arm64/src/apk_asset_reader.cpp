#include "apk_asset_reader.h"
#include "bl_log.h"

#include <algorithm>
#include <cstring>
#include <zlib.h>

namespace blhost {

namespace {

inline uint16_t Rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t Rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

}  // namespace

ApkAssetReader::~ApkAssetReader() {
    Close();
}

void ApkAssetReader::Close() {
    std::lock_guard<std::mutex> lk(io_mutex_);
    if (fp_) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
    entries_.clear();
    dir_files_.clear();
}

std::string ApkAssetReader::NormalizePath(const std::string& p) {
    std::string s = p;
    std::replace(s.begin(), s.end(), '\\', '/');
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    while (s.size() >= 2 && s[0] == '.' && s[1] == '/') s.erase(0, 2);
    while (!s.empty() && s.back() == '/') s.pop_back();
    if (s.rfind("assets/", 0) == 0) {
        s.erase(0, 7);
    }
    return s;
}

bool ApkAssetReader::OpenApk(const std::string& apk_path) {
    Close();
    if (apk_path.empty()) return false;

    std::lock_guard<std::mutex> lk(io_mutex_);
    fp_ = std::fopen(apk_path.c_str(), "rb");
    if (!fp_) {
        LogError("ApkAssetReader: failed to open %s", apk_path.c_str());
        return false;
    }

    if (fseeko(fp_, 0, SEEK_END) != 0) {
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }
    off_t file_size = ftello(fp_);
    if (file_size < 22) {
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    // Locate End of Central Directory (EOCD, signature 0x06054b50) in trailing 66 KiB
    size_t tail_len = static_cast<size_t>(std::min<off_t>(file_size, 65536 + 22));
    std::vector<uint8_t> tail(tail_len);
    fseeko(fp_, file_size - static_cast<off_t>(tail_len), SEEK_SET);
    if (std::fread(tail.data(), 1, tail_len, fp_) != tail_len) {
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    int eocd_pos = -1;
    for (int i = static_cast<int>(tail_len) - 22; i >= 0; --i) {
        if (Rd32(tail.data() + i) == 0x06054b50u) {
            eocd_pos = i;
            break;
        }
    }
    if (eocd_pos < 0) {
        LogError("ApkAssetReader: EOCD signature not found in %s", apk_path.c_str());
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    uint32_t cd_size = Rd32(tail.data() + eocd_pos + 12);
    uint32_t cd_offset = Rd32(tail.data() + eocd_pos + 16);
    if (static_cast<uint64_t>(cd_offset) + cd_size > static_cast<uint64_t>(file_size)) {
        LogError("ApkAssetReader: invalid central directory bounds");
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    std::vector<uint8_t> cd(cd_size);
    fseeko(fp_, static_cast<off_t>(cd_offset), SEEK_SET);
    if (std::fread(cd.data(), 1, cd_size, fp_) != cd_size) {
        std::fclose(fp_);
        fp_ = nullptr;
        return false;
    }

    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        if (Rd32(cd.data() + pos) != 0x02014b50u) break;
        uint16_t method = Rd16(cd.data() + pos + 10);
        uint32_t comp_size = Rd32(cd.data() + pos + 20);
        uint32_t uncomp_size = Rd32(cd.data() + pos + 24);
        uint16_t name_len = Rd16(cd.data() + pos + 28);
        uint16_t extra_len = Rd16(cd.data() + pos + 30);
        uint16_t comment_len = Rd16(cd.data() + pos + 32);
        uint32_t local_off = Rd32(cd.data() + pos + 42);

        if (pos + 46 + name_len > cd.size()) break;
        std::string name(reinterpret_cast<const char*>(cd.data() + pos + 46), name_len);
        pos += 46 + name_len + extra_len + comment_len;

        if (name.rfind("assets/", 0) == 0 && !name.empty() && name.back() != '/') {
            std::string rel = name.substr(7);
            entries_[rel] = ZipEntry{local_off, comp_size, uncomp_size, method};

            size_t slash = rel.rfind('/');
            std::string dir = (slash == std::string::npos) ? "" : rel.substr(0, slash);
            std::string fname = (slash == std::string::npos) ? rel : rel.substr(slash + 1);
            dir_files_[dir].push_back(fname);
        }
    }

    LogInfo("ApkAssetReader: indexed %zu assets from %s", entries_.size(), apk_path.c_str());
    return !entries_.empty();
}

bool ApkAssetReader::HasAsset(const std::string& asset_path) const {
    std::string norm = NormalizePath(asset_path);
    return entries_.find(norm) != entries_.end();
}

bool ApkAssetReader::ReadAsset(const std::string& asset_path, std::vector<uint8_t>& out) const {
    std::string norm = NormalizePath(asset_path);
    auto it = entries_.find(norm);
    if (it == entries_.end()) return false;
    const ZipEntry& e = it->second;

    std::vector<uint8_t> comp_buf(e.comp_size);
    {
        std::lock_guard<std::mutex> lk(io_mutex_);
        if (!fp_) return false;
        uint8_t lfh[30];
        if (fseeko(fp_, static_cast<off_t>(e.local_header_offset), SEEK_SET) != 0) return false;
        if (std::fread(lfh, 1, 30, fp_) != 30) return false;
        if (Rd32(lfh) != 0x04034b50u) return false;
        uint16_t name_len = Rd16(lfh + 26);
        uint16_t extra_len = Rd16(lfh + 28);
        off_t data_off = static_cast<off_t>(e.local_header_offset) + 30 + name_len + extra_len;
        if (fseeko(fp_, data_off, SEEK_SET) != 0) return false;
        if (e.comp_size > 0 && std::fread(comp_buf.data(), 1, e.comp_size, fp_) != e.comp_size) {
            return false;
        }
    }

    if (e.method == 0) {
        out = std::move(comp_buf);
        return true;
    }

    if (e.method == 8) {
        out.resize(e.uncomp_size);
        if (e.uncomp_size == 0) return true;
        z_stream zs{};
        zs.next_in = comp_buf.data();
        zs.avail_in = static_cast<uInt>(comp_buf.size());
        zs.next_out = out.data();
        zs.avail_out = static_cast<uInt>(out.size());
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            return false;
        }
        int ret = inflate(&zs, Z_FINISH);
        inflateEnd(&zs);
        if (ret != Z_STREAM_END && ret != Z_OK) {
            LogWarn("ApkAssetReader: inflate failed (%d) for '%s'", ret, norm.c_str());
            return false;
        }
        out.resize(zs.total_out);
        return true;
    }

    LogWarn("ApkAssetReader: unsupported ZIP method %u for '%s'", e.method, norm.c_str());
    return false;
}

std::vector<std::string> ApkAssetReader::ListDir(const std::string& dir_path) const {
    std::string norm = NormalizePath(dir_path);
    auto it = dir_files_.find(norm);
    if (it != dir_files_.end()) {
        return it->second;
    }
    return {};
}

}  // namespace blhost
