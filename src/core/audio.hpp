#pragma once
#include "common.hpp"

namespace enc {

class Archive;

// .ews: "ENCEWS1" + uint32 sampleRate + uint16 channels + uint16 bits
//       + uint32 frames + uint32 flags(1=deflated) + int16 PCM data
struct Sound {
    uint32_t sampleRate = 44100;
    uint16_t channels = 1, bits = 16;
    std::vector<int16_t> pcm;
};

struct ActiveVoice {
    std::string name;
    size_t pos = 0;
    float gain = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
};

class AudioEngine {
public:
    bool init(const std::string& dataDir);
    bool load(const std::string& name);   // "snd/gunshot.ews"
    void play(const std::string& name, float gain = 1.0f, float pitch = 1.0f, bool loop = false);
    void stopAll();
    void setMasterGain(float g) { masterGain_ = g; }
    float masterGain() const { return masterGain_; }
    void update(float dt);
    size_t voiceCount() const { return voices_.size(); }
    size_t soundCount() const { return sounds_.size(); }
    const std::string& dataDir() const { return dataDir_; }
    // Mix n frames of stereo int16 (also used by offline test/verification)
    void mix(int16_t* out, int frames);
    bool dumpWav(const std::string& path, float seconds);
private:
    std::string dataDir_;
    std::map<std::string, Sound> sounds_;
    std::vector<ActiveVoice> voices_;
    Archive* archive_ = nullptr;
    float masterGain_ = 1.0f;
};

} // namespace enc
