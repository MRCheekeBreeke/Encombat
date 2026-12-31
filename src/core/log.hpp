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

    static void write(Level lvl, const std::string& category, const std::string& msg);
    static void setLevel(Level lvl) { level_ = lvl; }
    static Level level() { return level_; }
    static void setSink(SinkFn fn) { sink_ = std::move(fn); }
    static void setEcho(bool on) { echo_ = on; }
    static void setFileEnabled(bool on) { fileEnabled_ = on; }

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

private:
    static std::vector<std::string> lines_;
    static std::string path_;
    static Level level_;
    static bool echo_;
    static bool fileEnabled_;
    static SinkFn sink_;
    static int sessionErrors_;
    static int sessionWarnings_;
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
