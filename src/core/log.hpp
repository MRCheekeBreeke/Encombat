#pragma once
#include "common.hpp"

namespace enc {

class Log {
public:
    static void init(const std::string& path);
    static void write(const std::string& msg);
    static void info(const std::string& msg);
    static void warn(const std::string& msg);
    static void error(const std::string& msg);
    static const std::vector<std::string>& lines() { return lines_; }
    static void clear() { lines_.clear(); }
private:
    static std::vector<std::string> lines_;
    static std::string path_;
};

} // namespace enc

#define LOGI(msg) enc::Log::info(msg)
#define LOGW(msg) enc::Log::warn(msg)
#define LOGE(msg) enc::Log::error(msg)
