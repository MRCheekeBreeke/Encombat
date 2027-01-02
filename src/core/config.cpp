#include "config.hpp"
#include <fstream>

namespace enc {

bool Config::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string section = "general";
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = lower(trim(line.substr(1, line.size() - 2)));
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = lower(trim(line.substr(0, eq)));
        std::string v = trim(line.substr(eq + 1));
        data_[section][k] = v;
    }
    return true;
}

bool Config::save(const std::string& path) const {
    std::ofstream f(path);
    if (!f) return false;
    f << "# Encombat config\n";
    for (auto& [sec, kv] : data_) {
        if (kv.empty()) continue;                  // emptied sections are dropped, not written blank
        f << "\n[" << sec << "]\n";
        for (auto& [k, v] : kv) f << k << " = " << v << "\n";
    }
    return true;
}

void Config::erase(const std::string& section, const std::string& key) {
    auto it = data_.find(lower(section));
    if (it != data_.end()) it->second.erase(lower(key));
}

void Config::eraseSection(const std::string& section) {
    data_.erase(lower(section));
}

std::string Config::get(const std::string& section, const std::string& key, const std::string& def) const {
    auto it = data_.find(lower(section));
    if (it == data_.end()) return def;
    auto jt = it->second.find(lower(key));
    if (jt == it->second.end()) return def;
    return jt->second;
}

int Config::getInt(const std::string& section, const std::string& key, int def) const {
    try { return std::stoi(get(section, key, std::to_string(def))); } catch (...) { return def; }
}

float Config::getFloat(const std::string& section, const std::string& key, float def) const {
    try { return std::stof(get(section, key, std::to_string(def))); } catch (...) { return def; }
}

bool Config::getBool(const std::string& section, const std::string& key, bool def) const {
    std::string v = lower(get(section, key, def ? "1" : "0"));
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

void Config::set(const std::string& section, const std::string& key, const std::string& value) {
    data_[lower(section)][lower(key)] = value;
}

std::vector<std::string> Config::sections() const {
    std::vector<std::string> out;
    for (auto& [k, _] : data_) out.push_back(k);
    return out;
}

std::vector<std::string> Config::keys(const std::string& section) const {
    std::vector<std::string> out;
    auto it = data_.find(lower(section));
    if (it != data_.end()) for (auto& [k, _] : it->second) out.push_back(k);
    return out;
}

} // namespace enc
