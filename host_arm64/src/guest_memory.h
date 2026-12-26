#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace blhost {

class GuestMemory {
public:
    static constexpr size_t kPageBits = 12;
    static constexpr size_t kPageSize = 1u << kPageBits;  // 4096
    static constexpr size_t kPageMask = kPageSize - 1;
    static constexpr size_t kNumPages = 1u << (32 - kPageBits);  // 1,048,576

    // 32-bit guest virtual address layout (0x00000000..0x50000000 contiguous arena = 1.25 GiB)
    static constexpr size_t kArenaReserveSize = 0x50000000u;

    static constexpr uint32_t kThunkRegionBase = 0x00100000u;
    static constexpr uint32_t kThunkRegionSize = 0x00100000u;  // 1 MiB (131,072 slots * 8 bytes)

    static constexpr uint32_t kRuntimeRegionBase = 0x00200000u;
    static constexpr uint32_t kRuntimeRegionSize = 0x00010000u;  // 64 KiB
    static constexpr uint32_t kReturnSentinelAddr = 0x00200000u;
    static constexpr uint32_t kMainTlsAddr = 0x00201000u;
    static constexpr uint32_t kMainErrnoAddr = 0x00201800u;
    static constexpr uint32_t kStackCanary = 0xDEADBEEFu;

    // Bionic global data symbols, JNI vtables & ANativeActivity32 (0x00210000..0x00260000)
    static constexpr uint32_t kBionicDataBase = 0x00210000u;
    static constexpr uint32_t kBionicDataSize = 0x00010000u;  // 64 KiB
    static constexpr uint32_t kStackChkGuardAddr = 0x00210000u;
    static constexpr uint32_t kPageSizeAddr = 0x00210010u;       // Bionic unsigned int __page_size = 4096
    static constexpr uint32_t kSfArrayAddr = 0x00210100u;       // __sF[3], 84 bytes each
    static constexpr uint32_t kSfEntrySize = 84u;
    static constexpr uint32_t kCtypeTableAddr = 0x00210400u;    // _ctype_ ptr + table
    static constexpr uint32_t kTolowerTableAddr = 0x00210800u;  // _tolower_tab_ ptr + table
    static constexpr uint32_t kToupperTableAddr = 0x00210C00u;  // _toupper_tab_ ptr + table
    static constexpr uint32_t kSoinfoBase = 0x00212000u;        // Guest Bionic soinfo structs (512B each)

    static constexpr uint32_t kJniRegionBase = 0x00220000u;
    static constexpr uint32_t kJniRegionSize = 0x00020000u;  // 128 KiB for JavaVM32 + JNIEnv32

    static constexpr uint32_t kActivityRegionBase = 0x00240000u;
    static constexpr uint32_t kActivityRegionSize = 0x00020000u;  // 128 KiB for ANativeActivity32 + paths

    static constexpr uint32_t kMmapRegionBase = 0x01000000u;
    static constexpr uint32_t kMmapRegionLimit = 0x0C000000u;  // 176 MiB for guest mmap()

    // Worker thread pool: 0x0C000000..0x0FE00000 (60 slots x 1 MiB each, recycled on exit)
    static constexpr uint32_t kThreadPoolBase = 0x0C000000u;
    static constexpr uint32_t kThreadSlotSize = 0x00100000u;  // 1 MiB per thread
    static constexpr size_t kMaxWorkerThreads = 60;

    static constexpr uint32_t kMainStackBase = 0x0FE00000u;
    static constexpr uint32_t kMainStackSize = 0x00200000u;  // 2 MiB
    static constexpr uint32_t kMainStackTop = kMainStackBase + kMainStackSize - 16u;

    static constexpr uint32_t kElfArenaBase = 0x10000000u;
    static constexpr uint32_t kElfArenaLimit = 0x18000000u;  // 128 MiB for ELF32 modules

    static constexpr uint32_t kHeapBase = 0x20000000u;
    static constexpr uint32_t kHeapMaxSize = 0x20000000u;  // 512 MiB O(1) binned guest heap

    static constexpr uint32_t kKuserPageAddr = 0xFFFF0000u;    // ARM32 Linux kernel kuser helpers

    static constexpr uint32_t kSvcKuserCmpxchg64 = 0x00FFFFFDu;
    static constexpr uint32_t kSvcReturnToHost = 0x00FFFFFEu;

    struct ThreadRegion {
        uint32_t tls_addr = 0;
        uint32_t errno_addr = 0;
        uint32_t stack_top = 0;
        size_t slot_index = 0;
        bool valid = false;
    };

    GuestMemory();
    ~GuestMemory();

    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;

    // Allocates and maps [vaddr, vaddr + size) (page-aligned internally).
    bool MapRegion(uint32_t vaddr, size_t size);
    bool IsMapped(uint32_t vaddr) const;
    bool IsContiguousArena() const { return arena_base_ != nullptr; }

    // Allocates / recycles a 1 MiB stack + Bionic TLS block for a guest pthread.
    ThreadRegion AllocThreadRegion();
    void FreeThreadRegion(size_t slot_index);

    // Allocates a page-aligned guest address in the ELF module arena (64 KiB aligned).
    uint32_t AllocElfRange(size_t size);

    // Allocates anonymous pages in the guest mmap region (for guest mmap() calls).
    uint32_t GuestMmap(uint32_t addr_hint, size_t length);
    void GuestMunmap(uint32_t addr, size_t length);

    // Guest heap allocator (returns 32-bit guest addresses in kHeapBase..kHeapBase+kHeapMaxSize).
    uint32_t GuestMalloc(size_t size, size_t alignment = 8);
    uint32_t GuestCalloc(size_t nmemb, size_t size);
    uint32_t GuestRealloc(uint32_t ptr, size_t new_size);
    void GuestFree(uint32_t ptr);
    size_t GuestAllocSize(uint32_t ptr) const;

    // Direct host pointer lookup (returns nullptr if unmapped).
    uint8_t* GuestToHost(uint32_t vaddr);
    const uint8_t* GuestToHost(uint32_t vaddr) const;

    // Safe byte/integer/string accessors crossing page boundaries.
    bool ReadBytes(uint32_t vaddr, void* dst, size_t size) const;
    bool WriteBytes(uint32_t vaddr, const void* src, size_t size);
    std::string ReadCString(uint32_t vaddr, size_t max_len = 4096) const;
    uint32_t WriteCStringToHeap(const std::string& s);

    uint8_t Read8(uint32_t vaddr) const;
    uint16_t Read16(uint32_t vaddr) const;
    uint32_t Read32(uint32_t vaddr) const;
    uint64_t Read64(uint32_t vaddr) const;

    void Write8(uint32_t vaddr, uint8_t val);
    void Write16(uint32_t vaddr, uint16_t val);
    void Write32(uint32_t vaddr, uint32_t val);
    void Write64(uint32_t vaddr, uint64_t val);

    // Atomic CAS helpers for ARM LDREX/STREX exclusive operations.
    bool CompareExchange8(uint32_t vaddr, uint8_t expected, uint8_t desired);
    bool CompareExchange16(uint32_t vaddr, uint16_t expected, uint16_t desired);
    bool CompareExchange32(uint32_t vaddr, uint32_t expected, uint32_t desired);
    bool CompareExchange64(uint32_t vaddr, uint64_t expected, uint64_t desired);

    std::array<uint8_t*, kNumPages>& PageTable() { return *page_table_; }

    size_t MappedBytes() const { return total_mapped_bytes_; }

private:
    struct MmapChunk {
        void* host_ptr = nullptr;
        size_t size = 0;
        uint32_t guest_base = 0;
    };

    struct FreeBlock {
        uint32_t addr = 0;
        size_t size = 0;
    };

    static constexpr size_t kNumHeapBins = 32;
    static size_t SizeToBin(size_t sz);

    void InitBionicDataTables();
    void InitTlsBlock(uint32_t tls_addr, uint32_t thread_id_val);

    size_t host_page_size_ = kPageSize;
    uint8_t* arena_base_ = nullptr;
    std::unique_ptr<std::array<uint8_t*, kNumPages>> page_table_;
    std::vector<MmapChunk> chunks_;
    mutable std::mutex mem_mutex_;
    size_t total_mapped_bytes_ = 0;

    // O(1) binned heap state
    uint32_t heap_cursor_ = kHeapBase;
    uint32_t heap_mapped_end_ = kHeapBase;
    std::unordered_map<uint32_t, size_t> alloc_sizes_;
    std::array<std::vector<FreeBlock>, kNumHeapBins> free_bins_;

    // Arena & thread pool cursors
    uint32_t elf_cursor_ = kElfArenaBase;
    uint32_t mmap_cursor_ = kMmapRegionBase;
    size_t next_thread_slot_ = 0;
    std::vector<size_t> free_thread_slots_;

    bool EnsureHeapMapped(uint32_t end_addr);
    bool MapRegionLocked(uint32_t vaddr, size_t size);
};

}  // namespace blhost
