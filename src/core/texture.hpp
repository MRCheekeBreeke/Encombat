#pragma once
#include "common.hpp"

namespace enc {

// Encombat archive (.epk): magic "ENCPAK1\0", then uint32 count, then
// count * { char name[96]; uint32 offset; uint32 size; uint32 rawSize; uint32 flags; uint32 crc; }
// followed by data blobs. flags bit0 = miniz deflate compressed.
class Archive {
public:
    struct Entry { std::string name; uint32_t offset = 0, size = 0, rawSize = 0, flags = 0, crc = 0; };
    bool load(const std::string& path);
    bool has(const std::string& name) const;
    bool read(const std::string& name, std::vector<uint8_t>& out) const;
    std::vector<std::string> names() const;
    uint32_t crc32(const uint8_t* p, size_t n) const;
    const std::vector<Entry>& entries() const { return entries_; }
    const std::string& path() const { return path_; }
private:
    std::string path_;
    std::vector<uint8_t> file_;
    std::map<std::string, size_t> index_;
    std::vector<Entry> entries_;
};

// Texture: custom .etx format: "ENCETX1" + uint16 w,h + uint8 channels + uint8 flags
// + uint32 dataLen + RGBA8 payload (deflated if flags&1), stored premultiplied-free.
struct Texture {
    unsigned glId = 0;
    int width = 0, height = 0, channels = 4;
    bool hasAlpha = false;   // true when any pixel of the RGBA buffer is not fully opaque
    std::vector<uint8_t> pixels;
};

class TextureManager {
public:
    bool init(const std::string& dataDir);
    unsigned load(const std::string& name);       // e.g. "tex/concrete.etx"
    unsigned loadPNG(const std::string& path);    // dev helper: load .png directly
    // Greyscale copy of an already-loaded texture (same size, Rec. 709 luma, alpha kept):
    // the menus draw the colour art only under the cursor and this copy the rest of the time.
    unsigned grayscaleCopy(unsigned id);
    unsigned get(const std::string& name);
    const Texture* info(unsigned id) const;   // id 0 = no texture, returns nullptr
    std::vector<std::string> list() const;
    size_t count() const { return textures_.size(); }
    const std::string& dataDir() const { return dataDir_; }
    Archive& archive() { return archive_; }
private:
    std::string dataDir_;
    Archive archive_;
    std::vector<std::shared_ptr<Texture>> textures_;
    std::map<std::string, unsigned> cache_;
    unsigned createGL(const Texture& t);
};

} // namespace enc
