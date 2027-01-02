#include "audio.hpp"
#include "texture.hpp"
#include "log.hpp"
#include "miniz.h"
#include "globals.hpp"
#include <fstream>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <thread>
#include <chrono>

#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <mmsystem.h>
#else
  #include <cstdio>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

namespace enc {

// ---------------------------------------------------------------- device output
// The mixer is real-time: an audio thread pulls stereo frames through AudioEngine::mix()
// and pushes them to the OS. Windows uses the WinMM waveOut API directly (no extra runtime);
// on Linux the first available command-line sink is spawned as a child process (pulseaudio
// `pacat`, then ALSA `aplay`, then `pw-cat`). Without any sink the game still runs silently
// and dump_audio can render the mix to a WAV file.
namespace {

class AudioDevice {
public:
    ~AudioDevice() { stop(); }
    bool start(AudioEngine* eng) {
        if (eng_) stop();
        eng_ = eng;
        running_ = true;
#if defined(_WIN32)
        thread_ = std::thread([this]() { threadWin(); });
#else
        thread_ = std::thread([this]() { threadPosix(); });
#endif
        return true;
    }
    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        eng_ = nullptr;
    }
    bool alive() const { return alive_; }
private:
    AudioEngine* eng_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> alive_{false};

#if defined(_WIN32)
    void threadWin() {
        const int rate = 44100, block = 1024, kBufs = 4;
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = rate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = fmt.nChannels * fmt.wBitsPerSample / 8;
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        HWAVEOUT h = nullptr;
        if (waveOutOpen(&h, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            LOGW_C("audio", "no audio output device (waveOutOpen failed) - silent");
            running_ = false;
            return;
        }
        std::vector<std::vector<int16_t>> bufs(kBufs, std::vector<int16_t>(size_t(block) * 2));
        std::vector<WAVEHDR> hdr(kBufs);
        for (int i = 0; i < kBufs; ++i) {
            std::memset(&hdr[i], 0, sizeof(WAVEHDR));
            hdr[i].lpData = (LPSTR)bufs[i].data();
            hdr[i].dwBufferLength = DWORD(bufs[i].size() * sizeof(int16_t));
            waveOutPrepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        }
        auto fill = [&](int i) {
            eng_->mix(bufs[i].data(), block);
            hdr[i].dwFlags &= ~WHDR_DONE;
            waveOutWrite(h, &hdr[i], sizeof(WAVEHDR));
        };
        // Prime every buffer. WHDR_DONE is set by hand so the refill poll below immediately
        // sees the first kBufs slots as "free" on the very first pass.
        for (int i = 0; i < kBufs; ++i) {
            hdr[i].dwFlags |= WHDR_DONE;
            fill(i);
        }
        alive_ = true;
        eng_->setDeviceActive(true);
        LOGI_C("audio", "audio output started: WinMM waveOut (44100 Hz stereo, 4 x 1024 frames)");
        while (running_) {
            bool any = false;
            for (int i = 0; i < kBufs; ++i) {
                if (hdr[i].dwFlags & WHDR_DONE) { fill(i); any = true; }
            }
            if (!any) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        alive_ = false;
        eng_->setDeviceActive(false);
        for (int i = 0; i < kBufs; ++i) waveOutUnprepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(h);
    }
#else
    void threadPosix() {
        const int block = 1024;   // 44.1 kHz stereo blocks pushed to the sink
        const char* cmds[] = {
            "pacat --raw --format=s16le --rate=44100 --channels=2 --latency-msec=40 2>/dev/null",
            "aplay -q -t raw -f S16_LE -r 44100 -c 2 2>/dev/null",
            "pw-cat --playback --format s16 --rate 44100 --channels 2 --raw - 2>/dev/null",
        };
        std::vector<int16_t> buf(size_t(block) * 2);
        for (const char* cmd : cmds) {
            FILE* f = popen(cmd, "w");
            if (!f) continue;
            // Push one silent block first: if the helper binary is missing the pipe closes.
            std::memset(buf.data(), 0, buf.size() * sizeof(int16_t));
            if (fwrite(buf.data(), sizeof(int16_t), buf.size(), f) != buf.size()) {
                pclose(f);
                continue;
            }
            alive_ = true;
            eng_->setDeviceActive(true);
            LOGI_C("audio", std::string("audio output started: ") + cmd);
            while (running_) {
                eng_->mix(buf.data(), block);
                if (fwrite(buf.data(), sizeof(int16_t), buf.size(), f) != buf.size()) break;
            }
            alive_ = false;
            eng_->setDeviceActive(false);
            pclose(f);
            return;
        }
        LOGW_C("audio", "no audio output available (install pulseaudio/pipewire/alsa-utils) - silent");
        running_ = false;
    }
#endif
};

AudioDevice* g_device = nullptr;

// ---- spatial model constants -------------------------------------------------------
constexpr int   kItdMaxSamples = 32;          // ~0.73 ms at 44.1 kHz (90 deg azimuth)
constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = 180.0f / kPi;

// One-pole low-pass coefficient for a corner frequency (Hz) at 44.1 kHz.
inline float onePoleLp(float hz) {
    hz = clampf(hz, 30.0f, 20000.0f);
    float x = std::exp(-2.0f * kPi * hz / 44100.0f);
    return clampf(1.0f - x, 0.0005f, 1.0f);
}
// One-pole low-pass coefficient expressed as "how much of the old sample to keep".
inline float onePoleKeep(float hz) { return 1.0f - onePoleLp(hz); }
// Linear interpolation inside the ITD ring buffer.
inline float itdRead(const float* buf, int idx, float delaySamples) {
    // Reads `delaySamples` back from the current write position.
    float pos = float(idx) - delaySamples;
    int i0 = int(std::floor(pos));
    float frac = pos - float(i0);
    int a = ((i0 % 64) + 64) % 64;
    int b = ((i0 + 1) % 64 + 64) % 64;
    return buf[a] + (buf[b] - buf[a]) * frac;
}

int16_t pcmFromFloat(float v) {
    if (v > 1.0f) v = 1.0f; else if (v < -1.0f) v = -1.0f;
    return int16_t(std::lround(v * 32767.0f));
}

// ---- HRTF data set (`.ehrf`) ----------------------------------------------------------
// Little-endian: char[8] "ENCHRF1\0", u32 sampleRate, u32 taps, u32 evCount, u32 total,
// f32 normGain, f32 coefScale, u16 azCount[evCount], f32 delay[total][2],
// i16 coef[total][taps][2].  Written by tools/hrtf_pack.py from the SADIE II KU100 set.

inline uint32_t rdU32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
inline float rdF32(const uint8_t* p) { float v; std::memcpy(&v, p, 4); return v; }

bool parseHrtf(const std::vector<uint8_t>& raw, HrtfBank& out) {
    if (raw.size() < 32 || std::memcmp(raw.data(), "ENCHRF1\0", 8) != 0) return false;
    const uint8_t* p = raw.data();
    uint32_t rate = rdU32(p + 8), taps = rdU32(p + 12), evCount = rdU32(p + 16), total = rdU32(p + 20);
    float normGain = rdF32(p + 24), coefScale = rdF32(p + 28);
    if (taps == 0 || taps > uint32_t(HrtfBank::kMaxTaps) || evCount == 0 || evCount > 64 || total == 0) return false;
    size_t need = 32 + evCount * 2 + size_t(total) * 2 * 4 + size_t(total) * taps * 2 * 2;
    if (raw.size() < need) return false;
    HrtfBank b;
    b.sampleRate = rate; b.taps = int(taps); b.evCount = int(evCount); b.total = int(total);
    b.normGain = normGain;
    const uint8_t* q = p + 32;
    b.azCount.resize(evCount);
    uint32_t sum = 0;
    for (uint32_t i = 0; i < evCount; ++i) {
        b.azCount[i] = uint16_t(q[0] | (q[1] << 8)); q += 2;
        sum += b.azCount[i];
    }
    if (sum != total) return false;
    b.evOffset.resize(evCount);
    uint32_t off = 0;
    for (uint32_t i = 0; i < evCount; ++i) { b.evOffset[i] = off; off += b.azCount[i]; }
    b.delays.resize(size_t(total) * 2);
    for (size_t i = 0; i < size_t(total) * 2; ++i) { b.delays[i] = rdF32(q); q += 4; }
    b.coefs.resize(size_t(total) * taps * 2);
    for (size_t i = 0; i < size_t(total) * taps * 2; ++i) {
        int16_t v = int16_t(uint16_t(q[0] | (q[1] << 8))); q += 2;
        b.coefs[i] = float(v) * coefScale;
    }
    b.loaded = true;
    out = std::move(b);
    return true;
}

} // namespace

// Bilinear direction pick: elevation layers are evenly spaced -90..+90, azimuths run
// clockwise from the front (0 deg ahead, +90 deg to the right).
void HrtfBank::sample(float azRad, float elRad, float* coefL, float* coefR,
                      float& delayL, float& delayR) const {
    constexpr float kPiF = 3.14159265358979f;
    const int T = taps;
    for (int i = 0; i < T; ++i) { coefL[i] = 0.0f; coefR[i] = 0.0f; }
    delayL = delayR = 0.0f;
    if (!loaded) return;
    // elevation index (fractional)
    float ev = (elRad * (1.0f / kPiF) + 0.5f) * float(evCount - 1);
    ev = clampf(ev, 0.0f, float(evCount - 1));
    int e0 = int(ev), e1 = std::min(e0 + 1, evCount - 1);
    float fe = ev - float(e0);
    if (e0 >= evCount - 1) { e0 = e1 = evCount - 1; fe = 0.0f; }
    float azNorm = azRad / (2.0f * kPiF);
    azNorm -= std::floor(azNorm);                    // 0..1 turn, + to the right
    const int layers[2] = {e0, e1};
    const float lw[2] = {1.0f - fe, fe};
    for (int li = 0; li < 2; ++li) {
        if (lw[li] <= 0.0f) continue;
        int n = int(azCount[size_t(layers[li])]);
        uint32_t base = evOffset[size_t(layers[li])];
        float j = azNorm * float(n);
        int j0 = int(std::floor(j)) % n; if (j0 < 0) j0 += n;
        int j1 = (j0 + 1) % n;
        float fa = j - std::floor(j);
        const int js[2] = {j0, j1};
        const float jw[2] = {(1.0f - fa) * lw[li], fa * lw[li]};
        for (int jj = 0; jj < 2; ++jj) {
            if (jw[jj] <= 0.0f) continue;
            size_t idx = size_t(base + uint32_t(js[jj]));
            const float* src = &coefs[idx * size_t(T) * 2];
            for (int k = 0; k < T; ++k) {
                coefL[k] += src[k * 2] * jw[jj];
                coefR[k] += src[k * 2 + 1] * jw[jj];
            }
            delayL += delays[idx * 2] * jw[jj];
            delayR += delays[idx * 2 + 1] * jw[jj];
        }
    }
}

AudioEngine::AudioEngine() = default;
AudioEngine::~AudioEngine() = default;

bool AudioEngine::init(const std::string& dataDir) {
    dataDir_ = dataDir;
    // The measured HRTF set rides in the archive (hrtf/sadie_ku100.ehrf); a loose copy in
    // data/hrtf is the fallback.  Without either the mixer falls back to the pan law.
    loadHrtf();
    return true;
}

bool AudioEngine::loadHrtf(const std::string& name) {
    if (name.empty()) return false;
    const std::string rel = "hrtf/" + name + ".ehrf";
    std::vector<uint8_t> raw;
    bool ok = false;
    if (g_textureManager) ok = g_textureManager->archive().read(rel, raw);
    if (!ok) {
        std::ifstream f(dataDir_ + "/" + rel, std::ios::binary);
        if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    if (raw.empty()) {
        LOGW_C("audio", "HRTF data set not found: " + rel + " (falling back to pan law)");
        return false;
    }
    HrtfBank b;
    if (!parseHrtf(raw, b)) {
        LOGW_C("audio", "bad HRTF data set: " + rel);
        return false;
    }
    b.name = name;
    std::lock_guard<std::mutex> lk(mtx_);
    hrtf_ = std::move(b);
    LOGI_C("audio", "HRTF loaded: " + rel + " (" + std::to_string(hrtf_.total) + " directions, " +
                    std::to_string(hrtf_.taps) + " taps, " + std::to_string(hrtf_.evCount) +
                    " elevations, norm gain " + std::to_string(hrtf_.normGain) + ")");
    return true;
}

bool AudioEngine::load(const std::string& name, bool quiet) {
    // An empty name would resolve to the data directory itself (ifstream on a directory
    // throws on some standard libraries), and it can never name a sound anyway.
    if (name.empty()) return false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (sounds_.count(name)) return true;
    }
    std::vector<uint8_t> raw;
    bool ok = false;
    if (g_textureManager) ok = g_textureManager->archive().read(name, raw);
    if (!ok) {
        std::ifstream f(dataDir_ + "/" + name, std::ios::binary);
        if (f) raw.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    if (raw.size() < 23 || std::memcmp(raw.data(), "ENCEWS1", 7) != 0) {
        if (!quiet) LOGW_C("audio", "bad .ews: " + name);
        return false;
    }
    Sound s;
    std::memcpy(&s.sampleRate, raw.data() + 7, 4);
    std::memcpy(&s.channels, raw.data() + 11, 2);
    std::memcpy(&s.bits, raw.data() + 13, 2);
    uint32_t frames = 0, flags = 0;
    std::memcpy(&frames, raw.data() + 15, 4);
    std::memcpy(&flags, raw.data() + 19, 4);
    if (s.channels < 1 || s.channels > 2 || frames == 0) {
        if (!quiet) LOGW_C("audio", "bad .ews header: " + name);
        return false;
    }
    const size_t bytes = size_t(frames) * s.channels * 2;
    std::vector<uint8_t> pcm;
    if (flags & 1) {
        // The payload is deflate-compressed: validate the DECOMPRESSED size. (The old code
        // compared the compressed blob size with the uncompressed PCM size, so every
        // compressed sound failed to load and the game was silent.)
        if (raw.size() <= 23) return false;
        pcm.resize(bytes);
        mz_ulong sz = bytes;
        int st = mz_uncompress(pcm.data(), &sz, raw.data() + 23, raw.size() - 23);
        if (st != MZ_OK || sz != bytes) {
            if (!quiet) LOGW_C("audio", "decompress failed: " + name);
            return false;
        }
    } else {
        if (raw.size() < 23 + bytes) {
            if (!quiet) LOGW_C("audio", "truncated .ews: " + name);
            return false;
        }
        pcm.assign(raw.begin() + 23, raw.begin() + 23 + bytes);
    }
    s.pcm.resize(frames * s.channels);
    std::memcpy(s.pcm.data(), pcm.data(), bytes);
    s.mono.resize(frames);
    if (s.channels == 1) {
        for (size_t i = 0; i < frames; ++i) s.mono[i] = float(s.pcm[i]) / 32768.0f;
    } else {
        for (size_t i = 0; i < frames; ++i)
            s.mono[i] = 0.5f * (float(s.pcm[i * 2]) + float(s.pcm[i * 2 + 1])) / 32768.0f;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        sounds_[name] = std::move(s);
    }
    return true;
}

float AudioEngine::soundDuration(const std::string& name) {
    if (!has(name)) return 0.0f;
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = sounds_.find(name);
    if (it == sounds_.end() || it->second.mono.empty() || it->second.sampleRate == 0) return 0.0f;
    return float(it->second.mono.size()) / float(it->second.sampleRate);
}

bool AudioEngine::has(const std::string& name) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (sounds_.count(name)) return true;
    }
    return load(name, true);
}

void AudioEngine::pushVoiceLocked(ActiveVoice&& v) {
    v.id = nextVoiceId_++;
    if (v.id <= 0) { nextVoiceId_ = 2; v.id = 1; }
    voices_.push_back(std::move(v));
    if (voices_.size() > maxVoices_) voices_.erase(voices_.begin());
}

void AudioEngine::play(const std::string& name, float gain, float pitch, bool loop) {
    if (!load(name)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    auto sit = sounds_.find(name);
    if (sit == sounds_.end()) return;
    ActiveVoice v;
    v.name = name; v.sound = &sit->second;
    v.gain = gain; v.pitch = pitch; v.loop = loop;
    v.gainCur = gain;
    v.spatial = false;
    attachVoiceDspLocked(v);
    pushVoiceLocked(std::move(v));
}

void AudioEngine::playAmbience(const std::string& name, float gain, float pitch, bool loop) {
    stopAmbience();
    if (!load(name)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    auto sit = sounds_.find(name);
    if (sit == sounds_.end()) return;
    ActiveVoice v;
    v.name = name; v.sound = &sit->second;
    v.gain = gain; v.pitch = pitch; v.loop = loop;
    v.gainCur = gain;
    v.spatial = false;
    v.ambience = true;
    attachVoiceDspLocked(v);
    pushVoiceLocked(std::move(v));
}

void AudioEngine::stopAmbience() {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto it = voices_.begin(); it != voices_.end(); )
        it = it->ambience ? voices_.erase(it) : std::next(it);
}

void AudioEngine::setEnvironment(const Environment& e) {
    std::lock_guard<std::mutex> lk(mtx_);
    env_ = e;
}

void AudioEngine::ensureEnvBuffersLocked() {
    if (envComb_[0][0].empty()) {
        for (int ch = 0; ch < 2; ++ch) {
            for (int k = 0; k < 4; ++k) envComb_[ch][k].assign(size_t(kEnvRing), 0.0f);
            for (int k = 0; k < 2; ++k) envAp_[ch][k].assign(size_t(kEnvRing), 0.0f);
        }
        envPre_.assign(size_t(kEnvRing), 0.0f);
    }
}

void AudioEngine::playAt(const std::string& name, float gain, float pitch, const Vec3& pos, bool loop) {
    if (!load(name)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    auto sit = sounds_.find(name);
    if (sit == sounds_.end()) return;
    ActiveVoice v;
    v.name = name; v.sound = &sit->second;
    v.gain = gain; v.pitch = pitch; v.loop = loop;
    v.spatial = true;
    v.lastPos = pos;
    v.vel = Vec3(0);
    Spatial sp;
    computeSpatial(pos, Vec3(0), gain, 0.0f, spatialOn_, sp);
    if (sp.gain <= 0.0005f) return;
    v.gainCur = sp.gain;
    v.panLCur = sp.panL; v.panRCur = sp.panR;
    v.lpLCur = sp.lpL; v.lpRCur = sp.lpR;
    v.hpCur = sp.hp;
    v.itdCur = sp.itd;
    v.wetCur = sp.wet;
    v.roomSendCur = sp.roomSend;
    v.envGainCur = sp.envGain;
    v.elevTiltCur = sp.elevTilt;
    v.dopplerCur = 1.0f;
    v.delay = sp.delay;
    attachVoiceDspLocked(v);
    pushVoiceLocked(std::move(v));
}

int AudioEngine::playAtVel(const std::string& name, float gain, float pitch, const Vec3& pos,
                           const Vec3& vel, bool loop) {
    if (!load(name)) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    auto sit = sounds_.find(name);
    if (sit == sounds_.end()) return 0;
    ActiveVoice v;
    v.name = name; v.sound = &sit->second;
    v.gain = gain; v.pitch = pitch; v.loop = loop;
    v.spatial = true;
    v.lastPos = pos;
    v.vel = vel;
    Spatial sp;
    computeSpatial(pos, vel, gain, 0.0f, spatialOn_, sp);
    if (sp.gain <= 0.0005f) return 0;
    v.gainCur = sp.gain;
    v.panLCur = sp.panL; v.panRCur = sp.panR;
    v.lpLCur = sp.lpL; v.lpRCur = sp.lpR;
    v.hpCur = sp.hp; v.itdCur = sp.itd; v.wetCur = sp.wet;
    v.roomSendCur = sp.roomSend;
    v.envGainCur = sp.envGain;
    v.elevTiltCur = sp.elevTilt;
    v.dopplerCur = sp.doppler;
    v.delay = sp.delay;
    attachVoiceDspLocked(v);
    int id = nextVoiceId_++;
    if (id <= 0) { nextVoiceId_ = 2; id = 1; }
    v.id = id;
    voices_.push_back(std::move(v));
    if (voices_.size() > maxVoices_) voices_.erase(voices_.begin());
    return id;
}

void AudioEngine::updateVoice(int id, const Vec3& pos, const Vec3& vel) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& v : voices_) {
        if (v.id == id) { v.lastPos = pos; v.vel = vel; return; }
    }
}

void AudioEngine::stopVoice(int id) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto it = voices_.begin(); it != voices_.end(); ++it) {
        if (it->id == id) { voices_.erase(it); return; }
    }
}

float AudioEngine::voiceDoppler(int id) const {
    std::lock_guard<std::mutex> lk(mtx_);
    for (const auto& v : voices_) if (v.id == id) return v.dopplerCur;
    return 1.0f;
}

void AudioEngine::stopAll() {
    std::lock_guard<std::mutex> lk(mtx_);
    voices_.clear();
}

void AudioEngine::setListener(const Vec3& pos, float yaw, float pitch) {
    std::lock_guard<std::mutex> lk(mtx_);
    listenerPos_ = pos;
    listenerYaw_ = yaw;
    listenerPitch_ = pitch;
}

void AudioEngine::refreshOcclusion(const OcclusionFn& fn) {
    if (!fn) return;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!occlusionOn_) {
        for (auto& v : voices_) v.occ = 0.0f;
        return;
    }
    int budget = 16;                       // at most 16 raycasts per refresh
    for (auto& v : voices_) {
        if (!v.spatial) continue;
        float d = glm::length(v.lastPos - listenerPos_);
        if (d > 90.0f) { v.occ = 0.0f; continue; }   // beyond 90 m the air low-pass dominates
        if (budget-- <= 0) break;
        v.occ = clampf(fn(listenerPos_, v.lastPos), 0.0f, 1.0f);
    }
}

// =====================================================================================
// Spatial model
// =====================================================================================
void AudioEngine::computeSpatial(const Vec3& pos, const Vec3& srcVel, float baseGain, float occ,
                                 bool enabled, Spatial& out) const {
    out = Spatial{};
    Vec3 rel = pos - listenerPos_;
    float dist = glm::length(rel);

    // Distance attenuation: near field flat, then 1/(1 + k*(d - minDist)); fade to silence
    // over the last 15 m so voices never pop out.
    const float minDist = 6.0f, maxDist = 250.0f, rolloff = 0.11f;
    float att = 1.0f / (1.0f + std::max(0.0f, dist - minDist) * rolloff);
    att *= clampf((maxDist - dist) / 15.0f, 0.0f, 1.0f);
    out.gain = baseGain * att * 1.25f;
    out.delay = delayOn_ ? dist / kSpeedOfSound : 0.0f;
    out.hp = 0.9995f;
    out.panL = out.panR = 0.7071f;
    out.lpL = out.lpR = 1.0f;
    out.doppler = 1.0f;
    if (!enabled) {
        // 2D fallback: no pan, no filters, no distance shaping beyond gain.
        out.panL = out.panR = 0.7071f;
        out.lpL = out.lpR = 1.0f;
        out.delay = 0.0f;
        out.roomSend = 1.0f;
        out.envGain = out.gain;
        return;
    }

    // Listener basis: at yaw 0 the camera looks down -Z (Camera::forward), +X is right.
    float cy = std::cos(listenerYaw_), sy = std::sin(listenerYaw_);
    float cp = std::cos(listenerPitch_), sp = std::sin(listenerPitch_);
    (void)cp; (void)sp;
    Vec3 right(cy, 0.0f, -sy);
    Vec3 up(0.0f, 1.0f, 0.0f);
    float u = 0.0f;
    if (dist > 1e-4f) u = glm::dot(rel / dist, up);
    // Front/back decomposition relative to the listener's yaw (ignoring pitch so that looking
    // up does not swing the horizontal image).
    Vec3 flatRel(rel.x, 0.0f, rel.z);
    float horiz = glm::length(flatRel);
    float front = 0.0f;
    if (horiz > 1e-4f) {
        Vec3 flatFwd(-sy, 0.0f, -cy);
        front = glm::dot(flatRel / horiz, flatFwd);       // +1 ahead, -1 behind
    } else {
        front = 1.0f;
    }
    // 0 ahead .. 1 behind. A lateral source (front = 0) is NOT "half behind" - the rear cue
    // only applies to sources that actually sit behind the listener.
    float behind = clampf(-front, 0.0f, 1.0f);
    float elevation = std::asin(clampf(u, -1.0f, 1.0f));           // +pi/2 straight up

    // --- Azimuth -> pan + ITD ---
    float az = 0.0f;   // -1 left .. +1 right
    if (horiz > 1e-4f) az = glm::dot(flatRel / horiz, right);      // sin(azimuth)
    az = clampf(az, -1.0f, 1.0f);
    // Elevation narrows the horizontal cue (a source overhead collapses to the centre).
    float elevScale = 1.0f - 0.45f * std::abs(std::sin(elevation));
    float a = az * elevScale;
    // Linear pan law on the frontal 90-degree half-arc: centre = 0.7071/0.7071 (equal power),
    // hard left = 1/0, hard right = 0/1.
    float theta = (a * 0.5f + 0.5f) * (kPi * 0.5f);
    out.panL = std::cos(theta);
    out.panR = std::sin(theta);
    // Inter-aural time delay, in samples, POSITIVE = right ear delayed (source on the LEFT).
    // `a` is negative for a left-hand source, hence the minus sign.
    out.itd = clampf(-a * float(kItdMaxSamples), -float(kItdMaxSamples), float(kItdMaxSamples));

    // --- Spectral shaping ---
    // Air absorption: corner frequency falls with distance.
    float airHz = 20000.0f;
    if (dist > 10.0f) airHz = 20000.0f * std::pow(0.30f, clampf((dist - 10.0f) / 110.0f, 0.0f, 1.0f));
    // Rear sources: duller (and a little quieter) - the pinna/head shadow cue for "behind".
    float rearHz = lerpf(20000.0f, 5200.0f, behind);
    // Elevation: above -> brighter and louder, below -> duller and quieter.  The torso and
    // shoulders act as a baffle (a source above the head is unobstructed, one below it is
    // shadowed), and the head-top reflection lifts the highs of an overhead source.  This
    // stage runs on BOTH render paths: the measured KU100 HRIR carries only a weak and
    // direction-dependent up/down difference once it is truncated to 48 taps (at some
    // elevations the data set even puts "below" slightly above "above"), so the shared
    // elevation stage is what makes up and down tell apart in the binaural render.
    auto elevationShape = [](float uu, float& hz, float& gain, float& tilt) {
        hz = 20000.0f; gain = 1.0f; tilt = 0.0f;
        if (uu > 0.10f) {
            float t = clampf((uu - 0.10f) / 0.90f, 0.0f, 1.0f);
            gain = lerpf(1.0f, 1.20f, t);          // +1.6 dB overhead: unobstructed
            tilt = 0.50f * t;                      // head-top reflection lifts the highs
        } else if (uu < -0.10f) {
            float t = clampf((-uu - 0.10f) / 0.90f, 0.0f, 1.0f);
            hz = lerpf(20000.0f, 5500.0f, t);      // torso shadow: dull
            gain = lerpf(1.0f, 0.70f, t);          // and ~3 dB quieter
        }
    };
    float elevHz = 20000.0f, elevGain = 1.0f, elevTilt = 0.0f;
    elevationShape(u, elevHz, elevGain, elevTilt);
    // Occlusion: a wall between listener and source => heavy gain cut + very dull.
    float occGain = 1.0f - 0.74f * clampf(occ, 0.0f, 1.0f);
    float occHz = lerpf(20000.0f, 900.0f, clampf(occ, 0.0f, 1.0f));

    // Direction-dependent gain shaping of the pan-law model.  The binaural path does NOT
    // apply it: the measured HRIR already carries the real level of every direction (a
    // source overhead is louder than one below, the rear is duller than the front).
    out.elevGain = elevGain;
    out.elevTilt = elevTilt;
    out.dirGain = elevGain * (1.0f - 0.10f * behind);
    float common = out.gain * occGain;          // path-independent gain (distance + occlusion)
    out.gain = common * out.dirGain;            // pan-law total
    if (out.gain < 0.0004f) out.gain = 0.0f;
    out.panGain = out.gain;
    out.gainBase = common;

    // Both ears see the source-side filters; the FAR ear additionally gets the head shadow
    // (corner falls with |az|).  (Pan-law path only.)
    float nearHz = std::min({airHz, rearHz, elevHz, occHz});
    float shadowHz = lerpf(20000.0f, 3600.0f, std::abs(az) * 0.85f);
    float farHz = std::min(nearHz, shadowHz);
    if (az >= 0.0f) {               // source on the RIGHT: left ear is the far ear
        out.lpL = onePoleLp(farHz); out.lpR = onePoleLp(nearHz);
    } else {                        // source on the LEFT: right ear is the far ear
        out.lpL = onePoleLp(nearHz); out.lpR = onePoleLp(farHz);
    }

    // --- Binaural path: pick the HRIR for the direction in listener space ---
    // The listener's head follows the camera: yaw AND pitch rotate the HRTF frame, so
    // looking up at an aircraft really moves the image.  Azimuth is clockwise from the
    // front (+ = to the right), elevation +pi/2 = straight up - the `.ehrf` convention.
    out.hrtf = binauralOn_ && hrtf_.loaded;
    if (out.hrtf) {
        Vec3 fwd3(-sy * cp, sp, -cy * cp);
        Vec3 right3(cy, 0.0f, -sy);
        Vec3 up3 = glm::cross(right3, fwd3);
        Vec3 d = dist > 1e-4f ? rel / dist : fwd3;
        float dx = glm::dot(d, right3), dy = glm::dot(d, up3), dz = glm::dot(d, fwd3);
        out.azRad = std::atan2(dx, dz);
        out.elRad = std::asin(clampf(dy, -1.0f, 1.0f));
        out.monoHz = std::min(std::min(airHz, occHz), elevHz);
        // The HRIR carries the azimuth + the pinna detail; the elevation stage adds what the
        // truncated data set misses: the baffle gain (above louder, below quieter) and the
        // high-shelf for overhead sources.  elevationShape() already folded both into
        // `elevHz` (inside monoHz) and `elevGain` (below).
        out.elevGain = elevGain;
        out.elevTilt = elevTilt;
        out.gain = common * elevGain;
        if (out.gain < 0.0004f) out.gain = 0.0f;
        out.envGain = out.gain;
    }

    // --- Doppler ---
    if (dopplerOn_) {
        Vec3 dir = dist > 1e-4f ? rel / dist : Vec3(0, 0, -1);
        float vL = glm::dot(listenerVel_, dir);
        float vS = glm::dot(srcVel, dir);
        const float c = kSpeedOfSound;
        float ratio = (c + vL) / std::max(c * 0.25f, c + vS);
        out.doppler = clampf(ratio, 0.55f, 1.6f);
    }

    // --- Reverb send: distant spatial events sit in a room; near ones stay dry ---
    out.wet = clampf(dist / 120.0f, 0.0f, 1.0f) * 0.35f * (0.35f + 0.65f * behind);
    // --- Room send (environment acoustics): every audible voice feeds the reverb of the
    // room the LISTENER is in.  Distance only scales how much of its energy reaches the
    // room (a shot 100 m away has little left to reverberate), the size/decay of the tail
    // comes from the environment itself, not from the source distance.
    out.roomSend = clampf(0.30f + 0.70f / (1.0f + std::max(0.0f, dist - 4.0f) * 0.035f), 0.0f, 1.0f);
    out.envGain = out.gain;
}

AudioEngine::Probe AudioEngine::probe3D(const Vec3& pos, const Vec3& vel, float baseGain) const {
    std::lock_guard<std::mutex> lk(mtx_);
    Probe p;
    Vec3 rel = pos - listenerPos_;
    p.dist = glm::length(rel);
    float cy = std::cos(listenerYaw_), sy = std::sin(listenerYaw_);
    float cp = std::cos(listenerPitch_), sp = std::sin(listenerPitch_);
    Vec3 fwd(-sy * cp, sp, -cy * cp);
    Vec3 right(cy, 0.0f, -sy);
    if (p.dist > 1e-4f) {
        Vec3 d = rel / p.dist;
        Vec3 flatFwd(-sy, 0.0f, -cy);
        Vec3 flatRel(rel.x, 0.0f, rel.z);
        float hz = glm::length(flatRel);
        float az = hz > 1e-4f ? std::atan2(glm::dot(flatRel / hz, right), glm::dot(flatRel / hz, flatFwd)) : 0.0f;
        p.azimuthDeg = az * kDeg;
        p.elevationDeg = std::asin(clampf(d.y, -1.0f, 1.0f)) * kDeg;
        (void)fwd; (void)right;
    }
    Spatial s;
    computeSpatial(pos, vel, baseGain, 0.0f, spatialOn_, s);
    p.gain = s.gain;
    p.panL = s.panL; p.panR = s.panR;
    p.itdMs = s.itd / 44.1f;
    p.lpL = s.lpL; p.lpR = s.lpR;
    p.doppler = s.doppler;
    p.delay = s.delay;
    p.wet = s.wet;
    return p;
}

bool AudioEngine::hrirEnergyDb(float azDeg, float elDeg, float& earDb, float& itdMs) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!hrtf_.loaded) return false;
    float cL[HrtfBank::kMaxTaps] = {}, cR[HrtfBank::kMaxTaps] = {};
    float dL = 0.0f, dR = 0.0f;
    float az = azDeg * (kPi / 180.0f), el = elDeg * (kPi / 180.0f);
    hrtf_.sample(az, el, cL, cR, dL, dR);
    double eL = 0.0, eR = 0.0;
    for (int t = 0; t < hrtf_.taps; ++t) { eL += double(cL[t]) * cL[t]; eR += double(cR[t]) * cR[t]; }
    earDb = float(10.0 * std::log10(std::max(eL, 1e-12) / std::max(eR, 1e-12)));
    itdMs = (dR - dL) / 44.1f;      // + = right ear late = source on the LEFT
    return true;
}

AudioEngine::HrtfProbe AudioEngine::probeHrtf(const Vec3& pos) const {
    std::lock_guard<std::mutex> lk(mtx_);
    HrtfProbe p;
    if (!hrtf_.loaded) return p;
    Spatial s;
    computeSpatial(pos, Vec3(0), 1.0f, 0.0f, true, s);
    if (!s.hrtf) return p;
    float cL[HrtfBank::kMaxTaps] = {}, cR[HrtfBank::kMaxTaps] = {};
    float dL = 0.0f, dR = 0.0f;
    hrtf_.sample(s.azRad, s.elRad, cL, cR, dL, dR);
    double eL = 0.0, eR = 0.0, dL2 = 0.0, dR2 = 0.0;
    const int T = hrtf_.taps;
    for (int t = 0; t < T; ++t) {
        float prevL = t ? cL[t - 1] : 0.0f, prevR = t ? cR[t - 1] : 0.0f;
        eL += double(cL[t]) * cL[t]; eR += double(cR[t]) * cR[t];
        dL2 += double(cL[t] - prevL) * (cL[t] - prevL);
        dR2 += double(cR[t] - prevR) * (cR[t] - prevR);
    }
    p.hrtf = true;
    p.earDb = float(10.0 * std::log10(std::max(eL, 1e-12) / std::max(eR, 1e-12)));
    p.itdMs = (dR - dL) / 44.1f;
    p.delayL = dL; p.delayR = dR;
    p.brightL = float(dL2 / std::max(eL, 1e-12));
    p.brightR = float(dR2 / std::max(eR, 1e-12));
    p.energy = float(eL + eR);
    p.azDeg = s.azRad * kDeg;
    p.elDeg = s.elRad * kDeg;
    return p;
}

void AudioEngine::update(float dt) {
    if (deviceActive_) return;      // the device thread advances the voices in mix()
    std::lock_guard<std::mutex> lk(mtx_);
    if (!music_.empty()) {
        musicFade_ = std::min(1.0f, musicFade_ + dt * 2.5f);
    }
    for (auto it = voices_.begin(); it != voices_.end(); ) {
        auto sit = sounds_.find(it->name);
        if (sit == sounds_.end()) { it = voices_.erase(it); continue; }
        it->sound = &sit->second;
        const Sound& s = sit->second;
        const size_t total = s.mono.size();
        if (total == 0) { it = voices_.erase(it); continue; }
        if (it->delay > 0.0f) { it->delay -= dt; ++it; continue; }
        it->pos += double(s.sampleRate) * double(it->pitch * it->dopplerCur) * double(dt);
        if (it->pos >= double(total)) {
            if (it->loop) it->pos = std::fmod(it->pos, double(total));
            else it = voices_.erase(it);
        } else ++it;
    }
}

void AudioEngine::mix(int16_t* out, int frames) {
    if (frames <= 0) return;
    if (mixAcc_.size() < size_t(frames) * 2) mixAcc_.resize(size_t(frames) * 2);
    std::fill(mixAcc_.begin(), mixAcc_.begin() + size_t(frames) * 2, 0.0f);
    float* acc = mixAcc_.data();

    std::lock_guard<std::mutex> lk(mtx_);
    const float mg = masterGain_;
    if (musicDec_ && musicFade_ < 1.0f)
        musicFade_ = std::min(1.0f, musicFade_ + float(frames) / 44100.0f * 0.55f);   // ~1.8 s fade-in

    // Re-evaluate the spatial parameters once per block (~23 ms per 1024-frame block).
    if (sendAcc_.size() < size_t(frames)) sendAcc_.resize(size_t(frames));
    std::fill(sendAcc_.begin(), sendAcc_.begin() + frames, 0.0f);
    // Environment acoustics: the room sets the reverb network, so its parameters glide per
    // block (a door opening / a step into an alley must not click).
    ensureEnvBuffersLocked();
    if (envOn_) {
        envWetCur_ += (clampf(env_.wet, 0.0f, 1.0f) - envWetCur_) * 0.25f;
        envToneCur_ += (clampf(env_.roomTone, 0.0f, 1.0f) - envToneCur_) * 0.25f;
        envTailCur_ += (clampf(env_.tail, 0.15f, 0.92f) - envTailCur_) * 0.25f;
        envDampCur_ += (clampf(env_.damp, 0.05f, 0.95f) - envDampCur_) * 0.25f;
        envSizeCur_ += (clampf(env_.size, 0.2f, 1.0f) - envSizeCur_) * 0.25f;
        envLeakCur_ += (clampf(env_.outsideLeak, 0.0f, 1.0f) - envLeakCur_) * 0.25f;
        envLeakPanCur_ += (clampf(env_.leakPan, -1.0f, 1.0f) - envLeakPanCur_) * 0.25f;
    } else {
        envWetCur_ = 0.0f; envToneCur_ = 0.0f; envLeakCur_ = 1.0f; envLeakPanCur_ = 0.0f;
    }
    if (envSend_.size() < size_t(frames)) envSend_.resize(size_t(frames));
    std::fill(envSend_.begin(), envSend_.begin() + frames, 0.0f);

    for (auto it = voices_.begin(); it != voices_.end(); ) {
        ActiveVoice& v = *it;
        auto sit = sounds_.find(v.name);
        if (sit == sounds_.end()) { it = voices_.erase(it); continue; }
        const Sound& s = sit->second;
        const size_t total = s.mono.size();
        if (total == 0) { it = voices_.erase(it); continue; }

        if (v.ambience && !v.spatial) {
            // The outdoor bed heard from inside a room: attenuated by the leak factor and
            // panned toward the door/window it comes through (set by the environment stage).
            const float g = v.gain * mg * sfxGain_ * envLeakCur_;
            const float theta = (clampf(envLeakPanCur_, -1.0f, 1.0f) * 0.5f + 0.5f) * (kPi * 0.5f);
            const float aL = std::cos(theta) * 1.4142f, aR = std::sin(theta) * 1.4142f;
            const double stepA = double(s.sampleRate) / 44100.0 * double(v.pitch) * double(pitchScale_);
            const float hpk = clampf(v.hpCur, 0.0f, 0.99995f);
            if (dspScratch_.size() < size_t(frames)) dspScratch_.resize(size_t(frames));
            int nA = 0;
            bool finishedA = false;
            for (int i = 0; i < frames; ++i) {
                if (v.pos >= double(total)) {
                    if (v.loop) v.pos = std::fmod(v.pos, double(total));
                    else { finishedA = true; break; }
                }
                size_t i0 = size_t(v.pos);
                size_t i1 = std::min(total - 1, i0 + 1);
                float frac = float(v.pos - double(i0));
                float smp = s.mono[i0] + (s.mono[i1] - s.mono[i0]) * frac;
                float hpOut = hpk * (v.hpState + smp - v.hpPrev);
                v.hpPrev = smp; v.hpState = hpOut;
                dspScratch_[size_t(nA++)] = hpOut;
                v.pos += stepA;
            }
            if (nA > 0 && dspOn_ && !v.dsp.empty()) v.dsp.process(dspScratch_.data(), nA, 1);
            for (int i = 0; i < nA; ++i) {
                size_t o = size_t(i) * 2;
                acc[o]     += dspScratch_[size_t(i)] * g * aL;
                acc[o + 1] += dspScratch_[size_t(i)] * g * aR;
            }
            if (finishedA) it = voices_.erase(it);
            else ++it;
            continue;
        }
        bool useHrtf = false;
        if (v.spatial) {
            Spatial sp;
            computeSpatial(v.lastPos, v.vel, v.gain, v.occ, spatialOn_, sp);
            // Smooth toward the new values so distance/facing changes never zipper.
            const float k = 0.35f;
            v.gainCur += (sp.gain - v.gainCur) * k;
            v.panLCur += (sp.panL - v.panLCur) * k;
            v.panRCur += (sp.panR - v.panRCur) * k;
            v.lpLCur += (sp.lpL - v.lpLCur) * k;
            v.lpRCur += (sp.lpR - v.lpRCur) * k;
            v.hpCur = sp.hp;
            v.itdCur += (sp.itd - v.itdCur) * k;
            v.wetCur += (sp.wet - v.wetCur) * k;
            v.roomSendCur += (sp.roomSend - v.roomSendCur) * k;
            v.envGainCur += (sp.envGain - v.envGainCur) * k;
            v.elevTiltCur += (sp.elevTilt - v.elevTiltCur) * k;
            v.dopplerCur += (sp.doppler - v.dopplerCur) * k;
            useHrtf = sp.hrtf;
            if (useHrtf) {
                // New HRIR pair for this block's direction.  The previous pair stays in the
                // voice so the first samples of the block can crossfade into the new one.
                float cL[HrtfBank::kMaxTaps] = {}, cR[HrtfBank::kMaxTaps] = {};
                float dL = 0.0f, dR = 0.0f;
                hrtf_.sample(sp.azRad, sp.elRad, cL, cR, dL, dR);
                const bool hadPrev = v.hrtfActive;
                for (int t = 0; t < hrtf_.taps; ++t) {
                    v.hCoefLPrev[t] = hadPrev ? v.hCoefL[t] : cL[t];
                    v.hCoefRPrev[t] = hadPrev ? v.hCoefR[t] : cR[t];
                    v.hCoefL[t] = cL[t];
                    v.hCoefR[t] = cR[t];
                }
                v.hDelayLPrev = hadPrev ? v.hDelayL : dL;
                v.hDelayRPrev = hadPrev ? v.hDelayR : dR;
                v.hDelayL = dL; v.hDelayR = dR;
                v.hrtfActive = true;
                v.lpMonoCur += (onePoleLp(sp.monoHz) - v.lpMonoCur) * 0.35f;
            }
            v.hrtfActive = useHrtf;
        }
        if (v.delay > 0.0f) {
            // Speed-of-sound delay: consume blocks silently until the wavefront arrives.
            float rem = float(frames) / 44100.0f;
            if (v.delay > rem) { v.delay -= rem; ++it; continue; }
            v.delay = 0.0f;
        }
        const double step = (double(s.sampleRate) / 44100.0) * double(v.pitch * v.dopplerCur) * double(pitchScale_);
        // ---- Source stage: resample the voice into dspScratch_, then run its DSP insert.
        // The insert sits after the DC blocker and before the 3D / HRIR stage, so a radio
        // effect on a voice is still spatialised afterwards (and a per-voice chain can be
        // changed or removed while the voice keeps playing).
        if (dspScratch_.size() < size_t(frames)) dspScratch_.resize(size_t(frames));
        int nGen = 0;
        bool finished = false;
        {
            const float hpk = clampf(v.hpCur, 0.0f, 0.99995f);
            for (int i = 0; i < frames; ++i) {
                if (v.pos >= double(total)) {
                    if (v.loop) v.pos = std::fmod(v.pos, double(total));
                    else { finished = true; break; }
                }
                size_t i0 = size_t(v.pos);
                size_t i1 = std::min(total - 1, i0 + 1);
                float frac = float(v.pos - double(i0));
                float smp = s.mono[i0] + (s.mono[i1] - s.mono[i0]) * frac;
                float hpOut = hpk * (v.hpState + smp - v.hpPrev);
                v.hpPrev = smp; v.hpState = hpOut;
                dspScratch_[size_t(nGen++)] = hpOut;
                v.pos += step;
            }
        }
        if (nGen > 0 && dspOn_ && !v.dsp.empty()) v.dsp.process(dspScratch_.data(), nGen, 1);
        if (nGen == 0) { if (finished) it = voices_.erase(it); else ++it; continue; }
        if (useHrtf) {
            // ---- Binaural render: the mono voice through a measured HRIR pair ----------
            const int T = hrtf_.taps;
            const float normGain = hrtf_.normGain;
            const float gBin = v.gainCur * normGain * mg * sfxGain_;
            const float lpMono = clampf(v.lpMonoCur, 0.002f, 1.0f);
            const float wet = v.wetCur;
            const uint32_t mask = uint32_t(ActiveVoice::kRing - 1);
            // Direction change crossfade: 48 samples from the previous HRIR pair and its
            // ear delays (a hard switch would click on every block boundary).
            const int kFade = 48;
            const float dL = v.hDelayL, dR = v.hDelayR;
            const int dLi = int(std::floor(dL)), dRi = int(std::floor(dR));
            const float fL = dL - float(dLi), fR = dR - float(dRi);
            const float pLd = v.hDelayLPrev, pRd = v.hDelayRPrev;
            const int pLi = int(std::floor(pLd)), pRi = int(std::floor(pRd));
            const float pfL = pLd - float(pLi), pfR = pRd - float(pRi);
            for (int i = 0; i < nGen; ++i) {
                float hpOut = dspScratch_[size_t(i)];
                // Air absorption + occlusion low-pass on the mono stream.
                v.lpMonoState += lpMono * (hpOut - v.lpMonoState);
                // Elevation high-shelf: a source above the listener gets a lifted top end
                // (head-top reflection), which is the brightness half of the up/down cue.
                float monoIn = v.lpMonoState;
                if (v.elevTiltCur > 0.0001f) {
                    v.elevTiltState += 0.30f * (monoIn - v.elevTiltState);   // ~2.3 kHz corner
                    monoIn += v.elevTiltCur * (monoIn - v.elevTiltState);
                }
                const uint32_t w = v.hPos & mask;
                v.hIn[w] = monoIn;
                // Fractional ear propagation delays (the ITD lives in the delays).
                {
                    uint32_t aL = (w - uint32_t(dLi)) & mask, bL = (w - uint32_t(dLi) - 1u) & mask;
                    uint32_t aR = (w - uint32_t(dRi)) & mask, bR = (w - uint32_t(dRi) - 1u) & mask;
                    v.hDelL[w] = v.hIn[aL] + (v.hIn[bL] - v.hIn[aL]) * fL;
                    v.hDelR[w] = v.hIn[aR] + (v.hIn[bR] - v.hIn[aR]) * fR;
                }
                // Convolution with the two ear HRIRs.  The previous pair reads the ring at
                // the previous ear delays, so both halves of the crossfade are coherent.
                float yL = 0.0f, yR = 0.0f, oL = 0.0f, oR = 0.0f;
                const bool fade = i < kFade;
                for (int t = 0; t < T; ++t) {
                    uint32_t r = (w - uint32_t(t)) & mask;
                    yL += v.hCoefL[t] * v.hDelL[r];
                    yR += v.hCoefR[t] * v.hDelR[r];
                }
                if (fade) {
                    for (int t = 0; t < T; ++t) {
                        uint32_t r = (w - uint32_t(t)) & mask;
                        uint32_t aL = (r - uint32_t(pLi)) & mask, bL = (r - uint32_t(pLi) - 1u) & mask;
                        uint32_t aR = (r - uint32_t(pRi)) & mask, bR = (r - uint32_t(pRi) - 1u) & mask;
                        float dl = v.hIn[aL] + (v.hIn[bL] - v.hIn[aL]) * pfL;
                        float dr = v.hIn[aR] + (v.hIn[bR] - v.hIn[aR]) * pfR;
                        oL += v.hCoefLPrev[t] * dl;
                        oR += v.hCoefRPrev[t] * dr;
                    }
                    float a = float(i) / float(kFade);
                    yL = oL + (yL - oL) * a;
                    yR = oR + (yR - oR) * a;
                }
                size_t o = size_t(i) * 2;
                acc[o]     += yL * gBin;
                acc[o + 1] += yR * gBin;
                if (wet > 0.0001f)
                    sendAcc_[size_t(i)] += 0.5f * (yL + yR) * gBin * wet / std::max(normGain, 0.001f);
                // Room send: the binaural output feeds the listener's room reverb.  The dry
                // level is unchanged (the room adds to the direct sound, it does not replace
                // it); envGainCur carries the same distance/occlusion scale as the dry path.
                if (v.roomSendCur > 0.0001f && envWetCur_ > 0.0001f)
                    envSend_[size_t(i)] += 0.5f * (yL + yR) * gBin * v.roomSendCur;
                v.hPos++;
            }
            if (finished) it = voices_.erase(it);
            else ++it;
            continue;
        }
        const float gL = v.gainCur * v.panLCur * mg * sfxGain_;
        const float gR = v.gainCur * v.panRCur * mg * sfxGain_;
        const float lpL = clampf(v.lpLCur, 0.002f, 1.0f);
        const float lpR = clampf(v.lpRCur, 0.002f, 1.0f);
        const float itd = v.itdCur;
        const float wet = v.wetCur;
        const float elevTilt = v.elevTiltCur;
        for (int i = 0; i < nGen; ++i) {
            float hpOut = dspScratch_[size_t(i)];
            // Same elevation high-shelf as the binaural path (keeps the two models in step).
            if (elevTilt > 0.0001f) {
                v.elevTiltState += 0.30f * (hpOut - v.elevTiltState);
                hpOut += elevTilt * (hpOut - v.elevTiltState);
            }
            // ITD ring buffer: write the current sample, read the delayed copy for the far ear.
            v.itdBuf[v.itdIdx & 63] = hpOut;
            float delayed = itdRead(v.itdBuf, v.itdIdx & 63, std::fabs(itd));
            v.itdIdx = (v.itdIdx + 1) & 63;
            float sigL, sigR;
            if (itd > 0.0f) { sigL = hpOut; sigR = delayed; }          // source on the left
            else if (itd < 0.0f) { sigL = delayed; sigR = hpOut; }     // source on the right
            else { sigL = sigR = hpOut; }
            // Per-ear low-pass (air absorption, head shadow, occlusion, elevation, rear).
            v.lpLState += lpL * (sigL - v.lpLState);
            v.lpRState += lpR * (sigR - v.lpRState);
            size_t o = size_t(i) * 2;
            acc[o]     += v.lpLState * gL;
            acc[o + 1] += v.lpRState * gR;
            // Reverb send: only spatial voices feed the bus, scaled by distance/behind.
            if (wet > 0.0001f) sendAcc_[size_t(i)] += 0.5f * (v.lpLState + v.lpRState) * wet;
            // Room send (pan law): the heard stereo signal feeds the room, so the reverb
            // level is a fixed fraction of the dry level regardless of the master volume.
            if (v.roomSendCur > 0.0001f && envWetCur_ > 0.0001f)
                envSend_[size_t(i)] += (gL * v.lpLState + gR * v.lpRState) * 0.5f * v.roomSendCur;
        }
        if (finished) it = voices_.erase(it);
        else ++it;
    }

    // ---- Reverb bus: two short comb delays (L/R staggered ~14 ms), little damping ----
    if (revL_.size() != 4096) { revL_.assign(4096, 0.0f); revR_.assign(4096, 0.0f); revIdx_ = 0; }
    for (int i = 0; i < frames; ++i) {
        float in = sendAcc_[size_t(i)] * mg;
        size_t wr = (revIdx_ + size_t(i)) % revL_.size();
        size_t rl = (wr + revL_.size() - 613) % revL_.size();
        size_t rr = (wr + revR_.size() - 709) % revR_.size();
        float yL = revL_[rl], yR = revR_[rr];
        revL_[wr] = in + yL * 0.42f;
        revR_[wr] = in + yR * 0.42f;
        size_t o = size_t(i) * 2;
        acc[o]     += yL * 0.30f;
        acc[o + 1] += yR * 0.30f;
    }
    revIdx_ = (revIdx_ + size_t(frames)) % revL_.size();

    // ---- Environment reverb: the reverb of the room the listener is standing in ----------
    // A small Schroeder network (4 combs + 2 allpass per channel).  Its delay lengths and
    // damping come from the measured room (size / tail / damp / brightness), so an open
    // street is dry, a corridor is a short bright slap, a small room is a tight bright
    // decay and a hall is a long dark tail.  The input is the room send of every audible
    // voice plus a procedural low room-tone (an empty room is never digitally silent).
    if (envWetCur_ > 0.0005f) {
        const float size = clampf(envSizeCur_, 0.2f, 1.0f);
        const float tail = clampf(envTailCur_, 0.15f, 0.92f);
        const float damp = clampf(envDampCur_, 0.05f, 0.95f);
        const float bright = clampf(env_.brightness, 0.2f, 1.5f);
        static const float kCombMs[4] = {29.7f, 37.1f, 41.1f, 43.7f};
        static const float kApMs[2] = {5.0f, 1.7f};
        static const float kStereo[2] = {0.0f, 0.9f};
        int combLen[2][4], apLen[2][2];
        for (int ch = 0; ch < 2; ++ch) {
            for (int k = 0; k < 4; ++k)
                combLen[ch][k] = std::max(16, int((kCombMs[k] * (0.55f + 0.9f * size) + kStereo[ch]) * 44.1f)) & (kEnvRing - 1);
            for (int k = 0; k < 2; ++k)
                apLen[ch][k] = std::max(8, int((kApMs[k] * (0.7f + 0.5f * size) + kStereo[ch] * 0.5f) * 44.1f)) & (kEnvRing - 1);
        }
        const int preSamples = int(clampf(env_.predelay, 0.0f, 180.0f) * 44.1f) & (kEnvRing - 1);
        const float dampK = clampf(0.12f + damp * 0.75f, 0.05f, 0.95f);   // comb-loop damping coefficient
        const float hpK = clampf(env_.lowCut, 0.0f, 0.95f);                // input high-pass
        const float tone = envToneCur_;
        const float retK = clampf(0.10f + 0.75f * bright * (1.0f - damp * 0.30f), 0.03f, 0.95f); // return low-pass
        for (int i = 0; i < frames; ++i) {
            float in = envSend_[size_t(i)];
            // pre-delay (0 ms = straight through)
            if (preSamples > 0) {
                envPre_[size_t(envPrePos_)] = in;
                in = envPre_[size_t((envPrePos_ + uint32_t(kEnvRing) - uint32_t(preSamples)) & uint32_t(kEnvRing - 1))];
            }
            envPrePos_ = (envPrePos_ + 1u) & uint32_t(kEnvRing - 1);
            // room tone: low-passed noise (the room's own air), scaled by the room size
            envNoise_ = envNoise_ * 1664525u + 1013904223u;
            float nz = float(int32_t(envNoise_)) / 2147483648.0f;
            envToneLp_ += 0.045f * (nz - envToneLp_);
            in += envToneLp_ * tone * (0.35f + 0.65f * size) * 0.30f;
            // input high-pass (corridor / alley: the lows do not bounce)
            envHpState_[0] = (1.0f - hpK) * (envHpState_[0] + in - envHpState_[1]);
            envHpState_[1] = in;
            const float sig = envHpState_[0];
            float out[2] = {0.0f, 0.0f};
            for (int ch = 0; ch < 2; ++ch) {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    int& pos = envCombPos_[ch][k];
                    int rp = (pos + kEnvRing - combLen[ch][k]) & (kEnvRing - 1);
                    float y = envComb_[ch][k][size_t(rp)];
                    envCombLp_[ch][k] += (1.0f - dampK) * (y - envCombLp_[ch][k]);
                    envComb_[ch][k][size_t(pos)] = sig + envCombLp_[ch][k] * tail;
                    pos = (pos + 1) & (kEnvRing - 1);
                    sum += y;
                }
                sum *= 0.25f;
                for (int k = 0; k < 2; ++k) {
                    int& pos = envApPos_[ch][k];
                    int rp = (pos + kEnvRing - apLen[ch][k]) & (kEnvRing - 1);
                    float delayed = envAp_[ch][k][size_t(rp)];
                    float v = sum + delayed * 0.5f;
                    envAp_[ch][k][size_t(pos)] = v;
                    pos = (pos + 1) & (kEnvRing - 1);
                    sum = delayed - v * 0.5f;
                }
                // return low-pass: brightness of the tail
                envOutLp_[ch][0] += retK * (sum - envOutLp_[ch][0]);
                out[ch] = envOutLp_[ch][0];
            }
            size_t o = size_t(i) * 2;
            acc[o]     += out[0] * envWetCur_ * 1.15f;
            acc[o + 1] += out[1] * envWetCur_ * 1.15f;
        }
    }

    // ---- Music bed (2D, bypasses the spatial path and the reverb) ----
    mixMusicLocked(acc, frames);

    // ---- Master DSP: stereo chain on the whole mix (voices + reverb bus + music) ----
    if (dspOn_ && !masterChain_.empty()) masterChain_.process(acc, frames, 2);

    // ---- Soft limiter + conversion ----
    for (int i = 0; i < frames * 2; ++i) {
        float s = acc[size_t(i)];
        if (s > 0.75f) s = 0.75f + 0.25f * std::tanh((s - 0.75f) * 4.0f);
        else if (s < -0.75f) s = -0.75f - 0.25f * std::tanh((-s - 0.75f) * 4.0f);
        out[i] = pcmFromFloat(s);
    }
}

// =====================================================================================
// Runtime DSP chains (see audio.hpp / dsp.hpp).  Everything below runs on the caller's
// thread (game / console): the graph is parsed, its delay buffers are allocated and the
// running voices are re-attached here, so the audio thread only ever multiplies samples.
// =====================================================================================
static bool buildChainFrom(const std::string& presetOrSpec, DspChain& out, std::string& err) {
    std::string s = trim(presetOrSpec);
    if (s.empty()) { out.clear(); return true; }
    DspChain c;
    if (dsp::buildPreset(lower(s), c)) { out = std::move(c); return true; }
    if (dsp::parseChainSpec(s, c, err)) { out = std::move(c); return true; }
    return false;
}

void AudioEngine::prepareChain(DspChain& c) {
    for (auto& n : c.nodes()) n.prepare();
}

void AudioEngine::attachVoiceDspLocked(ActiveVoice& v) {
    if (v.dspExplicit) return;
    auto it = soundChains_.find(v.name);
    if (it != soundChains_.end()) {
        v.dsp = it->second.clone();
        prepareChain(v.dsp);
        v.tracksGlobal = false;
        return;
    }
    if (!globalChain_.empty()) {
        v.dsp = globalChain_.clone();
        prepareChain(v.dsp);
        v.tracksGlobal = true;
        return;
    }
    v.dsp.clear();
    v.tracksGlobal = false;
}

bool AudioEngine::setMasterChain(const std::string& presetOrSpec, std::string* err) {
    DspChain c;
    std::string e;
    if (!buildChainFrom(presetOrSpec, c, e)) { if (err) *err = e; return false; }
    prepareChain(c);
    std::lock_guard<std::mutex> lk(mtx_);
    masterChain_ = std::move(c);
    masterName_ = trim(presetOrSpec);
    return true;
}

void AudioEngine::clearMasterChain() {
    std::lock_guard<std::mutex> lk(mtx_);
    masterChain_.clear();
    masterName_.clear();
}

bool AudioEngine::setGlobalChain(const std::string& presetOrSpec, std::string* err) {
    DspChain c;
    std::string e;
    if (!buildChainFrom(presetOrSpec, c, e)) { if (err) *err = e; return false; }
    prepareChain(c);
    std::lock_guard<std::mutex> lk(mtx_);
    globalChain_ = std::move(c);
    globalName_ = trim(presetOrSpec);
    // Live voices follow the new global chain unless they carry a chain of their own
    // (an explicit setVoiceChain or a per-sound rule).
    for (auto& v : voices_) {
        if (v.dspExplicit) continue;
        bool hasRule = soundChains_.count(v.name) != 0;
        if (hasRule) continue;
        v.dsp = globalChain_.clone();
        prepareChain(v.dsp);
        v.tracksGlobal = !globalChain_.empty();
    }
    return true;
}

void AudioEngine::clearGlobalChain() {
    std::lock_guard<std::mutex> lk(mtx_);
    globalChain_.clear();
    globalName_.clear();
    for (auto& v : voices_) {
        if (v.dspExplicit || !v.tracksGlobal) continue;
        attachVoiceDspLocked(v);
    }
}

bool AudioEngine::setVoiceChain(int voiceId, const std::string& presetOrSpec, std::string* err) {
    DspChain c;
    std::string e;
    if (!buildChainFrom(presetOrSpec, c, e)) { if (err) *err = e; return false; }
    prepareChain(c);
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& v : voices_) {
        if (v.id != voiceId) continue;
        v.dsp = std::move(c);
        v.dspExplicit = true;
        v.tracksGlobal = false;
        return true;
    }
    if (err) *err = "no such voice: " + std::to_string(voiceId);
    return false;
}

bool AudioEngine::clearVoiceChain(int voiceId) {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& v : voices_) {
        if (v.id != voiceId) continue;
        v.dspExplicit = false;
        v.dsp.clear();
        v.tracksGlobal = false;
        attachVoiceDspLocked(v);
        return true;
    }
    return false;
}

bool AudioEngine::setSoundChain(const std::string& sound, const std::string& presetOrSpec, std::string* err) {
    DspChain c;
    std::string e;
    if (!buildChainFrom(presetOrSpec, c, e)) { if (err) *err = e; return false; }
    prepareChain(c);
    std::lock_guard<std::mutex> lk(mtx_);
    if (c.empty()) {
        soundChains_.erase(sound);
        soundChainNames_.erase(sound);
    } else {
        soundChains_[sound] = c;
        soundChainNames_[sound] = trim(presetOrSpec);
    }
    // Live voices of that sound (without an explicit chain) pick the rule up immediately.
    for (auto& v : voices_) {
        if (v.name != sound || v.dspExplicit) continue;
        v.tracksGlobal = false;
        attachVoiceDspLocked(v);
    }
    return true;
}

bool AudioEngine::clearSoundChain(const std::string& sound) {
    std::lock_guard<std::mutex> lk(mtx_);
    soundChains_.erase(sound);
    soundChainNames_.erase(sound);
    for (auto& v : voices_) {
        if (v.name != sound || v.dspExplicit) continue;
        v.tracksGlobal = false;
        attachVoiceDspLocked(v);
    }
    return true;
}

bool AudioEngine::setChain(const std::string& target, const std::string& presetOrSpec, std::string* err) {
    std::string t = lower(trim(target));
    if (t == "master" || t == "mix" || t == "bus") return setMasterChain(presetOrSpec, err);
    if (t == "global" || t == "voices" || t == "all") return setGlobalChain(presetOrSpec, err);
    if (t.rfind("voice:", 0) == 0) {
        int id = 0;
        try { id = std::stoi(t.substr(6)); } catch (...) { if (err) *err = "bad voice id"; return false; }
        return setVoiceChain(id, presetOrSpec, err);
    }
    if (t.rfind("sound:", 0) == 0) return setSoundChain(target.substr(6), presetOrSpec, err);
    if (err) *err = "unknown target '" + target + "' (master | global | voice:<id> | sound:<name>)";
    return false;
}

bool AudioEngine::clearChain(const std::string& target) {
    std::string t = lower(trim(target));
    if (t == "master" || t == "mix" || t == "bus") { clearMasterChain(); return true; }
    if (t == "global" || t == "voices" || t == "all") { clearGlobalChain(); return true; }
    if (t == "level") { clearLevelDsp(); return true; }
    if (t.rfind("voice:", 0) == 0) {
        try { return clearVoiceChain(std::stoi(t.substr(6))); } catch (...) { return false; }
    }
    if (t.rfind("sound:", 0) == 0) return clearSoundChain(target.substr(6));
    return false;
}

std::string AudioEngine::describeChain(const std::string& target) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string t = lower(trim(target));
    if (t == "master" || t == "mix" || t == "bus") {
        if (masterChain_.empty()) return "master: none";
        return "master: [" + masterName_ + "] " + masterChain_.describe();
    }
    if (t == "global" || t == "voices" || t == "all") {
        if (globalChain_.empty()) return "global: none";
        return "global: [" + globalName_ + "] " + globalChain_.describe();
    }
    if (t.rfind("sound:", 0) == 0) {
        std::string name = target.substr(6);
        auto it = soundChainNames_.find(name);
        if (it == soundChainNames_.end()) return "sound:" + name + ": none";
        auto cit = soundChains_.find(name);
        return "sound:" + name + ": [" + it->second + "] " + (cit == soundChains_.end() ? std::string("?") : cit->second.describe());
    }
    if (t.rfind("voice:", 0) == 0) {
        int id = 0;
        try { id = std::stoi(t.substr(6)); } catch (...) { return "bad voice id"; }
        for (const auto& v : voices_) {
            if (v.id != id) continue;
            if (v.dsp.empty()) return "voice:" + std::to_string(id) + ": none";
            return "voice:" + std::to_string(id) + ": " + v.dsp.describe();
        }
        return "no such voice: " + std::to_string(id);
    }
    return "unknown target '" + target + "'";
}

std::vector<std::string> AudioEngine::soundChainRules() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<std::string> out;
    for (const auto& kv : soundChainNames_) out.push_back(kv.first + " = " + kv.second);
    return out;
}

void AudioEngine::resetDsp() {
    std::lock_guard<std::mutex> lk(mtx_);
    masterChain_.clear();
    globalChain_.clear();
    masterName_.clear();
    globalName_.clear();
    soundChains_.clear();
    soundChainNames_.clear();
    for (auto& v : voices_) {
        v.dsp.clear();
        v.dspExplicit = false;
        v.tracksGlobal = false;
    }
}

void AudioEngine::clearLevelDsp() {
    std::lock_guard<std::mutex> lk(mtx_);
    soundChains_.clear();
    soundChainNames_.clear();
    for (auto& v : voices_) {
        if (!v.dspExplicit) continue;
        v.dsp.clear();
        v.dspExplicit = false;
        v.tracksGlobal = false;
        attachVoiceDspLocked(v);
    }
}

size_t AudioEngine::dspMemoryBytes() const {
    std::lock_guard<std::mutex> lk(mtx_);
    size_t n = masterChain_.bufferBytes() + globalChain_.bufferBytes();
    for (const auto& kv : soundChains_) n += kv.second.bufferBytes();
    for (const auto& v : voices_) n += v.dsp.bufferBytes();
    return n;
}

size_t AudioEngine::dspChainCount() const {
    std::lock_guard<std::mutex> lk(mtx_);
    size_t n = masterChain_.empty() ? 0 : 1;
    n += globalChain_.empty() ? 0 : 1;
    n += soundChains_.size();
    for (const auto& v : voices_) if (!v.dsp.empty()) ++n;
    return n;
}

std::string AudioEngine::dspSummary() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string s = "dsp=";
    s += dspOn_ ? "on" : "off";
    s += " master=" + (masterChain_.empty() ? std::string("dry") : masterName_ + "(" + std::to_string(masterChain_.size()) + ")");
    s += " global=" + (globalChain_.empty() ? std::string("dry") : globalName_ + "(" + std::to_string(globalChain_.size()) + ")");
    s += " rules=" + std::to_string(soundChains_.size());
    int chained = 0;
    for (const auto& v : voices_) if (!v.dsp.empty()) ++chained;
    s += " voices_with_fx=" + std::to_string(chained) + "/" + std::to_string(voices_.size());
    return s;
}

// ---- music ------------------------------------------------------------------------
// Incremental mp3 decoder: the game thread only opens the file; mix() pulls decoded PCM
// on demand (~11 ms per 1024-frame block at 44.1 kHz yields 1024 samples, so the decoder
// stays comfortably ahead and a menu switch never blocks a frame).
struct AudioEngine::MusicDec {
    std::vector<uint8_t> data;
    size_t cursor = 0;
    mp3dec_t dec{};
    int rate = 44100;
    std::vector<int16_t> ring;      // decoded mono PCM; [head, size()) is the unconsumed tail
    size_t head = 0;                // index of the first unconsumed sample (was erase(begin))
    double resamplePos = 0.0;       // fractional source sample for non-44.1 kHz tracks
    size_t size() const { return ring.size() - head; }
    // Drop `n` consumed samples without shifting the whole ring on every audio block:
    // the head simply advances and the buffer is compacted only when it is mostly dead.
    void drop(size_t n) {
        head += std::min(n, size());
        if (head >= 4096 && head * 2 >= ring.size()) {
            ring.erase(ring.begin(), ring.begin() + std::ptrdiff_t(head));
            head = 0;
        }
    }
};

bool AudioEngine::openMusic(const std::string& name) {
    std::unique_ptr<MusicDec> md(new MusicDec());
    std::string used;
    const std::string cands[] = {
        dataDir_ + "/music/" + name + ".mp3", dataDir_ + "/" + name + ".mp3",
        dataDir_ + "/music/" + name + ".txt", dataDir_ + "/" + name + ".txt",
        dataDir_ + "/music/" + name, dataDir_ + "/" + name,
    };
    for (const auto& c : cands) {
        std::ifstream f(c, std::ios::binary);
        if (!f) continue;
        md->data.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (!md->data.empty()) { used = c; break; }
    }
    if (md->data.empty()) {
        LOGW_C("audio", "music file not found: " + name);
        return false;
    }
    // Skip an ID3v2 tag if present.
    if (md->data.size() > 10 && std::memcmp(md->data.data(), "ID3", 3) == 0) {
        size_t tagSize = (size_t(md->data[6] & 0x7f) << 21) | (size_t(md->data[7] & 0x7f) << 14) |
                         (size_t(md->data[8] & 0x7f) << 7) | size_t(md->data[9] & 0x7f);
        md->cursor = std::min(md->data.size(), size_t(10) + tagSize);
    }
    mp3dec_init(&md->dec);
    // Probe a couple of frames so a bogus file is rejected immediately and the sample rate
    // is known (for resampling in mix()).
    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    mp3dec_frame_info_t info{};
    int decoded = 0;
    while (md->cursor + 4 < md->data.size() && decoded < 4) {
        size_t before = md->cursor;
        int samples = mp3dec_decode_frame(&md->dec, md->data.data() + md->cursor,
                                          int(md->data.size() - md->cursor), pcm, &info);
        if (info.frame_bytes <= 0) { md->cursor = before + 4096; continue; }
        md->cursor += size_t(info.frame_bytes);
        if (samples <= 0) continue;
        md->rate = info.hz > 0 ? info.hz : 44100;
        const bool stereo = info.channels >= 2;
        for (int i = 0; i < samples; ++i) {
            int v = stereo ? (int(pcm[i * 2]) + int(pcm[i * 2 + 1])) / 2 : int(pcm[i]);
            md->ring.push_back(int16_t(clampf(float(v), -32768.0f, 32767.0f)));
        }
        ++decoded;
    }
    if (md->ring.empty()) {
        LOGW_C("audio", "music decode failed: " + used);
        return false;
    }
    LOGI_C("audio", "music stream open: " + used + " (" + std::to_string(md->data.size() / 1024) +
                    " KB, " + std::to_string(md->rate) + " Hz)");
    musicDec_ = std::move(md);
    music_ = name;
    musicFade_ = 0.0f;
    return true;
}

// Decodes more PCM into the ring until at least `wantSamples` are buffered (or EOF).
void AudioEngine::pumpMusicLocked(size_t wantSamples) {
    if (!musicDec_) return;
    MusicDec& md = *musicDec_;
    mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    mp3dec_frame_info_t info{};
    int guard = 0;
    while (md.size() < wantSamples && guard++ < 64) {
        if (md.cursor >= md.data.size()) {
            // Loop: rewind to the start of the stream (decoder state reset).
            md.cursor = 0;
            if (md.data.size() > 10 && std::memcmp(md.data.data(), "ID3", 3) == 0) {
                size_t tagSize = (size_t(md.data[6] & 0x7f) << 21) | (size_t(md.data[7] & 0x7f) << 14) |
                                 (size_t(md.data[8] & 0x7f) << 7) | size_t(md.data[9] & 0x7f);
                md.cursor = std::min(md.data.size(), size_t(10) + tagSize);
            }
            mp3dec_init(&md.dec);
            if (md.size() > size_t(md.rate) * 2) break;         // already have ~2 s buffered
            continue;
        }
        int samples = mp3dec_decode_frame(&md.dec, md.data.data() + md.cursor,
                                          int(md.data.size() - md.cursor), pcm, &info);
        if (info.frame_bytes <= 0) { md.cursor += 4096; continue; }
        md.cursor += size_t(info.frame_bytes);
        if (samples <= 0) continue;
        if (info.hz > 0) md.rate = info.hz;
        const bool stereo = info.channels >= 2;
        for (int i = 0; i < samples; ++i) {
            int v = stereo ? (int(pcm[i * 2]) + int(pcm[i * 2 + 1])) / 2 : int(pcm[i]);
            md.ring.push_back(int16_t(clampf(float(v), -32768.0f, 32767.0f)));
        }
    }
}

void AudioEngine::mixMusicLocked(float* acc, int frames) {
    if (!musicDec_) return;
    MusicDec& md = *musicDec_;
    const double step = double(md.rate) / 44100.0;
    pumpMusicLocked(size_t(double(frames) * step) + 2048);
    const size_t avail = md.size();
    if (avail < 2) return;
    const float base = musicFade_ * musicGain_ * masterGain_;
    const double startPos = md.resamplePos;
    const int16_t* ring = md.ring.data() + md.head;
    for (int i = 0; i < frames; ++i) {
        double t = startPos + double(i) * step;
        size_t i0 = size_t(t);
        if (i0 + 1 >= avail) break;                      // underrun: silence for the tail
        float fr = float(t - double(i0));
        float smp = float(ring[i0]) + (float(ring[i0 + 1]) - float(ring[i0])) * fr;
        float g = smp / 32768.0f * base;
        size_t o = size_t(i) * 2;
        acc[o] += g;
        acc[o + 1] += g;
    }
    md.resamplePos += double(frames) * step;
    // Advance the read head past the consumed prefix (no O(n) shift per block).
    size_t drop = std::min(avail - 1, size_t(md.resamplePos));
    if (drop > 0) { md.drop(drop); md.resamplePos -= double(drop); }
}

void AudioEngine::playMusic(const std::string& name) {
    if (name.empty()) { stopMusic(); return; }
    std::lock_guard<std::mutex> lk(mtx_);
    if (music_ == name && musicDec_) return;
    openMusic(name);
}

void AudioEngine::stopMusic() {
    std::lock_guard<std::mutex> lk(mtx_);
    musicDec_.reset();
    music_.clear();
    musicFade_ = 0.0f;
}

bool AudioEngine::dumpWav(const std::string& path, float seconds) {
    int frames = int(44100 * seconds);
    std::vector<int16_t> pcm(size_t(frames) * 2);
    mix(pcm.data(), frames);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto wr = [&](const void* p, size_t n) { f.write((const char*)p, n); };
    uint32_t dataSize = uint32_t(frames) * 4;
    wr("RIFF", 4); uint32_t riff = 36 + dataSize; wr(&riff, 4); wr("WAVEfmt ", 8);
    uint32_t fmtsz = 16; wr(&fmtsz, 4); uint16_t fmt = 1, ch = 2; uint32_t sr = 44100;
    wr(&fmt, 2); wr(&ch, 2); wr(&sr, 4);
    uint32_t br = sr * ch * 2; wr(&br, 4); uint16_t ba = 4, bps = 16;
    wr(&ba, 2); wr(&bps, 2); wr("data", 4); wr(&dataSize, 4);
    wr(pcm.data(), dataSize);
    return true;
}

std::string AudioEngine::statusLine() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string s = "sounds=" + std::to_string(sounds_.size()) + " voices=" + std::to_string(voices_.size());
    s += " spatial=" + std::string(spatialOn_ ? "on" : "off");
    s += " doppler=" + std::string(dopplerOn_ ? "on" : "off");
    s += " occlusion=" + std::string(occlusionOn_ ? "on" : "off");
    s += " hrtf=";
    if (hrtf_.loaded) s += (binauralOn_ ? "on " : "off ") + hrtf_.name + "(" + std::to_string(hrtf_.total) + "dir/" + std::to_string(hrtf_.taps) + "tap)";
    else s += "none";
    s += " music=" + (music_.empty() ? std::string("none") : music_);
    s += " " + dspSummary();
    return s;
}

// Start the OS output device for the live client. Safe to call when a device is already
// running; harmless (logs once) when the machine has no audio sink.
void startAudioOutput(AudioEngine* engine) {
    if (!engine || g_device) return;
    g_device = new AudioDevice();
    g_device->start(engine);
}

void stopAudioOutput() {
    if (!g_device) return;
    g_device->stop();
    delete g_device;
    g_device = nullptr;
}

bool audioOutputActive() { return g_device && g_device->alive(); }

} // namespace enc
