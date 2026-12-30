#include "log.hpp"
#include <cstdio>
#include <ctime>

namespace enc {

std::vector<std::string> Log::lines_;
std::string Log::path_;

void Log::init(const std::string& path) {
    path_ = path;
    FILE* f = std::fopen(path.c_str(), "w");
    if (f) std::fclose(f);
}

void Log::write(const std::string& msg) {
    std::time_t t = std::time(nullptr);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", std::localtime(&t));
    std::string line = std::string("[") + buf + "] " + msg;
    lines_.push_back(line);
    if (lines_.size() > 4000) lines_.erase(lines_.begin(), lines_.begin() + 1000);
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
    if (!path_.empty()) {
        FILE* f = std::fopen(path_.c_str(), "a");
        if (f) { std::fprintf(f, "%s\n", line.c_str()); std::fclose(f); }
    }
}

void Log::info(const std::string& msg) { write("INFO  " + msg); }
void Log::warn(const std::string& msg) { write("WARN  " + msg); }
void Log::error(const std::string& msg) { write("ERROR " + msg); }

} // namespace enc
