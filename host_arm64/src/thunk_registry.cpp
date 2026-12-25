#include "thunk_registry.h"
#include "bl_log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <sys/time.h>
#include <unistd.h>

namespace blhost {

namespace {

inline float BitsToFloat(uint32_t u) {
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline uint32_t FloatToBits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

inline double RegsToDouble(uint32_t lo, uint32_t hi) {
    uint64_t u = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
    double d;
    std::memcpy(&d, &u, sizeof(d));
    return d;
}

inline void DoubleToRegs(double d, uint32_t& lo, uint32_t& hi) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof(u));
    lo = static_cast<uint32_t>(u & 0xFFFFFFFFu);
    hi = static_cast<uint32_t>(u >> 32);
}

inline uint32_t ReadStackArg(GuestCpu& cpu, uint32_t stack_index) {
    return cpu.Memory().Read32(cpu.Regs()[13] + stack_index * 4u);
}

}  // namespace

GuestVarArgs::GuestVarArgs(GuestCpu& cpu, uint32_t first_reg_index)
    : cpu_(cpu), from_va_list_(false), reg_idx_(first_reg_index), va_ptr_(0) {}

GuestVarArgs::GuestVarArgs(GuestCpu& cpu, uint32_t va_list_ptr, bool /*is_va*/)
    : cpu_(cpu), from_va_list_(true), reg_idx_(0), va_ptr_(va_list_ptr) {}

uint32_t GuestVarArgs::NextU32() {
    if (from_va_list_) {
        if (va_ptr_ == 0) return 0;
        uint32_t v = cpu_.Memory().Read32(va_ptr_);
        va_ptr_ += 4;
        return v;
    }
    if (reg_idx_ < 4) {
        return cpu_.Regs()[reg_idx_++];
    }
    uint32_t stack_off = (reg_idx_ - 4) * 4u;
    reg_idx_++;
    return cpu_.Memory().Read32(cpu_.Regs()[13] + stack_off);
}

uint64_t GuestVarArgs::NextU64() {
    if (from_va_list_) {
        if ((va_ptr_ & 7u) != 0) va_ptr_ = (va_ptr_ + 7u) & ~7u;
    } else if ((reg_idx_ & 1u) != 0) {
        reg_idx_++;
    }
    uint32_t lo = NextU32();
    uint32_t hi = NextU32();
    return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
}

double GuestVarArgs::NextDouble() {
    uint64_t u = NextU64();
    double d;
    std::memcpy(&d, &u, sizeof(d));
    return d;
}

std::string FormatGuestPrintf(GuestMemory& mem, const std::string& fmt, GuestVarArgs& va) {
    std::string out;
    out.reserve(fmt.size() + 64);

    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') {
            out.push_back(fmt[i]);
            continue;
        }
        if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
            out.push_back('%');
            ++i;
            continue;
        }

        size_t spec_start = i;
        ++i;
        while (i < fmt.size() && strchr("-+ #0", fmt[i])) ++i;
        int dyn_width = -1;
        if (i < fmt.size() && fmt[i] == '*') {
            dyn_width = static_cast<int>(va.NextU32());
            ++i;
        } else {
            while (i < fmt.size() && isdigit(static_cast<unsigned char>(fmt[i]))) ++i;
        }
        int dyn_prec = -1;
        if (i < fmt.size() && fmt[i] == '.') {
            ++i;
            if (i < fmt.size() && fmt[i] == '*') {
                dyn_prec = static_cast<int>(va.NextU32());
                ++i;
            } else {
                while (i < fmt.size() && isdigit(static_cast<unsigned char>(fmt[i]))) ++i;
            }
        }
        int long_count = 0;
        while (i < fmt.size() && strchr("hljzt", fmt[i])) {
            if (fmt[i] == 'l') long_count++;
            ++i;
        }
        if (i >= fmt.size()) break;
        char conv = fmt[i];

        std::string spec = fmt.substr(spec_start, i - spec_start + 1);
        if (dyn_width >= 0 || dyn_prec >= 0) {
            spec = "%";
            if (dyn_width >= 0) spec += std::to_string(dyn_width);
            if (dyn_prec >= 0) spec += "." + std::to_string(dyn_prec);
            if (long_count >= 2) spec += "ll";
            spec.push_back(conv);
        }

        char buf[512];
        switch (conv) {
            case 's': {
                uint32_t ptr = va.NextU32();
                std::string s = ptr ? mem.ReadCString(ptr, 2048) : "(null)";
                if (dyn_prec >= 0 && static_cast<size_t>(dyn_prec) < s.size()) {
                    s.resize(static_cast<size_t>(dyn_prec));
                }
                out += s;
                break;
            }
            case 'c': {
                char c = static_cast<char>(va.NextU32() & 0xFFu);
                out.push_back(c);
                break;
            }
            case 'd':
            case 'i': {
                if (long_count >= 2) {
                    int64_t v = static_cast<int64_t>(va.NextU64());
                    snprintf(buf, sizeof(buf), spec.c_str(), v);
                } else {
                    int32_t v = static_cast<int32_t>(va.NextU32());
                    std::string s32 = spec;
                    if (long_count == 1) {
                        auto pos = s32.find('l');
                        if (pos != std::string::npos) s32.erase(pos, 1);
                    }
                    snprintf(buf, sizeof(buf), s32.c_str(), v);
                }
                out += buf;
                break;
            }
            case 'u':
            case 'x':
            case 'X':
            case 'o': {
                if (long_count >= 2) {
                    uint64_t v = va.NextU64();
                    snprintf(buf, sizeof(buf), spec.c_str(), v);
                } else {
                    uint32_t v = va.NextU32();
                    std::string s32 = spec;
                    if (long_count == 1) {
                        auto pos = s32.find('l');
                        if (pos != std::string::npos) s32.erase(pos, 1);
                    }
                    snprintf(buf, sizeof(buf), s32.c_str(), v);
                }
                out += buf;
                break;
            }
            case 'p': {
                uint32_t v = va.NextU32();
                snprintf(buf, sizeof(buf), "0x%x", v);
                out += buf;
                break;
            }
            case 'f':
            case 'F':
            case 'e':
            case 'E':
            case 'g':
            case 'G': {
                double d = va.NextDouble();
                snprintf(buf, sizeof(buf), spec.c_str(), d);
                out += buf;
                break;
            }
            default:
                out += spec;
                break;
        }
    }
    return out;
}

ThunkRegistry::ThunkRegistry(GuestMemory& memory) : memory_(memory) {
    entries_.push_back(ThunkEntry{"<reserved>", nullptr, false});
}

uint32_t ThunkRegistry::AllocateSlotLocked(const std::string& name, ThunkFn fn, bool is_missing_stub) {
    uint32_t id = static_cast<uint32_t>(entries_.size());
    uint32_t addr = GuestMemory::kThunkRegionBase + id * 8u;
    if (addr + 8u > GuestMemory::kThunkRegionBase + GuestMemory::kThunkRegionSize) {
        LogError("Thunk table overflow for symbol %s", name.c_str());
        return 0;
    }
    if (!memory_.IsMapped(addr)) {
        memory_.MapRegion(addr & ~GuestMemory::kPageMask, 0x10000u);
    }
    memory_.Write32(addr + 0, 0xEF000000u | (id & 0x00FFFFFFu));
    memory_.Write32(addr + 4, 0xE12FFF1Eu);
    entries_.push_back(ThunkEntry{name, std::move(fn), is_missing_stub});
    return addr;
}

uint32_t ThunkRegistry::RegisterThunk(const std::string& name, ThunkFn fn) {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    auto it = name_to_addr_.find(name);
    if (it != name_to_addr_.end() &&
        it->second >= GuestMemory::kThunkRegionBase &&
        it->second < GuestMemory::kThunkRegionBase + GuestMemory::kThunkRegionSize) {
        uint32_t id = (it->second - GuestMemory::kThunkRegionBase) / 8u;
        entries_[id].fn = std::move(fn);
        entries_[id].is_missing_stub = false;
        return it->second;
    }
    uint32_t addr = AllocateSlotLocked(name, std::move(fn), false);
    name_to_addr_[name] = addr;
    return addr;
}

void ThunkRegistry::RegisterDataSymbol(const std::string& name, uint32_t guest_addr) {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    name_to_addr_[name] = guest_addr;
}

uint32_t ThunkRegistry::RegisterAnonymousThunk(const std::string& debug_name, ThunkFn fn) {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    return AllocateSlotLocked(debug_name, std::move(fn), false);
}

uint32_t ThunkRegistry::Resolve(const std::string& name) const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    auto it = name_to_addr_.find(name);
    return it != name_to_addr_.end() ? it->second : 0;
}

uint32_t ThunkRegistry::GetOrCreateMissingStub(const std::string& name) {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    auto it_reg = name_to_addr_.find(name);
    if (it_reg != name_to_addr_.end()) return it_reg->second;
    auto it = missing_stubs_.find(name);
    if (it != missing_stubs_.end()) return it->second;

    std::string sym_copy = name;
    uint32_t addr = AllocateSlotLocked(name, [this, sym_copy](GuestCpu& cpu) -> bool {
        uint32_t lr = cpu.Regs()[14];
        char buf[256];
        snprintf(buf, sizeof(buf), "UNIMPLEMENTED THUNK CALLED: %s (LR=0x%08x R0=0x%x R1=0x%x)",
                 sym_copy.c_str(), lr, cpu.Regs()[0], cpu.Regs()[1]);
        {
            std::lock_guard<std::mutex> lg(registry_mutex_);
            called_missing_.push_back(sym_copy);
        }
        cpu.HaltWithError(buf);
        return false;
    }, true);
    missing_stubs_[name] = addr;
    return addr;
}

std::string ThunkRegistry::GetThunkName(uint32_t swi) const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    if (swi < entries_.size()) return entries_[swi].name;
    return "<swi#" + std::to_string(swi) + ">";
}

bool ThunkRegistry::DispatchSvc(GuestCpu& cpu, uint32_t swi) {
    ThunkFn fn;
    std::string dbg_name;
    const bool trace_w0 = (cpu.TlsAddr() == GuestMemory::kThreadPoolBase && cpu.TotalSvcCalls() <= 40);
    {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        if (swi == 0 || swi >= entries_.size() || !entries_[swi].fn) {
            char buf[128];
            snprintf(buf, sizeof(buf), "Invalid SVC #%u (LR=0x%08x)", swi, cpu.Regs()[14]);
            cpu.HaltWithError(buf);
            return false;
        }
        fn = entries_[swi].fn;
        dbg_name = entries_[swi].name;
    }
    if (trace_w0) {
        LogInfo("[W0 SVC#%llu] %s(R0=0x%08x R1=0x%08x R2=0x%08x) LR=0x%08x",
                static_cast<unsigned long long>(cpu.TotalSvcCalls()),
                dbg_name.c_str(), cpu.Regs()[0], cpu.Regs()[1], cpu.Regs()[2], cpu.Regs()[14]);
    }
    try {
        return fn(cpu);
    } catch (const std::exception& e) {
        LogError("Thunk '%s' threw C++ exception: %s (LR=0x%08x)",
                 dbg_name.c_str(), e.what(), cpu.Regs()[14]);
        cpu.HaltWithError("Thunk exception in " + dbg_name + ": " + e.what());
        return false;
    } catch (...) {
        LogError("Thunk '%s' threw unknown C++ exception (LR=0x%08x)",
                 dbg_name.c_str(), cpu.Regs()[14]);
        cpu.HaltWithError("Unknown thunk exception in " + dbg_name);
        return false;
    }
}

size_t ThunkRegistry::RegisteredCount() const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    return name_to_addr_.size();
}

size_t ThunkRegistry::MissingStubCount() const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    return missing_stubs_.size();
}

std::vector<std::string> ThunkRegistry::CalledMissingSymbols() const {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    return called_missing_;
}

void ThunkRegistry::RegisterCoreAndroidThunks() {
    // ===== Heap & Memory Allocation (libc + libstdc++) =====
    auto malloc_fn = [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.Memory().GuestMalloc(cpu.Regs()[0], 8);
        return true;
    };
    RegisterThunk("malloc", malloc_fn);
    RegisterThunk("_Znwj", malloc_fn);  // operator new(unsigned int)
    RegisterThunk("_Znaj", malloc_fn);  // operator new[](unsigned int)
    RegisterThunk("_ZnwjRKSt9nothrow_t", malloc_fn);
    RegisterThunk("_ZnajRKSt9nothrow_t", malloc_fn);

    RegisterThunk("calloc", [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.Memory().GuestCalloc(cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    RegisterThunk("realloc", [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.Memory().GuestRealloc(cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    auto free_fn = [](GuestCpu& cpu) {
        cpu.Memory().GuestFree(cpu.Regs()[0]);
        return true;
    };
    RegisterThunk("free", free_fn);
    RegisterThunk("_ZdlPv", free_fn);  // operator delete(void*)
    RegisterThunk("_ZdaPv", free_fn);  // operator delete[](void*)
    RegisterThunk("_ZdlPvRKSt9nothrow_t", free_fn);
    RegisterThunk("_ZdaPvRKSt9nothrow_t", free_fn);

    RegisterThunk("memalign", [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.Memory().GuestMalloc(cpu.Regs()[1], cpu.Regs()[0]);
        return true;
    });
    RegisterThunk("posix_memalign", [](GuestCpu& cpu) {
        uint32_t memptr = cpu.Regs()[0];
        size_t align = cpu.Regs()[1];
        size_t sz = cpu.Regs()[2];
        uint32_t ptr = cpu.Memory().GuestMalloc(sz, align);
        if (ptr == 0) {
            cpu.Regs()[0] = 12;  // ENOMEM
        } else {
            cpu.Memory().Write32(memptr, ptr);
            cpu.Regs()[0] = 0;
        }
        return true;
    });
    RegisterThunk("mmap", [](GuestCpu& cpu) {
        uint32_t addr = cpu.Regs()[0];
        uint32_t len = cpu.Regs()[1];
        uint32_t flags = cpu.Regs()[3];
        uint32_t sp = cpu.Regs()[13];
        int fd = static_cast<int>(cpu.Memory().Read32(sp + 0));
        off_t offset = static_cast<off_t>(static_cast<uint32_t>(cpu.Memory().Read32(sp + 4)));
        uint32_t ptr = cpu.Memory().GuestMmap(addr, len);
        if (ptr != 0xFFFFFFFFu && !(flags & 0x20u /* MAP_ANONYMOUS */) && fd >= 0 && len > 0) {
            std::vector<uint8_t> buf(std::min<size_t>(len, 65536u));
            size_t done = 0;
            while (done < len) {
                size_t chunk = std::min<size_t>(buf.size(), len - done);
                ssize_t n = ::pread(fd, buf.data(), chunk, offset + static_cast<off_t>(done));
                if (n <= 0) break;
                cpu.Memory().WriteBytes(ptr + static_cast<uint32_t>(done), buf.data(), static_cast<size_t>(n));
                done += static_cast<size_t>(n);
            }
        }
        cpu.Regs()[0] = ptr;
        return true;
    });
    RegisterThunk("munmap", [](GuestCpu& cpu) {
        cpu.Memory().GuestMunmap(cpu.Regs()[0], cpu.Regs()[1]);
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("mprotect", [](GuestCpu& cpu) {
        uint32_t addr = cpu.Regs()[0];
        uint32_t len = cpu.Regs()[1];
        if (len > 0) {
            cpu.InvalidateCacheRange(addr, len);
            GuestCpu::NotifyGlobalCacheFlush(addr, len);
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterDataSymbol("__page_size", GuestMemory::kPageSizeAddr);
    RegisterThunk("syslog", [](GuestCpu& cpu) {
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 512);
        GuestVarArgs va(cpu, 2);
        std::string msg = FormatGuestPrintf(cpu.Memory(), fmt, va);
        LogInfo("[guest syslog] %s", msg.c_str());
        return true;
    });
    RegisterThunk("prctl", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("ptrace", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(-1);
        return true;
    });
    RegisterThunk("__gnu_Unwind_Find_exidx", [](GuestCpu& cpu) {
        if (cpu.Regs()[1]) cpu.Memory().Write32(cpu.Regs()[1], 0);
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("bsearch", [](GuestCpu& cpu) {
        uint32_t key = cpu.Regs()[0];
        uint32_t base = cpu.Regs()[1];
        uint32_t nmemb = cpu.Regs()[2];
        uint32_t size = cpu.Regs()[3];
        uint32_t compar = cpu.Memory().Read32(cpu.Regs()[13]);
        if (!base || !nmemb || !size || !compar) {
            cpu.Regs()[0] = 0;
            return true;
        }
        uint32_t lo = 0, hi = nmemb;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            uint32_t elem = base + mid * size;
            auto r = cpu.CallGuestFunction(compar, key, elem);
            if (!r.ok) {
                cpu.Regs()[0] = 0;
                return false;
            }
            int32_t cmp = static_cast<int32_t>(r.r0);
            if (cmp == 0) {
                cpu.Regs()[0] = elem;
                return true;
            }
            if (cmp < 0) hi = mid;
            else lo = mid + 1;
        }
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== Memory Operations =====
    auto memcpy_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        uint32_t src = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        if (n > 0 && dst != src) {
            std::vector<uint8_t> tmp(n);
            cpu.Memory().ReadBytes(src, tmp.data(), n);
            cpu.Memory().WriteBytes(dst, tmp.data(), n);
        }
        cpu.Regs()[0] = dst;
        return true;
    };
    RegisterThunk("memcpy", memcpy_fn);
    RegisterThunk("memmove", memcpy_fn);
    RegisterThunk("__memcpy_chk", memcpy_fn);
    RegisterThunk("__memmove_chk", memcpy_fn);
    RegisterThunk("__aeabi_memcpy", memcpy_fn);
    RegisterThunk("__aeabi_memcpy4", memcpy_fn);
    RegisterThunk("__aeabi_memcpy8", memcpy_fn);
    RegisterThunk("__aeabi_memmove", memcpy_fn);
    RegisterThunk("__aeabi_memmove4", memcpy_fn);
    RegisterThunk("__aeabi_memmove8", memcpy_fn);

    auto memset_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        uint8_t c = static_cast<uint8_t>(cpu.Regs()[1] & 0xFFu);
        size_t n = cpu.Regs()[2];
        if (n > 0) {
            std::vector<uint8_t> buf(n, c);
            cpu.Memory().WriteBytes(dst, buf.data(), n);
        }
        cpu.Regs()[0] = dst;
        return true;
    };
    RegisterThunk("memset", memset_fn);
    RegisterThunk("__memset_chk", memset_fn);

    // Note: __aeabi_memset(dest, n, c) has n and c SWAPPED!
    auto aeabi_memset_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t n = cpu.Regs()[1];
        uint8_t c = static_cast<uint8_t>(cpu.Regs()[2] & 0xFFu);
        if (n > 0) {
            std::vector<uint8_t> buf(n, c);
            cpu.Memory().WriteBytes(dst, buf.data(), n);
        }
        return true;
    };
    RegisterThunk("__aeabi_memset", aeabi_memset_fn);
    RegisterThunk("__aeabi_memset4", aeabi_memset_fn);
    RegisterThunk("__aeabi_memset8", aeabi_memset_fn);

    auto aeabi_memclr_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t n = cpu.Regs()[1];
        if (n > 0) {
            std::vector<uint8_t> buf(n, 0);
            cpu.Memory().WriteBytes(dst, buf.data(), n);
        }
        return true;
    };
    RegisterThunk("__aeabi_memclr", aeabi_memclr_fn);
    RegisterThunk("__aeabi_memclr4", aeabi_memclr_fn);
    RegisterThunk("__aeabi_memclr8", aeabi_memclr_fn);

    RegisterThunk("memcmp", [](GuestCpu& cpu) {
        size_t n = cpu.Regs()[2];
        if (n == 0) {
            cpu.Regs()[0] = 0;
            return true;
        }
        std::vector<uint8_t> a(n), b(n);
        cpu.Memory().ReadBytes(cpu.Regs()[0], a.data(), n);
        cpu.Memory().ReadBytes(cpu.Regs()[1], b.data(), n);
        cpu.Regs()[0] = static_cast<uint32_t>(std::memcmp(a.data(), b.data(), n));
        return true;
    });
    RegisterThunk("memchr", [](GuestCpu& cpu) {
        uint32_t ptr = cpu.Regs()[0];
        uint8_t target = static_cast<uint8_t>(cpu.Regs()[1] & 0xFFu);
        size_t n = cpu.Regs()[2];
        for (size_t i = 0; i < n; ++i) {
            if (cpu.Memory().Read8(ptr + static_cast<uint32_t>(i)) == target) {
                cpu.Regs()[0] = ptr + static_cast<uint32_t>(i);
                return true;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== String Functions =====
    RegisterThunk("strlen", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(cpu.Memory().ReadCString(cpu.Regs()[0], 1048576).size());
        return true;
    });
    RegisterThunk("__strlen_chk", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(cpu.Memory().ReadCString(cpu.Regs()[0], 1048576).size());
        return true;
    });
    RegisterThunk("strnlen", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(cpu.Memory().ReadCString(cpu.Regs()[0], cpu.Regs()[1]).size());
        return true;
    });
    RegisterThunk("strcmp", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        cpu.Regs()[0] = static_cast<uint32_t>(std::strcmp(a.c_str(), b.c_str()));
        return true;
    });
    RegisterThunk("strncmp", [](GuestCpu& cpu) {
        size_t n = cpu.Regs()[2];
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], n);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], n);
        cpu.Regs()[0] = static_cast<uint32_t>(std::strncmp(a.c_str(), b.c_str(), n));
        return true;
    });
    RegisterThunk("strcasecmp", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        cpu.Regs()[0] = static_cast<uint32_t>(::strcasecmp(a.c_str(), b.c_str()));
        return true;
    });
    RegisterThunk("strncasecmp", [](GuestCpu& cpu) {
        size_t n = cpu.Regs()[2];
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], n);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], n);
        cpu.Regs()[0] = static_cast<uint32_t>(::strncasecmp(a.c_str(), b.c_str(), n));
        return true;
    });
    auto strcpy_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string src = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        cpu.Memory().WriteBytes(dst, src.c_str(), src.size() + 1);
        cpu.Regs()[0] = dst;
        return true;
    };
    RegisterThunk("strcpy", strcpy_fn);
    RegisterThunk("__strcpy_chk", strcpy_fn);

    auto strncpy_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        uint32_t src_addr = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        std::string src = cpu.Memory().ReadCString(src_addr, n);
        std::vector<uint8_t> buf(n, 0);
        std::memcpy(buf.data(), src.data(), std::min(n, src.size()));
        cpu.Memory().WriteBytes(dst, buf.data(), n);
        cpu.Regs()[0] = dst;
        return true;
    };
    RegisterThunk("strncpy", strncpy_fn);
    RegisterThunk("__strncpy_chk", strncpy_fn);

    RegisterThunk("strlcpy", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string src = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        size_t n = cpu.Regs()[2];
        if (n > 0) {
            size_t copy = std::min(src.size(), n - 1);
            cpu.Memory().WriteBytes(dst, src.data(), copy);
            cpu.Memory().Write8(dst + static_cast<uint32_t>(copy), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(src.size());
        return true;
    });
    auto strcat_fn = [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string d = cpu.Memory().ReadCString(dst, 65536);
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        d += s;
        cpu.Memory().WriteBytes(dst, d.c_str(), d.size() + 1);
        cpu.Regs()[0] = dst;
        return true;
    };
    RegisterThunk("strcat", strcat_fn);
    RegisterThunk("__strcat_chk", strcat_fn);
    RegisterThunk("strncat", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string d = cpu.Memory().ReadCString(dst, 65536);
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[1], cpu.Regs()[2]);
        d += s;
        cpu.Memory().WriteBytes(dst, d.c_str(), d.size() + 1);
        cpu.Regs()[0] = dst;
        return true;
    });
    RegisterThunk("strchr", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0];
        char c = static_cast<char>(cpu.Regs()[1] & 0xFFu);
        std::string str = cpu.Memory().ReadCString(s, 65536);
        if (c == '\0') {
            cpu.Regs()[0] = s + static_cast<uint32_t>(str.size());
            return true;
        }
        auto pos = str.find(c);
        cpu.Regs()[0] = (pos != std::string::npos) ? (s + static_cast<uint32_t>(pos)) : 0;
        return true;
    });
    RegisterThunk("strrchr", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0];
        char c = static_cast<char>(cpu.Regs()[1] & 0xFFu);
        std::string str = cpu.Memory().ReadCString(s, 65536);
        if (c == '\0') {
            cpu.Regs()[0] = s + static_cast<uint32_t>(str.size());
            return true;
        }
        auto pos = str.rfind(c);
        cpu.Regs()[0] = (pos != std::string::npos) ? (s + static_cast<uint32_t>(pos)) : 0;
        return true;
    });
    RegisterThunk("strstr", [](GuestCpu& cpu) {
        uint32_t h = cpu.Regs()[0];
        std::string hay = cpu.Memory().ReadCString(h, 65536);
        std::string ned = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        auto pos = hay.find(ned);
        cpu.Regs()[0] = (pos != std::string::npos) ? (h + static_cast<uint32_t>(pos)) : 0;
        return true;
    });
    RegisterThunk("strdup", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        cpu.Regs()[0] = cpu.Memory().WriteCStringToHeap(s);
        return true;
    });
    RegisterThunk("atoi", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        cpu.Regs()[0] = static_cast<uint32_t>(std::atoi(s.c_str()));
        return true;
    });
    RegisterThunk("atol", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        cpu.Regs()[0] = static_cast<uint32_t>(std::atol(s.c_str()));
        return true;
    });
    RegisterThunk("strtol", [](GuestCpu& cpu) {
        uint32_t nptr = cpu.Regs()[0];
        uint32_t endptr_guest = cpu.Regs()[1];
        int base = static_cast<int>(cpu.Regs()[2]);
        std::string s = cpu.Memory().ReadCString(nptr, 256);
        char* endp = nullptr;
        long val = std::strtol(s.c_str(), &endp, base);
        if (endptr_guest != 0 && endp) {
            cpu.Memory().Write32(endptr_guest, nptr + static_cast<uint32_t>(endp - s.c_str()));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(static_cast<int32_t>(val));
        return true;
    });
    RegisterThunk("strtoul", [](GuestCpu& cpu) {
        uint32_t nptr = cpu.Regs()[0];
        uint32_t endptr_guest = cpu.Regs()[1];
        int base = static_cast<int>(cpu.Regs()[2]);
        std::string s = cpu.Memory().ReadCString(nptr, 256);
        char* endp = nullptr;
        unsigned long val = std::strtoul(s.c_str(), &endp, base);
        if (endptr_guest != 0 && endp) {
            cpu.Memory().Write32(endptr_guest, nptr + static_cast<uint32_t>(endp - s.c_str()));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(val);
        return true;
    });
    RegisterThunk("strtod", [](GuestCpu& cpu) {
        uint32_t nptr = cpu.Regs()[0];
        uint32_t endptr_guest = cpu.Regs()[1];
        std::string s = cpu.Memory().ReadCString(nptr, 256);
        char* endp = nullptr;
        double val = std::strtod(s.c_str(), &endp);
        if (endptr_guest != 0 && endp) {
            cpu.Memory().Write32(endptr_guest, nptr + static_cast<uint32_t>(endp - s.c_str()));
        }
        DoubleToRegs(val, cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    RegisterThunk("atof", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        DoubleToRegs(std::atof(s.c_str()), cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });

    // ===== Formatting & Logging =====
    RegisterThunk("sprintf", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        GuestVarArgs va(cpu, 2);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        cpu.Memory().WriteBytes(dst, res.c_str(), res.size() + 1);
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("snprintf", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t size = cpu.Regs()[1];
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[2], 4096);
        GuestVarArgs va(cpu, 3);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        if (dst != 0 && size > 0) {
            size_t copy = std::min(res.size(), size - 1);
            cpu.Memory().WriteBytes(dst, res.data(), copy);
            cpu.Memory().Write8(dst + static_cast<uint32_t>(copy), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("__snprintf_chk", [](GuestCpu& cpu) {
        // (dst, maxlen, flag, slen, fmt, ...)
        uint32_t dst = cpu.Regs()[0];
        size_t size = cpu.Regs()[1];
        uint32_t fmt_addr = ReadStackArg(cpu, 0);
        std::string fmt = cpu.Memory().ReadCString(fmt_addr, 4096);
        GuestVarArgs va(cpu, 5);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        if (dst != 0 && size > 0) {
            size_t copy = std::min(res.size(), size - 1);
            cpu.Memory().WriteBytes(dst, res.data(), copy);
            cpu.Memory().Write8(dst + static_cast<uint32_t>(copy), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("vsnprintf", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t size = cpu.Regs()[1];
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[2], 4096);
        GuestVarArgs va(cpu, cpu.Regs()[3], true);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        if (dst != 0 && size > 0) {
            size_t copy = std::min(res.size(), size - 1);
            cpu.Memory().WriteBytes(dst, res.data(), copy);
            cpu.Memory().Write8(dst + static_cast<uint32_t>(copy), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("vsprintf", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        GuestVarArgs va(cpu, cpu.Regs()[2], true);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        cpu.Memory().WriteBytes(dst, res.c_str(), res.size() + 1);
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("printf", [](GuestCpu& cpu) {
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[0], 4096);
        GuestVarArgs va(cpu, 1);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        LogInfo("[guest stdout] %s", res.c_str());
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    RegisterThunk("puts", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 4096);
        LogInfo("[guest stdout] %s", s.c_str());
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("__android_log_write", [](GuestCpu& cpu) {
        std::string tag = cpu.Memory().ReadCString(cpu.Regs()[1], 256);
        std::string msg = cpu.Memory().ReadCString(cpu.Regs()[2], 2048);
        LogInfo("[guest/%s] %s", tag.c_str(), msg.c_str());
        cpu.Regs()[0] = static_cast<uint32_t>(msg.size());
        return true;
    });
    RegisterThunk("__android_log_print", [](GuestCpu& cpu) {
        std::string tag = cpu.Memory().ReadCString(cpu.Regs()[1], 256);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[2], 2048);
        GuestVarArgs va(cpu, 3);
        std::string msg = FormatGuestPrintf(cpu.Memory(), fmt, va);
        LogInfo("[guest/%s] %s", tag.c_str(), msg.c_str());
        cpu.Regs()[0] = static_cast<uint32_t>(msg.size());
        return true;
    });
    RegisterThunk("__android_log_vprint", [](GuestCpu& cpu) {
        std::string tag = cpu.Memory().ReadCString(cpu.Regs()[1], 256);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[2], 2048);
        GuestVarArgs va(cpu, cpu.Regs()[3], true);
        std::string msg = FormatGuestPrintf(cpu.Memory(), fmt, va);
        LogInfo("[guest/%s] %s", tag.c_str(), msg.c_str());
        cpu.Regs()[0] = static_cast<uint32_t>(msg.size());
        return true;
    });

    // ===== qsort (uses re-entrant CallGuestFunction!) =====
    RegisterThunk("qsort", [](GuestCpu& cpu) {
        uint32_t base = cpu.Regs()[0];
        size_t nmemb = cpu.Regs()[1];
        size_t size = cpu.Regs()[2];
        uint32_t compar = cpu.Regs()[3];
        if (nmemb <= 1 || size == 0 || compar == 0) return true;
        // Simple stable insertion/shell sort in guest memory via guest comparator
        std::vector<uint8_t> a(size), b(size);
        for (size_t i = 1; i < nmemb; ++i) {
            size_t j = i;
            while (j > 0) {
                uint32_t p1 = base + static_cast<uint32_t>((j - 1) * size);
                uint32_t p2 = base + static_cast<uint32_t>(j * size);
                auto res = cpu.CallGuestFunction(compar, p1, p2);
                if (!res.ok) return false;
                if (static_cast<int32_t>(res.r0) <= 0) break;
                cpu.Memory().ReadBytes(p1, a.data(), size);
                cpu.Memory().ReadBytes(p2, b.data(), size);
                cpu.Memory().WriteBytes(p1, b.data(), size);
                cpu.Memory().WriteBytes(p2, a.data(), size);
                --j;
            }
        }
        return true;
    });

    // ===== C++ ABI & Bionic Runtime =====
    RegisterThunk("__cxa_atexit", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("__aeabi_atexit", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("__cxa_finalize", [](GuestCpu&) { return true; });
    RegisterThunk("__cxa_pure_virtual", [](GuestCpu& cpu) {
        cpu.HaltWithError("Guest called __cxa_pure_virtual()");
        return false;
    });
    RegisterThunk("__cxa_guard_acquire", [](GuestCpu& cpu) {
        uint32_t guard_addr = cpu.Regs()[0];
        uint32_t val = cpu.Memory().Read32(guard_addr);
        if ((val & 1u) != 0) {
            cpu.Regs()[0] = 0;  // already initialized
        } else {
            cpu.Regs()[0] = 1;  // caller should initialize
        }
        return true;
    });
    RegisterThunk("__cxa_guard_release", [](GuestCpu& cpu) {
        uint32_t guard_addr = cpu.Regs()[0];
        cpu.Memory().Write32(guard_addr, 1u);
        return true;
    });
    RegisterThunk("__cxa_guard_abort", [](GuestCpu&) { return true; });
    RegisterThunk("__stack_chk_fail", [](GuestCpu& cpu) {
        cpu.HaltWithError("Guest stack canary check failed (__stack_chk_fail)");
        return false;
    });
    RegisterThunk("__errno", [](GuestCpu& cpu) {
        cpu.Regs()[0] = cpu.ErrnoAddr();
        return true;
    });
    RegisterThunk("abort", [](GuestCpu& cpu) {
        cpu.HaltWithError("Guest called abort()");
        return false;
    });
    RegisterThunk("exit", [](GuestCpu& cpu) {
        cpu.HaltWithError("Guest called exit()");
        return false;
    });
    RegisterThunk("sysconf", [](GuestCpu& cpu) {
        int name = static_cast<int>(cpu.Regs()[0]);
        // Bionic ARM32 _SC_PAGESIZE = 39 or 40 depending on API, _SC_NPROCESSORS_ONLN = 97
        if (name == 39 || name == 40) {
            cpu.Regs()[0] = 4096;
        } else if (name == 96 || name == 97) {
            cpu.Regs()[0] = 4;
        } else {
            cpu.Regs()[0] = static_cast<uint32_t>(::sysconf(name));
        }
        return true;
    });
    RegisterThunk("getenv", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("getpid", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::getpid());
        return true;
    });
    RegisterThunk("gettid", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::gettid());
        return true;
    });
    RegisterThunk("rand", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(std::rand());
        return true;
    });
    RegisterThunk("srand", [](GuestCpu& cpu) {
        std::srand(cpu.Regs()[0]);
        return true;
    });

    // ===== Time & Sleep =====
    RegisterThunk("time", [](GuestCpu& cpu) {
        time_t t = ::time(nullptr);
        if (cpu.Regs()[0] != 0) {
            cpu.Memory().Write32(cpu.Regs()[0], static_cast<uint32_t>(t));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(t);
        return true;
    });
    RegisterThunk("gettimeofday", [](GuestCpu& cpu) {
        struct timeval tv {};
        int r = ::gettimeofday(&tv, nullptr);
        if (cpu.Regs()[0] != 0) {
            cpu.Memory().Write32(cpu.Regs()[0] + 0, static_cast<uint32_t>(tv.tv_sec));
            cpu.Memory().Write32(cpu.Regs()[0] + 4, static_cast<uint32_t>(tv.tv_usec));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    RegisterThunk("clock_gettime", [](GuestCpu& cpu) {
        struct timespec ts {};
        int r = ::clock_gettime(static_cast<clockid_t>(cpu.Regs()[0]), &ts);
        if (cpu.Regs()[1] != 0) {
            cpu.Memory().Write32(cpu.Regs()[1] + 0, static_cast<uint32_t>(ts.tv_sec));
            cpu.Memory().Write32(cpu.Regs()[1] + 4, static_cast<uint32_t>(ts.tv_nsec));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    RegisterThunk("usleep", [](GuestCpu& cpu) {
        ::usleep(std::min<uint32_t>(cpu.Regs()[0], 100000u));
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("nanosleep", [](GuestCpu& cpu) {
        uint32_t req_addr = cpu.Regs()[0];
        uint32_t rem_addr = cpu.Regs()[1];
        if (!req_addr) {
            cpu.Regs()[0] = static_cast<uint32_t>(-1);
            return true;
        }
        struct timespec req {};
        struct timespec rem {};
        req.tv_sec = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(req_addr + 0)));
        req.tv_nsec = static_cast<long>(static_cast<int32_t>(cpu.Memory().Read32(req_addr + 4)));
        if (req.tv_sec < 0) req.tv_sec = 0;
        if (req.tv_sec > 5) req.tv_sec = 5;
        if (req.tv_nsec < 0 || req.tv_nsec >= 1000000000L) req.tv_nsec = 0;
        int r = ::nanosleep(&req, rem_addr ? &rem : nullptr);
        if (rem_addr && r != 0) {
            cpu.Memory().Write32(rem_addr + 0, static_cast<uint32_t>(rem.tv_sec));
            cpu.Memory().Write32(rem_addr + 4, static_cast<uint32_t>(rem.tv_nsec));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    RegisterThunk("sched_yield", [](GuestCpu& cpu) {
        ::sched_yield();
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== pthread (single-threaded Stage 2 semantics) =====
    auto ret_zero = [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    };
    RegisterThunk("pthread_mutex_init", ret_zero);
    RegisterThunk("pthread_mutex_destroy", ret_zero);
    RegisterThunk("pthread_mutex_lock", ret_zero);
    RegisterThunk("pthread_mutex_trylock", ret_zero);
    RegisterThunk("pthread_mutex_unlock", ret_zero);
    RegisterThunk("pthread_mutexattr_init", ret_zero);
    RegisterThunk("pthread_mutexattr_destroy", ret_zero);
    RegisterThunk("pthread_mutexattr_settype", ret_zero);
    RegisterThunk("pthread_cond_init", ret_zero);
    RegisterThunk("pthread_cond_destroy", ret_zero);
    RegisterThunk("pthread_cond_signal", ret_zero);
    RegisterThunk("pthread_cond_broadcast", ret_zero);
    RegisterThunk("pthread_attr_init", ret_zero);
    RegisterThunk("pthread_attr_destroy", ret_zero);
    RegisterThunk("pthread_attr_setdetachstate", ret_zero);
    RegisterThunk("pthread_attr_setstacksize", ret_zero);
    RegisterThunk("pthread_rwlock_init", ret_zero);
    RegisterThunk("pthread_rwlock_destroy", ret_zero);
    RegisterThunk("pthread_rwlock_rdlock", ret_zero);
    RegisterThunk("pthread_rwlock_wrlock", ret_zero);
    RegisterThunk("pthread_rwlock_unlock", ret_zero);
    RegisterThunk("pthread_self", [](GuestCpu& cpu) {
        cpu.Regs()[0] = GuestMemory::kMainTlsAddr + 0x400u;
        return true;
    });
    RegisterThunk("pthread_equal", [](GuestCpu& cpu) {
        cpu.Regs()[0] = (cpu.Regs()[0] == cpu.Regs()[1]) ? 1u : 0u;
        return true;
    });
    RegisterThunk("pthread_once", [](GuestCpu& cpu) {
        uint32_t once_ctrl = cpu.Regs()[0];
        uint32_t init_fn = cpu.Regs()[1];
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
    RegisterThunk("pthread_key_create", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(pthread_mutex_);
        uint32_t key = next_pthread_key_++;
        if (cpu.Regs()[0] != 0) {
            cpu.Memory().Write32(cpu.Regs()[0], key);
        }
        pthread_key_values_[key] = 0;
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("pthread_key_delete", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(pthread_mutex_);
        pthread_key_values_.erase(cpu.Regs()[0]);
        cpu.Regs()[0] = 0;
        return true;
    });
    RegisterThunk("pthread_getspecific", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(pthread_mutex_);
        auto it = pthread_key_values_.find(cpu.Regs()[0]);
        cpu.Regs()[0] = (it != pthread_key_values_.end()) ? it->second : 0;
        return true;
    });
    RegisterThunk("pthread_setspecific", [this](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(pthread_mutex_);
        pthread_key_values_[cpu.Regs()[0]] = cpu.Regs()[1];
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== libdl =====
    RegisterThunk("dlopen", [this](GuestCpu& cpu) {
        std::string name = cpu.Memory().ReadCString(cpu.Regs()[0], 1024);
        int flags = static_cast<int>(cpu.Regs()[1]);
        cpu.Regs()[0] = dlopen_cb_ ? dlopen_cb_(name, flags) : 0;
        return true;
    });
    RegisterThunk("dlsym", [this](GuestCpu& cpu) {
        uint32_t handle = cpu.Regs()[0];
        std::string sym = cpu.Memory().ReadCString(cpu.Regs()[1], 1024);
        cpu.Regs()[0] = dlsym_cb_ ? dlsym_cb_(handle, sym) : 0;
        return true;
    });
    RegisterThunk("dlclose", ret_zero);
    RegisterThunk("dlerror", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });

    // ===== libm (Android armeabi-v7a softfp ABI: float in R0/R1, double in R0:R1 / R2:R3) =====
    auto reg_f1 = [this](const char* name, float (*fn)(float)) {
        RegisterThunk(name, [fn](GuestCpu& cpu) {
            cpu.Regs()[0] = FloatToBits(fn(BitsToFloat(cpu.Regs()[0])));
            return true;
        });
    };
    auto reg_f2 = [this](const char* name, float (*fn)(float, float)) {
        RegisterThunk(name, [fn](GuestCpu& cpu) {
            cpu.Regs()[0] = FloatToBits(fn(BitsToFloat(cpu.Regs()[0]), BitsToFloat(cpu.Regs()[1])));
            return true;
        });
    };
    auto reg_d1 = [this](const char* name, double (*fn)(double)) {
        RegisterThunk(name, [fn](GuestCpu& cpu) {
            double r = fn(RegsToDouble(cpu.Regs()[0], cpu.Regs()[1]));
            DoubleToRegs(r, cpu.Regs()[0], cpu.Regs()[1]);
            return true;
        });
    };
    auto reg_d2 = [this](const char* name, double (*fn)(double, double)) {
        RegisterThunk(name, [fn](GuestCpu& cpu) {
            double r = fn(RegsToDouble(cpu.Regs()[0], cpu.Regs()[1]),
                          RegsToDouble(cpu.Regs()[2], cpu.Regs()[3]));
            DoubleToRegs(r, cpu.Regs()[0], cpu.Regs()[1]);
            return true;
        });
    };

    reg_f1("sinf", ::sinf);   reg_d1("sin", ::sin);
    reg_f1("cosf", ::cosf);   reg_d1("cos", ::cos);
    reg_f1("tanf", ::tanf);   reg_d1("tan", ::tan);
    reg_f1("asinf", ::asinf); reg_d1("asin", ::asin);
    reg_f1("acosf", ::acosf); reg_d1("acos", ::acos);
    reg_f1("atanf", ::atanf); reg_d1("atan", ::atan);
    reg_f2("atan2f", ::atan2f); reg_d2("atan2", ::atan2);
    reg_f1("sinhf", ::sinhf); reg_d1("sinh", ::sinh);
    reg_f1("coshf", ::coshf); reg_d1("cosh", ::cosh);
    reg_f1("tanhf", ::tanhf); reg_d1("tanh", ::tanh);
    reg_f1("sqrtf", ::sqrtf); reg_d1("sqrt", ::sqrt);
    reg_f2("powf", ::powf);   reg_d2("pow", ::pow);
    reg_f1("expf", ::expf);   reg_d1("exp", ::exp);
    reg_f1("exp2f", ::exp2f); reg_d1("exp2", ::exp2);
    reg_f1("logf", ::logf);   reg_d1("log", ::log);
    reg_f1("log2f", ::log2f); reg_d1("log2", ::log2);
    reg_f1("log10f", ::log10f); reg_d1("log10", ::log10);
    reg_f1("floorf", ::floorf); reg_d1("floor", ::floor);
    reg_f1("ceilf", ::ceilf);   reg_d1("ceil", ::ceil);
    reg_f1("roundf", ::roundf); reg_d1("round", ::round);
    reg_f1("truncf", ::truncf); reg_d1("trunc", ::trunc);
    reg_f2("fmodf", ::fmodf);   reg_d2("fmod", ::fmod);
    reg_f1("fabsf", ::fabsf);   reg_d1("fabs", ::fabs);
    reg_f2("hypotf", ::hypotf); reg_d2("hypot", ::hypot);
    reg_f1("cbrtf", ::cbrtf);   reg_d1("cbrt", ::cbrt);

    RegisterThunk("ldexp", [](GuestCpu& cpu) {
        double d = RegsToDouble(cpu.Regs()[0], cpu.Regs()[1]);
        int exp = static_cast<int>(cpu.Regs()[2]);
        DoubleToRegs(::ldexp(d, exp), cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    RegisterThunk("ldexpf", [](GuestCpu& cpu) {
        float f = BitsToFloat(cpu.Regs()[0]);
        int exp = static_cast<int>(cpu.Regs()[1]);
        cpu.Regs()[0] = FloatToBits(::ldexpf(f, exp));
        return true;
    });
    RegisterThunk("frexp", [](GuestCpu& cpu) {
        double d = RegsToDouble(cpu.Regs()[0], cpu.Regs()[1]);
        int exp = 0;
        double r = ::frexp(d, &exp);
        if (cpu.Regs()[2] != 0) cpu.Memory().Write32(cpu.Regs()[2], static_cast<uint32_t>(exp));
        DoubleToRegs(r, cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
}

}  // namespace blhost
