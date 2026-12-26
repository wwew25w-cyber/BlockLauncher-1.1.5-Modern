#include "guest_memory.h"
#include "bl_log.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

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

    long sys_page = sysconf(_SC_PAGESIZE);
    if (sys_page >= static_cast<long>(kPageSize) &&
        (static_cast<size_t>(sys_page) & (static_cast<size_t>(sys_page) - 1u)) == 0) {
        host_page_size_ = static_cast<size_t>(sys_page);
    } else {
        host_page_size_ = kPageSize;
    }

    // Reserve a single contiguous 1.25 GiB virtual arena so every multi-page guest buffer
    // (GLESv2 textures, VBOs, client vertex arrays, AAsset_getBuffer) is contiguous in host RAM!
    void* arena = mmap(nullptr, kArenaReserveSize, PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (arena != MAP_FAILED) {
        arena_base_ = static_cast<uint8_t*>(arena);
        LogInfo("Reserved contiguous 1.25 GiB guest arena at %p (host page=%zu B)", arena, host_page_size_);
    } else {
        LogWarn("Contiguous arena reserve failed (%s), falling back to chunked mmap (host page=%zu B)",
                strerror(errno), host_page_size_);
    }

    // Map runtime control region (return sentinel + Bionic TLS + errno)
    MapRegion(kRuntimeRegionBase, kRuntimeRegionSize);
    Write32(kReturnSentinelAddr, 0xEF000000u | (kSvcReturnToHost & 0x00FFFFFFu));

    InitTlsBlock(kMainTlsAddr, kMainTlsAddr + 0x400u);
    Write32(kMainErrnoAddr, 0);

    // Map Bionic global data tables (__stack_chk_guard, __sF, _ctype_, _tolower_tab_, _toupper_tab_)
    MapRegion(kBionicDataBase, kBionicDataSize);
    InitBionicDataTables();

    // Map JNI 32-bit vtable region & ANativeActivity32 region
    MapRegion(kJniRegionBase, kJniRegionSize);
    MapRegion(kActivityRegionBase, kActivityRegionSize);

    // Map initial 128 KiB of Thunk trampoline region
    MapRegion(kThunkRegionBase, 0x20000u);

    // Map main thread stack (2 MiB)
    MapRegion(kMainStackBase, kMainStackSize);

    // Map ARM32 Linux kernel kuser helper vector page at 0xFFFF0000 (used by LevelDB / old GCC atomics)
    if (MapRegion(kKuserPageAddr, kPageSize)) {
        // 0xFFFF0F60: __kuser_cmpxchg64 -> svc #kSvcKuserCmpxchg64; bx lr
        Write32(0xFFFF0F60u, 0xEF000000u | (kSvcKuserCmpxchg64 & 0x00FFFFFFu));
        Write32(0xFFFF0F64u, 0xE12FFF1Eu);
        // 0xFFFF0FA0: __kuser_memory_barrier -> dmb sy; bx lr
        Write32(0xFFFF0FA0u, 0xF57FF05Fu);
        Write32(0xFFFF0FA4u, 0xE12FFF1Eu);
        // 0xFFFF0FC0: __kuser_cmpxchg (official Linux ARMv7 8-instruction implementation)
        Write32(0xFFFF0FC0u, 0xE1923F9Fu);  // ldrex   r3, [r2]
        Write32(0xFFFF0FC4u, 0xE0533000u);  // subs    r3, r3, r0
        Write32(0xFFFF0FC8u, 0x01823F91u);  // strexeq r3, r1, [r2]
        Write32(0xFFFF0FCCu, 0x03330001u);  // teqeq   r3, #1
        Write32(0xFFFF0FD0u, 0x0AFFFFFAu);  // beq     0xFFFF0FC0
        Write32(0xFFFF0FD4u, 0xF57FF05Fu);  // dmb     sy
        Write32(0xFFFF0FD8u, 0xE2730000u);  // rsbs    r0, r3, #0
        Write32(0xFFFF0FDCu, 0xE12FFF1Eu);  // bx      lr
        // 0xFFFF0FE0: __kuser_get_tls -> mrc p15, 0, r0, c13, c0, 3; bx lr
        Write32(0xFFFF0FE0u, 0xEE1D0F70u);
        Write32(0xFFFF0FE4u, 0xE12FFF1Eu);
        // 0xFFFF0FFC: __kuser_helper_version = 5
        Write32(0xFFFF0FFCu, 5u);
    }
}

GuestMemory::~GuestMemory() {
    std::lock_guard<std::mutex> lock(mem_mutex_);
    for (const auto& c : chunks_) {
        if (c.host_ptr && c.host_ptr != MAP_FAILED) {
            munmap(c.host_ptr, c.size);
        }
    }
    chunks_.clear();
    if (arena_base_) {
        munmap(arena_base_, kArenaReserveSize);
        arena_base_ = nullptr;
    }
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
    // 1. __stack_chk_guard & __page_size
    Write32(kStackChkGuardAddr, kStackCanary);
    Write32(kPageSizeAddr, kPageSize);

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
    size_t idx = 0;
    if (!free_thread_slots_.empty()) {
        idx = free_thread_slots_.back();
        free_thread_slots_.pop_back();
    } else {
        if (next_thread_slot_ >= kMaxWorkerThreads) {
            LogError("Worker thread stack pool exhausted (max=%zu)", kMaxWorkerThreads);
            return tr;
        }
        idx = next_thread_slot_++;
    }
    uint32_t base = kThreadPoolBase + static_cast<uint32_t>(idx) * kThreadSlotSize;
    if (!MapRegionLocked(base, kThreadSlotSize)) {
        free_thread_slots_.push_back(idx);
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

void GuestMemory::FreeThreadRegion(size_t slot_index) {
    if (slot_index >= kMaxWorkerThreads) return;
    std::lock_guard<std::mutex> lock(mem_mutex_);
    free_thread_slots_.push_back(slot_index);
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
        uint64_t run_guest_start = static_cast<uint64_t>(run_start) << kPageBits;

        uint8_t* base = nullptr;
        if (arena_base_ != nullptr && run_guest_start + run_bytes <= kArenaReserveSize) {
            base = arena_base_ + run_guest_start;
            const uintptr_t raw_start = reinterpret_cast<uintptr_t>(base);
            const uintptr_t prot_start = raw_start & ~(host_page_size_ - 1u);
            const uintptr_t raw_end = raw_start + run_bytes;
            const uintptr_t prot_end = (raw_end + host_page_size_ - 1u) & ~(host_page_size_ - 1u);
            if (mprotect(reinterpret_cast<void*>(prot_start), prot_end - prot_start,
                         PROT_READ | PROT_WRITE) != 0) {
                LogError("mprotect failed for guest 0x%08x (%zu bytes, host_page=%zu): %s",
                         static_cast<uint32_t>(run_guest_start), run_bytes, host_page_size_,
                         strerror(errno));
                return false;
            }
        } else {
            const size_t alloc_bytes = AlignUpSize(run_bytes, host_page_size_);
            void* host = mmap(nullptr, alloc_bytes, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (host == MAP_FAILED) {
                LogError("mmap failed for guest 0x%08x (%zu bytes): %s",
                         static_cast<uint32_t>(run_guest_start), alloc_bytes, strerror(errno));
                return false;
            }
            base = static_cast<uint8_t*>(host);
            chunks_.push_back(MmapChunk{host, alloc_bytes, static_cast<uint32_t>(run_guest_start)});
        }

        for (uint32_t i = 0; i < run_pages; ++i) {
            (*page_table_)[run_start + i] = base + static_cast<size_t>(i) * kPageSize;
        }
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

size_t GuestMemory::SizeToBin(size_t sz) {
    if (sz <= 8) return 0;
    size_t bin = 0;
    size_t v = sz - 1;
    while (v >>= 1) {
        bin++;
    }
    // sz=9..16 -> bin=3 -> map cleanly into 0..31
    if (bin >= kNumHeapBins) return kNumHeapBins - 1;
    return bin;
}

bool GuestMemory::EnsureHeapMapped(uint32_t end_addr) {
    if (end_addr <= heap_mapped_end_) return true;
    uint32_t new_end = AlignUp32(end_addr, 0x100000u);  // 1 MiB growth granularity
    if (new_end > kHeapBase + kHeapMaxSize) {
        new_end = kHeapBase + kHeapMaxSize;
        if (end_addr > new_end) {
            LogError("Guest heap OOM! requested end=0x%08x", end_addr);
            return false;
        }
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

    // O(1) segregated bin lookup (check exact bin and next 2 larger bins)
    size_t start_bin = SizeToBin(alloc_sz);
    for (size_t b = start_bin; b < kNumHeapBins; ++b) {
        auto& vec = free_bins_[b];
        if (vec.empty()) continue;
        // Scan up to last 8 entries in bin for O(1) amortized reuse
        size_t limit = vec.size() > 8 ? vec.size() - 8 : 0;
        for (size_t idx = vec.size(); idx > limit; --idx) {
            size_t i = idx - 1;
            if (vec[i].size >= alloc_sz && (vec[i].addr % alignment) == 0) {
                uint32_t addr = vec[i].addr;
                size_t bsize = vec[i].size;
                vec[i] = vec.back();
                vec.pop_back();
                // Split excess tail if big enough to reuse
                if (bsize >= alloc_sz + 64 && bsize >= alloc_sz * 2) {
                    uint32_t rem_addr = addr + static_cast<uint32_t>(alloc_sz);
                    size_t rem_sz = bsize - alloc_sz;
                    free_bins_[SizeToBin(rem_sz)].push_back(FreeBlock{rem_addr, rem_sz});
                    bsize = alloc_sz;
                }
                alloc_sizes_[addr] = bsize;
                return addr;
            }
        }
        // Only try one larger non-empty bin to avoid fragmenting giant blocks
        if (b > start_bin + 2) break;
    }

    uint32_t addr = AlignUp32(heap_cursor_, static_cast<uint32_t>(alignment));
    uint64_t end = static_cast<uint64_t>(addr) + alloc_sz;
    if (end > kHeapBase + kHeapMaxSize) {
        LogError("GuestMalloc OOM: size=%zu (cursor=0x%08x)", size, heap_cursor_);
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
        if (arena_base_ && static_cast<uint64_t>(ptr) + total <= kArenaReserveSize) {
            std::memset(arena_base_ + ptr, 0, static_cast<size_t>(total));
        } else {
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
        if (arena_base_ && static_cast<uint64_t>(ptr) + old_size <= kArenaReserveSize &&
            static_cast<uint64_t>(new_ptr) + old_size <= kArenaReserveSize) {
            std::memcpy(arena_base_ + new_ptr, arena_base_ + ptr, old_size);
        } else {
            std::vector<uint8_t> tmp(old_size);
            ReadBytes(ptr, tmp.data(), old_size);
            WriteBytes(new_ptr, tmp.data(), old_size);
        }
    }
    GuestFree(ptr);
    return new_ptr;
}

void GuestMemory::GuestFree(uint32_t ptr) {
    if (ptr == 0) return;
    std::lock_guard<std::mutex> lock(mem_mutex_);
    auto it = alloc_sizes_.find(ptr);
    if (it != alloc_sizes_.end()) {
        size_t sz = it->second;
        alloc_sizes_.erase(it);
        // Fast path: roll back bump cursor if freeing the top-most block
        if (ptr + sz == heap_cursor_) {
            heap_cursor_ = ptr;
            return;
        }
        free_bins_[SizeToBin(sz)].push_back(FreeBlock{ptr, sz});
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
