#include "log.hpp"
#if !defined(_WIN32)
#include <execinfo.h>
#endif
#include <cstdio>
#include <cstring>
#include <ctime>
#include <chrono>
#include <mutex>
#include <csignal>
#include <cstdlib>

#if defined(_WIN32)
  #include <windows.h>
  #include <io.h>
  #include <fcntl.h>
#endif
#include <sys/stat.h>

namespace enc {

std::vector<std::string> Log::lines_;
std::string Log::path_;
Log::Level Log::level_ = Log::Level::Info;
bool Log::echo_ = true;
bool Log::fileEnabled_ = true;
Log::SinkFn Log::sink_;
int Log::sessionErrors_ = 0;
int Log::sessionWarnings_ = 0;
std::string Log::source_ = "client";
int Log::suppressed_ = 0;
size_t Log::maxFileBytes_ = 16u * 1024u * 1024u;      // 16 MiB per session log
std::string Log::lastWarnKey_;
int Log::lastWarnCount_ = 0;
double Log::lastWarnTime_ = -1e9;

namespace {
std::mutex g_logMutex;
FILE* g_logFile = nullptr;
bool g_stdoutConsole = false;
// Path this process already opened. A second Log::init() for the same file (renderer
// fallback: OpenGL attempt fails -> software attempt re-inits the game) must APPEND to the
// same session log instead of rotating it away, otherwise the reason for the fallback (the
// shader/GL error) disappears from the file the player sends.
std::string g_sessionPath;

// Translate the process exit code into a human readable reason for crash reports.
const char* exceptionReason(unsigned long code) {
    switch (code) {
        case 0xC0000005ul: return "access violation (0xC0000005)";
        case 0xC0000094ul: return "integer division by zero (0xC0000094)";
        case 0xC00000FDul: return "stack overflow (0xC00000FD)";
        case 0xC0000409ul: return "stack buffer overrun / fast fail (0xC0000409)";
        case 0xC0000374ul: return "heap corruption (0xC0000374)";
        case 0x80000003ul: return "breakpoint (0x80000003)";
        case 0xE06D7363ul: return "unhandled C++ exception (0xE06D7363)";
        default: return nullptr;
    }
}

#if defined(_WIN32)
void writeCrashLine(LPEXCEPTION_POINTERS ep, const char* what) {
    char buf[512];
    unsigned long code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    const char* reason = exceptionReason(code);
    std::snprintf(buf, sizeof(buf), "%s: exception 0x%08lX (%s) at address %p",
                  what, code, reason ? reason : "unknown", (void*)0);
    Log::error(std::string(buf) + ", out of memory: reachable", "crash");
    if (ep && ep->ExceptionRecord) {
        void* addr = (void*)ep->ExceptionRecord->ExceptionAddress;
        std::snprintf(buf, sizeof(buf), "faulting instruction address: %p", addr);
        Log::error(buf, "crash");
        HMODULE mod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)addr, &mod) && mod) {
            char path[MAX_PATH] = {};
            GetModuleFileNameA(mod, path, MAX_PATH);
            std::snprintf(buf, sizeof(buf), "faulting module: %s", path);
            Log::error(buf, "crash");
        }
        if (ep->ExceptionRecord->NumberParameters >= 2) {
            std::snprintf(buf, sizeof(buf), "parameters: %p %p", (void*)ep->ExceptionRecord->ExceptionInformation[0],
                          (void*)ep->ExceptionRecord->ExceptionInformation[1]);
            Log::error(buf, "crash");
        }
    }
}

LONG WINAPI unhandledExceptionFilter(LPEXCEPTION_POINTERS ep) {
    writeCrashLine(ep, "unhandled exception");
    Log::error("process terminated after unhandled exception", "crash");
    Log::shutdown();
    return EXCEPTION_EXECUTE_HANDLER;
}

void signalHandler(int sig) {
    Log::error("fatal signal " + std::to_string(sig), "crash");
    Log::shutdown();
    std::_Exit(3);
}

void enableCrashHandlers() {
    SetUnhandledExceptionFilter(unhandledExceptionFilter);
    std::signal(SIGSEGV, signalHandler);
    std::signal(SIGFPE, signalHandler);
    std::signal(SIGILL, signalHandler);
    std::signal(SIGABRT, signalHandler);
}
#else
// Linux/macOS: dump a symbolised backtrace into the crash report. Without this a SIGSEGV
// only leaves "fatal signal 11" in the log, which says nothing about where it happened.
void enableCrashHandlers() {
    std::signal(SIGSEGV, [](int sig) {
        Log::error("fatal signal " + std::to_string(sig), "crash");
        void* frames[48];
        int n = backtrace(frames, 48);
        char** syms = backtrace_symbols(frames, n);
        if (syms) {
            for (int i = 0; i < n; ++i) Log::error(std::string("  bt: ") + syms[i], "crash");
        }
        Log::shutdown();
        std::_Exit(3);
    });
}
#endif

bool fileExists(const std::string& p) {
    struct stat st{};
    return ::stat(p.c_str(), &st) == 0;
}

void ensureDir(const std::string& dir) {
#if defined(_WIN32)
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    ::mkdir(dir.c_str(), 0755);
#endif
}

void attachStdoutIfPossible() {
    // The client is linked as a GUI (subsystem WINDOWS) so Windows does not open a console
    // for it. If the player launched it from an existing cmd/PowerShell we still want the
    // log echoed there: attach to the parent console but never create a new window.
#if defined(_WIN32)
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
        g_stdoutConsole = true;
    }
#endif
}
} // namespace

std::string Log::levelName(Level l) {
    switch (l) {
        case Level::Trace: return "TRACE";
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO";
        case Level::Warn:  return "WARN";
        case Level::Error: return "ERROR";
    }
    return "INFO";
}

void Log::forceStdoutEcho(bool on) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_stdoutConsole = on;
}

void Log::init(const std::string& path, const std::string& header) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) { std::fclose(g_logFile); g_logFile = nullptr; }
    const bool sameSession = (path == g_sessionPath && !path.empty());
    path_ = path;
    level_ = Level::Debug;
    echo_ = true;
    fileEnabled_ = true;
    if (!sameSession) {
        lines_.clear();
        sessionErrors_ = 0;
        sessionWarnings_ = 0;
        suppressed_ = 0;
        lastWarnKey_.clear();
        lastWarnCount_ = 0;
        lastWarnTime_ = -1e9;
    }
    attachStdoutIfPossible();
    enableCrashHandlers();
    // Keep the previous session as encombat.previous.log so a crash log is not overwritten
    // before the player sends it. Skipped when this process already owns the file.
    if (!sameSession && fileExists(path)) {
        std::string prev = path + ".previous";
        std::remove(prev.c_str());
        std::rename(path.c_str(), prev.c_str());
    }
    // If the requested directory does not exist yet, fall back to the working directory.
    size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        std::string dir = path.substr(0, slash);
        if (!dir.empty() && !fileExists(dir)) ensureDir(dir);
    }
    g_logFile = std::fopen(path.c_str(), sameSession ? "ab" : "wb");
    if (!g_logFile) {
        // Last resort: log next to the executable / in the working directory.
        size_t slash2 = path.find_last_of("/\\");
        std::string base = slash2 == std::string::npos ? path : path.substr(slash2 + 1);
        path_ = base;
        g_logFile = std::fopen(path_.c_str(), "wb");
    }
    if (g_logFile) {
        g_sessionPath = path;
        std::time_t t = std::time(nullptr);
        char ts[64] = {};
        std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        if (sameSession) std::fprintf(g_logFile, "\n---- same-process re-init (renderer/fallback) ----\n");
        std::fprintf(g_logFile, "============================================================\n");
        std::fprintf(g_logFile, " ENCOMBAT // 2082 - session log\n");
        std::fprintf(g_logFile, " started: %s\n", ts);
        std::fprintf(g_logFile, " %s\n", header.c_str());
        std::fprintf(g_logFile, "============================================================\n");
        std::fflush(g_logFile);
    }
}

void Log::shutdown() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        std::string summary = "session finished: " + std::to_string(sessionErrors_) + " errors, " +
                              std::to_string(sessionWarnings_) + " warnings";
        if (suppressed_ > 0) summary += " (" + std::to_string(suppressed_) + " repeated warnings collapsed)";
        std::fprintf(g_logFile, "[session] %s\n", summary.c_str());
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

static std::string nowStamp() {
    using namespace std::chrono;
    auto tp = system_clock::now();
    auto ms = duration_cast<milliseconds>(tp.time_since_epoch()) % 1000;
    std::time_t t = system_clock::to_time_t(tp);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                  tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                  tmv.tm_hour, tmv.tm_min, tmv.tm_sec, int(ms.count()));
    return buf;
}

size_t Log::fileBytes() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_logFile || path_.empty()) return 0;
    struct stat st{};
    if (::stat(path_.c_str(), &st) != 0) return 0;
    return size_t(st.st_size);
}

// Rotate the live log file once it grows past maxFileBytes_: the previous content is kept
// as <path>.previous (single generation, so disk use is bounded) and a new file is opened.
// Long sessions with a noisy subsystem therefore never produce a multi-gigabyte log.
void Log::rotateFileLocked(const std::string& note) {
    if (!g_logFile) return;
    std::fclose(g_logFile);
    g_logFile = nullptr;
    std::string prev = path_ + ".previous";
    std::remove(prev.c_str());
    std::rename(path_.c_str(), prev.c_str());
    g_logFile = std::fopen(path_.c_str(), "wb");
    if (g_logFile) {
        std::time_t t = std::time(nullptr);
        char ts[64] = {};
        std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        std::fprintf(g_logFile, "============================================================\n");
        std::fprintf(g_logFile, " ENCOMBAT // 2082 - session log (rotated %s)\n", ts);
        std::fprintf(g_logFile, " %s\n", note.c_str());
        std::fprintf(g_logFile, "============================================================\n");
        std::fflush(g_logFile);
    }
}

void Log::write(Level lvl, const std::string& category, const std::string& msg,
                const char* source, bool toSink) {
    if (int(lvl) < int(level_)) return;
    std::string src = (source && *source) ? std::string(source) : source_;
    std::string line = nowStamp() + " [" + levelName(lvl) + "] [" + src + "] [" + category + "] " + msg;
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (lvl == Level::Error) sessionErrors_++;
        else if (lvl == Level::Warn) sessionWarnings_++;
        // Collapse identical warnings/errors (physics clamp spam, repeated asset misses):
        // the first occurrence is written in full, repeats of the same category+message
        // within a 10 s window are counted and only summarised once the message changes or
        // the window expires. Without this a bug that fires every physics substep wrote
        // thousands of lines a second (and an fflush per line).
        if (lvl == Level::Warn || lvl == Level::Error) {
            std::string key = category + "|" + msg;
            double nowS = double(std::time(nullptr));
            if (key == lastWarnKey_ && nowS - lastWarnTime_ < 10.0) {
                lastWarnCount_++;
                suppressed_++;
                return;                       // counted, not written
            }
            if (!lastWarnKey_.empty() && lastWarnCount_ > 0) {
                std::string recap = nowStamp() + " [" + levelName(lvl) + "] [" + src + "] [" + category +
                                    "] (previous message repeated " + std::to_string(lastWarnCount_) + " more time(s))";
                lines_.push_back(recap);
                if (echo_ && g_stdoutConsole) std::fprintf(stdout, "%s\n", recap.c_str());
                if (fileEnabled_ && g_logFile) std::fprintf(g_logFile, "%s\n", recap.c_str());
            }
            lastWarnKey_ = key;
            lastWarnCount_ = 0;
            lastWarnTime_ = nowS;
        } else if (!lastWarnKey_.empty() && lastWarnCount_ > 0) {
            // A normal line closes a repeat run: flush its summary before the new line.
            std::string recap = nowStamp() + " [INFO] [" + src + "] [" + category + "] (previous message repeated " +
                                std::to_string(lastWarnCount_) + " more time(s))";
            lines_.push_back(recap);
            if (echo_ && g_stdoutConsole) std::fprintf(stdout, "%s\n", recap.c_str());
            if (fileEnabled_ && g_logFile) std::fprintf(g_logFile, "%s\n", recap.c_str());
            lastWarnKey_.clear();
            lastWarnCount_ = 0;
        }
        if (lvl != Level::Warn && lvl != Level::Error) { /* dedup bookkeeping only */ }
        lines_.push_back(line);
        if (lines_.size() > 4000) lines_.erase(lines_.begin(), lines_.begin() + 1000);
        if (echo_ && g_stdoutConsole) {
            std::fprintf(stdout, "%s\n", line.c_str());
            std::fflush(stdout);
        }
        if (fileEnabled_ && g_logFile) {
            std::fprintf(g_logFile, "%s\n", line.c_str());
            std::fflush(g_logFile);
            if (maxFileBytes_ > 0) {
                static double lastCheck = 0.0;
                double nowS = double(std::time(nullptr));
                if (nowS != lastCheck) {
                    lastCheck = nowS;
                    struct stat st{};
                    if (!path_.empty() && ::stat(path_.c_str(), &st) == 0 && size_t(st.st_size) > maxFileBytes_)
                        rotateFileLocked("log file reached its size cap; earlier lines are in " + path_ + ".previous");
                }
            }
        }
    }
    if (toSink && sink_) sink_(lvl, line);
}

int Log::countLevel(Level l) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    int n = 0;
    for (const auto& s : lines_) if (s.find(std::string("[") + levelName(l) + "]") != std::string::npos) ++n;
    return n;
}

void Log::infof(const std::string& cat, const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    write(Level::Info, cat, buf);
}
void Log::warnf(const std::string& cat, const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    write(Level::Warn, cat, buf);
}
void Log::errorf(const std::string& cat, const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    write(Level::Error, cat, buf);
}

} // namespace enc
