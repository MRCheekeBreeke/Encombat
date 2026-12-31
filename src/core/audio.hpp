#pragma once
#include "common.hpp"
#include <mutex>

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
    double pos = 0.0;          // fractional playback cursor (frames)
    float gain = 1.0f;
    float pitch = 1.0f;
    float panL = 1.0f, panR = 1.0f;   // constant-power pan gains
    float lp = 1.0f;           // one-pole lowpass coefficient (1 = off, distance muffling)
    bool loop = false;
    float lpState = 0.0f;
};

// Real-time mixer. `mix()` renders stereo interleaved int16 for the audio device (or for
// dump_audio in the headless test build). Sounds are loaded from the asset archive lazily
// and cached; every voice is resampled with linear interpolation and panned.
class AudioEngine {
public:
    bool init(const std::string& dataDir);
    bool load(const std::string& name, bool quiet = false);   // "snd/rifle_556.ews"
    bool has(const std::string& name);                        // loads on demand, never warns
    void play(const std::string& name, float gain = 1.0f, float pitch = 1.0f, bool loop = false);
    // Positional playback relative to the listener (distance attenuation + stereo panning).
    void playAt(const std::string& name, float gain, float pitch, const Vec3& pos, bool loop = false);
    void stopAll();
    void setMasterGain(float g) { masterGain_ = g; }
    float masterGain() const { return masterGain_; }
    void setListener(const Vec3& pos, float yaw, float pitch = 0.0f) {
        listenerPos_ = pos; listenerYaw_ = yaw;
    }
    void setMaxVoices(size_t n) { maxVoices_ = std::max<size_t>(1, n); }
    void update(float dt);
    size_t voiceCount() const { std::lock_guard<std::mutex> lk(mtx_); return voices_.size(); }
    size_t soundCount() const { std::lock_guard<std::mutex> lk(mtx_); return sounds_.size(); }
    const std::string& dataDir() const { return dataDir_; }
    // Mix n frames of stereo int16 (advances the voices; used by the device thread and tests)
    void mix(int16_t* out, int frames);
    bool dumpWav(const std::string& path, float seconds);
    // True while a device thread is consuming mix() (so update() does not double-advance).
    void setDeviceActive(bool on) { deviceActive_ = on; lastMixTime_ = 0.0; }
    bool deviceActive() const { return deviceActive_; }
private:
    std::string dataDir_;
    std::map<std::string, Sound> sounds_;
    std::vector<ActiveVoice> voices_;
    Archive* archive_ = nullptr;
    float masterGain_ = 1.0f;
    size_t maxVoices_ = 64;
    Vec3 listenerPos_{0};
    float listenerYaw_ = 0.0f;
    bool deviceActive_ = false;
    double clock_ = 0.0, lastMixTime_ = -10.0;
    mutable std::mutex mtx_;
};

// OS output sink for the live client (waveOut on Windows, a PCM pipe to pulse/alsa/pipewire
// on Linux). Safe to call without a device: the game then stays silent.
void startAudioOutput(AudioEngine* engine);
void stopAudioOutput();
bool audioOutputActive();

} // namespace enc
