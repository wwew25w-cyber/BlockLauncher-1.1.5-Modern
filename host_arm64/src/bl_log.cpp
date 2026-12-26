#include "bl_log.h"

#include <android/log.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <signal.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>

namespace blhost {

namespace {

constexpr const char* kLogTag = "BLHost64";
constexpr size_t kMaxRingLines = 400;

std::mutex g_log_mutex;
std::deque<std::string> g_log_ring;
std::string g_log_file_path;
char g_crash_file_path[512] = {0};
stack_t g_alt_stack{};
uint8_t g_alt_stack_mem[65536];
bool g_crash_handler_installed = false;

void AppendLogLine(int prio, const char* level, const char* fmt, va_list ap) {
    char msg[2048];
    vsnprintf(msg, sizeof(msg), fmt, ap);

    __android_log_print(prio, kLogTag, "%s", msg);

    struct timespec ts {};
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_now {};
    localtime_r(&ts.tv_sec, &tm_now);

    char line[2300];
    int len = snprintf(line, sizeof(line), "%02d:%02d:%02d.%03ld [%s] %s",
                       tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
                       ts.tv_nsec / 1000000L, level, msg);
    if (len < 0) return;

    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log_ring.emplace_back(line);
    while (g_log_ring.size() > kMaxRingLines) {
        g_log_ring.pop_front();
    }

    if (!g_log_file_path.empty()) {
        int fd = open(g_log_file_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            (void)write(fd, line, strlen(line));
            (void)write(fd, "\n", 1);
            close(fd);
        }
    }
}

void WriteStrRaw(int fd, const char* s) {
    if (fd >= 0 && s) {
        (void)write(fd, s, strlen(s));
    }
}

void WriteHex64Raw(int fd, uint64_t val) {
    static const char hex[] = "0123456789abcdef";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xF];
    }
    buf[18] = '\0';
    WriteStrRaw(fd, buf);
}

struct CrashBacktraceState {
    uintptr_t frames[18];
    int count = 0;
};

_Unwind_Reason_Code CrashUnwindCb(struct _Unwind_Context* ctx, void* arg) {
    auto* st = static_cast<CrashBacktraceState*>(arg);
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && st->count < 18) {
        st->frames[st->count++] = pc;
    }
    return st->count >= 18 ? _URC_END_OF_STACK : _URC_NO_REASON;
}

void WriteSymbolFrame(int fd, int idx, uintptr_t addr) {
    WriteStrRaw(fd, "  #");
    char idx_buf[4] = {static_cast<char>('0' + (idx / 10)), static_cast<char>('0' + (idx % 10)), ' ', '\0'};
    WriteStrRaw(fd, idx_buf);
    WriteHex64Raw(fd, static_cast<uint64_t>(addr));
    Dl_info dli{};
    if (dladdr(reinterpret_cast<void*>(addr), &dli)) {
        if (dli.dli_fname) {
            const char* base = strrchr(dli.dli_fname, '/');
            WriteStrRaw(fd, " ");
            WriteStrRaw(fd, base ? base + 1 : dli.dli_fname);
            WriteStrRaw(fd, "+");
            WriteHex64Raw(fd, static_cast<uint64_t>(addr - reinterpret_cast<uintptr_t>(dli.dli_fbase)));
        }
        if (dli.dli_sname) {
            WriteStrRaw(fd, " (");
            WriteStrRaw(fd, dli.dli_sname);
            WriteStrRaw(fd, ")");
        }
    }
    WriteStrRaw(fd, "\n");
}

void NativeCrashHandler(int sig, siginfo_t* info, void* uctx_void) {
    if (g_crash_file_path[0] != '\0') {
        int fd = open(g_crash_file_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            WriteStrRaw(fd, "=== NATIVE C++ CRASH REPORT (arm64-v8a) ===\n");
            WriteStrRaw(fd, "Signal: ");
            WriteHex64Raw(fd, static_cast<uint64_t>(sig));
            WriteStrRaw(fd, "\nFault addr (si_addr): ");
            WriteHex64Raw(fd, info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0);
            WriteStrRaw(fd, "\n");
#if defined(__aarch64__)
            if (uctx_void) {
                auto* uc = reinterpret_cast<ucontext_t*>(uctx_void);
                WriteStrRaw(fd, "PC: ");
                WriteHex64Raw(fd, uc->uc_mcontext.pc);
                WriteStrRaw(fd, "\nSP: ");
                WriteHex64Raw(fd, uc->uc_mcontext.sp);
                WriteStrRaw(fd, "\nLR (x30): ");
                WriteHex64Raw(fd, uc->uc_mcontext.regs[30]);
                WriteStrRaw(fd, "\n");
                WriteStrRaw(fd, "PC/LR symbols:\n");
                WriteSymbolFrame(fd, 0, static_cast<uintptr_t>(uc->uc_mcontext.pc));
                WriteSymbolFrame(fd, 1, static_cast<uintptr_t>(uc->uc_mcontext.regs[30]));
            }
#endif
            CrashBacktraceState bt{};
            _Unwind_Backtrace(&CrashUnwindCb, &bt);
            WriteStrRaw(fd, "Backtrace:\n");
            for (int i = 0; i < bt.count; ++i) {
                WriteSymbolFrame(fd, i, bt.frames[i]);
            }
            close(fd);
        }
    }

    // Re-raise default handler so Android records the crash cleanly
    signal(sig, SIG_DFL);
    raise(sig);
}

}  // namespace

void InitLogger(const std::string& log_dir) {
    mkdir(log_dir.c_str(), 0755);
    static bool process_log_reset = false;
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        g_log_file_path = log_dir + "/bl_host.log";
        std::string crash_path = log_dir + "/last_crash.log";
        snprintf(g_crash_file_path, sizeof(g_crash_file_path), "%s", crash_path.c_str());
        if (!process_log_reset) {
            process_log_reset = true;
            g_log_ring.clear();
            int fd = open(g_log_file_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) close(fd);
        }
    }
    InstallCrashHandler();
    LogInfo("Logger initialized in %s", log_dir.c_str());
}

void InstallCrashHandler() {
    if (g_crash_handler_installed) return;
    g_crash_handler_installed = true;

    g_alt_stack.ss_sp = g_alt_stack_mem;
    g_alt_stack.ss_size = sizeof(g_alt_stack_mem);
    g_alt_stack.ss_flags = 0;
    sigaltstack(&g_alt_stack, nullptr);

    struct sigaction sa {};
    sa.sa_sigaction = NativeCrashHandler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);

    const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGFPE};
    for (int s : sigs) {
        sigaction(s, &sa, nullptr);
    }
}

void LogInfo(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    AppendLogLine(ANDROID_LOG_INFO, "INFO", fmt, ap);
    va_end(ap);
}

void LogWarn(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    AppendLogLine(ANDROID_LOG_WARN, "WARN", fmt, ap);
    va_end(ap);
}

void LogError(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    AppendLogLine(ANDROID_LOG_ERROR, "ERR ", fmt, ap);
    va_end(ap);
}

std::string GetLogSnapshot() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::string out;
    for (const auto& line : g_log_ring) {
        out += line;
        out += '\n';
    }
    return out;
}

}  // namespace blhost
