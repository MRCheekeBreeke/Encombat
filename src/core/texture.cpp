#include "texture.hpp"
#include "log.hpp"
#include "globals.hpp"
#include "renderer.hpp"
#include "miniz.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <fstream>
#include <cstring>
#undef crc32
#include "GL/gl_api.h"

namespace enc {

namespace {
uint32_t computeCrc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & uint32_t(-int(c & 1)));
    }
    return c ^ 0xFFFFFFFFu;
}
}
uint32_t Archive::crc32(const uint8_t* p, size_t n) const {
    return computeCrc32(p, n);
}

bool Archive::load(const std::string& path) {
    path_ = path;
    file_.clear(); entries_.clear(); index_.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    file_.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (file_.size() < 12 || std::memcmp(file_.data(), "ENCPAK1\0", 8) != 0) {
        LOGW_C("render", "bad archive magic: " + path);
        return false;
    }
    uint32_t count = 0;
    std::memcpy(&count, file_.data() + 8, 4);
    size_t pos = 12;
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 96 + 20 > file_.size()) return false;
        Entry e;
        e.name = std::string((const char*)file_.data() + pos, strnlen((const char*)file_.data() + pos, 96));
        pos += 96;
        std::memcpy(&e.offset, file_.data() + pos, 4);
        std::memcpy(&e.size, file_.data() + pos + 4, 4);
        std::memcpy(&e.rawSize, file_.data() + pos + 8, 4);
        std::memcpy(&e.flags, file_.data() + pos + 12, 4);
        std::memcpy(&e.crc, file_.data() + pos + 16, 4);
        pos += 20;
        if (e.offset + e.size > file_.size()) return false;
        index_[e.name] = entries_.size();
        entries_.push_back(e);
    }
    LOGI_C("render", "archive loaded: " + path + " (" + std::to_string(count) + " entries)");
    return true;
}

bool Archive::has(const std::string& name) const { return index_.count(name) != 0; }

bool Archive::read(const std::string& name, std::vector<uint8_t>& out) const {
    auto it = index_.find(name);
    if (it == index_.end()) return false;
    const Entry& e = entries_[it->second];
    const uint8_t* src = file_.data() + e.offset;
    if (e.flags & 1) {
        out.resize(e.rawSize);
        mz_ulong sz = e.rawSize;
        int st = mz_uncompress(out.data(), &sz, src, e.size);
        if (st != MZ_OK || sz != e.rawSize) return false;
    } else {
        out.assign(src, src + e.size);
    }
    return Archive::crc32(out.data(), out.size()) == e.crc;
}

std::vector<std::string> Archive::names() const {
    std::vector<std::string> out;
    for (auto& e : entries_) out.push_back(e.name);
    return out;
}

unsigned TextureManager::createGL(const Texture& t) {
    // Software presentation never reads GL ids, and with no current context GL calls are
    // meaningless (and on some drivers noisy), so skip the upload entirely.
    if (!g_renderer || g_renderer->softwareMode()) return 0;
    unsigned id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, t.pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    return id;
}

bool TextureManager::init(const std::string& dataDir) {
    dataDir_ = dataDir;
    archive_.load(dataDir + "/assets.epk");
    // Slot 0 is the "no texture" sentinel; real textures are addressed from 1 upward.
    textures_.clear(); cache_.clear();
    textures_.push_back(nullptr);
    return true;
}

unsigned TextureManager::load(const std::string& name) {
    auto it = cache_.find(name);
    if (it != cache_.end()) return it->second;
    std::vector<uint8_t> raw;
    bool ok = archive_.read(name, raw);
    if (!ok) {
        std::ifstream f(dataDir_ + "/" + name, std::ios::binary);
        if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        else { LOGW_C("render", "texture missing: " + name); return 0; }
    }
    if (raw.size() < 16 || std::memcmp(raw.data(), "ENCETX1", 7) != 0) {
        LOGW_C("render", "bad .etx magic: " + name); return 0;
    }
    Texture t;
    int c = 0;
    t.width = raw[7] | (raw[8] << 8);
    t.height = raw[9] | (raw[10] << 8);
    t.channels = raw[11];
    uint8_t flags = raw[12];
    uint32_t len = uint32_t(raw[13]) | (uint32_t(raw[14]) << 8) | (uint32_t(raw[15]) << 16);
    if (raw.size() < 16 + len) { LOGW_C("render", "truncated .etx: " + name); return 0; }
    if (flags & 1) {
        t.pixels.resize(size_t(t.width) * t.height * 4);
        mz_ulong sz = t.pixels.size();
        if (mz_uncompress(t.pixels.data(), &sz, raw.data() + 16, len) != MZ_OK) return 0;
    } else {
        t.pixels.assign(raw.begin() + 16, raw.begin() + 16 + len);
    }
    if (t.channels == 3) {
        std::vector<uint8_t> rgba(size_t(t.width) * t.height * 4);
        for (size_t i = 0; i < size_t(t.width) * t.height; ++i) {
            rgba[i*4] = t.pixels[i*3]; rgba[i*4+1] = t.pixels[i*3+1];
            rgba[i*4+2] = t.pixels[i*3+2]; rgba[i*4+3] = 255;
        }
        t.pixels.swap(rgba);
        t.channels = 4;
    }
    if (t.channels == 4) {
        for (size_t i = 3; i < t.pixels.size(); i += 4)
            if (t.pixels[i] != 255) { t.hasAlpha = true; break; }
    }
    t.glId = createGL(t);
    unsigned id = unsigned(textures_.size());
    cache_[name] = id;
    textures_.push_back(std::make_shared<Texture>(std::move(t)));
    return id;
}

unsigned TextureManager::loadPNG(const std::string& path) {
    auto it = cache_.find(path);
    if (it != cache_.end()) return it->second;
    int c = 4, w = 0, h = 0;
    unsigned char* p = stbi_load(path.c_str(), &w, &h, &c, 4);
    if (!p) { LOGW_C("render", "png load failed: " + path); return 0; }
    Texture t;
    t.width = w; t.height = h; t.channels = 4;
    t.pixels.assign(p, p + size_t(t.width) * t.height * 4);
    stbi_image_free(p);
    for (size_t i = 3; i < t.pixels.size(); i += 4)
        if (t.pixels[i] != 255) { t.hasAlpha = true; break; }
    t.glId = createGL(t);
    unsigned id = unsigned(textures_.size());
    cache_[path] = id;
    textures_.push_back(std::make_shared<Texture>(std::move(t)));
    return id;
}

unsigned TextureManager::grayscaleCopy(unsigned id) {
    const Texture* src = info(id);
    if (!src || src->pixels.empty()) return 0;
    std::string key = "gray#" + std::to_string(id);
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;
    Texture t;
    t.width = src->width; t.height = src->height; t.channels = 4;
    t.hasAlpha = src->hasAlpha;
    t.pixels.resize(src->pixels.size());
    for (size_t i = 0; i + 3 < src->pixels.size(); i += 4) {
        // Rec. 709 luma: a plain channel average washes the reds out of the dark art.
        float l = 0.2126f * src->pixels[i] + 0.7152f * src->pixels[i + 1] + 0.0722f * src->pixels[i + 2];
        uint8_t g = uint8_t(l < 0.0f ? 0.0f : (l > 255.0f ? 255.0f : l + 0.5f));
        t.pixels[i] = t.pixels[i + 1] = t.pixels[i + 2] = g;
        t.pixels[i + 3] = src->pixels[i + 3];
    }
    t.glId = createGL(t);
    unsigned nid = unsigned(textures_.size());
    cache_[key] = nid;
    textures_.push_back(std::make_shared<Texture>(std::move(t)));
    return nid;
}

unsigned TextureManager::get(const std::string& name) {
    auto it = cache_.find(name);
    if (it != cache_.end()) return it->second;
    return load(name);
}

const Texture* TextureManager::info(unsigned id) const {
    if (id >= textures_.size()) return nullptr;
    return textures_[id].get();
}

std::vector<std::string> TextureManager::list() const {
    std::vector<std::string> out;
    for (auto& [k, _] : cache_) out.push_back(k);
    return out;
}

} // namespace enc
