#include "guest_memory.h"
#include "bl_log.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <sys/mman.h>

namespace blhost {

namespace {

inline uint32_t AlignUp32(uint32_t v, uint32_t align) {
    return (v + align - 1u) & ~(align - 1u);
}

inline size_t AlignUpSize(size_t v, size_t align) {
    return (v + align - 1u) & ~(align - 1u);
}

}  // namespace

GuestMemory::GuestMemory()
    : page_table_(std::make_unique<std::array<uint8_t*, kNumPages>>()) {
    page_table_->fill(nullptr);

    // Map runtime control region (return sentinel + Bionic TLS + errno)
    MapRegion(kRuntimeRegionBase, kRuntimeRegionSize);
    Write32(kReturnSentinelAddr, 0xEF000000u | (kSvcReturnToHost & 0x00FFFFFFu));

    InitTlsBlock(kMainTlsAddr, kMainTlsAddr + 0x400u);
    Write32(kMainErrnoAddr, 0);

    // Map Bionic global data tables (__stack_chk_guard, __sF, _ctype_, _tolower_tab_, _toupper_tab_)
    MapRegion(kBionicDataBase, kBionicDataSize);
    InitBionicDataTables();

    // Map JNI 32-bit vtable region
    MapRegion(kJniRegionBase, kJniRegionSize);

    // Map initial 128 KiB of Thunk trampoline region
    MapRegion(kThunkRegionBase, 0x20000u);

    // Map main thread stack (2 MiB)
    MapRegion(kMainStackBase, kMainStackSize);
}

GuestMemory::~GuestMemory() {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    for (const auto& c : chunks_) {
        if (c.host_ptr && c.host_ptr != MAP_FAILED) {
            munmap(c.host_ptr, c.size);
        }
    }
    chunks_.clear();
}

void GuestMemory::InitTlsBlock(uint32_t tls_addr, uint32_t thread_id_val) {
    Write32(tls_addr + 0, tls_addr);       // TLS_SLOT_SELF
    Write32(tls_addr + 4, thread_id_val);  // TLS_SLOT_THREAD_ID
    Write32(tls_addr + 8, 0);              // TLS_SLOT_ERRNO
    Write32(tls_addr + 12, 0);
    Write32(tls_addr + 16, 0);
    Write32(tls_addr + 20, kStackCanary);  // TLS_SLOT_STACK_GUARD
}

void GuestMemory::InitBionicDataTables() {
    // 1. __stack_chk_guard (uintptr_t variable)
    Write32(kStackChkGuardAddr, kStackCanary);

    // 2. __sF[3] (array of 3 Bionic struct __sFILE, 84 bytes each; short _file is at offset +14)
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t base = kSfArrayAddr + i * kSfEntrySize;
        Write16(base + 12, 0);                        // _flags
        Write16(base + 14, static_cast<uint16_t>(i)); // _file (0=stdin, 1=stdout, 2=stderr)
    }

    // 3. _ctype_ is `extern const char *_ctype_;` in Android Bionic!
    // Store 4-byte pointer at kCtypeTableAddr pointing to 257-byte table at kCtypeTableAddr + 0x100
    const uint32_t ctype_data_addr = kCtypeTableAddr + 0x100u;
    uint8_t ctype_tab[257] = {0};
    for (int c = 0; c < 256; ++c) {
        uint8_t flags = 0;
        if (c >= 'A' && c <= 'Z') flags |= 0x01;
        if (c >= 'a' && c <= 'z') flags |= 0x02;
        if (c >= '0' && c <= '9') flags |= 0x04;
        if (c == ' ' || (c >= '\t' && c <= '\r')) flags |= 0x08;
        if (std::ispunct(c)) flags |= 0x10;
        if (std::iscntrl(c)) flags |= 0x20;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) flags |= 0x40;
        if (c == ' ') flags |= 0x80;
        ctype_tab[c + 1] = flags;
    }
    WriteBytes(ctype_data_addr, ctype_tab, sizeof(ctype_tab));
    Write32(kCtypeTableAddr, ctype_data_addr);

    // 4. _tolower_tab_ and _toupper_tab_ are `extern const short *` pointers in Android Bionic!
    const uint32_t tolower_data_addr = kTolowerTableAddr + 0x100u;
    const uint32_t toupper_data_addr = kToupperTableAddr + 0x100u;
    int16_t tolower_tab[257];
    int16_t toupper_tab[257];
    tolower_tab[0] = -1;
    toupper_tab[0] = -1;
    for (int c = 0; c < 256; ++c) {
        tolower_tab[c + 1] = static_cast<int16_t>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
        toupper_tab[c + 1] = static_cast<int16_t>((c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c);
    }
    WriteBytes(tolower_data_addr, tolower_tab, sizeof(tolower_tab));
    Write32(kTolowerTableAddr, tolower_data_addr);
    WriteBytes(toupper_data_addr, toupper_tab, sizeof(toupper_tab));
    Write32(kToupperTableAddr, toupper_data_addr);
}

GuestMemory::ThreadRegion GuestMemory::AllocThreadRegion() {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    ThreadRegion tr{};
    if (next_thread_slot_ >= kMaxWorkerThreads) {
        LogError("Worker thread stack pool exhausted (max=%zu)", kMaxWorkerThreads);
        return tr;
    }
    size_t idx = next_thread_slot_++;
    uint32_t base = kThreadPoolBase + static_cast<uint32_t>(idx) * kThreadSlotSize;
    if (!MapRegionLocked(base, kThreadSlotSize)) {
        return tr;
    }
    tr.slot_index = idx;
    tr.tls_addr = base;
    tr.errno_addr = base + 0x800u;
    tr.stack_top = base + kThreadSlotSize - 16u;
    tr.valid = true;
    InitTlsBlock(tr.tls_addr, tr.tls_addr + 0x400u);
    Write32(tr.errno_addr, 0);
    return tr;
}

bool GuestMemory::MapRegionLocked(uint32_t vaddr, size_t size) {
    if (size == 0) return true;
    const uint32_t start_page = vaddr >> kPageBits;
    const uint64_t end_addr = static_cast<uint64_t>(vaddr) + size;
    if (end_addr > 0x100000000ULL) {
        LogError("MapRegion overflow: vaddr=0x%08x size=%zu", vaddr, size);
        return false;
    }
    const uint32_t end_page = static_cast<uint32_t>((end_addr + kPageMask) >> kPageBits);

    uint32_t p = start_page;
    while (p < end_page) {
        while (p < end_page && (*page_table_)[p] != nullptr) {
            ++p;
        }
        if (p >= end_page) break;

        uint32_t run_start = p;
        while (p < end_page && (*page_table_)[p] == nullptr) {
            ++p;
        }
        uint32_t run_pages = p - run_start;
        size_t run_bytes = static_cast<size_t>(run_pages) * kPageSize;

        void* host = mmap(nullptr, run_bytes, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (host == MAP_FAILED) {
            LogError("mmap failed for guest 0x%08x (%zu bytes): %s",
                     run_start << kPageBits, run_bytes, strerror(errno));
            return false;
        }

        auto* base = static_cast<uint8_t*>(host);
        for (uint32_t i = 0; i < run_pages; ++i) {
            (*page_table_)[run_start + i] = base + static_cast<size_t>(i) * kPageSize;
        }
        chunks_.push_back(MmapChunk{host, run_bytes, run_start << kPageBits});
        total_mapped_bytes_ += run_bytes;
    }
    return true;
}

bool GuestMemory::MapRegion(uint32_t vaddr, size_t size) {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    return MapRegionLocked(vaddr, size);
}

bool GuestMemory::IsMapped(uint32_t vaddr) const {
    return (*page_table_)[vaddr >> kPageBits] != nullptr;
}

uint32_t GuestMemory::AllocElfRange(size_t size) {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    uint32_t aligned = AlignUp32(static_cast<uint32_t>(size), 0x10000u);
    if (static_cast<uint64_t>(elf_cursor_) + aligned > kElfArenaLimit) {
        LogError("ELF arena exhausted! cursor=0x%08x req=0x%x", elf_cursor_, aligned);
        return 0;
    }
    uint32_t base = elf_cursor_;
    elf_cursor_ += aligned;
    return base;
}

uint32_t GuestMemory::GuestMmap(uint32_t addr_hint, size_t length) {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    size_t aligned = AlignUpSize(length == 0 ? kPageSize : length, kPageSize);
    uint32_t target = 0;
    if (addr_hint != 0 && (addr_hint & kPageMask) == 0 && addr_hint >= kMmapRegionBase &&
        static_cast<uint64_t>(addr_hint) + aligned <= kMmapRegionLimit) {
        bool free = true;
        uint32_t p0 = addr_hint >> kPageBits;
        uint32_t p1 = static_cast<uint32_t>((addr_hint + aligned) >> kPageBits);
        for (uint32_t p = p0; p < p1; ++p) {
            if ((*page_table_)[p] != nullptr) {
                free = false;
                break;
            }
        }
        if (free) target = addr_hint;
    }
    if (target == 0) {
        if (static_cast<uint64_t>(mmap_cursor_) + aligned > kMmapRegionLimit) {
            return 0xFFFFFFFFu;  // MAP_FAILED
        }
        target = mmap_cursor_;
        mmap_cursor_ += static_cast<uint32_t>(aligned);
    }
    if (!MapRegionLocked(target, aligned)) {
        return 0xFFFFFFFFu;
    }
    return target;
}

void GuestMemory::GuestMunmap(uint32_t /*addr*/, size_t /*length*/) {}

bool GuestMemory::EnsureHeapMapped(uint32_t end_addr) {
    if (end_addr <= heap_mapped_end_) return true;
    uint32_t new_end = AlignUp32(end_addr, 0x10000u);
    if (new_end > kHeapBase + kHeapMaxSize) {
        LogError("Guest heap OOM! requested end=0x%08x", end_addr);
        return false;
    }
    if (!MapRegionLocked(heap_mapped_end_, new_end - heap_mapped_end_)) {
        return false;
    }
    heap_mapped_end_ = new_end;
    return true;
}

uint32_t GuestMemory::GuestMalloc(size_t size, size_t alignment) {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    if (size == 0) size = 8;
    if (alignment < 8) alignment = 8;
    size_t alloc_sz = AlignUpSize(size, 8);

    for (size_t i = 0; i < free_blocks_.size(); ++i) {
        if (free_blocks_[i].size >= alloc_sz && (free_blocks_[i].addr % alignment) == 0) {
            uint32_t addr = free_blocks_[i].addr;
            size_t bsize = free_blocks_[i].size;
            free_blocks_.erase(free_blocks_.begin() + static_cast<ptrdiff_t>(i));
            alloc_sizes_[addr] = bsize;
            return addr;
        }
    }

    uint32_t addr = AlignUp32(heap_cursor_, static_cast<uint32_t>(alignment));
    uint64_t end = static_cast<uint64_t>(addr) + alloc_sz;
    if (end > kHeapBase + kHeapMaxSize) {
        LogError("GuestMalloc OOM: size=%zu", size);
        return 0;
    }
    if (!EnsureHeapMapped(static_cast<uint32_t>(end))) {
        return 0;
    }
    heap_cursor_ = static_cast<uint32_t>(end);
    alloc_sizes_[addr] = alloc_sz;
    return addr;
}

uint32_t GuestMemory::GuestCalloc(size_t nmemb, size_t size) {
    uint64_t total = static_cast<uint64_t>(nmemb) * static_cast<uint64_t>(size);
    if (total > kHeapMaxSize) return 0;
    uint32_t ptr = GuestMalloc(static_cast<size_t>(total), 8);
    if (ptr != 0 && total > 0) {
        std::vector<uint8_t> zeros(std::min<size_t>(total, 4096), 0);
        uint32_t cur = ptr;
        size_t rem = static_cast<size_t>(total);
        while (rem > 0) {
            size_t chunk = std::min(rem, zeros.size());
            WriteBytes(cur, zeros.data(), chunk);
            cur += static_cast<uint32_t>(chunk);
            rem -= chunk;
        }
    }
    return ptr;
}

uint32_t GuestMemory::GuestRealloc(uint32_t ptr, size_t new_size) {
    if (ptr == 0) return GuestMalloc(new_size);
    if (new_size == 0) {
        GuestFree(ptr);
        return 0;
    }
    size_t old_size = GuestAllocSize(ptr);
    if (old_size >= new_size) {
        return ptr;
    }
    uint32_t new_ptr = GuestMalloc(new_size);
    if (new_ptr == 0) return 0;
    if (old_size > 0) {
        std::vector<uint8_t> tmp(old_size);
        ReadBytes(ptr, tmp.data(), old_size);
        WriteBytes(new_ptr, tmp.data(), old_size);
    }
    GuestFree(ptr);
    return new_ptr;
}

void GuestMemory::GuestFree(uint32_t ptr) {
    if (ptr == 0) return;
    std::lock_guard<std::mutex> lock(mem_mutex_);
    auto it = alloc_sizes_.find(ptr);
    if (it != alloc_sizes_.end()) {
        free_blocks_.push_back(FreeBlock{ptr, it->second});
        alloc_sizes_.erase(it);
    }
}

size_t GuestMemory::GuestAllocSize(uint32_t ptr) const {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    auto it = alloc_sizes_.find(ptr);
    return it != alloc_sizes_.end() ? it->second : 0;
}

uint8_t* GuestMemory::GuestToHost(uint32_t vaddr) {
    uint8_t* page = (*page_table_)[vaddr >> kPageBits];
    return page ? (page + (vaddr & kPageMask)) : nullptr;
}

const uint8_t* GuestMemory::GuestToHost(uint32_t vaddr) const {
    const uint8_t* page = (*page_table_)[vaddr >> kPageBits];
    return page ? (page + (vaddr & kPageMask)) : nullptr;
}

bool GuestMemory::ReadBytes(uint32_t vaddr, void* dst, size_t size) const {
    auto* out = static_cast<uint8_t*>(dst);
    size_t offset = 0;
    while (offset < size) {
        uint32_t cur = vaddr + static_cast<uint32_t>(offset);
        const uint8_t* host = GuestToHost(cur);
        if (!host) return false;
        size_t page_rem = kPageSize - (cur & kPageMask);
        size_t chunk = std::min(size - offset, page_rem);
        std::memcpy(out + offset, host, chunk);
        offset += chunk;
    }
    return true;
}

bool GuestMemory::WriteBytes(uint32_t vaddr, const void* src, size_t size) {
    const auto* in = static_cast<const uint8_t*>(src);
    size_t offset = 0;
    while (offset < size) {
        uint32_t cur = vaddr + static_cast<uint32_t>(offset);
        uint8_t* host = GuestToHost(cur);
        if (!host) return false;
        size_t page_rem = kPageSize - (cur & kPageMask);
        size_t chunk = std::min(size - offset, page_rem);
        std::memcpy(host, in + offset, chunk);
        offset += chunk;
    }
    return true;
}

std::string GuestMemory::ReadCString(uint32_t vaddr, size_t max_len) const {
    if (vaddr == 0) return {};
    std::string s;
    for (size_t i = 0; i < max_len; ++i) {
        const uint8_t* p = GuestToHost(vaddr + static_cast<uint32_t>(i));
        if (!p || *p == 0) break;
        s.push_back(static_cast<char>(*p));
    }
    return s;
}

uint32_t GuestMemory::WriteCStringToHeap(const std::string& s) {
    uint32_t addr = GuestMalloc(s.size() + 1, 4);
    if (addr != 0) {
        WriteBytes(addr, s.c_str(), s.size() + 1);
    }
    return addr;
}

uint8_t GuestMemory::Read8(uint32_t vaddr) const {
    const uint8_t* p = GuestToHost(vaddr);
    return p ? *p : 0;
}

uint16_t GuestMemory::Read16(uint32_t vaddr) const {
    uint16_t v = 0;
    ReadBytes(vaddr, &v, sizeof(v));
    return v;
}

uint32_t GuestMemory::Read32(uint32_t vaddr) const {
    uint32_t v = 0;
    ReadBytes(vaddr, &v, sizeof(v));
    return v;
}

uint64_t GuestMemory::Read64(uint32_t vaddr) const {
    uint64_t v = 0;
    ReadBytes(vaddr, &v, sizeof(v));
    return v;
}

void GuestMemory::Write8(uint32_t vaddr, uint8_t val) {
    uint8_t* p = GuestToHost(vaddr);
    if (p) *p = val;
}

void GuestMemory::Write16(uint32_t vaddr, uint16_t val) {
    WriteBytes(vaddr, &val, sizeof(val));
}

void GuestMemory::Write32(uint32_t vaddr, uint32_t val) {
    WriteBytes(vaddr, &val, sizeof(val));
}

void GuestMemory::Write64(uint32_t vaddr, uint64_t val) {
    WriteBytes(vaddr, &val, sizeof(val));
}

bool GuestMemory::CompareExchange8(uint32_t vaddr, uint8_t expected, uint8_t desired) {
    uint8_t* p = GuestToHost(vaddr);
    if (!p) return false;
    return __atomic_compare_exchange_n(p, &expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

bool GuestMemory::CompareExchange16(uint32_t vaddr, uint16_t expected, uint16_t desired) {
    uint8_t* p = GuestToHost(vaddr);
    if (!p || (vaddr & 1u) != 0) return false;
    return __atomic_compare_exchange_n(reinterpret_cast<uint16_t*>(p), &expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

bool GuestMemory::CompareExchange32(uint32_t vaddr, uint32_t expected, uint32_t desired) {
    uint8_t* p = GuestToHost(vaddr);
    if (!p || (vaddr & 3u) != 0) return false;
    return __atomic_compare_exchange_n(reinterpret_cast<uint32_t*>(p), &expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

bool GuestMemory::CompareExchange64(uint32_t vaddr, uint64_t expected, uint64_t desired) {
    uint8_t* p = GuestToHost(vaddr);
    if (!p || (vaddr & 7u) != 0) return false;
    return __atomic_compare_exchange_n(reinterpret_cast<uint64_t*>(p), &expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

}  // namespace blhost
