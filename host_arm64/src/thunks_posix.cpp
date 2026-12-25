#include "thunk_registry.h"
#include "bl_log.h"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <dirent.h>
#include <fcntl.h>
#include <mutex>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <unordered_map>
#include <utime.h>
#include <vector>

namespace blhost {

namespace {

inline void SetGuestErrno(GuestCpu& cpu, int err) {
    cpu.Memory().Write32(cpu.ErrnoAddr(), static_cast<uint32_t>(err));
}

inline uint32_t ReadStackArg(GuestCpu& cpu, uint32_t idx) {
    return cpu.Memory().Read32(cpu.Regs()[13] + idx * 4u);
}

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

// Shared per-process POSIX handle tables (FILE*, DIR*, addrinfo, sem_t)
struct PosixState {
    std::mutex mutex;

    std::unordered_map<uint32_t, FILE*> files;

    std::unordered_map<uint32_t, DIR*> dirs;
    std::unordered_map<uint32_t, uint32_t> dir_dirent_bufs;

    std::unordered_map<uint32_t, sem_t*> sems;

    uint32_t static_tm_buf = 0;
    uint32_t static_ctime_buf = 0;
    uint32_t static_ntoa_buf = 0;
    uint32_t static_locale_buf = 0;
    std::unordered_map<int, uint32_t> strerror_cache;

    static void SyncFileFlags(GuestMemory& mem, uint32_t g_fp, FILE* fp) {
        if (!g_fp || !fp) return;
        uint16_t flags = 0;
        if (std::feof(fp)) flags |= 0x0020u;   // Bionic __SEOF
        if (std::ferror(fp)) flags |= 0x0040u; // Bionic __SERR
        mem.Write16(g_fp + 12, flags);
    }

    FILE* LookupFile(uint32_t guest_fp) {
        if (guest_fp == GuestMemory::kSfArrayAddr + 0 * GuestMemory::kSfEntrySize) return stdin;
        if (guest_fp == GuestMemory::kSfArrayAddr + 1 * GuestMemory::kSfEntrySize) return stdout;
        if (guest_fp == GuestMemory::kSfArrayAddr + 2 * GuestMemory::kSfEntrySize) return stderr;
        std::lock_guard<std::mutex> lock(mutex);
        auto it = files.find(guest_fp);
        return it != files.end() ? it->second : nullptr;
    }

    uint32_t RegisterFile(GuestMemory& mem, FILE* fp) {
        if (!fp) return 0;
        uint32_t g_fp = mem.GuestCalloc(1, GuestMemory::kSfEntrySize);
        if (!g_fp) return 0;
        int fd = ::fileno(fp);
        mem.Write16(g_fp + 12, 0);
        mem.Write16(g_fp + 14, static_cast<uint16_t>(static_cast<int16_t>(fd)));
        std::lock_guard<std::mutex> lock(mutex);
        files[g_fp] = fp;
        return g_fp;
    }

    void UnregisterFile(GuestMemory& mem, uint32_t id) {
        bool should_free = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = files.find(id);
            if (it != files.end()) {
                files.erase(it);
                should_free = true;
            }
        }
        if (should_free) mem.GuestFree(id);
    }

    sem_t* GetOrCreateSem(uint32_t guest_sem_addr, unsigned int init_val = 0) {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = sems.find(guest_sem_addr);
        if (it != sems.end()) return it->second;
        auto* s = new sem_t{};
        sem_init(s, 0, init_val);
        sems[guest_sem_addr] = s;
        return s;
    }
};

// Write Android Bionic ARM32 struct stat (104 bytes) into guest memory
void WriteBionicStat32(GuestMemory& mem, uint32_t dst, const struct stat& st) {
    uint8_t buf[104] = {0};
    auto w32 = [&](size_t off, uint32_t v) { std::memcpy(buf + off, &v, 4); };
    auto w64 = [&](size_t off, uint64_t v) { std::memcpy(buf + off, &v, 8); };
    w64(0, static_cast<uint64_t>(st.st_dev));
    w32(12, static_cast<uint32_t>(st.st_ino));
    w32(16, static_cast<uint32_t>(st.st_mode));
    w32(20, static_cast<uint32_t>(st.st_nlink));
    w32(24, static_cast<uint32_t>(st.st_uid));
    w32(28, static_cast<uint32_t>(st.st_gid));
    w64(32, static_cast<uint64_t>(st.st_rdev));
    w64(48, static_cast<uint64_t>(st.st_size));  // 8-byte aligned on ARM32 EABI
    w32(56, static_cast<uint32_t>(st.st_blksize));
    w64(64, static_cast<uint64_t>(st.st_blocks));
    w32(72, static_cast<uint32_t>(st.st_atime));
    w32(80, static_cast<uint32_t>(st.st_mtime));
    w32(88, static_cast<uint32_t>(st.st_ctime));
    w64(96, static_cast<uint64_t>(st.st_ino));
    mem.WriteBytes(dst, buf, sizeof(buf));
}

void WriteTm32(GuestMemory& mem, uint32_t dst, const struct tm& t) {
    int32_t fields[11] = {
        t.tm_sec, t.tm_min, t.tm_hour, t.tm_mday, t.tm_mon, t.tm_year,
        t.tm_wday, t.tm_yday, t.tm_isdst, static_cast<int32_t>(t.tm_gmtoff), 0
    };
    mem.WriteBytes(dst, fields, sizeof(fields));
}

void ReadTm32(GuestMemory& mem, uint32_t src, struct tm& t) {
    std::memset(&t, 0, sizeof(t));
    int32_t fields[11] = {0};
    mem.ReadBytes(src, fields, sizeof(fields));
    t.tm_sec = fields[0];
    t.tm_min = fields[1];
    t.tm_hour = fields[2];
    t.tm_mday = fields[3];
    t.tm_mon = fields[4];
    t.tm_year = fields[5];
    t.tm_wday = fields[6];
    t.tm_yday = fields[7];
    t.tm_isdst = fields[8];
}

}  // namespace

void RegisterPosixThunks(ThunkRegistry& thunks) {
    auto state = std::make_shared<PosixState>();

    // ===== 1. Bionic 5 Global Data Symbols =====
    thunks.RegisterDataSymbol("__stack_chk_guard", GuestMemory::kStackChkGuardAddr);
    thunks.RegisterDataSymbol("__sF", GuestMemory::kSfArrayAddr);
    thunks.RegisterDataSymbol("_ctype_", GuestMemory::kCtypeTableAddr);
    thunks.RegisterDataSymbol("_tolower_tab_", GuestMemory::kTolowerTableAddr);
    thunks.RegisterDataSymbol("_toupper_tab_", GuestMemory::kToupperTableAddr);

    // ===== 2. Standard I/O (FILE*) =====
    thunks.RegisterThunk("fopen", [state](GuestCpu& cpu) {
        std::string path = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        std::string mode = cpu.Memory().ReadCString(cpu.Regs()[1], 32);
        FILE* fp = std::fopen(path.c_str(), mode.c_str());
        if (!fp) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = state->RegisterFile(cpu.Memory(), fp);
        return true;
    });
    thunks.RegisterThunk("fdopen", [state](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        std::string mode = cpu.Memory().ReadCString(cpu.Regs()[1], 32);
        FILE* fp = ::fdopen(fd, mode.c_str());
        if (!fp) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = state->RegisterFile(cpu.Memory(), fp);
        return true;
    });
    thunks.RegisterThunk("fclose", [state](GuestCpu& cpu) {
        uint32_t id = cpu.Regs()[0];
        FILE* fp = state->LookupFile(id);
        if (!fp) {
            cpu.Regs()[0] = static_cast<uint32_t>(EOF);
            return true;
        }
        int r = (fp == stdin || fp == stdout || fp == stderr) ? 0 : std::fclose(fp);
        state->UnregisterFile(cpu.Memory(), id);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fread", [state](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t sz = cpu.Regs()[1];
        size_t nmemb = cpu.Regs()[2];
        uint32_t g_fp = cpu.Regs()[3];
        FILE* fp = state->LookupFile(g_fp);
        if (!fp || sz == 0 || nmemb == 0) {
            cpu.Regs()[0] = 0;
            return true;
        }
        size_t total = sz * nmemb;
        std::vector<uint8_t> buf(total);
        size_t got = std::fread(buf.data(), sz, nmemb, fp);
        if (got > 0) cpu.Memory().WriteBytes(dst, buf.data(), got * sz);
        PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        cpu.Regs()[0] = static_cast<uint32_t>(got);
        return true;
    });
    thunks.RegisterThunk("fwrite", [state](GuestCpu& cpu) {
        uint32_t src = cpu.Regs()[0];
        size_t sz = cpu.Regs()[1];
        size_t nmemb = cpu.Regs()[2];
        uint32_t g_fp = cpu.Regs()[3];
        FILE* fp = state->LookupFile(g_fp);
        if (!fp || sz == 0 || nmemb == 0) {
            cpu.Regs()[0] = 0;
            return true;
        }
        size_t total = sz * nmemb;
        std::vector<uint8_t> buf(total);
        cpu.Memory().ReadBytes(src, buf.data(), total);
        if (fp == stdout || fp == stderr) {
            std::string s(reinterpret_cast<char*>(buf.data()), total);
            LogInfo("[guest stdio] %s", s.c_str());
            cpu.Regs()[0] = static_cast<uint32_t>(nmemb);
        } else {
            cpu.Regs()[0] = static_cast<uint32_t>(std::fwrite(buf.data(), sz, nmemb, fp));
            PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        }
        return true;
    });
    thunks.RegisterThunk("fseek", [state](GuestCpu& cpu) {
        uint32_t g_fp = cpu.Regs()[0];
        FILE* fp = state->LookupFile(g_fp);
        long off = static_cast<int32_t>(cpu.Regs()[1]);
        int whence = static_cast<int>(cpu.Regs()[2]);
        int r = fp ? std::fseek(fp, off, whence) : -1;
        if (fp) PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fseeko", [state](GuestCpu& cpu) {
        uint32_t g_fp = cpu.Regs()[0];
        FILE* fp = state->LookupFile(g_fp);
        off_t off = static_cast<int32_t>(cpu.Regs()[1]);
        int whence = static_cast<int>(cpu.Regs()[2]);
        int r = fp ? ::fseeko(fp, off, whence) : -1;
        if (fp) PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("ftell", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::ftell(fp)) : static_cast<uint32_t>(-1);
        return true;
    });
    thunks.RegisterThunk("ftello", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(::ftello(fp)) : static_cast<uint32_t>(-1);
        return true;
    });
    thunks.RegisterThunk("fflush", [state](GuestCpu& cpu) {
        FILE* fp = cpu.Regs()[0] ? state->LookupFile(cpu.Regs()[0]) : nullptr;
        cpu.Regs()[0] = static_cast<uint32_t>(std::fflush(fp));
        return true;
    });
    thunks.RegisterThunk("feof", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::feof(fp)) : 1u;
        return true;
    });
    thunks.RegisterThunk("ferror", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::ferror(fp)) : 1u;
        return true;
    });
    thunks.RegisterThunk("rewind", [state](GuestCpu& cpu) {
        uint32_t g_fp = cpu.Regs()[0];
        FILE* fp = state->LookupFile(g_fp);
        if (fp) {
            std::rewind(fp);
            PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        }
        return true;
    });
    auto fgetc_fn = [state](GuestCpu& cpu) {
        uint32_t g_fp = cpu.Regs()[0];
        FILE* fp = state->LookupFile(g_fp);
        int ch = fp ? std::fgetc(fp) : EOF;
        if (fp) PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        cpu.Regs()[0] = static_cast<uint32_t>(ch);
        return true;
    };
    thunks.RegisterThunk("fgetc", fgetc_fn);
    thunks.RegisterThunk("getc", fgetc_fn);
    thunks.RegisterThunk("ungetc", [state](GuestCpu& cpu) {
        uint32_t g_fp = cpu.Regs()[1];
        FILE* fp = state->LookupFile(g_fp);
        int r = fp ? std::ungetc(static_cast<int>(cpu.Regs()[0]), fp) : EOF;
        if (fp) PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fgets", [state](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        int sz = static_cast<int>(cpu.Regs()[1]);
        uint32_t g_fp = cpu.Regs()[2];
        FILE* fp = state->LookupFile(g_fp);
        if (!fp || sz <= 0) {
            cpu.Regs()[0] = 0;
            return true;
        }
        std::vector<char> buf(static_cast<size_t>(sz), 0);
        char* r = std::fgets(buf.data(), sz, fp);
        PosixState::SyncFileFlags(cpu.Memory(), g_fp, fp);
        if (!r) {
            cpu.Regs()[0] = 0;
        } else {
            cpu.Memory().WriteBytes(dst, buf.data(), std::strlen(buf.data()) + 1);
            cpu.Regs()[0] = dst;
        }
        return true;
    });
    auto fputc_fn = [state](GuestCpu& cpu) {
        int ch = static_cast<int>(cpu.Regs()[0]);
        FILE* fp = state->LookupFile(cpu.Regs()[1]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::fputc(ch, fp)) : static_cast<uint32_t>(EOF);
        return true;
    };
    thunks.RegisterThunk("fputc", fputc_fn);
    thunks.RegisterThunk("putc", fputc_fn);
    thunks.RegisterThunk("fputs", [state](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 8192);
        FILE* fp = state->LookupFile(cpu.Regs()[1]);
        if (fp == stdout || fp == stderr) {
            LogInfo("[guest stdio] %s", s.c_str());
            cpu.Regs()[0] = 0;
        } else {
            cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::fputs(s.c_str(), fp)) : static_cast<uint32_t>(EOF);
        }
        return true;
    });
    thunks.RegisterThunk("fprintf", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        GuestVarArgs va(cpu, 2);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        if (!fp || fp == stdout || fp == stderr) {
            LogInfo("[guest fprintf] %s", res.c_str());
        } else {
            std::fwrite(res.data(), 1, res.size(), fp);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    thunks.RegisterThunk("vfprintf", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        GuestVarArgs va(cpu, cpu.Regs()[2], true);
        std::string res = FormatGuestPrintf(cpu.Memory(), fmt, va);
        if (!fp || fp == stdout || fp == stderr) {
            LogInfo("[guest vfprintf] %s", res.c_str());
        } else {
            std::fwrite(res.data(), 1, res.size(), fp);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(res.size());
        return true;
    });
    thunks.RegisterThunk("setvbuf", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("perror", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 512);
        LogWarn("[guest perror] %s: errno=%u", s.c_str(), cpu.Memory().Read32(cpu.ErrnoAddr()));
        return true;
    });
    thunks.RegisterThunk("remove", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int r = std::remove(p.c_str());
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("rename", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 2048);
        int r = std::rename(a.c_str(), b.c_str());
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });

    // Basic sscanf / fscanf (handles %d, %u, %x, %f, %lf, %s, %c)
    auto do_sscanf = [](GuestCpu& cpu, const std::string& input, const std::string& fmt, uint32_t first_arg_reg) -> int {
        GuestVarArgs va(cpu, first_arg_reg);
        const char* p = input.c_str();
        int matched = 0;
        for (size_t i = 0; i < fmt.size() && *p; ++i) {
            if (std::isspace(static_cast<unsigned char>(fmt[i]))) {
                while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
                continue;
            }
            if (fmt[i] != '%') {
                if (*p != fmt[i]) break;
                ++p;
                continue;
            }
            ++i;
            bool suppress = false;
            if (i < fmt.size() && fmt[i] == '*') { suppress = true; ++i; }
            int width = 0;
            while (i < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[i]))) {
                width = width * 10 + (fmt[i] - '0');
                ++i;
            }
            int lcount = 0;
            while (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'h')) {
                if (fmt[i] == 'l') lcount++;
                ++i;
            }
            if (i >= fmt.size()) break;
            char conv = fmt[i];
            if (conv != 'c') {
                while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
            }
            if (!*p) break;
            uint32_t out_ptr = suppress ? 0 : va.NextU32();
            if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X') {
                int base = (conv == 'x' || conv == 'X') ? 16 : (conv == 'i' ? 0 : 10);
                char* endp = nullptr;
                long long v = std::strtoll(p, &endp, base);
                if (endp == p) break;
                p = endp;
                if (!suppress && out_ptr) {
                    if (lcount >= 2) cpu.Memory().Write64(out_ptr, static_cast<uint64_t>(v));
                    else cpu.Memory().Write32(out_ptr, static_cast<uint32_t>(v));
                    matched++;
                }
            } else if (conv == 'f' || conv == 'g' || conv == 'e') {
                char* endp = nullptr;
                double v = std::strtod(p, &endp);
                if (endp == p) break;
                p = endp;
                if (!suppress && out_ptr) {
                    if (lcount >= 1) {
                        uint64_t bits;
                        std::memcpy(&bits, &v, 8);
                        cpu.Memory().Write64(out_ptr, bits);
                    } else {
                        cpu.Memory().Write32(out_ptr, FloatToBits(static_cast<float>(v)));
                    }
                    matched++;
                }
            } else if (conv == 's') {
                std::string tok;
                while (*p && !std::isspace(static_cast<unsigned char>(*p)) && (width == 0 || static_cast<int>(tok.size()) < width)) {
                    tok.push_back(*p++);
                }
                if (tok.empty()) break;
                if (!suppress && out_ptr) {
                    cpu.Memory().WriteBytes(out_ptr, tok.c_str(), tok.size() + 1);
                    matched++;
                }
            } else if (conv == 'c') {
                char c = *p++;
                if (!suppress && out_ptr) {
                    cpu.Memory().Write8(out_ptr, static_cast<uint8_t>(c));
                    matched++;
                }
            } else {
                break;
            }
        }
        return matched;
    };
    thunks.RegisterThunk("sscanf", [do_sscanf](GuestCpu& cpu) {
        std::string in = cpu.Memory().ReadCString(cpu.Regs()[0], 8192);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 1024);
        cpu.Regs()[0] = static_cast<uint32_t>(do_sscanf(cpu, in, fmt, 2));
        return true;
    });
    thunks.RegisterThunk("fscanf", [state, do_sscanf](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 1024);
        if (!fp) {
            cpu.Regs()[0] = static_cast<uint32_t>(EOF);
            return true;
        }
        char line[1024] = {0};
        if (!std::fgets(line, sizeof(line), fp)) {
            cpu.Regs()[0] = static_cast<uint32_t>(EOF);
            return true;
        }
        cpu.Regs()[0] = static_cast<uint32_t>(do_sscanf(cpu, line, fmt, 2));
        return true;
    });

    // ===== 3. POSIX File Descriptors & Filesystem =====
    thunks.RegisterThunk("open", [](GuestCpu& cpu) {
        std::string path = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int flags = static_cast<int>(cpu.Regs()[1]);
        mode_t mode = static_cast<mode_t>(cpu.Regs()[2]);
        int fd = ::open(path.c_str(), flags, mode);
        if (fd < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(fd);
        return true;
    });
    thunks.RegisterThunk("close", [](GuestCpu& cpu) {
        int r = ::close(static_cast<int>(cpu.Regs()[0]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("read", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        uint32_t dst = cpu.Regs()[1];
        size_t cnt = cpu.Regs()[2];
        std::vector<uint8_t> buf(cnt);
        ssize_t r = ::read(fd, buf.data(), cnt);
        if (r > 0) cpu.Memory().WriteBytes(dst, buf.data(), static_cast<size_t>(r));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("pread", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        uint32_t dst = cpu.Regs()[1];
        size_t cnt = cpu.Regs()[2];
        off_t off = static_cast<int32_t>(cpu.Regs()[3]);
        std::vector<uint8_t> buf(cnt);
        ssize_t r = ::pread(fd, buf.data(), cnt, off);
        if (r > 0) cpu.Memory().WriteBytes(dst, buf.data(), static_cast<size_t>(r));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("write", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        uint32_t src = cpu.Regs()[1];
        size_t cnt = cpu.Regs()[2];
        std::vector<uint8_t> buf(cnt);
        cpu.Memory().ReadBytes(src, buf.data(), cnt);
        ssize_t r = ::write(fd, buf.data(), cnt);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("writev", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        uint32_t iov_addr = cpu.Regs()[1];
        int iovcnt = static_cast<int>(cpu.Regs()[2]);
        ssize_t total = 0;
        for (int i = 0; i < iovcnt; ++i) {
            uint32_t base = cpu.Memory().Read32(iov_addr + static_cast<uint32_t>(i * 8));
            uint32_t len = cpu.Memory().Read32(iov_addr + static_cast<uint32_t>(i * 8 + 4));
            if (len == 0) continue;
            std::vector<uint8_t> buf(len);
            cpu.Memory().ReadBytes(base, buf.data(), len);
            ssize_t r = ::write(fd, buf.data(), len);
            if (r < 0) {
                SetGuestErrno(cpu, errno);
                total = -1;
                break;
            }
            total += r;
        }
        cpu.Regs()[0] = static_cast<uint32_t>(total);
        return true;
    });
    thunks.RegisterThunk("lseek", [](GuestCpu& cpu) {
        off_t r = ::lseek(static_cast<int>(cpu.Regs()[0]),
                          static_cast<int32_t>(cpu.Regs()[1]),
                          static_cast<int>(cpu.Regs()[2]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("stat", [](GuestCpu& cpu) {
        std::string path = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        struct stat st {};
        int r = ::stat(path.c_str(), &st);
        if (r == 0 && cpu.Regs()[1]) WriteBionicStat32(cpu.Memory(), cpu.Regs()[1], st);
        else if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fstat", [](GuestCpu& cpu) {
        struct stat st {};
        int r = ::fstat(static_cast<int>(cpu.Regs()[0]), &st);
        if (r == 0 && cpu.Regs()[1]) WriteBionicStat32(cpu.Memory(), cpu.Regs()[1], st);
        else if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("access", [](GuestCpu& cpu) {
        std::string path = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int r = ::access(path.c_str(), static_cast<int>(cpu.Regs()[1]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fcntl", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        int cmd = static_cast<int>(cpu.Regs()[1]);
        uint32_t arg = cpu.Regs()[2];
        int r = -1;
        if (cmd == F_GETLK || cmd == F_SETLK || cmd == F_SETLKW) {
            struct flock fl {};
            if (arg && cpu.Memory().IsMapped(arg)) {
                fl.l_type = static_cast<short>(cpu.Memory().Read16(arg + 0));
                fl.l_whence = static_cast<short>(cpu.Memory().Read16(arg + 2));
                fl.l_start = static_cast<off_t>(static_cast<int32_t>(cpu.Memory().Read32(arg + 4)));
                fl.l_len = static_cast<off_t>(static_cast<int32_t>(cpu.Memory().Read32(arg + 8)));
                fl.l_pid = static_cast<pid_t>(static_cast<int32_t>(cpu.Memory().Read32(arg + 12)));
            }
            r = ::fcntl(fd, cmd, &fl);
            if (r >= 0 && cmd == F_GETLK && arg && cpu.Memory().IsMapped(arg)) {
                cpu.Memory().Write16(arg + 0, static_cast<uint16_t>(fl.l_type));
                cpu.Memory().Write16(arg + 2, static_cast<uint16_t>(fl.l_whence));
                cpu.Memory().Write32(arg + 4, static_cast<uint32_t>(fl.l_start));
                cpu.Memory().Write32(arg + 8, static_cast<uint32_t>(fl.l_len));
                cpu.Memory().Write32(arg + 12, static_cast<uint32_t>(fl.l_pid));
            }
        } else if (cmd == 12 || cmd == 13 || cmd == 14) {
            // ARM32 F_GETLK64(12) / F_SETLK64(13) / F_SETLKW64(14) -> map to 64-bit F_GETLK/SETLK/SETLKW
            int host_cmd = (cmd == 12) ? F_GETLK : (cmd == 13 ? F_SETLK : F_SETLKW);
            struct flock fl {};
            if (arg && cpu.Memory().IsMapped(arg)) {
                fl.l_type = static_cast<short>(cpu.Memory().Read16(arg + 0));
                fl.l_whence = static_cast<short>(cpu.Memory().Read16(arg + 2));
                fl.l_start = static_cast<off_t>(static_cast<int64_t>(cpu.Memory().Read64(arg + 8)));
                fl.l_len = static_cast<off_t>(static_cast<int64_t>(cpu.Memory().Read64(arg + 16)));
                fl.l_pid = static_cast<pid_t>(static_cast<int32_t>(cpu.Memory().Read32(arg + 24)));
            }
            r = ::fcntl(fd, host_cmd, &fl);
            if (r >= 0 && cmd == 12 && arg && cpu.Memory().IsMapped(arg)) {
                cpu.Memory().Write16(arg + 0, static_cast<uint16_t>(fl.l_type));
                cpu.Memory().Write16(arg + 2, static_cast<uint16_t>(fl.l_whence));
                cpu.Memory().Write64(arg + 8, static_cast<uint64_t>(fl.l_start));
                cpu.Memory().Write64(arg + 16, static_cast<uint64_t>(fl.l_len));
                cpu.Memory().Write32(arg + 24, static_cast<uint32_t>(fl.l_pid));
            }
        } else {
            r = ::fcntl(fd, cmd, static_cast<int>(arg));
        }
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("ioctl", [](GuestCpu& cpu) {
        int fd = static_cast<int>(cpu.Regs()[0]);
        unsigned long req = cpu.Regs()[1];
        uint32_t arg = cpu.Regs()[2];
        int val = arg ? static_cast<int>(cpu.Memory().Read32(arg)) : 0;
        int r = ::ioctl(fd, req, arg ? &val : nullptr);
        if (r >= 0 && arg) cpu.Memory().Write32(arg, static_cast<uint32_t>(val));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("fsync", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::fsync(static_cast<int>(cpu.Regs()[0])));
        return true;
    });
    thunks.RegisterThunk("fdatasync", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::fdatasync(static_cast<int>(cpu.Regs()[0])));
        return true;
    });
    thunks.RegisterThunk("ftruncate", [](GuestCpu& cpu) {
        int r = ::ftruncate(static_cast<int>(cpu.Regs()[0]), static_cast<int32_t>(cpu.Regs()[1]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("chmod", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        cpu.Regs()[0] = static_cast<uint32_t>(::chmod(p.c_str(), static_cast<mode_t>(cpu.Regs()[1])));
        return true;
    });
    thunks.RegisterThunk("mkdir", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int r = ::mkdir(p.c_str(), static_cast<mode_t>(cpu.Regs()[1]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("rmdir", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int r = ::rmdir(p.c_str());
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("unlink", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        int r = ::unlink(p.c_str());
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("utime", [](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        uint32_t times_ptr = cpu.Regs()[1];
        struct utimbuf tb {};
        if (times_ptr) {
            tb.actime = static_cast<time_t>(cpu.Memory().Read32(times_ptr));
            tb.modtime = static_cast<time_t>(cpu.Memory().Read32(times_ptr + 4));
        }
        int r = ::utime(p.c_str(), times_ptr ? &tb : nullptr);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("opendir", [state](GuestCpu& cpu) {
        std::string p = cpu.Memory().ReadCString(cpu.Regs()[0], 2048);
        DIR* d = ::opendir(p.c_str());
        if (!d) {
            SetGuestErrno(cpu, errno);
            cpu.Regs()[0] = 0;
            return true;
        }
        uint32_t g_dir = cpu.Memory().GuestCalloc(1, 32);
        uint32_t g_buf = cpu.Memory().GuestMalloc(280, 8);
        if (!g_dir || !g_buf) {
            if (g_dir) cpu.Memory().GuestFree(g_dir);
            if (g_buf) cpu.Memory().GuestFree(g_buf);
            ::closedir(d);
            cpu.Regs()[0] = 0;
            return true;
        }
        cpu.Memory().Write32(g_dir, static_cast<uint32_t>(::dirfd(d)));
        std::lock_guard<std::mutex> lock(state->mutex);
        state->dirs[g_dir] = d;
        state->dir_dirent_bufs[g_dir] = g_buf;
        cpu.Regs()[0] = g_dir;
        return true;
    });
    thunks.RegisterThunk("readdir", [state](GuestCpu& cpu) {
        uint32_t id = cpu.Regs()[0];
        DIR* d = nullptr;
        uint32_t buf_addr = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            auto it = state->dirs.find(id);
            if (it != state->dirs.end()) {
                d = it->second;
                buf_addr = state->dir_dirent_bufs[id];
            }
        }
        if (!d || !buf_addr) {
            cpu.Regs()[0] = 0;
            return true;
        }
        struct dirent* ent = ::readdir(d);
        if (!ent) {
            cpu.Regs()[0] = 0;
            return true;
        }
        uint8_t out[280] = {0};
        uint64_t ino = static_cast<uint64_t>(ent->d_ino);
        int64_t off = static_cast<int64_t>(ent->d_off);
        uint16_t reclen = ent->d_reclen;
        uint8_t dtype = ent->d_type;
        std::memcpy(out + 0, &ino, 8);
        std::memcpy(out + 8, &off, 8);
        std::memcpy(out + 16, &reclen, 2);
        out[18] = dtype;
        std::strncpy(reinterpret_cast<char*>(out + 19), ent->d_name, 255);
        cpu.Memory().WriteBytes(buf_addr, out, sizeof(out));
        cpu.Regs()[0] = buf_addr;
        return true;
    });
    thunks.RegisterThunk("closedir", [state](GuestCpu& cpu) {
        uint32_t id = cpu.Regs()[0];
        DIR* d = nullptr;
        uint32_t buf_addr = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            auto it = state->dirs.find(id);
            if (it != state->dirs.end()) {
                d = it->second;
                buf_addr = state->dir_dirent_bufs[id];
                state->dirs.erase(it);
                state->dir_dirent_bufs.erase(id);
            }
        }
        if (buf_addr) cpu.Memory().GuestFree(buf_addr);
        if (d) cpu.Memory().GuestFree(id);
        cpu.Regs()[0] = d ? static_cast<uint32_t>(::closedir(d)) : static_cast<uint32_t>(-1);
        return true;
    });
    thunks.RegisterThunk("pipe", [](GuestCpu& cpu) {
        int fds[2] = {-1, -1};
        int r = ::pipe(fds);
        if (r == 0 && cpu.Regs()[0]) {
            cpu.Memory().Write32(cpu.Regs()[0] + 0, static_cast<uint32_t>(fds[0]));
            cpu.Memory().Write32(cpu.Regs()[0] + 4, static_cast<uint32_t>(fds[1]));
        } else if (r < 0) {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("poll", [](GuestCpu& cpu) {
        uint32_t fds_addr = cpu.Regs()[0];
        nfds_t nfds = cpu.Regs()[1];
        int timeout = static_cast<int>(cpu.Regs()[2]);
        std::vector<struct pollfd> pfds(nfds);
        if (nfds > 0) cpu.Memory().ReadBytes(fds_addr, pfds.data(), nfds * sizeof(struct pollfd));
        int r = ::poll(pfds.data(), nfds, timeout);
        if (nfds > 0) cpu.Memory().WriteBytes(fds_addr, pfds.data(), nfds * sizeof(struct pollfd));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("select", [](GuestCpu& cpu) {
        int nfds = static_cast<int>(cpu.Regs()[0]);
        uint32_t rfds_addr = cpu.Regs()[1];
        uint32_t wfds_addr = cpu.Regs()[2];
        uint32_t efds_addr = cpu.Regs()[3];
        uint32_t tv_addr = ReadStackArg(cpu, 0);
        fd_set rfds, wfds, efds;
        FD_ZERO(&rfds); FD_ZERO(&wfds); FD_ZERO(&efds);
        auto load_set = [&](uint32_t addr, fd_set& dst) {
            if (!addr) return;
            for (int fd = 0; fd < nfds && fd < FD_SETSIZE; ++fd) {
                uint32_t word = cpu.Memory().Read32(addr + static_cast<uint32_t>((fd / 32) * 4));
                if ((word & (1u << (fd % 32))) != 0) FD_SET(fd, &dst);
            }
        };
        auto store_set = [&](uint32_t addr, const fd_set& src) {
            if (!addr) return;
            size_t words = static_cast<size_t>((nfds + 31) / 32);
            for (size_t w = 0; w < words; ++w) {
                uint32_t val = 0;
                for (int b = 0; b < 32; ++b) {
                    int fd = static_cast<int>(w * 32 + b);
                    if (fd < nfds && fd < FD_SETSIZE && FD_ISSET(fd, &src)) val |= (1u << b);
                }
                cpu.Memory().Write32(addr + static_cast<uint32_t>(w * 4), val);
            }
        };
        load_set(rfds_addr, rfds);
        load_set(wfds_addr, wfds);
        load_set(efds_addr, efds);
        struct timeval tv {};
        if (tv_addr) {
            tv.tv_sec = static_cast<int32_t>(cpu.Memory().Read32(tv_addr));
            tv.tv_usec = static_cast<int32_t>(cpu.Memory().Read32(tv_addr + 4));
        }
        int r = ::select(nfds, rfds_addr ? &rfds : nullptr, wfds_addr ? &wfds : nullptr,
                         efds_addr ? &efds : nullptr, tv_addr ? &tv : nullptr);
        if (r >= 0) {
            store_set(rfds_addr, rfds);
            store_set(wfds_addr, wfds);
            store_set(efds_addr, efds);
        } else {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("epoll_create", [](GuestCpu& cpu) {
        int r = ::epoll_create(static_cast<int>(cpu.Regs()[0]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("epoll_ctl", [](GuestCpu& cpu) {
        struct epoll_event ev {};
        if (cpu.Regs()[3]) cpu.Memory().ReadBytes(cpu.Regs()[3], &ev, sizeof(ev));
        int r = ::epoll_ctl(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]),
                            static_cast<int>(cpu.Regs()[2]), cpu.Regs()[3] ? &ev : nullptr);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("epoll_wait", [](GuestCpu& cpu) {
        int maxev = static_cast<int>(cpu.Regs()[2]);
        std::vector<struct epoll_event> evs(maxev > 0 ? static_cast<size_t>(maxev) : 1);
        int r = ::epoll_wait(static_cast<int>(cpu.Regs()[0]), evs.data(), maxev,
                             static_cast<int>(cpu.Regs()[3]));
        if (r > 0 && cpu.Regs()[1]) {
            cpu.Memory().WriteBytes(cpu.Regs()[1], evs.data(), static_cast<size_t>(r) * sizeof(struct epoll_event));
        } else if (r < 0) {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });

    // ===== 4. Sockets & Networking =====
    thunks.RegisterThunk("socket", [](GuestCpu& cpu) {
        int r = ::socket(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]), static_cast<int>(cpu.Regs()[2]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("bind", [](GuestCpu& cpu) {
        socklen_t len = cpu.Regs()[2];
        std::vector<uint8_t> sa(len);
        if (len > 0) cpu.Memory().ReadBytes(cpu.Regs()[1], sa.data(), len);
        int r = ::bind(static_cast<int>(cpu.Regs()[0]), reinterpret_cast<struct sockaddr*>(sa.data()), len);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("listen", [](GuestCpu& cpu) {
        int r = ::listen(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("accept", [](GuestCpu& cpu) {
        socklen_t len = cpu.Regs()[2] ? cpu.Memory().Read32(cpu.Regs()[2]) : 0;
        std::vector<uint8_t> sa(len > 0 ? len : 128);
        int r = ::accept(static_cast<int>(cpu.Regs()[0]),
                         cpu.Regs()[1] ? reinterpret_cast<struct sockaddr*>(sa.data()) : nullptr,
                         cpu.Regs()[2] ? &len : nullptr);
        if (r >= 0) {
            if (cpu.Regs()[1] && len > 0) cpu.Memory().WriteBytes(cpu.Regs()[1], sa.data(), len);
            if (cpu.Regs()[2]) cpu.Memory().Write32(cpu.Regs()[2], len);
        } else {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("connect", [](GuestCpu& cpu) {
        socklen_t len = cpu.Regs()[2];
        std::vector<uint8_t> sa(len);
        if (len > 0) cpu.Memory().ReadBytes(cpu.Regs()[1], sa.data(), len);
        int r = ::connect(static_cast<int>(cpu.Regs()[0]), reinterpret_cast<struct sockaddr*>(sa.data()), len);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("send", [](GuestCpu& cpu) {
        size_t len = cpu.Regs()[2];
        std::vector<uint8_t> buf(len);
        if (len > 0) cpu.Memory().ReadBytes(cpu.Regs()[1], buf.data(), len);
        ssize_t r = ::send(static_cast<int>(cpu.Regs()[0]), buf.data(), len, static_cast<int>(cpu.Regs()[3]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("sendto", [](GuestCpu& cpu) {
        size_t len = cpu.Regs()[2];
        int flags = static_cast<int>(cpu.Regs()[3]);
        uint32_t addr_ptr = ReadStackArg(cpu, 0);
        socklen_t addr_len = ReadStackArg(cpu, 1);
        std::vector<uint8_t> buf(len);
        if (len > 0) cpu.Memory().ReadBytes(cpu.Regs()[1], buf.data(), len);
        std::vector<uint8_t> sa(addr_len);
        if (addr_ptr && addr_len > 0) cpu.Memory().ReadBytes(addr_ptr, sa.data(), addr_len);
        ssize_t r = ::sendto(static_cast<int>(cpu.Regs()[0]), buf.data(), len, flags,
                             addr_ptr ? reinterpret_cast<struct sockaddr*>(sa.data()) : nullptr, addr_len);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("recv", [](GuestCpu& cpu) {
        size_t len = cpu.Regs()[2];
        std::vector<uint8_t> buf(len);
        ssize_t r = ::recv(static_cast<int>(cpu.Regs()[0]), buf.data(), len, static_cast<int>(cpu.Regs()[3]));
        if (r > 0) cpu.Memory().WriteBytes(cpu.Regs()[1], buf.data(), static_cast<size_t>(r));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("recvfrom", [](GuestCpu& cpu) {
        size_t len = cpu.Regs()[2];
        int flags = static_cast<int>(cpu.Regs()[3]);
        uint32_t addr_ptr = ReadStackArg(cpu, 0);
        uint32_t addrlen_ptr = ReadStackArg(cpu, 1);
        socklen_t alen = addrlen_ptr ? cpu.Memory().Read32(addrlen_ptr) : 0;
        std::vector<uint8_t> buf(len);
        std::vector<uint8_t> sa(alen > 0 ? alen : 128);
        ssize_t r = ::recvfrom(static_cast<int>(cpu.Regs()[0]), buf.data(), len, flags,
                               addr_ptr ? reinterpret_cast<struct sockaddr*>(sa.data()) : nullptr,
                               addrlen_ptr ? &alen : nullptr);
        if (r > 0) cpu.Memory().WriteBytes(cpu.Regs()[1], buf.data(), static_cast<size_t>(r));
        if (r >= 0) {
            if (addr_ptr && alen > 0) cpu.Memory().WriteBytes(addr_ptr, sa.data(), alen);
            if (addrlen_ptr) cpu.Memory().Write32(addrlen_ptr, alen);
        } else {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("sendmsg", [](GuestCpu& cpu) {
        SetGuestErrno(cpu, ENOSYS);
        cpu.Regs()[0] = static_cast<uint32_t>(-1);
        return true;
    });
    thunks.RegisterThunk("recvmsg", [](GuestCpu& cpu) {
        SetGuestErrno(cpu, ENOSYS);
        cpu.Regs()[0] = static_cast<uint32_t>(-1);
        return true;
    });
    thunks.RegisterThunk("shutdown", [](GuestCpu& cpu) {
        int r = ::shutdown(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]));
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("setsockopt", [](GuestCpu& cpu) {
        socklen_t optlen = ReadStackArg(cpu, 0);
        std::vector<uint8_t> opt(optlen);
        if (optlen > 0 && cpu.Regs()[3]) cpu.Memory().ReadBytes(cpu.Regs()[3], opt.data(), optlen);
        int r = ::setsockopt(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]),
                             static_cast<int>(cpu.Regs()[2]), opt.data(), optlen);
        if (r < 0) SetGuestErrno(cpu, errno);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("getsockopt", [](GuestCpu& cpu) {
        uint32_t optlen_ptr = ReadStackArg(cpu, 0);
        socklen_t optlen = optlen_ptr ? cpu.Memory().Read32(optlen_ptr) : 0;
        std::vector<uint8_t> opt(optlen > 0 ? optlen : 64);
        int r = ::getsockopt(static_cast<int>(cpu.Regs()[0]), static_cast<int>(cpu.Regs()[1]),
                             static_cast<int>(cpu.Regs()[2]), opt.data(), &optlen);
        if (r == 0) {
            if (cpu.Regs()[3] && optlen > 0) cpu.Memory().WriteBytes(cpu.Regs()[3], opt.data(), optlen);
            if (optlen_ptr) cpu.Memory().Write32(optlen_ptr, optlen);
        } else {
            SetGuestErrno(cpu, errno);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("getsockname", [](GuestCpu& cpu) {
        socklen_t len = cpu.Regs()[2] ? cpu.Memory().Read32(cpu.Regs()[2]) : 0;
        std::vector<uint8_t> sa(len > 0 ? len : 128);
        int r = ::getsockname(static_cast<int>(cpu.Regs()[0]), reinterpret_cast<struct sockaddr*>(sa.data()), &len);
        if (r == 0) {
            if (cpu.Regs()[1] && len > 0) cpu.Memory().WriteBytes(cpu.Regs()[1], sa.data(), len);
            if (cpu.Regs()[2]) cpu.Memory().Write32(cpu.Regs()[2], len);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("getpeername", [](GuestCpu& cpu) {
        socklen_t len = cpu.Regs()[2] ? cpu.Memory().Read32(cpu.Regs()[2]) : 0;
        std::vector<uint8_t> sa(len > 0 ? len : 128);
        int r = ::getpeername(static_cast<int>(cpu.Regs()[0]), reinterpret_cast<struct sockaddr*>(sa.data()), &len);
        if (r == 0) {
            if (cpu.Regs()[1] && len > 0) cpu.Memory().WriteBytes(cpu.Regs()[1], sa.data(), len);
            if (cpu.Regs()[2]) cpu.Memory().Write32(cpu.Regs()[2], len);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("getaddrinfo", [](GuestCpu& cpu) {
        std::string node = cpu.Regs()[0] ? cpu.Memory().ReadCString(cpu.Regs()[0], 512) : "";
        std::string service = cpu.Regs()[1] ? cpu.Memory().ReadCString(cpu.Regs()[1], 128) : "";
        struct addrinfo hints {};
        if (cpu.Regs()[2]) {
            hints.ai_flags = static_cast<int>(cpu.Memory().Read32(cpu.Regs()[2] + 0));
            hints.ai_family = static_cast<int>(cpu.Memory().Read32(cpu.Regs()[2] + 4));
            hints.ai_socktype = static_cast<int>(cpu.Memory().Read32(cpu.Regs()[2] + 8));
            hints.ai_protocol = static_cast<int>(cpu.Memory().Read32(cpu.Regs()[2] + 12));
        }
        struct addrinfo* res = nullptr;
        int r = ::getaddrinfo(cpu.Regs()[0] ? node.c_str() : nullptr,
                              cpu.Regs()[1] ? service.c_str() : nullptr,
                              cpu.Regs()[2] ? &hints : nullptr, &res);
        if (r == 0 && res && cpu.Regs()[3]) {
            uint32_t head = 0, prev = 0;
            for (auto* cur = res; cur; cur = cur->ai_next) {
                uint32_t g_ai = cpu.Memory().GuestCalloc(1, 32);
                uint32_t g_sa = cur->ai_addr ? cpu.Memory().GuestMalloc(cur->ai_addrlen, 4) : 0;
                if (g_sa) cpu.Memory().WriteBytes(g_sa, cur->ai_addr, cur->ai_addrlen);
                uint32_t g_cn = cur->ai_canonname ? cpu.Memory().WriteCStringToHeap(cur->ai_canonname) : 0;
                cpu.Memory().Write32(g_ai + 0, static_cast<uint32_t>(cur->ai_flags));
                cpu.Memory().Write32(g_ai + 4, static_cast<uint32_t>(cur->ai_family));
                cpu.Memory().Write32(g_ai + 8, static_cast<uint32_t>(cur->ai_socktype));
                cpu.Memory().Write32(g_ai + 12, static_cast<uint32_t>(cur->ai_protocol));
                cpu.Memory().Write32(g_ai + 16, static_cast<uint32_t>(cur->ai_addrlen));
                cpu.Memory().Write32(g_ai + 20, g_cn);
                cpu.Memory().Write32(g_ai + 24, g_sa);
                cpu.Memory().Write32(g_ai + 28, 0);
                if (!head) head = g_ai;
                if (prev) cpu.Memory().Write32(prev + 28, g_ai);
                prev = g_ai;
            }
            cpu.Memory().Write32(cpu.Regs()[3], head);
            ::freeaddrinfo(res);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("freeaddrinfo", [](GuestCpu& cpu) {
        uint32_t cur = cpu.Regs()[0];
        while (cur) {
            uint32_t next = cpu.Memory().Read32(cur + 28);
            uint32_t cn = cpu.Memory().Read32(cur + 20);
            uint32_t sa = cpu.Memory().Read32(cur + 24);
            if (cn) cpu.Memory().GuestFree(cn);
            if (sa) cpu.Memory().GuestFree(sa);
            cpu.Memory().GuestFree(cur);
            cur = next;
        }
        return true;
    });
    thunks.RegisterThunk("gai_strerror", [](GuestCpu& cpu) {
        const char* s = ::gai_strerror(static_cast<int>(cpu.Regs()[0]));
        cpu.Regs()[0] = cpu.Memory().WriteCStringToHeap(s ? s : "unknown error");
        return true;
    });
    thunks.RegisterThunk("gethostname", [](GuestCpu& cpu) {
        size_t len = cpu.Regs()[1];
        std::vector<char> buf(len > 0 ? len : 64, 0);
        int r = ::gethostname(buf.data(), buf.size());
        if (r == 0 && cpu.Regs()[0] && len > 0) cpu.Memory().WriteBytes(cpu.Regs()[0], buf.data(), len);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("gethostbyname", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("getnameinfo", [](GuestCpu& cpu) {
        socklen_t salen = cpu.Regs()[1];
        uint32_t host_ptr = cpu.Regs()[2];
        socklen_t hostlen = cpu.Regs()[3];
        uint32_t serv_ptr = ReadStackArg(cpu, 0);
        socklen_t servlen = ReadStackArg(cpu, 1);
        int flags = static_cast<int>(ReadStackArg(cpu, 2));
        std::vector<uint8_t> sa(salen);
        if (salen > 0) cpu.Memory().ReadBytes(cpu.Regs()[0], sa.data(), salen);
        std::vector<char> hbuf(hostlen > 0 ? hostlen : 1, 0);
        std::vector<char> sbuf(servlen > 0 ? servlen : 1, 0);
        int r = ::getnameinfo(reinterpret_cast<struct sockaddr*>(sa.data()), salen,
                              host_ptr ? hbuf.data() : nullptr, hostlen,
                              serv_ptr ? sbuf.data() : nullptr, servlen, flags);
        if (r == 0) {
            if (host_ptr && hostlen > 0) cpu.Memory().WriteBytes(host_ptr, hbuf.data(), hostlen);
            if (serv_ptr && servlen > 0) cpu.Memory().WriteBytes(serv_ptr, sbuf.data(), servlen);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("inet_addr", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 128);
        cpu.Regs()[0] = static_cast<uint32_t>(::inet_addr(s.c_str()));
        return true;
    });
    thunks.RegisterThunk("inet_ntoa", [state](GuestCpu& cpu) {
        struct in_addr in {};
        in.s_addr = cpu.Regs()[0];
        const char* s = ::inet_ntoa(in);
        if (!state->static_ntoa_buf) state->static_ntoa_buf = cpu.Memory().GuestMalloc(64, 4);
        cpu.Memory().WriteBytes(state->static_ntoa_buf, s, std::strlen(s) + 1);
        cpu.Regs()[0] = state->static_ntoa_buf;
        return true;
    });
    thunks.RegisterThunk("inet_ntop", [](GuestCpu& cpu) {
        int af = static_cast<int>(cpu.Regs()[0]);
        uint8_t src[16] = {0};
        cpu.Memory().ReadBytes(cpu.Regs()[1], src, af == AF_INET6 ? 16 : 4);
        socklen_t sz = cpu.Regs()[3];
        std::vector<char> dst(sz > 0 ? sz : 64, 0);
        const char* r = ::inet_ntop(af, src, dst.data(), sz);
        if (r && cpu.Regs()[2]) {
            cpu.Memory().WriteBytes(cpu.Regs()[2], dst.data(), std::strlen(dst.data()) + 1);
            cpu.Regs()[0] = cpu.Regs()[2];
        } else {
            cpu.Regs()[0] = 0;
        }
        return true;
    });
    thunks.RegisterThunk("inet_pton", [](GuestCpu& cpu) {
        int af = static_cast<int>(cpu.Regs()[0]);
        std::string src = cpu.Memory().ReadCString(cpu.Regs()[1], 128);
        uint8_t dst[16] = {0};
        int r = ::inet_pton(af, src.c_str(), dst);
        if (r == 1 && cpu.Regs()[2]) cpu.Memory().WriteBytes(cpu.Regs()[2], dst, af == AF_INET6 ? 16 : 4);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("if_nametoindex", [](GuestCpu& cpu) {
        std::string n = cpu.Memory().ReadCString(cpu.Regs()[0], 64);
        cpu.Regs()[0] = ::if_nametoindex(n.c_str());
        return true;
    });
    thunks.RegisterThunk("if_indextoname", [](GuestCpu& cpu) {
        char buf[IF_NAMESIZE + 1] = {0};
        char* r = ::if_indextoname(cpu.Regs()[0], buf);
        if (r && cpu.Regs()[1]) {
            cpu.Memory().WriteBytes(cpu.Regs()[1], buf, std::strlen(buf) + 1);
            cpu.Regs()[0] = cpu.Regs()[1];
        } else {
            cpu.Regs()[0] = 0;
        }
        return true;
    });

    // ===== 5. Time, Env, Locale, Uname, Misc =====
    thunks.RegisterThunk("clock", [](GuestCpu& cpu) {
        cpu.Regs()[0] = static_cast<uint32_t>(::clock());
        return true;
    });
    thunks.RegisterThunk("difftime", [](GuestCpu& cpu) {
        double d = std::difftime(static_cast<time_t>(static_cast<int32_t>(cpu.Regs()[0])),
                                 static_cast<time_t>(static_cast<int32_t>(cpu.Regs()[1])));
        DoubleToRegs(d, cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    thunks.RegisterThunk("gmtime_r", [](GuestCpu& cpu) {
        time_t t = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(cpu.Regs()[0])));
        struct tm res {};
        ::gmtime_r(&t, &res);
        if (cpu.Regs()[1]) WriteTm32(cpu.Memory(), cpu.Regs()[1], res);
        cpu.Regs()[0] = cpu.Regs()[1];
        return true;
    });
    thunks.RegisterThunk("gmtime", [state](GuestCpu& cpu) {
        time_t t = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(cpu.Regs()[0])));
        struct tm res {};
        ::gmtime_r(&t, &res);
        if (!state->static_tm_buf) state->static_tm_buf = cpu.Memory().GuestMalloc(64, 4);
        WriteTm32(cpu.Memory(), state->static_tm_buf, res);
        cpu.Regs()[0] = state->static_tm_buf;
        return true;
    });
    thunks.RegisterThunk("localtime_r", [](GuestCpu& cpu) {
        time_t t = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(cpu.Regs()[0])));
        struct tm res {};
        ::localtime_r(&t, &res);
        if (cpu.Regs()[1]) WriteTm32(cpu.Memory(), cpu.Regs()[1], res);
        cpu.Regs()[0] = cpu.Regs()[1];
        return true;
    });
    thunks.RegisterThunk("localtime", [state](GuestCpu& cpu) {
        time_t t = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(cpu.Regs()[0])));
        struct tm res {};
        ::localtime_r(&t, &res);
        if (!state->static_tm_buf) state->static_tm_buf = cpu.Memory().GuestMalloc(64, 4);
        WriteTm32(cpu.Memory(), state->static_tm_buf, res);
        cpu.Regs()[0] = state->static_tm_buf;
        return true;
    });
    thunks.RegisterThunk("ctime", [state](GuestCpu& cpu) {
        time_t t = static_cast<time_t>(static_cast<int32_t>(cpu.Memory().Read32(cpu.Regs()[0])));
        char buf[64] = {0};
        ::ctime_r(&t, buf);
        if (!state->static_ctime_buf) state->static_ctime_buf = cpu.Memory().GuestMalloc(64, 4);
        cpu.Memory().WriteBytes(state->static_ctime_buf, buf, std::strlen(buf) + 1);
        cpu.Regs()[0] = state->static_ctime_buf;
        return true;
    });
    thunks.RegisterThunk("mktime", [](GuestCpu& cpu) {
        struct tm t {};
        ReadTm32(cpu.Memory(), cpu.Regs()[0], t);
        time_t r = ::mktime(&t);
        WriteTm32(cpu.Memory(), cpu.Regs()[0], t);
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("strftime", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        size_t maxsz = cpu.Regs()[1];
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[2], 512);
        struct tm t {};
        ReadTm32(cpu.Memory(), cpu.Regs()[3], t);
        std::vector<char> buf(maxsz > 0 ? maxsz : 1, 0);
        size_t n = std::strftime(buf.data(), maxsz, fmt.c_str(), &t);
        if (dst && maxsz > 0) cpu.Memory().WriteBytes(dst, buf.data(), std::min(n + 1, maxsz));
        cpu.Regs()[0] = static_cast<uint32_t>(n);
        return true;
    });
    thunks.RegisterThunk("strptime", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 512);
        std::string fmt = cpu.Memory().ReadCString(cpu.Regs()[1], 512);
        struct tm t {};
        if (cpu.Regs()[2]) ReadTm32(cpu.Memory(), cpu.Regs()[2], t);
        char* endp = ::strptime(s.c_str(), fmt.c_str(), &t);
        if (endp && cpu.Regs()[2]) WriteTm32(cpu.Memory(), cpu.Regs()[2], t);
        cpu.Regs()[0] = endp ? (cpu.Regs()[0] + static_cast<uint32_t>(endp - s.c_str())) : 0;
        return true;
    });
    thunks.RegisterThunk("tzset", [](GuestCpu&) {
        ::tzset();
        return true;
    });
    thunks.RegisterThunk("setenv", [](GuestCpu& cpu) {
        std::string k = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        std::string v = cpu.Memory().ReadCString(cpu.Regs()[1], 1024);
        cpu.Regs()[0] = static_cast<uint32_t>(::setenv(k.c_str(), v.c_str(), static_cast<int>(cpu.Regs()[2])));
        return true;
    });
    thunks.RegisterThunk("unsetenv", [](GuestCpu& cpu) {
        std::string k = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        cpu.Regs()[0] = static_cast<uint32_t>(::unsetenv(k.c_str()));
        return true;
    });
    thunks.RegisterThunk("setlocale", [state](GuestCpu& cpu) {
        if (!state->static_locale_buf) state->static_locale_buf = cpu.Memory().WriteCStringToHeap("C");
        cpu.Regs()[0] = state->static_locale_buf;
        return true;
    });
    thunks.RegisterThunk("uname", [](GuestCpu& cpu) {
        struct utsname u {};
        int r = ::uname(&u);
        if (r == 0 && cpu.Regs()[0]) {
            // Android utsname has 6 fields of 65 bytes each (sysname, nodename, release, version, machine, domainname)
            uint8_t buf[6 * 65] = {0};
            std::strncpy(reinterpret_cast<char*>(buf + 0), u.sysname, 64);
            std::strncpy(reinterpret_cast<char*>(buf + 65), u.nodename, 64);
            std::strncpy(reinterpret_cast<char*>(buf + 130), u.release, 64);
            std::strncpy(reinterpret_cast<char*>(buf + 195), u.version, 64);
            std::strncpy(reinterpret_cast<char*>(buf + 260), "armv7l", 64);
            cpu.Memory().WriteBytes(cpu.Regs()[0], buf, sizeof(buf));
        }
        cpu.Regs()[0] = static_cast<uint32_t>(r);
        return true;
    });
    thunks.RegisterThunk("getuid", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(::getuid()); return true; });
    thunks.RegisterThunk("geteuid", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(::geteuid()); return true; });
    thunks.RegisterThunk("_exit", [](GuestCpu& cpu) { cpu.HaltWithError("Guest called _exit()"); return false; });
    thunks.RegisterThunk("sleep", [](GuestCpu& cpu) {
        uint32_t sec = std::min<uint32_t>(cpu.Regs()[0], 1u);
        if (sec > 0) ::usleep(sec * 100000u);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("lrand48", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(::lrand48()); return true; });
    thunks.RegisterThunk("srand48", [](GuestCpu& cpu) { ::srand48(static_cast<long>(cpu.Regs()[0])); return true; });
    thunks.RegisterThunk("nearbyintf", [](GuestCpu& cpu) {
        cpu.Regs()[0] = FloatToBits(::nearbyintf(BitsToFloat(cpu.Regs()[0])));
        return true;
    });
    thunks.RegisterThunk("rint", [](GuestCpu& cpu) {
        DoubleToRegs(::rint(RegsToDouble(cpu.Regs()[0], cpu.Regs()[1])), cpu.Regs()[0], cpu.Regs()[1]);
        return true;
    });
    thunks.RegisterThunk("setpriority", [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; });
    thunks.RegisterThunk("__assert2", [](GuestCpu& cpu) {
        std::string file = cpu.Memory().ReadCString(cpu.Regs()[0], 256);
        uint32_t line = cpu.Regs()[1];
        std::string fn = cpu.Memory().ReadCString(cpu.Regs()[2], 256);
        std::string expr = cpu.Memory().ReadCString(cpu.Regs()[3], 256);
        char msg[512];
        snprintf(msg, sizeof(msg), "Guest __assert2 failed: %s:%u (%s): %s",
                 file.c_str(), line, fn.c_str(), expr.c_str());
        cpu.HaltWithError(msg);
        return false;
    });
    thunks.RegisterThunk("syscall", [](GuestCpu& cpu) {
        int num = static_cast<int>(cpu.Regs()[0]);
        // ARM32 SYS_gettid = 224, SYS_futex = 240
        if (num == 224) {
            cpu.Regs()[0] = static_cast<uint32_t>(::gettid());
            return true;
        }
        LogWarn("Guest syscall(%d) stubbed -> -1 (ENOSYS)", num);
        SetGuestErrno(cpu, ENOSYS);
        cpu.Regs()[0] = static_cast<uint32_t>(-1);
        return true;
    });

    // ===== 6. Remaining Strings & Ctype =====
    thunks.RegisterThunk("strerror", [state](GuestCpu& cpu) {
        int err = static_cast<int>(cpu.Regs()[0]);
        std::lock_guard<std::mutex> lock(state->mutex);
        auto it = state->strerror_cache.find(err);
        if (it != state->strerror_cache.end()) {
            cpu.Regs()[0] = it->second;
            return true;
        }
        const char* s = std::strerror(err);
        uint32_t addr = cpu.Memory().WriteCStringToHeap(s ? s : "Unknown error");
        state->strerror_cache[err] = addr;
        cpu.Regs()[0] = addr;
        return true;
    });
    thunks.RegisterThunk("strcoll", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        cpu.Regs()[0] = static_cast<uint32_t>(std::strcmp(a.c_str(), b.c_str()));
        return true;
    });
    thunks.RegisterThunk("strcspn", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        cpu.Regs()[0] = static_cast<uint32_t>(std::strcspn(a.c_str(), b.c_str()));
        return true;
    });
    thunks.RegisterThunk("strspn", [](GuestCpu& cpu) {
        std::string a = cpu.Memory().ReadCString(cpu.Regs()[0], 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        cpu.Regs()[0] = static_cast<uint32_t>(std::strspn(a.c_str(), b.c_str()));
        return true;
    });
    thunks.RegisterThunk("strpbrk", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0];
        std::string a = cpu.Memory().ReadCString(s, 65536);
        std::string b = cpu.Memory().ReadCString(cpu.Regs()[1], 4096);
        const char* p = std::strpbrk(a.c_str(), b.c_str());
        cpu.Regs()[0] = p ? (s + static_cast<uint32_t>(p - a.c_str())) : 0;
        return true;
    });
    thunks.RegisterThunk("strtoull", [](GuestCpu& cpu) {
        uint32_t nptr = cpu.Regs()[0];
        uint32_t endptr = cpu.Regs()[1];
        int base = static_cast<int>(cpu.Regs()[2]);
        std::string s = cpu.Memory().ReadCString(nptr, 256);
        char* endp = nullptr;
        unsigned long long v = std::strtoull(s.c_str(), &endp, base);
        if (endptr && endp) cpu.Memory().Write32(endptr, nptr + static_cast<uint32_t>(endp - s.c_str()));
        cpu.Regs()[0] = static_cast<uint32_t>(v & 0xFFFFFFFFu);
        cpu.Regs()[1] = static_cast<uint32_t>(v >> 32);
        return true;
    });
    thunks.RegisterThunk("strxfrm", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string src = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        size_t n = cpu.Regs()[2];
        if (dst && n > 0) {
            size_t copy = std::min(src.size(), n - 1);
            cpu.Memory().WriteBytes(dst, src.data(), copy);
            cpu.Memory().Write8(dst + static_cast<uint32_t>(copy), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(src.size());
        return true;
    });
    thunks.RegisterThunk("memmem", [](GuestCpu& cpu) {
        uint32_t hay_addr = cpu.Regs()[0];
        size_t hay_len = cpu.Regs()[1];
        uint32_t ned_addr = cpu.Regs()[2];
        size_t ned_len = cpu.Regs()[3];
        if (ned_len == 0) { cpu.Regs()[0] = hay_addr; return true; }
        if (ned_len > hay_len) { cpu.Regs()[0] = 0; return true; }
        std::vector<uint8_t> h(hay_len), n(ned_len);
        cpu.Memory().ReadBytes(hay_addr, h.data(), hay_len);
        cpu.Memory().ReadBytes(ned_addr, n.data(), ned_len);
        void* p = ::memmem(h.data(), hay_len, n.data(), ned_len);
        cpu.Regs()[0] = p ? (hay_addr + static_cast<uint32_t>(static_cast<uint8_t*>(p) - h.data())) : 0;
        return true;
    });
    thunks.RegisterThunk("isalnum", [](GuestCpu& cpu) { cpu.Regs()[0] = std::isalnum(static_cast<int>(cpu.Regs()[0])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("isspace", [](GuestCpu& cpu) { cpu.Regs()[0] = std::isspace(static_cast<int>(cpu.Regs()[0])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("isupper", [](GuestCpu& cpu) { cpu.Regs()[0] = std::isupper(static_cast<int>(cpu.Regs()[0])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("isxdigit", [](GuestCpu& cpu) { cpu.Regs()[0] = std::isxdigit(static_cast<int>(cpu.Regs()[0])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("tolower", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(std::tolower(static_cast<int>(cpu.Regs()[0]))); return true; });

    // ===== 7. Wide-char (wchar_t is 32-bit unsigned int on Android ARM32 & ARM64!) =====
    thunks.RegisterThunk("btowc", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(std::btowc(static_cast<int>(cpu.Regs()[0]))); return true; });
    thunks.RegisterThunk("wctob", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(std::wctob(static_cast<wint_t>(cpu.Regs()[0]))); return true; });
    thunks.RegisterThunk("iswctype", [](GuestCpu& cpu) { cpu.Regs()[0] = std::iswctype(static_cast<wint_t>(cpu.Regs()[0]), static_cast<wctype_t>(cpu.Regs()[1])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("iswspace", [](GuestCpu& cpu) { cpu.Regs()[0] = std::iswspace(static_cast<wint_t>(cpu.Regs()[0])) ? 1u : 0u; return true; });
    thunks.RegisterThunk("wctype", [](GuestCpu& cpu) {
        std::string s = cpu.Memory().ReadCString(cpu.Regs()[0], 64);
        cpu.Regs()[0] = static_cast<uint32_t>(std::wctype(s.c_str()));
        return true;
    });
    thunks.RegisterThunk("towlower", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(std::towlower(static_cast<wint_t>(cpu.Regs()[0]))); return true; });
    thunks.RegisterThunk("towupper", [](GuestCpu& cpu) { cpu.Regs()[0] = static_cast<uint32_t>(std::towupper(static_cast<wint_t>(cpu.Regs()[0]))); return true; });
    thunks.RegisterThunk("mbrtowc", [](GuestCpu& cpu) {
        uint32_t pwc = cpu.Regs()[0];
        uint32_t s = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        if (!s) { cpu.Regs()[0] = 0; return true; }
        if (n == 0) { cpu.Regs()[0] = static_cast<uint32_t>(-2); return true; }
        uint8_t b = cpu.Memory().Read8(s);
        if (pwc) cpu.Memory().Write32(pwc, b);
        cpu.Regs()[0] = (b == 0) ? 0u : 1u;
        return true;
    });
    thunks.RegisterThunk("wcrtomb", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0];
        uint32_t wc = cpu.Regs()[1];
        if (!s) { cpu.Regs()[0] = 1u; return true; }
        cpu.Memory().Write8(s, static_cast<uint8_t>(wc & 0xFFu));
        cpu.Regs()[0] = 1u;
        return true;
    });
    thunks.RegisterThunk("mbstowcs", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        std::string src = cpu.Memory().ReadCString(cpu.Regs()[1], 65536);
        size_t n = cpu.Regs()[2];
        size_t cnt = dst ? std::min(src.size(), n) : src.size();
        if (dst) {
            for (size_t i = 0; i < cnt; ++i) {
                cpu.Memory().Write32(dst + static_cast<uint32_t>(i * 4), static_cast<uint8_t>(src[i]));
            }
            if (cnt < n) cpu.Memory().Write32(dst + static_cast<uint32_t>(cnt * 4), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(cnt);
        return true;
    });
    thunks.RegisterThunk("wcstombs", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0];
        uint32_t src = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        size_t i = 0;
        while (true) {
            uint32_t wc = cpu.Memory().Read32(src + static_cast<uint32_t>(i * 4));
            if (wc == 0) break;
            if (dst && i < n) cpu.Memory().Write8(dst + static_cast<uint32_t>(i), static_cast<uint8_t>(wc & 0xFFu));
            ++i;
            if (dst && i >= n) break;
        }
        if (dst && i < n) cpu.Memory().Write8(dst + static_cast<uint32_t>(i), 0);
        cpu.Regs()[0] = static_cast<uint32_t>(i);
        return true;
    });
    thunks.RegisterThunk("wcslen", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0];
        uint32_t len = 0;
        while (s && cpu.Memory().Read32(s + len * 4u) != 0 && len < 65536) ++len;
        cpu.Regs()[0] = len;
        return true;
    });
    thunks.RegisterThunk("wcscoll", [](GuestCpu& cpu) {
        uint32_t a = cpu.Regs()[0], b = cpu.Regs()[1];
        for (uint32_t i = 0; i < 65536; ++i) {
            uint32_t ca = cpu.Memory().Read32(a + i * 4u);
            uint32_t cb = cpu.Memory().Read32(b + i * 4u);
            if (ca != cb || ca == 0) {
                cpu.Regs()[0] = (ca < cb) ? static_cast<uint32_t>(-1) : (ca > cb ? 1u : 0u);
                return true;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("wcsxfrm", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0], src = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        size_t len = 0;
        while (cpu.Memory().Read32(src + static_cast<uint32_t>(len * 4)) != 0 && len < 65536) ++len;
        if (dst && n > 0) {
            size_t copy = std::min(len, n - 1);
            for (size_t i = 0; i < copy; ++i) {
                cpu.Memory().Write32(dst + static_cast<uint32_t>(i * 4), cpu.Memory().Read32(src + static_cast<uint32_t>(i * 4)));
            }
            cpu.Memory().Write32(dst + static_cast<uint32_t>(copy * 4), 0);
        }
        cpu.Regs()[0] = static_cast<uint32_t>(len);
        return true;
    });
    thunks.RegisterThunk("wcsftime", [](GuestCpu& cpu) {
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("wmemcpy", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0], src = cpu.Regs()[1];
        size_t bytes = static_cast<size_t>(cpu.Regs()[2]) * 4;
        if (bytes > 0) {
            std::vector<uint8_t> tmp(bytes);
            cpu.Memory().ReadBytes(src, tmp.data(), bytes);
            cpu.Memory().WriteBytes(dst, tmp.data(), bytes);
        }
        cpu.Regs()[0] = dst;
        return true;
    });
    thunks.RegisterThunk("wmemmove", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0], src = cpu.Regs()[1];
        size_t bytes = static_cast<size_t>(cpu.Regs()[2]) * 4;
        if (bytes > 0) {
            std::vector<uint8_t> tmp(bytes);
            cpu.Memory().ReadBytes(src, tmp.data(), bytes);
            cpu.Memory().WriteBytes(dst, tmp.data(), bytes);
        }
        cpu.Regs()[0] = dst;
        return true;
    });
    thunks.RegisterThunk("wmemset", [](GuestCpu& cpu) {
        uint32_t dst = cpu.Regs()[0], wc = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        for (size_t i = 0; i < n; ++i) cpu.Memory().Write32(dst + static_cast<uint32_t>(i * 4), wc);
        cpu.Regs()[0] = dst;
        return true;
    });
    thunks.RegisterThunk("wmemcmp", [](GuestCpu& cpu) {
        uint32_t a = cpu.Regs()[0], b = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        for (size_t i = 0; i < n; ++i) {
            uint32_t ca = cpu.Memory().Read32(a + static_cast<uint32_t>(i * 4));
            uint32_t cb = cpu.Memory().Read32(b + static_cast<uint32_t>(i * 4));
            if (ca != cb) {
                cpu.Regs()[0] = (ca < cb) ? static_cast<uint32_t>(-1) : 1u;
                return true;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("wmemchr", [](GuestCpu& cpu) {
        uint32_t s = cpu.Regs()[0], wc = cpu.Regs()[1];
        size_t n = cpu.Regs()[2];
        for (size_t i = 0; i < n; ++i) {
            if (cpu.Memory().Read32(s + static_cast<uint32_t>(i * 4)) == wc) {
                cpu.Regs()[0] = s + static_cast<uint32_t>(i * 4);
                return true;
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("getwc", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[0]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::fgetc(fp)) : static_cast<uint32_t>(WEOF);
        return true;
    });
    thunks.RegisterThunk("putwc", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[1]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::fputc(static_cast<int>(cpu.Regs()[0] & 0xFFu), fp))
                           : static_cast<uint32_t>(WEOF);
        return true;
    });
    thunks.RegisterThunk("ungetwc", [state](GuestCpu& cpu) {
        FILE* fp = state->LookupFile(cpu.Regs()[1]);
        cpu.Regs()[0] = fp ? static_cast<uint32_t>(std::ungetc(static_cast<int>(cpu.Regs()[0] & 0xFFu), fp))
                           : static_cast<uint32_t>(WEOF);
        return true;
    });

    // ===== 8. Signals, Semaphores, setjmp =====
    auto ret_zero = [](GuestCpu& cpu) { cpu.Regs()[0] = 0; return true; };
    thunks.RegisterThunk("bsd_signal", [](GuestCpu& cpu) {
        int sig = static_cast<int>(cpu.Regs()[0]);
        uint32_t handler = cpu.Regs()[1];
        uint32_t prev = 0;
        if (sig == SIGILL) {
            prev = GuestCpu::GetGlobalSigIllHandler();
            GuestCpu::SetGlobalSigIllHandler(handler);
        }
        cpu.Regs()[0] = prev;
        return true;
    });
    thunks.RegisterThunk("sigaction", [](GuestCpu& cpu) {
        int sig = static_cast<int>(cpu.Regs()[0]);
        uint32_t act_addr = cpu.Regs()[1];
        uint32_t oldact_addr = cpu.Regs()[2];
        if (sig == SIGILL) {
            uint32_t prev = GuestCpu::GetGlobalSigIllHandler();
            if (oldact_addr) {
                cpu.Memory().Write32(oldact_addr + 0, prev);
                cpu.Memory().Write32(oldact_addr + 4, 0);
                cpu.Memory().Write32(oldact_addr + 8, 0);
                cpu.Memory().Write32(oldact_addr + 12, 0);
            }
            if (act_addr) {
                uint32_t new_handler = cpu.Memory().Read32(act_addr + 0);
                GuestCpu::SetGlobalSigIllHandler(new_handler);
            }
        } else if (oldact_addr) {
            cpu.Memory().Write32(oldact_addr + 0, 0);
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("sigprocmask", ret_zero);
    thunks.RegisterThunk("raise", [](GuestCpu& cpu) {
        LogWarn("Guest called raise(%u)", cpu.Regs()[0]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("sigsetjmp", [](GuestCpu& cpu) {
        uint32_t env = cpu.Regs()[0];
        if (env) {
            for (uint32_t r = 4; r <= 14; ++r) {
                cpu.Memory().Write32(env + (r - 4) * 4u, cpu.Regs()[r]);
            }
            auto& ext = cpu.ExtRegs();
            for (uint32_t d = 16; d < 32; ++d) {
                cpu.Memory().Write32(env + (12 + (d - 16)) * 4u, ext[d]);
            }
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("siglongjmp", [](GuestCpu& cpu) {
        uint32_t env = cpu.Regs()[0];
        uint32_t val = cpu.Regs()[1] ? cpu.Regs()[1] : 1u;
        if (env) {
            for (uint32_t r = 4; r <= 14; ++r) {
                cpu.Regs()[r] = cpu.Memory().Read32(env + (r - 4) * 4u);
            }
            auto& ext = cpu.ExtRegs();
            for (uint32_t d = 16; d < 32; ++d) {
                ext[d] = cpu.Memory().Read32(env + (12 + (d - 16)) * 4u);
            }
        }
        cpu.Regs()[0] = val;
        return true;
    });
    thunks.RegisterThunk("sem_init", [state](GuestCpu& cpu) {
        state->GetOrCreateSem(cpu.Regs()[0], cpu.Regs()[2]);
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("sem_destroy", [state](GuestCpu& cpu) {
        std::lock_guard<std::mutex> lock(state->mutex);
        auto it = state->sems.find(cpu.Regs()[0]);
        if (it != state->sems.end()) {
            sem_destroy(it->second);
            delete it->second;
            state->sems.erase(it);
        }
        cpu.Regs()[0] = 0;
        return true;
    });
    thunks.RegisterThunk("sem_wait", [state](GuestCpu& cpu) {
        sem_t* s = state->GetOrCreateSem(cpu.Regs()[0], 0);
        cpu.Regs()[0] = static_cast<uint32_t>(sem_wait(s));
        return true;
    });
    thunks.RegisterThunk("sem_post", [state](GuestCpu& cpu) {
        sem_t* s = state->GetOrCreateSem(cpu.Regs()[0], 0);
        cpu.Regs()[0] = static_cast<uint32_t>(sem_post(s));
        return true;
    });
}

}  // namespace blhost
