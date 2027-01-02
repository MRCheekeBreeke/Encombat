#pragma once
#include "common.hpp"
#include "dsp.hpp"
#include <mutex>
#include <atomic>

namespace enc {

class Archive;

// .ews: "ENCEWS1" + uint32 sampleRate + uint16 channels + uint16 bits
//       + uint32 frames + uint32 flags(1 = payload is deflate-compressed) + int16 PCM.
// The payload is validated after decompression (never against the packed size).
struct Sound {
    uint32_t sampleRate = 44100;
    uint16_t channels = 1, bits = 16;
    std::vector<int16_t> pcm;        // interleaved, as stored
    std::vector<float> mono;         // cached mono mix used by the mixer
};

// Head-related transfer function data set (`.ehrf`, see tools/hrtf_pack.py): a measured
// minimum-phase HRIR (left + right ear taps) per direction, on a regular elevation grid
// with a uniform azimuth grid per elevation.  Directions are az clockwise from front
// (0 deg ahead, +90 deg to the right) and elevation -90..+90 deg; delays are fractional
// samples at 44.1 kHz (the inter-aural time difference lives in the two ear delays).
struct HrtfBank {
    static constexpr int kMaxTaps = 64;
    bool loaded = false;
    std::string name;
    uint32_t sampleRate = 44100;
    int taps = 0, evCount = 0, total = 0;
    float normGain = 1.0f;                 // makeup so a diffuse field matches the pan law
    std::vector<uint16_t> azCount;         // azimuths per elevation layer
    std::vector<uint32_t> evOffset;        // first HRIR index of each layer
    std::vector<float> coefs;              // total * taps * 2 (L,R interleaved per tap)
    std::vector<float> delays;             // total * 2 (samples @44.1k, fractional)
    // Bilinear pick of the HRIR for a direction (radians).  Fills taps*2 coefficients and
    // the two ear delays.  Safe to call from the mixer (read-only after load).
    void sample(float azRad, float elRad, float* coefL, float* coefR,
                float& delayL, float& delayR) const;
};

struct ActiveVoice {
    int id = 0;
    std::string name;
    const Sound* sound = nullptr;
    double pos = 0.0;                // fractional playback cursor (frames)
    float gain = 1.0f;               // base gain requested at play time
    float pitch = 1.0f;              // requested pitch (before Doppler)
    bool loop = false;
    bool spatial = false;
    Vec3 lastPos{0};
    Vec3 vel{0};                     // emitter velocity (m/s), for Doppler
    float minDist = 6.0f, maxDist = 250.0f, rolloff = 0.11f;
    float delay = 0.0f;              // pending speed-of-sound propagation delay (s)
    float occ = 0.0f;                // last occlusion probe result 0..1
    // Smoothed render parameters (updated once per mix block).
    float gainCur = 1.0f;
    float panLCur = 0.7071f, panRCur = 0.7071f;
    float lpLCur = 1.0f, lpRCur = 1.0f;
    float hpCur = 1.0f;
    float itdCur = 0.0f;             // inter-aural delay in samples, >0 = right ear late
    float wetCur = 0.0f;             // reverb send (distance behind: the classic far tail)
    float roomSendCur = 0.0f;        // environment reverb send (the room the LISTENER is in)
    float envGainCur = 0.0f;         // voice gain driving the room send (distance + occ + dir)
    float elevTiltCur = 0.0f;        // elevation high-shelf amount (0..1, up sources brighter)
    float elevTiltState = 0.0f;      // shelf low-pass state
    float dopplerCur = 1.0f;
    bool ambience = false;           // the outdoor ambience bed: pans to the door leak
    // Per-channel filter state (pan-law fallback path).
    float lpLState = 0.0f, lpRState = 0.0f;
    float hpState = 0.0f, hpPrev = 0.0f;
    float itdBuf[64]{};              // ring buffer for the inter-aural delay line
    int itdIdx = 0;
    // Binaural (HRTF) render state: one measured HRIR pair convolved with the mono input.
    // The mono stream is delayed per ear (fractional propagation delay from the data set)
    // and convolved with that ear's HRIR taps.  Rings are stored doubled (position p and
    // p + kRing hold the same sample) so the last T samples form one contiguous window
    // for the convolution.  kRing must be > max delay (~48) + taps (48).
    static constexpr int kRing = 128;
    static constexpr int kRing2 = kRing * 2 + 8;
    bool hrtfActive = false;            // this voice is currently rendered through the HRIR
    float lpMonoCur = 1.0f;             // air absorption + occlusion low-pass on the mono input
    float lpMonoState = 0.0f;
    // HRIR coefficients, reversed (index 0 multiplies the NEWEST sample) so the inner
    // product runs over a contiguous window.  `Prev` is the previous block's pair and is
    // crossfaded out over the first frames of the block.
    float hCoefL[HrtfBank::kMaxTaps]{}, hCoefR[HrtfBank::kMaxTaps]{};
    float hCoefLPrev[HrtfBank::kMaxTaps]{}, hCoefRPrev[HrtfBank::kMaxTaps]{};
    float hDelayL = 0.0f, hDelayR = 0.0f;   // ear propagation delays, samples @44.1 kHz
    float hDelayLPrev = 0.0f, hDelayRPrev = 0.0f;
    float hIn[kRing2]{}, hDelL[kRing2]{}, hDelR[kRing2]{};
    uint32_t hPos = 0;                  // write position in the ring (0..kRing-1)
    // ---- DSP insert (mono, applied to the voice BEFORE the 3D / HRIR stage) ----
    // Every voice may carry its own effect chain (from a per-sound rule or setVoiceChain);
    // a voice without one follows the global chain when it is set.  The chain runs on the
    // resampled mono signal, so a radio/telephone effect on a spoken line is still placed in
    // space by the HRTF stage afterwards.
    DspChain dsp;
    bool dspExplicit = false;           // set by setVoiceChain(): the chain belongs to this voice
    bool tracksGlobal = false;          // currently a clone of the global chain (follows changes)
};

// Real-time 3D mixer.
//
// Spatial model (per voice, re-evaluated every mix block):
//   * BINAURAL (binauralOn_, default): the source is rendered through a measured
//     head-related impulse response (HRIR) from the HRTF data set (`hrtf/…ehrf`, the SADIE
//     II KU100 set from OpenAL Soft).  Azimuth AND elevation pick the HRIR (the pinna
//     notches that tell up from down and front from back are in there), and the head shadow
//     / inter-aural time difference fall out of the left/right ear responses themselves;
//     the ear delays add the propagation-time difference.  A small equal-power crossfade
//     between consecutive display directions keeps sweeps click-free.
//   * Pan-law fallback (binaural off or no data set): constant-power pan + ITD (~0.7 ms) +
//     far-ear shadow LP + rear/elevation spectral shaping.
// Common to both paths:
//   * distance attenuation 1/(1 + max(0, d - minDist) * rolloff), silent past maxDist;
//   * air absorption: a low-pass corner that falls with distance, so far gunfire loses its
//     crack before its body;
//   * occlusion: raycast listener->emitter cuts gain (to -16 dB) and closes the low-pass;
//   * Doppler: pitch shifts with the radial relative velocity of emitter and listener;
//   * propagation delay: distant events are heard d/343 s late (block granularity).
// A short stereo comb reverb bus catches distant spatial sounds. Music and 2D sounds
// bypass the spatial path and the reverb.
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    bool init(const std::string& dataDir);
    // Load the HRTF data set: looks for `hrtf/<name>.ehrf` (default "sadie_ku100") in the
    // archive, then loose under dataDir.  Returns true when a usable set is resident.
    bool loadHrtf(const std::string& name = "sadie_ku100");
    bool hrtfLoaded() const { std::lock_guard<std::mutex> lk(mtx_); return hrtf_.loaded; }
    const char* hrtfName() const { std::lock_guard<std::mutex> lk(mtx_); return hrtf_.name.c_str(); }
    int hrtfTaps() const { std::lock_guard<std::mutex> lk(mtx_); return hrtf_.taps; }
    int hrtfDirections() const { std::lock_guard<std::mutex> lk(mtx_); return hrtf_.total; }
    // snd_hrtf: binaural HRTF rendering (1) or the classic pan-law fallback (0).
    void setBinauralEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); binauralOn_ = on; }
    bool binauralEnabled() const { std::lock_guard<std::mutex> lk(mtx_); return binauralOn_; }
    // Binaural probe for tests/diagnostics: the ear energy balance (dB, 10*log10(eL/eR)),
    // the inter-aural delay (ms, + = right ear late = source on the LEFT, same sign
    // convention as Probe::itdMs), the raw ear delays (samples), and the spectral
    // "brightness" per ear (energy of the first difference / energy, high = bright: the
    // front/back and up/down cue the pinna notches carry).
    struct HrtfProbe {
        bool hrtf = false;
        float earDb = 0, itdMs = 0;
        float delayL = 0, delayR = 0;
        float brightL = 0, brightR = 0;
        float energy = 0;            // eL + eR, raw HRIR energy (diffuse mean = 0.415)
        float azDeg = 0, elDeg = 0;
    };
    HrtfProbe probeHrtf(const Vec3& pos) const;
    // Energy probe on the HRIR grid: left/right ear energy ratio (dB, L/R) and the
    // inter-aural delay (ms) of the direction.  False when no data set is loaded.
    bool hrirEnergyDb(float azDeg, float elDeg, float& earDb, float& itdMs) const;
    bool load(const std::string& name, bool quiet = false);   // "snd/rifle_556.ews"
    bool has(const std::string& name);                        // loads on demand, never warns
    void play(const std::string& name, float gain = 1.0f, float pitch = 1.0f, bool loop = false);
    // The level's ambience bed: a 2D loop that the environment stage re-pans and muffles
    // when the listener is indoors (the outdoor sound arrives through the door / windows).
    void playAmbience(const std::string& name, float gain = 1.0f, float pitch = 1.0f, bool loop = true);
    // Silences the ambience-tagged voices (map change / back to menu).
    void stopAmbience();
    void playAt(const std::string& name, float gain, float pitch, const Vec3& pos, bool loop = false);
    // Spatial voice with an explicit emitter velocity (rockets, thrown grenades). Returns a
    // handle usable with updateVoice()/stopVoice().
    int playAtVel(const std::string& name, float gain, float pitch, const Vec3& pos, const Vec3& vel, bool loop);
    void updateVoice(int id, const Vec3& pos, const Vec3& vel);
    void stopVoice(int id);
    // Menu / background music. Accepts a track name ("mus_menu_main"); the file is looked up
    // as data/music/<name>.mp3 (decoded on the fly by minimp3) or an .ews in the archive.
    void playMusic(const std::string& name);
    void stopMusic();
    const std::string& musicName() const { return music_; }
    bool musicPlaying() const { return !music_.empty(); }
    void stopAll();
    void setMasterGain(float g) { std::lock_guard<std::mutex> lk(mtx_); masterGain_ = g; }
    float masterGain() const { std::lock_guard<std::mutex> lk(mtx_); return masterGain_; }
    void setMusicGain(float g) { std::lock_guard<std::mutex> lk(mtx_); musicGain_ = g; }
    // snd_pitch: global playback speed/pitch multiplier applied to every voice.
    void setPitchScale(float p) { std::lock_guard<std::mutex> lk(mtx_); pitchScale_ = p; }
    float pitchScale() const { std::lock_guard<std::mutex> lk(mtx_); return pitchScale_; }
    // snd_sfxvolume: extra gain on non-music voices (masterGain_ covers everything).
    void setSfxGain(float g) { std::lock_guard<std::mutex> lk(mtx_); sfxGain_ = g; }
    float sfxGain() const { std::lock_guard<std::mutex> lk(mtx_); return sfxGain_; }
    void set3DEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); spatialOn_ = on; }
    bool spatialEnabled() const { std::lock_guard<std::mutex> lk(mtx_); return spatialOn_; }
    void setDopplerEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); dopplerOn_ = on; }
    void setOcclusionEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); occlusionOn_ = on; }
    void setSpeedOfSoundDelay(bool on) { std::lock_guard<std::mutex> lk(mtx_); delayOn_ = on; }
    void setListener(const Vec3& pos, float yaw, float pitch = 0.0f);
    void setListenerVel(const Vec3& vel) { std::lock_guard<std::mutex> lk(mtx_); listenerVel_ = vel; }
    // Occlusion probe, called from the GAME thread (never from the audio thread, so the
    // world/physics queries never race with the mixer). For every spatial voice it is
    // given the listener and emitter positions and returns 0 (clear) .. 1 (fully blocked).
    // Called at ~20 Hz by Game::tick.
    using OcclusionFn = std::function<float(const Vec3& from, const Vec3& to)>;
    void refreshOcclusion(const OcclusionFn& fn);
    // ---- Environment acoustics (snd_env) ------------------------------------------------
    // What the LISTENER stands in decides the reverb: open sky (no tail), a corridor or
    // alley (short slap, mid tail), a small/medium room (tight bright decay), a huge hall
    // (long dark tail).  The game measures the room every ~10 Hz from the level geometry
    // and hands the result here; the mixer turns it into a reverb bus that the dry mix
    // feeds, scaled by the chosen reverb amount.  One global "open-air back wall" value
    // (reflectionReturn) makes shots fired in the open still get a faint slap.
    struct Environment {
        float dry = 1.0f;          // direct sound scale (1 = untouched)
        float wet = 0.0f;          // reverb return gain, 0..1 (0 = dead open air)
        float tail = 0.35f;        // comb feedback 0.25 (short slap) .. 0.80 (big hall)
        float damp = 0.55f;        // comb damping 0.2 bright .. 0.8 dark
        float size = 0.3f;         // buffer scale 0.25 (corridor) .. 1.0 (hall)
        float predelay = 0.0f;     // milliseconds of pre-delay
        float lowCut = 0.0f;       // extra high-pass on the reverb input (0..1)
        float brightness = 1.0f;   // high-frequency damping of the tail (1 = flat, 0.5 = dark)
        float outsideLeak = 0.0f;  // 0..1: how much of the open-air bed leaks into a closed room
        float leakPan = 0.0f;      // -1..1: where the leak comes from (door on the right = +1)
        float roomSend = 1.0f;     // how strongly the dry mix feeds the room (distance cull)
        float roomTone = 0.0f;     // 0..1: the room's own low air/rumble bed (procedural)
        int zone = 0;              // 0 open, 1 corridor, 2 room, 3 hall (informative)
    };
    static const char* environmentZoneName(int zone) {
        switch (zone) {
            case 0: return "open";
            case 1: return "corridor";
            case 2: return "room";
            case 3: return "hall";
            default: return "?";
        }
    }
    void setEnvironment(const Environment& e);
    Environment environment() const { std::lock_guard<std::mutex> lk(mtx_); return env_; }
    void setEnvironmentEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); envOn_ = on; }
    bool environmentEnabled() const { std::lock_guard<std::mutex> lk(mtx_); return envOn_; }
    // Current environment reverb return gain (the smoothed wet), exposed for tests.
    float envWetGain() const { std::lock_guard<std::mutex> lk(mtx_); return envWetCur_; }
    // The ambience bed follows the environment: outsideLeak / leakPan attenuate and pan the
    // outdoor loop so a door on the right puts the street sound on the right.
    void setMaxVoices(size_t n) { maxVoices_ = std::max<size_t>(1, n); }
    void update(float dt);
    size_t voiceCount() const { std::lock_guard<std::mutex> lk(mtx_); return voices_.size(); }
    size_t soundCount() const { std::lock_guard<std::mutex> lk(mtx_); return sounds_.size(); }
    // Diagnostics for tests/console: smoothed Doppler factor of a voice (1 if unknown).
    float voiceDoppler(int id) const;
    // Length of a loaded sound in seconds (loads on demand; 0 when the asset is missing).
    // Used by the scripted sound test to pace its timeline.
    float soundDuration(const std::string& name);
    const std::string& dataDir() const { return dataDir_; }
    // Mix n frames of stereo int16 (advances the voices; used by the device thread and tests)
    void mix(int16_t* out, int frames);
    bool dumpWav(const std::string& path, float seconds);
    // True while a device thread is consuming mix() (so update() does not double-advance).
    void setDeviceActive(bool on) { deviceActive_ = on; }
    bool deviceActive() const { return deviceActive_; }
    // Diagnostics for the console (`audio_status`).
    std::string statusLine() const;
    // Spatial probe for tests/diagnostics: the gain/pan/ITD/low-pass/Doppler/delay a source
    // at pos with velocity vel would receive right now.
    struct Probe {
        float gain = 0, panL = 0.7071f, panR = 0.7071f;
        float itdMs = 0, lpL = 1.0f, lpR = 1.0f, doppler = 1.0f, delay = 0.0f, wet = 0.0f;
        float azimuthDeg = 0, elevationDeg = 0, dist = 0;
    };
    Probe probe3D(const Vec3& pos, const Vec3& vel = Vec3(0), float baseGain = 1.0f) const;
    static constexpr float kSpeedOfSound = 343.0f;

    // =================================================================================
    // Runtime DSP (snd_dsp).  Chains are independent of the sound files: they process the
    // samples while they play.  A chain can be given as a preset name ("radio", "hall",
    // "master_punch", ...) or as a spec string ("biquad kind=hp freq=300 | distortion drive=6").
    //   master  - stereo chain on the final mix (all voices + music + reverb bus)
    //   global  - mono chain cloned for every voice that has no chain of its own
    //   voice:N - chain for one live voice handle (from playAtVel / Lua)
    //   sound:X - rule: every voice of sound X gets this chain, every time it plays
    // Every setter takes the engine mutex, builds the graph and pre-allocates its buffers
    // here (never on the audio thread).  Unknown preset/spec text leaves the chain untouched
    // and returns false with `err` filled in.
    // =================================================================================
    void setDspEnabled(bool on) { std::lock_guard<std::mutex> lk(mtx_); dspOn_ = on; }
    bool dspEnabled() const { std::lock_guard<std::mutex> lk(mtx_); return dspOn_; }
    bool setMasterChain(const std::string& presetOrSpec, std::string* err = nullptr);
    void clearMasterChain();
    bool setGlobalChain(const std::string& presetOrSpec, std::string* err = nullptr);
    void clearGlobalChain();
    bool setVoiceChain(int voiceId, const std::string& presetOrSpec, std::string* err = nullptr);
    bool clearVoiceChain(int voiceId);
    bool setSoundChain(const std::string& sound, const std::string& presetOrSpec, std::string* err = nullptr);
    bool clearSoundChain(const std::string& sound);
    // Uniform entry: target = "master" | "global" | "voice:<id>" | "sound:<name>".
    // clearChain() additionally accepts "level" (everything a level can set: sound rules
    // and per-voice chains) and "all" (that plus master and global).
    bool setChain(const std::string& target, const std::string& presetOrSpec, std::string* err = nullptr);
    bool clearChain(const std::string& target);
    std::string describeChain(const std::string& target) const;
    // Requested names/specs ("" = none) for the console and config persistence.
    std::string masterChainName() const { std::lock_guard<std::mutex> lk(mtx_); return masterName_; }
    std::string globalChainName() const { std::lock_guard<std::mutex> lk(mtx_); return globalName_; }
    std::vector<std::string> soundChainRules() const;
    // Drops every chain and its state.
    void resetDsp();
    // Drops only what a level can set (sound:* rules and per-voice chains); the master and
    // global chains are session settings and survive a map change.
    void clearLevelDsp();
    // Heap held by every DSP delay buffer in the engine (voices + master + global + rules).
    size_t dspMemoryBytes() const;
    // Number of chains the engine owns right now (master + global + sound rules + voices).
    size_t dspChainCount() const;
    std::string dspSummary() const;
private:
    struct Spatial {
        float gain = 0, panL = 0.7071f, panR = 0.7071f;
        float itd = 0;            // samples, + = source on the LEFT (right ear delayed)
        float lpL = 1.0f, lpR = 1.0f;   // per-channel one-pole low-pass coefficients
        float hp = 1.0f;
        float doppler = 1.0f;
        float delay = 0.0f;
        float wet = 0.0f;
        // Binaural path: direction in listener space (radians) and the mono low-pass
        // (air absorption + occlusion) that feeds the HRIR convolution.  `hrtf` is set
        // when the voice should be rendered through the data set instead of the pan law.
        bool hrtf = false;
        float azRad = 0.0f, elRad = 0.0f;
        float monoHz = 20000.0f;
        float roomSend = 0.0f;    // send into the environment reverb (listener's room)
        float envGain = 0.0f;     // total voice gain used by the room send (incl. distance/occ)
        float elevGain = 1.0f;    // elevation baffle gain (above louder, below quieter) — BOTH paths
        float elevTilt = 0.0f;    // elevation high-shelf 0..1 (above brighter) — BOTH paths
        float dirGain = 1.0f;     // pan-law direction shaping (elevation/rear gain)
        float gainBase = 0.0f;    // distance + base gain (no direction shaping)
        float panGain = 0.0f;     // pan-law total gain (base * shaping, pre-occlusion cut)
    };
    std::string dataDir_;
    std::map<std::string, Sound> sounds_;
    std::vector<ActiveVoice> voices_;
    mutable std::mutex mtx_;
    HrtfBank hrtf_;                          // measured HRIR set (binaural path)
    bool binauralOn_ = true;                 // snd_hrtf
    float masterGain_ = 1.0f;
    float musicGain_ = 0.5f;
    float pitchScale_ = 1.0f;
    float sfxGain_ = 1.0f;
    size_t maxVoices_ = 64;
    Vec3 listenerPos_{0};
    Vec3 listenerVel_{0};
    float listenerYaw_ = 0.0f;
    float listenerPitch_ = 0.0f;
    std::atomic<bool> deviceActive_{false};
    bool spatialOn_ = true, dopplerOn_ = true, occlusionOn_ = true, delayOn_ = true;
    int nextVoiceId_ = 1;
    // Music: the active track is decoded incrementally by minimp3 inside mix(), so switching
    // menus never blocks the frame for the ~250 ms a full 4-minute track takes to decode.
    struct MusicDec;
    std::unique_ptr<MusicDec> musicDec_;
    std::string music_;
    float musicFade_ = 0.0f;          // 0..1, fades in/out
    // Far-field reverb bus (fed by the spatial distance/behind send, never by the dry mix).
    std::vector<float> revL_, revR_;
    size_t revIdx_ = 0;
    std::vector<float> mixAcc_, sendAcc_, dspScratch_;
    // Environment reverb (the listener's room): its own send bus and a Schroeder network
    // (4 combs + 2 allpass per channel).  Delay lengths and damping come from env_.size /
    // env_.tail / env_.damp and are re-derived every block, so a room change glides.
    Environment env_;
    bool envOn_ = true;
    float envSendGain_ = 1.0f;
    float envWetCur_ = 0.0f, envToneCur_ = 0.0f;
    float envTailCur_ = 0.35f, envDampCur_ = 0.55f, envSizeCur_ = 0.3f;
    float envLeakCur_ = 1.0f, envLeakPanCur_ = 0.0f;
    std::vector<float> envSend_;
    static constexpr int kEnvRing = 8192;
    std::vector<float> envComb_[2][4], envAp_[2][2];
    std::vector<float> envPre_;          // pre-delay line (up to 180 ms)
    int envCombPos_[2][4]{}, envApPos_[2][2]{};
    float envCombLp_[2][4]{}, envOutLp_[2][2]{};
    float envApState_[2][2]{};
    float envHpState_[2]{};              // input high-pass memory (state, previous input)
    float envToneLp_ = 0.0f;             // room-tone noise low-pass
    uint32_t envNoise_ = 0x9E3779B9u;
    uint32_t envPrePos_ = 0;
    void ensureEnvBuffersLocked();
    // ---- DSP state (see the API block above) ----
    bool dspOn_ = true;
    DspChain masterChain_, globalChain_;
    std::string masterName_, globalName_;     // what was requested last (for change detection)
    std::map<std::string, DspChain> soundChains_;
    std::map<std::string, std::string> soundChainNames_;
    void attachVoiceDspLocked(ActiveVoice& v);
    void prepareChain(DspChain& c);
    void computeSpatial(const Vec3& pos, const Vec3& srcVel, float baseGain, float occ,
                        bool enabled, Spatial& out) const;
    void pushVoiceLocked(ActiveVoice&& v);
    bool openMusic(const std::string& name);
    void pumpMusicLocked(size_t wantSamples);
    void mixMusicLocked(float* acc, int frames);
};

// OS output sink for the live client (waveOut on Windows, a PCM pipe to pulse/alsa/pipewire
// on Linux). Safe to call without a device: the game then stays silent.
void startAudioOutput(AudioEngine* engine);
void stopAudioOutput();
bool audioOutputActive();

} // namespace enc
