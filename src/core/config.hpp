#pragma once
#include "common.hpp"

namespace enc {

// Simple key=value config with sections. Values are plain strings.
class Config {
public:
    bool load(const std::string& path);
    bool save(const std::string& path) const;

    std::string get(const std::string& section, const std::string& key, const std::string& def = "") const;
    int getInt(const std::string& section, const std::string& key, int def = 0) const;
    float getFloat(const std::string& section, const std::string& key, float def = 0) const;
    bool getBool(const std::string& section, const std::string& key, bool def = false) const;
    void set(const std::string& section, const std::string& key, const std::string& value);
    void setInt(const std::string& section, const std::string& key, int v) { set(section, key, std::to_string(v)); }
    void setFloat(const std::string& section, const std::string& key, float v) { set(section, key, std::to_string(v)); }
    void setBool(const std::string& section, const std::string& key, bool v) { set(section, key, v ? "1" : "0"); }
    void erase(const std::string& section, const std::string& key);
    void eraseSection(const std::string& section);

    std::vector<std::string> sections() const;
    std::vector<std::string> keys(const std::string& section) const;

private:
    std::map<std::string, std::map<std::string, std::string>> data_;
};

} // namespace enc
