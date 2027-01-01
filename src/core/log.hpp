#pragma once
#include "common.hpp"
#include <cstdarg>

namespace enc {

// Session logging used all over the engine so players can send a single file when
// something goes wrong. Every line carries a wall-clock timestamp with milliseconds, a
// severity, a category and the message. Lines are mirrored to stdout (when a console is
// attached), to an in-memory ring buffer, to the optional sink (the in-game console) and
// to the log file (flushed after every write so a crash never loses the tail).
class Log {
public:
    enum class Level { Trace = 0, Debug, Info, Warn, Error };
    using SinkFn = std::function<void(Level, const std::string&)>;

    // Opens/truncates the log file and writes the session header.
    static void init(const std::string& path, const std::string& header = "");
    static bool opened() { return !path_.empty(); }
    static const std::string& path() { return path_; }
    static void shutdown();

    // `source` tags where the line came from: "client" (local game/client subsystem) or
    // "server" (dedicated server / server-side network code). nullptr = process default,
    // set with setDefaultSource() at startup (client app -> "client", server app -> "server").
    // `toSink=false` writes the line to the file/ring only (used for console echo lines that
    // are already shown in the console).
    static void write(Level lvl, const std::string& category, const std::string& msg,
                      const char* source = nullptr, bool toSink = true);
    static void setDefaultSource(const std::string& s) { source_ = s; }
    static const std::string& defaultSource() { return source_; }
    static void setLevel(Level lvl) { level_ = lvl; }
    static Level level() { return level_; }
    static void setSink(SinkFn fn) { sink_ = std::move(fn); }
    static void setEcho(bool on) { echo_ = on; }
    // Dedicated server: mirror every log line to stdout even on platforms where the
    // process has no "attached" console detection (Linux terminal / Windows console EXE).
    static void forceStdoutEcho(bool on);
    static void setFileEnabled(bool on) { fileEnabled_ = on; }

    // NOTE: info/warn/error take (msg, category) and are kept for older call sites;
    // LOGD_C/LOGI_C/LOGW_C/LOGE_C and the LOGC_*/LOGS_* macros take the category first —
    // use those in new code.
    static void trace(const std::string& cat, const std::string& msg) { write(Level::Trace, cat, msg); }
    static void debug(const std::string& cat, const std::string& msg) { write(Level::Debug, cat, msg); }
    static void info(const std::string& msg, const std::string& cat = "core") { write(Level::Info, cat, msg); }
    static void warn(const std::string& msg, const std::string& cat = "core") { write(Level::Warn, cat, msg); }
    static void error(const std::string& msg, const std::string& cat = "core") { write(Level::Error, cat, msg); }
    static void infof(const std::string& cat, const char* fmt, ...);
    static void warnf(const std::string& cat, const char* fmt, ...);
    static void errorf(const std::string& cat, const char* fmt, ...);

    static const std::vector<std::string>& lines() { return lines_; }
    static void clear() { lines_.clear(); }
    static std::string levelName(Level l);
    static int sessionErrors() { return sessionErrors_; }
    static int sessionWarnings() { return sessionWarnings_; }
    // Long-session log hygiene: identical warnings/errors are collapsed into one line per
    // category+message with a "(xN)" counter (a per-frame physics warning used to write
    // ~2500 lines a second, flushing the file every line). Returns the number of lines the
    // last such group suppressed (0 when the line was written normally) and the suppressed
    // total so far, for the session summary.
    static int suppressedLines() { return suppressed_; }
    // Log file size cap in bytes (0 = unlimited). When the active log exceeds it, it is
    // rotated to <path>.previous and a fresh file is opened with a "- rotated" note.
    static void setMaxFileBytes(size_t n) { maxFileBytes_ = n; }
    static size_t maxFileBytes() { return maxFileBytes_; }
    static size_t fileBytes();
    // Counts across the in-memory ring (not just the session counters) for `log_stats`.
    static int countLevel(Level l);

private:
    static std::vector<std::string> lines_;
    static std::string path_;
    static Level level_;
    static bool echo_;
    static bool fileEnabled_;
    static SinkFn sink_;
    static int sessionErrors_;
    static int sessionWarnings_;
    static std::string source_;
    static int suppressed_;
    static size_t maxFileBytes_;
    // Dedup state: last warning/error key and repeat count.
    static std::string lastWarnKey_;
    static int lastWarnCount_;
    static double lastWarnTime_;
    static void rotateFileLocked(const std::string& note);
};

} // namespace enc

// Variadic so both LOGI("msg") and LOGI("msg", "category") work.
#define LOGI(...) enc::Log::info(__VA_ARGS__)
#define LOGW(...) enc::Log::warn(__VA_ARGS__)
#define LOGE(...) enc::Log::error(__VA_ARGS__)
#define LOGI_C(cat, msg) enc::Log::info((msg), (cat))
#define LOGW_C(cat, msg) enc::Log::warn((msg), (cat))
#define LOGE_C(cat, msg) enc::Log::error((msg), (cat))
#define LOGD_C(cat, msg) enc::Log::debug((cat), (msg))
#define LOGT_C(cat, msg) enc::Log::trace((cat), (msg))
// Explicit-source variants: server-side messages (net server, dedicated server) use S,
// client-side messages use C. Anything not tagged uses the process default source.
#define LOGS_D(cat, msg) enc::Log::write(enc::Log::Level::Debug, (cat), (msg), "server")
#define LOGS_I(cat, msg) enc::Log::write(enc::Log::Level::Info, (cat), (msg), "server")
#define LOGS_W(cat, msg) enc::Log::write(enc::Log::Level::Warn, (cat), (msg), "server")
#define LOGS_E(cat, msg) enc::Log::write(enc::Log::Level::Error, (cat), (msg), "server")
#define LOGC_D(cat, msg) enc::Log::write(enc::Log::Level::Debug, (cat), (msg), "client")
#define LOGC_I(cat, msg) enc::Log::write(enc::Log::Level::Info, (cat), (msg), "client")
#define LOGC_W(cat, msg) enc::Log::write(enc::Log::Level::Warn, (cat), (msg), "client")
#define LOGC_E(cat, msg) enc::Log::write(enc::Log::Level::Error, (cat), (msg), "client")
