#include "audio.hpp"
#include "texture.hpp"
#include "log.hpp"
#include "miniz.h"
#include "globals.hpp"
#include <fstream>
#include <cstring>

namespace enc {

bool AudioEngine::init(const std::string& dataDir) {
    dataDir_ = dataDir;
    // Deliberately not caching Archive* here: TextureManager may be recreated/reloaded.
    archive_ = nullptr;
    return true;
}

bool AudioEngine::load(const std::string& name) {
    if (sounds_.count(name)) return true;
    std::vector<uint8_t> raw;
    bool ok = false;
    if (g_textureManager) ok = g_textureManager->archive().read(name, raw);
    if (!ok) {
        std::ifstream f(dataDir_ + "/" + name, std::ios::binary);
        if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    if (raw.size() < 17 || std::memcmp(raw.data(), "ENCEWS1", 7) != 0) {
        LOGC_W("audio", "bad .ews: " + name); return false;
    }
    Sound s;
    std::memcpy(&s.sampleRate, raw.data() + 7, 4);
    std::memcpy(&s.channels, raw.data() + 11, 2);
    std::memcpy(&s.bits, raw.data() + 13, 2);
    uint32_t frames = 0, flags = 0;
    std::memcpy(&frames, raw.data() + 15, 4);
    std::memcpy(&flags, raw.data() + 19, 4);
    size_t bytes = size_t(frames) * s.channels * 2;
    if (raw.size() < 23 + bytes) return false;
    s.pcm.resize(frames * s.channels);
    if (flags & 1) {
        mz_ulong sz = bytes;
        if (mz_uncompress((uint8_t*)s.pcm.data(), &sz, raw.data() + 23, raw.size() - 23) != MZ_OK) return false;
    } else {
        std::memcpy(s.pcm.data(), raw.data() + 23, bytes);
    }
    sounds_[name] = std::move(s);
    return true;
}

void AudioEngine::play(const std::string& name, float gain, float pitch, bool loop) {
    if (!load(name)) return;
    ActiveVoice v;
    v.name = name; v.gain = gain; v.pitch = pitch; v.loop = loop;
    voices_.push_back(v);
    if (voices_.size() > 64) voices_.erase(voices_.begin());
}

void AudioEngine::stopAll() { voices_.clear(); }

void AudioEngine::update(float dt) {
    for (auto it = voices_.begin(); it != voices_.end(); ) {
        auto& s = sounds_[it->name];
        float step = 44100.0f * it->pitch * dt;
        it->pos += size_t(step);
        size_t total = s.pcm.size() / std::max(1, (int)s.channels);
        if (it->pos >= total) {
            if (it->loop) { it->pos = 0; ++it; }
            else it = voices_.erase(it);
        } else ++it;
    }
}

void AudioEngine::mix(int16_t* out, int frames) {
    std::memset(out, 0, size_t(frames) * 2 * sizeof(int16_t));
    for (auto& v : voices_) {
        auto it = sounds_.find(v.name);
        if (it == sounds_.end()) continue;
        const Sound& s = it->second;
        int ch = std::max(1, (int)s.channels);
        size_t total = s.pcm.size() / ch;
        for (int i = 0; i < frames; ++i) {
            size_t idx = v.pos + size_t(i * v.pitch);
            if (idx >= total) break;
            int32_t sample = int32_t(s.pcm[idx * ch]) + (ch > 1 ? int32_t(s.pcm[idx * ch + 1]) : 0);
            sample = int32_t(sample * v.gain * masterGain_ * (ch > 1 ? 0.5f : 1.0f));
            out[i*2] = (int16_t)clampf(out[i*2] + sample, -32768, 32767);
            out[i*2+1] = (int16_t)clampf(out[i*2+1] + sample, -32768, 32767);
        }
        v.pos += size_t(frames * v.pitch);
    }
}

bool AudioEngine::dumpWav(const std::string& path, float seconds) {
    int frames = int(44100 * seconds);
    std::vector<int16_t> pcm(frames * 2);
    mix(pcm.data(), frames);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto wr = [&](const void* p, size_t n) { f.write((const char*)p, n); };
    uint32_t dataSize = frames * 4;
    wr("RIFF", 4); uint32_t riff = 36 + dataSize; wr(&riff, 4); wr("WAVEfmt ", 8);
    uint32_t fmtsz = 16; wr(&fmtsz, 4); uint16_t fmt = 1, ch = 2; uint32_t sr = 44100;
    wr(&fmt, 2); wr(&ch, 2); wr(&sr, 4);
    uint32_t br = sr * ch * 2; wr(&br, 4); uint16_t ba = 4, bps = 16;
    wr(&ba, 2); wr(&bps, 2); wr("data", 4); wr(&dataSize, 4);
    wr(pcm.data(), dataSize);
    return true;
}

} // namespace enc
