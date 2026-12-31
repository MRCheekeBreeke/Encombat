#include "audio.hpp"
#include "texture.hpp"
#include "log.hpp"
#include "miniz.h"
#include "globals.hpp"
#include <fstream>
#include <cstring>
#include <atomic>
#include <thread>
#include <chrono>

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
        const int rate = 44100, block = 1024;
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
        const int kBufs = 3;
        std::vector<std::vector<int16_t>> bufs(kBufs, std::vector<int16_t>(size_t(block) * 2));
        std::vector<WAVEHDR> hdr(kBufs);
        for (int i = 0; i < kBufs; ++i) {
            std::memset(&hdr[i], 0, sizeof(WAVEHDR));
            hdr[i].lpData = (LPSTR)bufs[i].data();
            hdr[i].dwBufferLength = DWORD(bufs[i].size() * sizeof(int16_t));
            waveOutPrepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        }
        int cur = 0;
        auto fill = [&](int i) {
            eng_->mix(bufs[i].data(), block);
            hdr[i].dwFlags &= ~WHDR_DONE;
            waveOutWrite(h, &hdr[i], sizeof(WAVEHDR));
        };
        for (int i = 0; i < kBufs - 1; ++i) fill(cur++);
        alive_ = true;
        eng_->setDeviceActive(true);
        while (running_) {
            int slot = cur % kBufs;
            int guard = 0;
            while (running_ && !(hdr[slot].dwFlags & WHDR_DONE) && guard++ < 400)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!running_) break;
            fill(slot);
            ++cur;
        }
        alive_ = false;
        eng_->setDeviceActive(false);
        for (int i = 0; i < kBufs; ++i) waveOutUnprepareHeader(h, &hdr[i], sizeof(WAVEHDR));
        waveOutClose(h);
    }
#else
    void threadPosix() {
        const int block = 1024;   // 44.1 kHz stereo blocks pushed to the sink
        // Pick the first sink we can start. `true` = raw PCM on stdin.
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

} // namespace

bool AudioEngine::init(const std::string& dataDir) {
    dataDir_ = dataDir;
    // Deliberately not caching Archive* here: TextureManager may be recreated/reloaded.
    archive_ = nullptr;
    return true;
}

bool AudioEngine::load(const std::string& name, bool quiet) {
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
    size_t bytes = size_t(frames) * s.channels * 2;
    if (raw.size() < 23 + bytes) return false;
    s.pcm.resize(frames * s.channels);
    if (flags & 1) {
        mz_ulong sz = bytes;
        if (mz_uncompress((uint8_t*)s.pcm.data(), &sz, raw.data() + 23, raw.size() - 23) != MZ_OK) return false;
    } else {
        std::memcpy(s.pcm.data(), raw.data() + 23, bytes);
    }
    std::lock_guard<std::mutex> lk(mtx_);
    sounds_[name] = std::move(s);
    return true;
}

bool AudioEngine::has(const std::string& name) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (sounds_.count(name)) return true;
    }
    return load(name, true);
}

void AudioEngine::play(const std::string& name, float gain, float pitch, bool loop) {
    if (!load(name)) return;
    std::lock_guard<std::mutex> lk(mtx_);
    ActiveVoice v;
    v.name = name; v.gain = gain; v.pitch = pitch; v.loop = loop;
    v.panL = v.panR = 1.0f;
    voices_.push_back(v);
    if (voices_.size() > maxVoices_) voices_.erase(voices_.begin());
}

void AudioEngine::playAt(const std::string& name, float gain, float pitch, const Vec3& pos, bool loop) {
    if (!load(name)) return;
    Vec3 d = pos - listenerPos_;
    float dist = glm::length(d);
    // Distance attenuation: full level within 6 m, -24 dB at 120 m, silent beyond 250 m.
    float att = 1.0f / (1.0f + std::max(0.0f, dist - 6.0f) * 0.11f);
    if (dist > 250.0f) return;
    att = std::max(0.0f, att);
    // Pan: project the offset onto the listener's right vector.
    Vec3 right(std::cos(listenerYaw_), 0.0f, -std::sin(listenerYaw_));
    float pan = dist > 0.01f ? glm::dot(d, right) / dist : 0.0f;
    float ang = clampf(pan, -1.0f, 1.0f) * 1.15f;           // up to ~66 deg off-centre
    float th = (ang * 0.5f + 0.5f) * 1.5707963f;
    std::lock_guard<std::mutex> lk(mtx_);
    ActiveVoice v;
    v.name = name; v.gain = gain * att * 1.6f; v.pitch = pitch; v.loop = loop;
    v.panL = std::cos(th); v.panR = std::sin(th);
    // Air absorption: distant shots lose their crack (one-pole LPF, closer = lighter).
    float cut = clampf(1.0f - dist / 260.0f, 0.12f, 1.0f);
    v.lp = cut;
    voices_.push_back(v);
    if (voices_.size() > maxVoices_) voices_.erase(voices_.begin());
}

void AudioEngine::stopAll() {
    std::lock_guard<std::mutex> lk(mtx_);
    voices_.clear();
}

void AudioEngine::update(float dt) {
    if (deviceActive_) return;      // the device thread advances the voices in mix()
    // No audio device: advance the cursors so voices still expire (and dump_audio stays sane).
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto it = voices_.begin(); it != voices_.end(); ) {
        auto sit = sounds_.find(it->name);
        if (sit == sounds_.end()) { it = voices_.erase(it); continue; }
        const Sound& s = sit->second;
        size_t total = s.pcm.size() / std::max(1, (int)s.channels);
        it->pos += 44100.0 * double(it->pitch) * double(dt);
        if (it->pos >= double(total)) {
            if (it->loop) it->pos = std::fmod(it->pos, double(std::max<size_t>(1, total)));
            else it = voices_.erase(it);
        } else ++it;
    }
}

void AudioEngine::mix(int16_t* out, int frames) {
    if (frames <= 0) return;
    std::vector<int32_t> acc(size_t(frames) * 2, 0);
    std::lock_guard<std::mutex> lk(mtx_);
    const float mg = masterGain_;
    for (auto it = voices_.begin(); it != voices_.end(); ) {
        auto sit = sounds_.find(it->name);
        if (sit == sounds_.end()) { it = voices_.erase(it); continue; }
        ActiveVoice& v = *it;
        const Sound& s = sit->second;
        const int ch = std::max(1, (int)s.channels);
        const size_t total = s.pcm.size() / size_t(ch);
        if (total == 0) { it = voices_.erase(it); continue; }
        const double step = (double(s.sampleRate) / 44100.0) * double(v.pitch);
        const float gL = v.gain * v.panL * mg, gR = v.gain * v.panR * mg;
        const float lp = clampf(v.lp, 0.02f, 1.0f);
        bool finished = false;
        for (int i = 0; i < frames; ++i) {
            if (v.pos >= double(total)) {
                if (v.loop) v.pos = std::fmod(v.pos, double(total));
                else { finished = true; break; }
            }
            size_t i0 = size_t(v.pos);
            size_t i1 = std::min(total - 1, i0 + 1);
            float frac = float(v.pos - double(i0));
            float a = float(s.pcm[i0 * size_t(ch)]), b = float(s.pcm[i1 * size_t(ch)]);
            if (ch > 1) {
                a = 0.5f * (a + float(s.pcm[i0 * size_t(ch) + 1]));
                b = 0.5f * (b + float(s.pcm[i1 * size_t(ch) + 1]));
            }
            float sample = a + (b - a) * frac;
            v.lpState += lp * (sample - v.lpState);
            float val = v.lpState;
            acc[size_t(i) * 2]     += int32_t(val * gL);
            acc[size_t(i) * 2 + 1] += int32_t(val * gR);
            v.pos += step;
        }
        if (finished) it = voices_.erase(it);
        else ++it;
    }
    for (int i = 0; i < frames * 2; ++i) {
        int32_t s = acc[size_t(i)];
        if (s > 32767) s = 32767; else if (s < -32768) s = -32768;
        out[i] = int16_t(s);
    }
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
