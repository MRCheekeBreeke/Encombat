#include "dsp.hpp"
#include <cstring>
#include <cstdlib>

namespace enc {

// =====================================================================================
// Runtime DSP graph (see dsp.hpp for the overview and the honest limits).
// Everything below is pure sample math on a float buffer: no file I/O, no allocation in
// the steady state (buffers are sized in prepare() when a node is created or a parameter
// changes).
// =====================================================================================

namespace {

constexpr float kRate = 44100.0f;
constexpr float kTwoPi = 6.283185307179586f;
constexpr float kPi = 3.14159265358979f;

inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }
inline float linToDb(float v) { return 20.0f * std::log10(std::max(v, 1e-9f)); }
inline float clampD(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float frac(float x) { return x - std::floor(x); }

// Deterministic per-node LCG (never touches the shared randf() state: the audio thread
// must not race with gameplay random numbers).
inline float nextNoise(int& seed) {
    uint32_t s = uint32_t(seed);
    s = s * 1664525u + 1013904223u;
    seed = int(s);
    return (float(s >> 8) - 8388608.0f) * (1.0f / 8388608.0f);
}

// RBJ cookbook biquad coefficients, normalised so a0 = 1.  out = {b0,b1,b2,a1,a2}.
void biquadCoefs(float kind, float freq, float q, float gainDb, float* out) {
    float f = clampD(freq, 15.0f, kRate * 0.45f);
    float Q = std::max(0.05f, q);
    float w0 = kTwoPi * f / kRate;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / (2.0f * Q);
    float A = std::pow(10.0f, gainDb / 40.0f);
    float b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    int k = int(kind + 0.5f);
    switch (k) {
        case 0:  // low-pass
            b0 = (1 - cw) * 0.5f; b1 = 1 - cw; b2 = (1 - cw) * 0.5f;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case 1:  // high-pass
            b0 = (1 + cw) * 0.5f; b1 = -(1 + cw); b2 = (1 + cw) * 0.5f;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case 2:  // band-pass (constant 0 dB peak)
            b0 = alpha; b1 = 0; b2 = -alpha;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case 3:  // notch
            b0 = 1; b1 = -2 * cw; b2 = 1;
            a0 = 1 + alpha; a1 = -2 * cw; a2 = 1 - alpha;
            break;
        case 4:  // peaking EQ
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            break;
        case 5: {  // low shelf
            float sq = 2.0f * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) - (A - 1) * cw + sq);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - sq);
            a0 = (A + 1) + (A - 1) * cw + sq;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - sq;
            break;
        }
        default: {  // high shelf
            float sq = 2.0f * std::sqrt(A) * alpha;
            b0 = A * ((A + 1) + (A - 1) * cw + sq);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - sq);
            a0 = (A + 1) - (A - 1) * cw + sq;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - sq;
            break;
        }
    }
    if (std::abs(a0) < 1e-9f) a0 = 1.0f;
    out[0] = b0 / a0; out[1] = b1 / a0; out[2] = b2 / a0; out[3] = a1 / a0; out[4] = a2 / a0;
}

// Transposed direct form II biquad on one channel.
inline float runBiquad(const float* c, float& z1, float& z2, float x) {
    float y = c[0] * x + z1;
    z1 = c[1] * x - c[3] * y + z2;
    z2 = c[2] * x - c[4] * y;
    return y;
}

inline float onePoleCoef(float hz) {
    hz = clampD(hz, 10.0f, kRate * 0.45f);
    return clampD(1.0f - std::exp(-kTwoPi * hz / kRate), 0.0005f, 1.0f);
}

} // namespace

// =====================================================================================
// Parameter table
// =====================================================================================
static const DspTypeDesc kTypes[] = {
    {"gain", "усиление/ослабление", false, 1,
     {{"gain", 0.0f, -60.0f, 24.0f}}},
    {"biquad", "биквад: kind=lp|hp|bp|notch|peak|ls|hs; freq(Гц), q, gain(дБ)", false, 4,
     {{"kind", 0.0f, 0.0f, 6.0f}, {"freq", 1000.0f, 15.0f, 20000.0f}, {"q", 0.707f, 0.05f, 24.0f}, {"gain", 0.0f, -36.0f, 36.0f}}},
    {"distortion", "драйв: mode=soft|hard|tube|fold|fuzz; drive, mix, tone(Гц), output(дБ), bias", false, 6,
     {{"mode", 0.0f, 0.0f, 4.0f}, {"drive", 4.0f, 0.1f, 60.0f}, {"mix", 1.0f, 0.0f, 1.0f},
      {"tone", 8000.0f, 200.0f, 20000.0f}, {"output", 0.0f, -36.0f, 12.0f}, {"bias", 0.0f, -0.9f, 0.9f}}},
    {"compressor", "компрессор: threshold(дБ), ratio, attack(мс), release(мс), knee(дБ), makeup(дБ), mix", false, 7,
     {{"threshold", -18.0f, -72.0f, 0.0f}, {"ratio", 4.0f, 1.0f, 40.0f}, {"attack", 10.0f, 0.05f, 500.0f},
      {"release", 120.0f, 1.0f, 3000.0f}, {"knee", 6.0f, 0.0f, 36.0f}, {"makeup", 0.0f, -24.0f, 36.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"limiter", "лимитер: threshold(дБ), attack(мс), release(мс), makeup(дБ)", false, 4,
     {{"threshold", -1.0f, -36.0f, 0.0f}, {"attack", 1.0f, 0.05f, 20.0f}, {"release", 60.0f, 1.0f, 2000.0f}, {"makeup", 0.0f, -24.0f, 36.0f}}},
    {"gate", "гейт/экспандер: threshold(дБ), attack(мс), release(мс), hold(мс), range(дБ)", false, 5,
     {{"threshold", -45.0f, -96.0f, 0.0f}, {"attack", 1.0f, 0.05f, 200.0f}, {"release", 80.0f, 1.0f, 3000.0f},
      {"hold", 10.0f, 0.0f, 500.0f}, {"range", -60.0f, -96.0f, 0.0f}}},
    {"bitcrush", "биткрашер: bits(1..16), downsample(1..64), mix", false, 3,
     {{"bits", 8.0f, 1.0f, 16.0f}, {"downsample", 4.0f, 1.0f, 64.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"ringmod", "кольцевая модуляция: freq(Гц), depth, mix, mode=sine|square|noise", false, 4,
     {{"freq", 440.0f, 1.0f, 8000.0f}, {"depth", 1.0f, 0.0f, 1.0f}, {"mix", 1.0f, 0.0f, 1.0f}, {"mode", 0.0f, 0.0f, 2.0f}}},
    {"tremolo", "тремоло: rate(Гц), depth, shape=sine|square|tri, phase, stereo", false, 5,
     {{"rate", 5.0f, 0.05f, 40.0f}, {"depth", 0.6f, 0.0f, 1.0f}, {"shape", 0.0f, 0.0f, 2.0f},
      {"phase", 0.0f, 0.0f, 1.0f}, {"stereo", 0.0f, 0.0f, 1.0f}}},
    {"delay", "эхо/дилей: time(мс), feedback, mix, pingpong, tone(Гц), offset(мс для R)", false, 6,
     {{"time", 250.0f, 1.0f, 2000.0f}, {"feedback", 0.35f, 0.0f, 0.95f}, {"mix", 0.35f, 0.0f, 1.0f},
      {"pingpong", 0.0f, 0.0f, 1.0f}, {"tone", 6000.0f, 200.0f, 20000.0f}, {"offset", 0.0f, 0.0f, 500.0f}}},
    {"reverb", "реверб (4 комба + 2 оллпаса): size, damp, mix, predelay(мс), width", false, 5,
     {{"size", 0.6f, 0.0f, 1.0f}, {"damp", 0.4f, 0.0f, 1.0f}, {"mix", 0.35f, 0.0f, 1.0f},
      {"predelay", 15.0f, 0.0f, 120.0f}, {"width", 0.8f, 0.0f, 1.0f}}},
    {"chorus", "хорус: rate(Гц), depth(мс), delay(мс), mix", false, 4,
     {{"rate", 0.8f, 0.02f, 12.0f}, {"depth", 3.0f, 0.0f, 20.0f}, {"delay", 18.0f, 1.0f, 60.0f}, {"mix", 0.5f, 0.0f, 1.0f}}},
    {"flanger", "фленджер: rate(Гц), depth(мс), feedback, delay(мс), mix", false, 5,
     {{"rate", 0.4f, 0.02f, 12.0f}, {"depth", 2.5f, 0.0f, 12.0f}, {"feedback", 0.6f, -0.95f, 0.95f},
      {"delay", 3.0f, 0.2f, 20.0f}, {"mix", 0.5f, 0.0f, 1.0f}}},
    {"phaser", "фейзер: rate(Гц), depth, feedback, stages(2..8), center(Гц), mix", false, 6,
     {{"rate", 0.5f, 0.02f, 12.0f}, {"depth", 0.8f, 0.0f, 1.0f}, {"feedback", 0.3f, -0.95f, 0.95f},
      {"stages", 6.0f, 2.0f, 8.0f}, {"center", 700.0f, 80.0f, 6000.0f}, {"mix", 0.5f, 0.0f, 1.0f}}},
    {"vibrato", "вибрато: rate(Гц), depth(мс), mix", false, 3,
     {{"rate", 5.5f, 0.05f, 20.0f}, {"depth", 2.0f, 0.0f, 12.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"pitchshift", "питч-шифт (гранулярный): semitones(-24..24), window(мс), mix", false, 3,
     {{"semitones", 0.0f, -24.0f, 24.0f}, {"window", 40.0f, 8.0f, 100.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"formant", "резонансные форманты (голосовые пики): semitones(-24..24), q, mix", false, 3,
     {{"semitones", 0.0f, -24.0f, 24.0f}, {"q", 6.0f, 0.5f, 24.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"noise", "генератор шума (аддитивно): level(дБ), type=white|pink|brown, stereo", false, 3,
     {{"level", -40.0f, -90.0f, 0.0f}, {"type", 0.0f, 0.0f, 2.0f}, {"stereo", 0.0f, 0.0f, 1.0f}}},
    {"autowah", "авто-вау (конверт → полосовой фильтр): low(Гц), high(Гц), sens, attack(мс), release(мс), q, mix", false, 7,
     {{"low", 300.0f, 40.0f, 4000.0f}, {"high", 2500.0f, 80.0f, 12000.0f}, {"sens", 2.0f, 0.1f, 40.0f},
      {"attack", 5.0f, 0.1f, 200.0f}, {"release", 80.0f, 1.0f, 2000.0f}, {"q", 4.0f, 0.5f, 24.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"comb", "гребенчатый фильтр: freq(Гц), feedback, damp(Гц), mix", false, 4,
     {{"freq", 200.0f, 20.0f, 4000.0f}, {"feedback", 0.6f, -0.95f, 0.95f}, {"damp", 5000.0f, 200.0f, 20000.0f}, {"mix", 0.5f, 0.0f, 1.0f}}},
    {"stereowidth", "стерео-ширина (только стерео-цепочка): width(0..2), bassmono(Гц)", true, 2,
     {{"width", 1.5f, 0.0f, 2.0f}, {"bassmono", 120.0f, 0.0f, 1000.0f}}},
    {"haas", "расширение Хааса (только стерео): delay(мс), side=0|1, level(дБ), mix", true, 4,
     {{"delay", 14.0f, 0.5f, 40.0f}, {"side", 1.0f, 0.0f, 1.0f}, {"level", 0.0f, -24.0f, 6.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
    {"crossfeed", "кроссфид для наушников (только стерео): level(дБ), cut(Гц), mix", true, 3,
     {{"level", -9.0f, -40.0f, 0.0f}, {"cut", 700.0f, 150.0f, 8000.0f}, {"mix", 1.0f, 0.0f, 1.0f}}},
};
static const int kTypeCount = int(sizeof(kTypes) / sizeof(kTypes[0]));
static_assert(kTypeCount == int(DspType::Count), "DSP type table out of sync with DspType");

const DspTypeDesc& dspTypeDesc(DspType t) {
    int i = int(t);
    if (i < 0 || i >= kTypeCount) i = 0;
    return kTypes[i];
}

int dspTypeFromName(const std::string& name) {
    std::string n = lower(trim(name));
    for (int i = 0; i < kTypeCount; ++i) if (n == kTypes[i].name) return i;
    // Common aliases people type in the console / scripts.
    if (n == "eq" || n == "filter") return int(DspType::Biquad);
    if (n == "dist" || n == "overdrive" || n == "fuzz") return int(DspType::Distortion);
    if (n == "comp") return int(DspType::Compressor);
    if (n == "crush" || n == "bitcrusher") return int(DspType::Bitcrush);
    if (n == "ring" || n == "ringmodulator") return int(DspType::RingMod);
    if (n == "echo") return int(DspType::Delay);
    if (n == "rev") return int(DspType::Reverb);
    if (n == "pitch" || n == "transpose") return int(DspType::PitchShift);
    if (n == "width") return int(DspType::StereoWidth);
    if (n == "wah") return int(DspType::AutoWah);
    if (n == "lfo") return int(DspType::Tremolo);
    return -1;
}

std::string dspTypeList() {
    std::string s;
    for (int i = 0; i < kTypeCount; ++i) {
        if (!s.empty()) s += "\n";
        s += std::string("  ") + kTypes[i].name + (kTypes[i].stereoOnly ? " [stereo]" : "") + " — " + kTypes[i].help + "  (";
        for (int k = 0; k < kTypes[i].nparams; ++k) {
            if (k) s += ", ";
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s=%.3g [%.3g..%.3g]", kTypes[i].p[k].name, kTypes[i].p[k].def,
                          kTypes[i].p[k].min, kTypes[i].p[k].max);
            s += buf;
        }
        s += ")";
    }
    return s;
}

// =====================================================================================
// Node
// =====================================================================================
DspNode::DspNode(DspType t) : type(t) {
    const DspTypeDesc& d = dspTypeDesc(t);
    for (int i = 0; i < 8; ++i) p[i] = i < d.nparams ? d.p[i].def : 0.0f;
}

void DspNode::resetState() {
    for (int ch = 0; ch < 2; ++ch) {
        for (int i = 0; i < 16; ++i) { st[ch][i] = 0.0f; ix[ch][i] = 0; }
        std::fill(buf[ch].begin(), buf[ch].end(), 0.0f);
    }
    dirty = true;
}

int DspNode::paramIndex(const std::string& key) const {
    static const struct { const char* alias; const char* full; } kAlias[] = {
        {"thr", "threshold"}, {"thresh", "threshold"}, {"fb", "feedback"}, {"att", "attack"},
        {"rel", "release"}, {"mk", "makeup"}, {"make", "makeup"}, {"wet", "mix"},
        {"hz", "freq"}, {"db", "gain"}, {"out", "output"}, {"lvl", "level"},
    };
    const DspTypeDesc& d = dspTypeDesc(type);
    std::string k = lower(trim(key));
    for (int i = 0; i < d.nparams; ++i) if (k == d.p[i].name) return i;
    for (const auto& a : kAlias) {
        if (k != a.alias) continue;
        for (int i = 0; i < d.nparams; ++i) if (std::string(a.full) == d.p[i].name) return i;
    }
    return -1;
}

void DspNode::prepare() {
    const DspTypeDesc& d = dspTypeDesc(type);
    for (int i = 0; i < d.nparams; ++i) p[i] = clampD(p[i], d.p[i].min, d.p[i].max);
    for (int i = 0; i < 24; ++i) coef[i] = 0.0f;
    for (int ch = 0; ch < 2; ++ch) len[ch] = 0;
    auto sizeBuf = [&](int n) {
        n = std::max(8, n);
        for (int ch = 0; ch < 2; ++ch) {
            if (len[ch] != n) buf[ch].assign(size_t(n), 0.0f);
            len[ch] = n;
        }
    };
    switch (type) {
        case DspType::Gain:
            coef[0] = dbToLin(p[0]);
            break;
        case DspType::Biquad:
            biquadCoefs(p[0], p[1], p[2], p[3], coef);
            break;
        case DspType::Distortion:
            coef[0] = p[1];                              // drive
            coef[1] = p[2];                              // mix
            coef[2] = onePoleCoef(p[3]);                 // post tone
            coef[3] = dbToLin(p[4]);                     // output
            coef[4] = p[0];                              // mode
            coef[5] = p[5];                              // bias
            coef[6] = std::tanh(std::max(0.1f, p[1]));   // normaliser for soft clip
            coef[7] = onePoleCoef(18.0f);                // DC blocker (bias removal)
            break;
        case DspType::Compressor:
            coef[0] = p[0];                              // threshold dB
            coef[1] = p[1];                              // ratio
            coef[2] = std::exp(-1.0f / std::max(1.0f, (p[2] * 0.001f) * kRate));   // attack
            coef[3] = std::exp(-1.0f / std::max(1.0f, (p[3] * 0.001f) * kRate));   // release
            coef[4] = p[4];                              // knee
            coef[5] = dbToLin(p[5]);                     // makeup
            coef[6] = p[6];                              // mix
            break;
        case DspType::Limiter:
            coef[0] = p[0];
            coef[2] = std::exp(-1.0f / std::max(1.0f, (p[1] * 0.001f) * kRate));
            coef[3] = std::exp(-1.0f / std::max(1.0f, (p[2] * 0.001f) * kRate));
            coef[4] = dbToLin(p[3]);
            break;
        case DspType::Gate:
            coef[0] = std::exp(-1.0f / std::max(1.0f, (p[1] * 0.001f) * kRate));
            coef[1] = std::exp(-1.0f / std::max(1.0f, (p[2] * 0.001f) * kRate));
            coef[2] = std::pow(10.0f, std::max(-96.0f, p[4]) * 0.05f);
            coef[3] = std::max(0.0f, p[3]);              // hold ms
            break;
        case DspType::Bitcrush:
            coef[0] = std::pow(2.0f, clampD(p[0], 1.0f, 16.0f) - 1.0f);
            coef[1] = std::max(1.0f, std::floor(p[1] + 0.5f));
            coef[2] = p[2];
            break;
        case DspType::RingMod:
            coef[0] = kTwoPi * p[0] / kRate;
            coef[1] = p[1];
            coef[2] = p[2];
            break;
        case DspType::Tremolo:
            coef[0] = p[0] / kRate;
            coef[1] = p[1];
            coef[2] = p[2];
            coef[3] = p[3];
            coef[4] = p[4];
            break;
        case DspType::Delay: {
            int n = int(std::ceil((p[0] + p[5]) * 0.001f * kRate)) + 16;
            n = std::min(n, int(kRate * 2.5f));
            sizeBuf(n);
            coef[0] = p[0] * 0.001f * kRate;
            coef[1] = (p[0] + p[5]) * 0.001f * kRate;
            coef[2] = p[1];
            coef[3] = p[2];
            coef[4] = p[3];
            coef[5] = onePoleCoef(p[4]);
            break;
        }
        case DspType::Reverb: {
            const int pred = int(clampD(p[3], 0.0f, 120.0f) * 0.001f * kRate);
            const float scale = 0.45f + 1.45f * p[0];
            static const int kComb[4] = {1116, 1188, 1277, 1356};
            static const int kAp[2] = {556, 441};
            int offs[7];
            offs[0] = 0;
            int total = std::max(1, pred) + 8;
            for (int k = 0; k < 4; ++k) {
                offs[1 + k] = total;
                total += std::max(8, int(float(kComb[k]) * scale) + k * 37) + 1;
            }
            for (int k = 0; k < 2; ++k) {
                offs[5 + k] = total;
                total += std::max(8, int(float(kAp[k]) * scale)) + 1;
            }
            sizeBuf(total);
            for (int ch = 0; ch < 2; ++ch) for (int k = 0; k < 7; ++k) ix[ch][8 + k] = offs[k];
            coef[1] = onePoleCoef(lerpf(16000.0f, 1200.0f, p[1]));
            coef[2] = p[2];
            coef[3] = 0.70f + 0.25f * p[0];
            coef[4] = p[4];
            coef[5] = 0.5f;
            coef[8] = float(std::max(1, pred));
            for (int k = 0; k < 4; ++k) coef[9 + k] = float(std::max(8, int(float(kComb[k]) * scale) + k * 37));
            coef[13] = float(std::max(8, int(float(kAp[0]) * scale)));
            coef[14] = float(std::max(8, int(float(kAp[1]) * scale)));
            break;
        }
        case DspType::Chorus: {
            int n = int(std::ceil((p[2] + p[1] + 2.0f) * 0.001f * kRate)) + 16;
            n = std::min(n, int(kRate * 0.5f));
            sizeBuf(n);
            coef[0] = p[0] / kRate;
            coef[1] = p[1] * 0.001f * kRate;
            coef[2] = p[2] * 0.001f * kRate;
            coef[3] = p[3];
            break;
        }
        case DspType::Flanger: {
            int n = int(std::ceil((p[3] + p[1] + 2.0f) * 0.001f * kRate)) + 16;
            n = std::min(n, int(kRate * 0.5f));
            sizeBuf(n);
            coef[0] = p[0] / kRate;
            coef[1] = p[1] * 0.001f * kRate;
            coef[2] = p[3] * 0.001f * kRate;
            coef[3] = p[2];
            coef[4] = p[4];
            break;
        }
        case DspType::Phaser:
            coef[0] = p[0] / kRate;
            coef[1] = p[1];
            coef[2] = p[2];
            coef[3] = clampD(p[3], 2.0f, 8.0f);
            coef[4] = p[4];
            coef[5] = p[5];
            break;
        case DspType::Vibrato: {
            int n = int(std::ceil(p[1] * 0.001f * kRate)) + 8;
            sizeBuf(n);
            coef[0] = p[0] / kRate;
            coef[1] = p[1] * 0.001f * kRate;
            coef[2] = p[2];
            break;
        }
        case DspType::PitchShift: {
            int W = std::max(64, std::min(4096, int(p[1] * 0.001f * kRate)));
            sizeBuf(W + 32);
            coef[0] = std::pow(2.0f, p[0] / 12.0f);
            coef[1] = float(W);
            coef[2] = p[2];
            break;
        }
        case DspType::Formant:
            coef[0] = std::pow(2.0f, p[0] / 12.0f);
            coef[1] = p[1];
            coef[2] = p[2];
            break;
        case DspType::Noise:
            coef[0] = dbToLin(p[0]);
            coef[1] = p[1];
            coef[2] = p[2];
            break;
        case DspType::AutoWah:
            coef[0] = p[0];
            coef[1] = p[1];
            coef[2] = p[2];
            coef[3] = std::exp(-1.0f / std::max(1.0f, p[3] * 0.001f * kRate));
            coef[4] = std::exp(-1.0f / std::max(1.0f, p[4] * 0.001f * kRate));
            coef[5] = p[5];
            coef[6] = p[6];
            break;
        case DspType::Comb: {
            int L = int(kRate / clampD(p[0], 20.0f, 4000.0f));
            sizeBuf(std::min(4096, std::max(4, L)));
            coef[0] = p[1];
            coef[1] = onePoleCoef(p[2]);
            coef[2] = p[3];
            break;
        }
        case DspType::StereoWidth:
            coef[0] = p[0];
            coef[1] = p[1] <= 0.0f ? 1.0f : onePoleCoef(p[1]);
            break;
        case DspType::Haas: {
            int n = int(std::ceil(p[0] * 0.001f * kRate)) + 8;
            n = std::max(8, std::min(n, 4096));
            sizeBuf(n);
            coef[0] = p[0] * 0.001f * kRate;
            coef[1] = p[1];
            coef[2] = dbToLin(p[2]);
            coef[3] = p[3];
            break;
        }
        case DspType::Crossfeed:
            sizeBuf(24);
            coef[0] = dbToLin(p[0]);
            coef[1] = onePoleCoef(p[1]);
            coef[2] = p[2];
            break;
        default: break;
    }
    dirty = false;
}

void DspNode::process(float* io, int frames, int channels) {
    if (!enabled || frames <= 0 || channels <= 0) return;
    if (dirty) prepare();
    if (channels > 2) channels = 2;
    const int C = channels;

    switch (type) {
        case DspType::Gain: {
            const float g = coef[0];
            for (int i = 0; i < frames * C; ++i) io[i] *= g;
            break;
        }
        case DspType::Biquad: {
            for (int ch = 0; ch < C; ++ch) {
                float& z1 = st[ch][0]; float& z2 = st[ch][1];
                for (int i = 0; i < frames; ++i) io[i * C + ch] = runBiquad(coef, z1, z2, io[i * C + ch]);
            }
            break;
        }
        case DspType::Distortion: {
            const float drive = coef[0], mix = coef[1], tone = coef[2], outG = coef[3];
            const int mode = int(coef[4] + 0.5f);
            const float bias = coef[5];
            const float norm = std::max(0.05f, coef[6]);
            const float dcC = coef[7];
            for (int ch = 0; ch < C; ++ch) {
                float& lp = st[ch][0]; float& dc = st[ch][1];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    float d = x * drive + bias;
                    float y;
                    switch (mode) {
                        case 1: y = clampD(d, -1.0f, 1.0f); break;
                        case 2: y = d >= 0.0f ? std::tanh(d) : std::tanh(d * 0.72f) * 0.72f; break;
                        case 3: {   // wave folder: triangle fold of the driven signal
                            float t = frac(d * 0.25f + 0.5f) * 4.0f;
                            y = t < 2.0f ? t - 1.0f : 3.0f - t;
                            break;
                        }
                        case 4: {   // fuzz: sign * sqrt of the squashed signal
                            float sg = std::tanh(d);
                            y = (sg >= 0.0f ? 1.0f : -1.0f) * std::sqrt(std::abs(sg));
                            break;
                        }
                        default: y = std::tanh(d) / norm; break;
                    }
                    if (bias != 0.0f) {
                        dc += dcC * ((y * 0.25f) - dc);
                        y -= dc;
                    }
                    lp += tone * (y - lp);
                    y = lp * outG;
                    io[i * C + ch] = x + (y - x) * mix;
                }
            }
            break;
        }
        case DspType::Compressor: {
            const float thr = coef[0], ratio = std::max(1.0f, coef[1]);
            const float aA = coef[2], aR = coef[3], knee = std::max(0.0f, coef[4]);
            const float makeup = coef[5], mix = coef[6];
            float& env = st[0][0];
            float& gr = st[0][1];
            for (int i = 0; i < frames; ++i) {
                float pk = 0.0f;
                for (int ch = 0; ch < C; ++ch) pk = std::max(pk, std::abs(io[i * C + ch]));
                env = pk > env ? pk : env * aR + pk * (1.0f - aR);
                float inDb = linToDb(env);
                float over = inDb - thr;
                float outDb = inDb;
                if (knee > 0.0f && over > -knee * 0.5f && over < knee * 0.5f) {
                    float t = over + knee * 0.5f;
                    outDb = inDb + (1.0f / ratio - 1.0f) * (t * t) / (2.0f * knee);
                } else if (over > 0.0f) {
                    outDb = thr + over / ratio;
                }
                float target = dbToLin(outDb - inDb);
                gr = target < gr ? (gr * aA + target * (1.0f - aA)) : (gr * aR + target * (1.0f - aR));
                float g = gr * makeup;
                for (int ch = 0; ch < C; ++ch) {
                    float x = io[i * C + ch];
                    io[i * C + ch] = x + (x * g - x) * mix;
                }
            }
            break;
        }
        case DspType::Limiter: {
            const float thrLin = dbToLin(coef[0]);
            const float aA = coef[2], aR = coef[3], makeup = coef[4];
            float& gr = st[0][0];
            for (int i = 0; i < frames; ++i) {
                float pk = 0.0f;
                for (int ch = 0; ch < C; ++ch) pk = std::max(pk, std::abs(io[i * C + ch]));
                float target = pk > thrLin ? thrLin / pk : 1.0f;
                gr = target < gr ? (gr * aA + target * (1.0f - aA)) : (gr * aR + target * (1.0f - aR));
                float g = gr * makeup;
                for (int ch = 0; ch < C; ++ch) io[i * C + ch] *= g;
            }
            break;
        }
        case DspType::Gate: {
            const float thrLin = dbToLin(p[0]);
            const float aA = coef[0], aR = coef[1], range = coef[2];
            const int holdSamples = int(coef[3] * 0.001f * kRate);
            float& env = st[0][0];
            float& g = st[0][1];
            int& hold = ix[0][0];
            for (int i = 0; i < frames; ++i) {
                float pk = 0.0f;
                for (int ch = 0; ch < C; ++ch) pk = std::max(pk, std::abs(io[i * C + ch]));
                env = pk > env ? (env * 0.5f + pk * 0.5f) : (env * aR + pk * (1.0f - aR));
                bool open = env > thrLin;
                if (open) hold = holdSamples;
                else if (hold > 0) { --hold; open = true; }
                float target = open ? 1.0f : range;
                g = target > g ? (g * aA + target * (1.0f - aA)) : (g * aR + target * (1.0f - aR));
                for (int ch = 0; ch < C; ++ch) io[i * C + ch] *= g;
            }
            break;
        }
        case DspType::Bitcrush: {
            const float steps = std::max(1.0f, coef[0]);
            const int ds = std::max(1, int(coef[1] + 0.5f));
            const float mix = coef[2];
            for (int ch = 0; ch < C; ++ch) {
                int& cnt = ix[ch][0];
                float& held = st[ch][0];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    if (cnt <= 0) {
                        cnt = ds;
                        held = std::round(clampD(x, -1.5f, 1.5f) * steps) / steps;
                    }
                    --cnt;
                    io[i * C + ch] = x + (held - x) * mix;
                }
            }
            break;
        }
        case DspType::RingMod: {
            const float inc = coef[0], depth = coef[1], mix = coef[2];
            const int mode = int(clampD(p[3], 0.0f, 2.0f) + 0.5f);
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= kTwoPi) ph -= kTwoPi;
                float m;
                if (mode == 1) m = std::sin(ph) >= 0.0f ? 1.0f : -1.0f;
                else if (mode == 2) m = (frac(ph / kTwoPi) < 0.5f) ? 0.85f : -0.85f;
                else m = std::sin(ph);
                float g = 1.0f + (m - 1.0f) * depth;
                for (int ch = 0; ch < C; ++ch) {
                    float x = io[i * C + ch];
                    io[i * C + ch] = x + (x * g - x) * mix;
                }
            }
            break;
        }
        case DspType::Tremolo: {
            const float inc = coef[0], depth = coef[1];
            const int shape = int(coef[2] + 0.5f);
            const float phase = coef[3];
            const bool stereo = coef[4] > 0.5f;
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                for (int ch = 0; ch < C; ++ch) {
                    float q = ph + phase + (stereo && ch == 1 ? 0.5f : 0.0f);
                    q -= std::floor(q);
                    float m;
                    if (shape == 1) m = q < 0.5f ? 1.0f : -1.0f;
                    else if (shape == 2) m = q < 0.5f ? (q * 4.0f - 1.0f) : (3.0f - q * 4.0f);
                    else m = std::sin(kTwoPi * q);
                    io[i * C + ch] *= 1.0f - depth * (0.5f - 0.5f * m);
                }
            }
            break;
        }
        case DspType::Delay: {
            const float mix = coef[3], fb = coef[2], tone = coef[5];
            const bool ping = coef[4] > 0.5f && C == 2;
            const int dL = std::max(1, std::min(len[0] - 2, int(coef[0] + 0.5f)));
            const int dR = std::max(1, std::min(len[1] - 2, int(coef[1] + 0.5f)));
            float* bL = buf[0].data();
            float* bR = buf[1].data();
            int& wL = ix[0][0];
            int& wR = ix[1][0];
            float& lpL = st[0][0];
            float& lpR = st[1][0];
            const int LL = len[0], LR = len[1];
            for (int i = 0; i < frames; ++i) {
                int rL = wL - dL; if (rL < 0) rL += LL;
                int rR = wR - dR; if (rR < 0) rR += LR;
                float yL = bL[rL], yR = bR[rR];
                lpL += tone * (yL - lpL);
                lpR += tone * (yR - lpR);
                float xL = io[i * C + 0];
                float xR = C == 2 ? io[i * C + 1] : xL;
                if (ping) {
                    bL[wL] = xL + lpR * fb;
                    bR[wR] = xR + lpL * fb;
                } else {
                    bL[wL] = xL + lpL * fb;
                    bR[wR] = xR + lpR * fb;
                }
                wL = (wL + 1 >= LL) ? 0 : wL + 1;
                wR = (wR + 1 >= LR) ? 0 : wR + 1;
                io[i * C + 0] = xL + yL * mix;
                if (C == 2) io[i * C + 1] = xR + yR * mix;
            }
            break;
        }
        case DspType::Reverb: {
            const float mix = coef[2], fbBase = coef[3], width = coef[4], damp = coef[1], apG = coef[5];
            const int predLen = std::max(1, int(coef[8] + 0.5f));
            const int predBuf = predLen + 8;
            const int cl[4] = { int(coef[9] + 0.5f), int(coef[10] + 0.5f), int(coef[11] + 0.5f), int(coef[12] + 0.5f) };
            const int apl[2] = { int(coef[13] + 0.5f), int(coef[14] + 0.5f) };
            for (int ch = 0; ch < C; ++ch) {
                float* b = buf[ch].data();
                int* w = &ix[ch][0];
                int* off = &ix[ch][8];
                float* lpS = &st[ch][0];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    float* pb = b + off[0];
                    int& wp = w[0];
                    int pr = wp - predLen; if (pr < 0) pr += predBuf;
                    float in = pb[pr];
                    pb[wp] = x;
                    wp = (wp + 1 >= predBuf) ? 0 : wp + 1;
                    float acc = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        int L = cl[k] + 1;
                        float* cb = b + off[1 + k];
                        int& wc = w[1 + k];
                        float y = cb[wc];
                        lpS[k] += damp * (y - lpS[k]);
                        cb[wc] = in + lpS[k] * fbBase;
                        wc = (wc + 1 >= L) ? 0 : wc + 1;
                        acc += y;
                    }
                    acc *= 0.25f;
                    for (int k = 0; k < 2; ++k) {
                        int L = apl[k] + 1;
                        float* ab = b + off[5 + k];
                        int& wa = w[5 + k];
                        float y = ab[wa];
                        ab[wa] = acc + y * apG;
                        float out = y - acc * apG;
                        wa = (wa + 1 >= L) ? 0 : wa + 1;
                        acc = out;
                    }
                    io[i * C + ch] = x + acc * mix;
                }
            }
            if (C == 2 && width < 0.999f) {
                for (int i = 0; i < frames; ++i) {
                    float l = io[i * 2], r = io[i * 2 + 1];
                    float m = 0.5f * (l + r);
                    float k = (1.0f - width) * std::min(1.0f, mix * 2.0f);
                    io[i * 2] = l + (m - l) * k;
                    io[i * 2 + 1] = r + (m - r) * k;
                }
            }
            break;
        }
        case DspType::Chorus: {
            const float inc = coef[0], depth = coef[1], base = coef[2], mix = coef[3];
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                for (int ch = 0; ch < C; ++ch) {
                    float* b = buf[ch].data();
                    int L = len[ch];
                    int& w = ix[ch][0];
                    float x = io[i * C + ch];
                    float wet = 0.0f;
                    for (int t = 0; t < 2; ++t) {
                        float q = ph + float(t) * 0.33f + float(ch) * 0.25f;
                        q -= std::floor(q);
                        float d = base + depth * (0.5f + 0.5f * std::sin(kTwoPi * q));
                        float rp = float(w) - d;
                        while (rp < 0.0f) rp += float(L);
                        int i0 = int(rp) % L;
                        int i1 = (i0 + 1) % L;
                        float f = rp - std::floor(rp);
                        wet += b[i0] + (b[i1] - b[i0]) * f;
                    }
                    wet *= 0.5f;
                    b[w] = x;
                    w = (w + 1 >= L) ? 0 : w + 1;
                    io[i * C + ch] = x + (wet - x) * mix;
                }
            }
            break;
        }
        case DspType::Flanger: {
            const float inc = coef[0], depth = coef[1], base = coef[2], fb = coef[3], mix = coef[4];
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                for (int ch = 0; ch < C; ++ch) {
                    float* b = buf[ch].data();
                    int L = len[ch];
                    int& w = ix[ch][0];
                    float x = io[i * C + ch];
                    float q = ph + float(ch) * 0.5f;
                    q -= std::floor(q);
                    float d = base + depth * (0.5f + 0.5f * std::sin(kTwoPi * q));
                    float rp = float(w) - d;
                    while (rp < 0.0f) rp += float(L);
                    int i0 = int(rp) % L;
                    int i1 = (i0 + 1) % L;
                    float f = rp - std::floor(rp);
                    float wet = b[i0] + (b[i1] - b[i0]) * f;
                    b[w] = x + wet * fb;
                    w = (w + 1 >= L) ? 0 : w + 1;
                    io[i * C + ch] = x + (wet - x) * mix;
                }
            }
            break;
        }
        case DspType::Phaser: {
            const float inc = coef[0], depth = coef[1], fb = coef[2];
            const int stages = int(clampD(coef[3], 2.0f, 8.0f) + 0.5f);
            const float center = coef[4], mix = coef[5];
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                float lfo = 0.5f - 0.5f * std::cos(kTwoPi * ph);
                float f = center * std::pow(2.0f, depth * 3.0f * (lfo - 0.5f));
                float t = std::tan(clampD(3.14159265f * f / kRate, 0.001f, 1.2f));
                float a = clampD((1.0f - t) / (1.0f + t), -0.98f, 0.98f);
                for (int ch = 0; ch < C; ++ch) {
                    float dry = io[i * C + ch];
                    float s = dry + st[ch][9] * fb;
                    for (int k = 0; k < stages; ++k) {
                        float& z = st[ch][k];
                        float y = a * s + z;
                        z = s - a * y;
                        s = y;
                    }
                    st[ch][9] = s;
                    io[i * C + ch] = dry + (0.5f * (dry + s) - dry) * mix;
                }
            }
            break;
        }
        case DspType::Vibrato: {
            const float inc = coef[0], depth = coef[1], mix = coef[2];
            float& ph = st[0][15];
            for (int i = 0; i < frames; ++i) {
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
                float lfo = 0.5f - 0.5f * std::cos(kTwoPi * ph);
                for (int ch = 0; ch < C; ++ch) {
                    float* b = buf[ch].data();
                    int L = len[ch];
                    int& w = ix[ch][0];
                    float x = io[i * C + ch];
                    float d = depth * lfo;
                    float rp = float(w) - d;
                    while (rp < 0.0f) rp += float(L);
                    int i0 = int(rp) % L;
                    int i1 = (i0 + 1) % L;
                    float f = rp - std::floor(rp);
                    float y = b[i0] + (b[i1] - b[i0]) * f;
                    b[w] = x;
                    w = (w + 1 >= L) ? 0 : w + 1;
                    io[i * C + ch] = x + (y - x) * mix;
                }
            }
            break;
        }
        case DspType::PitchShift: {
            // Two Hann-windowed grains per channel; the phase advances at (1 - ratio) so the
            // read pointer slides inside the history buffer.  A static ratio is pitched
            // up/down by this classic dual-tap granular method.
            const float ratio = coef[0], W = std::max(16.0f, coef[1]), mix = coef[2];
            float& ph = st[0][15];
            const float dph = (1.0f - ratio) / W;
            for (int i = 0; i < frames; ++i) {
                ph += dph;
                ph -= std::floor(ph);
                float g1 = std::sin(kPi * ph); g1 *= g1;
                float ph2 = ph + 0.5f; if (ph2 >= 1.0f) ph2 -= 1.0f;
                float g2 = std::sin(kPi * ph2); g2 *= g2;
                for (int ch = 0; ch < C; ++ch) {
                    float* b = buf[ch].data();
                    int L = len[ch];
                    int& w = ix[ch][0];
                    float x = io[i * C + ch];
                    b[w] = x;
                    float y = 0.0f;
                    for (int t = 0; t < 2; ++t) {
                        float delay = (t == 0 ? ph : ph2) * W;
                        float rp = float(w) - delay;
                        while (rp < 0.0f) rp += float(L);
                        int i0 = int(rp) % L;
                        int i1 = (i0 + 1) % L;
                        float f = rp - std::floor(rp);
                        y += (b[i0] + (b[i1] - b[i0]) * f) * (t == 0 ? g1 : g2);
                    }
                    w = (w + 1 >= L) ? 0 : w + 1;
                    io[i * C + ch] = x + (y - x) * mix;
                }
            }
            break;
        }
        case DspType::Formant: {
            const float ratio = coef[0], q = std::max(0.5f, coef[1]), mix = coef[2];
            const float base[3] = { 520.0f, 1250.0f, 2600.0f };
            const float damp = 1.0f / q;
            float fcoef[3];
            for (int k = 0; k < 3; ++k)
                fcoef[k] = 2.0f * std::sin(kPi * clampD(base[k] * ratio, 60.0f, kRate * 0.45f) / kRate);
            for (int ch = 0; ch < C; ++ch) {
                float* lp = &st[ch][0];
                float* bp = &st[ch][3];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    float acc = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        lp[k] += fcoef[k] * bp[k];
                        bp[k] += fcoef[k] * (x - lp[k] - damp * bp[k]);
                        acc += bp[k] * (0.5f + 0.5f * damp);
                    }
                    float y = acc * 0.6f;
                    io[i * C + ch] = x + (y - x) * mix;
                }
            }
            break;
        }
        case DspType::Noise: {
            const float lvl = coef[0];
            const int ntype = int(clampD(coef[1], 0.0f, 2.0f) + 0.5f);
            const bool stereo = coef[2] > 0.5f;
            for (int i = 0; i < frames; ++i) {
                float v[2] = {0.0f, 0.0f};
                for (int ch = 0; ch < (stereo ? C : 1); ++ch) {
                    int& seed = ix[ch][0];
                    if (seed == 0) seed = 12345 + ch * 7919;
                    float n = nextNoise(seed);
                    if (ntype == 1) {
                        float& a = st[ch][0]; float& bb = st[ch][1]; float& c = st[ch][2];
                        a = 0.99765f * a + n * 0.0990460f;
                        bb = 0.96300f * bb + n * 0.2965164f;
                        c = 0.57000f * c + n * 1.0526913f;
                        n = (a + bb + c + n * 0.1848f) * 0.25f;
                    } else if (ntype == 2) {
                        float& bb = st[ch][3];
                        bb = (bb + n * 0.02f) * 0.998f;
                        n = bb * 3.5f;
                    }
                    v[ch] = n * lvl;
                }
                if (C == 1) io[i] += v[0];
                else {
                    io[i * 2] += v[0];
                    io[i * 2 + 1] += stereo ? v[1] : v[0];
                }
            }
            break;
        }
        case DspType::AutoWah: {
            const float lo = coef[0], hi = coef[1], sens = coef[2];
            const float aA = coef[3], aR = coef[4], q = std::max(0.5f, coef[5]), mix = coef[6];
            const float damp = 1.0f / q;
            for (int ch = 0; ch < C; ++ch) {
                float& env = st[ch][0];
                float& lp = st[ch][1];
                float& bp = st[ch][2];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    float ax = std::abs(x);
                    env = ax > env ? (env * aA + ax * (1.0f - aA)) : (env * aR + ax * (1.0f - aR));
                    float t = clampD(env * sens, 0.0f, 1.0f);
                    float f = lo * std::pow(hi / std::max(lo, 1.0f), t);
                    float fcoef = 2.0f * std::sin(kPi * clampD(f, 40.0f, kRate * 0.45f) / kRate);
                    lp += fcoef * bp;
                    bp += fcoef * (x - lp - damp * bp);
                    io[i * C + ch] = x + (bp - x) * mix;
                }
            }
            break;
        }
        case DspType::Comb: {
            const float fb = coef[0], damp = coef[1], mix = coef[2];
            for (int ch = 0; ch < C; ++ch) {
                float* b = buf[ch].data();
                int L = len[ch];
                int& w = ix[ch][0];
                float& lp = st[ch][0];
                for (int i = 0; i < frames; ++i) {
                    float x = io[i * C + ch];
                    float y = b[w];
                    lp += damp * (y - lp);
                    b[w] = x + lp * fb;
                    w = (w + 1 >= L) ? 0 : w + 1;
                    io[i * C + ch] = x + (y - x) * mix;
                }
            }
            break;
        }
        case DspType::StereoWidth: {
            if (C != 2) break;
            const float width = coef[0], bmc = coef[1];
            const bool monoBass = p[1] > 0.01f;
            float& lpS = st[0][0];
            for (int i = 0; i < frames; ++i) {
                float l = io[i * 2], r = io[i * 2 + 1];
                float m = 0.5f * (l + r), s = 0.5f * (l - r);
                if (monoBass) {
                    lpS += bmc * (s - lpS);
                    s = s - lpS;
                }
                s *= width;
                io[i * 2] = m + s;
                io[i * 2 + 1] = m - s;
            }
            break;
        }
        case DspType::Haas: {
            if (C != 2) break;
            const int d = std::max(1, std::min(len[0] - 2, int(coef[0] + 0.5f)));
            const int side = coef[1] > 0.5f ? 1 : 0;
            const float level = coef[2], mix = coef[3];
            const int other = side ^ 1;
            float* b = buf[other].data();
            int& w = ix[other][0];
            int L = len[other];
            for (int i = 0; i < frames; ++i) {
                float src = io[i * 2 + side];
                b[w] = src;
                int r = w - d; if (r < 0) r += L;
                float y = b[r] * level;
                w = (w + 1 >= L) ? 0 : w + 1;
                io[i * 2 + other] += y * mix;
            }
            break;
        }
        case DspType::Crossfeed: {
            if (C != 2) break;
            const float level = coef[0], cut = coef[1], mix = coef[2];
            const int d = 9;                       // ~0.2 ms inter-aural delay
            for (int i = 0; i < frames; ++i) {
                float l = io[i * 2], r = io[i * 2 + 1];
                float dl = 0.0f, dr = 0.0f;
                for (int ch = 0; ch < 2; ++ch) {
                    float* b = buf[ch].data();
                    int& w = ix[ch][0];
                    float x = ch == 0 ? l : r;
                    b[w] = x;
                    int rp = w - d; if (rp < 0) rp += len[ch];
                    float y = b[rp];
                    st[ch][0] += cut * (y - st[ch][0]);
                    w = (w + 1 >= len[ch]) ? 0 : w + 1;
                    if (ch == 0) dl = st[ch][0]; else dr = st[ch][0];
                }
                io[i * 2] = l + dr * level * mix;
                io[i * 2 + 1] = r + dl * level * mix;
            }
            break;
        }
        default: break;
    }
}

// =====================================================================================
// Chain
// =====================================================================================
bool DspChain::remove(size_t i) {
    if (i >= nodes_.size()) return false;
    nodes_.erase(nodes_.begin() + std::ptrdiff_t(i));
    return true;
}

DspChain DspChain::clone() const {
    DspChain c;
    c.nodes_.reserve(nodes_.size());
    for (const auto& n : nodes_) {
        DspNode m = n;
        for (int ch = 0; ch < 2; ++ch) {
            for (int k = 0; k < 16; ++k) { m.st[ch][k] = 0.0f; m.ix[ch][k] = 0; }
            m.buf[ch].clear();
            m.len[ch] = 0;
        }
        m.dirty = true;
        c.nodes_.push_back(std::move(m));
    }
    return c;
}

void DspChain::resetState() {
    for (auto& n : nodes_) n.resetState();
}

void DspChain::process(float* io, int frames, int channels) {
    if (nodes_.empty() || frames <= 0) return;
    for (auto& n : nodes_) {
        if (!n.enabled) continue;
        if (channels == 1 && dspTypeDesc(n.type).stereoOnly) continue;
        n.process(io, frames, channels);
    }
}

std::string DspChain::describe() const {
    if (nodes_.empty()) return "empty";
    std::string s;
    for (size_t i = 0; i < nodes_.size(); ++i) {
        const DspNode& n = nodes_[i];
        if (i) s += " -> ";
        s += std::to_string(i) + " " + dspTypeDesc(n.type).name;
        if (!n.enabled) s += "(off)";
        s += "(";
        const DspTypeDesc& d = dspTypeDesc(n.type);
        for (int k = 0; k < d.nparams; ++k) {
            if (k) s += " ";
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s=%.4g", d.p[k].name, n.p[k]);
            s += buf;
        }
        s += ")";
    }
    return s;
}

std::string DspChain::spec() const {
    std::string s;
    for (size_t i = 0; i < nodes_.size(); ++i) {
        const DspNode& n = nodes_[i];
        if (i) s += " | ";
        if (!n.enabled) s += "!";
        s += dspTypeDesc(n.type).name;
        const DspTypeDesc& d = dspTypeDesc(n.type);
        for (int k = 0; k < d.nparams; ++k) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), " %s=%.6g", d.p[k].name, n.p[k]);
            s += buf;
        }
    }
    return s;
}

size_t DspChain::bufferBytes() const {
    size_t n = 0;
    for (auto& nd : nodes_) for (int ch = 0; ch < 2; ++ch) n += nd.buf[ch].size() * sizeof(float);
    return n;
}

// =====================================================================================
// Spec parsing + presets
// =====================================================================================
namespace dsp {

int typeFromName(const std::string& name) { return dspTypeFromName(name); }

namespace {
// Named enum-style values for the "kind/mode/shape/type" parameters.
bool enumValue(DspType t, const std::string& key, const std::string& val, float& out) {
    std::string k = lower(key), v = lower(val);
    if (t == DspType::Biquad && k == "kind") {
        if (v == "lp" || v == "lowpass" || v == "low") { out = 0; return true; }
        if (v == "hp" || v == "highpass" || v == "high") { out = 1; return true; }
        if (v == "bp" || v == "bandpass" || v == "band") { out = 2; return true; }
        if (v == "notch" || v == "br" || v == "bandstop") { out = 3; return true; }
        if (v == "peak" || v == "peaking" || v == "bell") { out = 4; return true; }
        if (v == "ls" || v == "lowshelf" || v == "loshelf") { out = 5; return true; }
        if (v == "hs" || v == "highshelf" || v == "hishelf") { out = 6; return true; }
        return false;
    }
    if (t == DspType::Distortion && k == "mode") {
        if (v == "soft") { out = 0; return true; }
        if (v == "hard" || v == "clip") { out = 1; return true; }
        if (v == "tube" || v == "warm") { out = 2; return true; }
        if (v == "fold" || v == "wavefold") { out = 3; return true; }
        if (v == "fuzz") { out = 4; return true; }
        return false;
    }
    if (t == DspType::Tremolo && k == "shape") {
        if (v == "sine" || v == "sin") { out = 0; return true; }
        if (v == "square" || v == "sq") { out = 1; return true; }
        if (v == "tri" || v == "triangle") { out = 2; return true; }
        return false;
    }
    if (t == DspType::RingMod && k == "mode") {
        if (v == "sine" || v == "sin") { out = 0; return true; }
        if (v == "square" || v == "sq") { out = 1; return true; }
        if (v == "noise" || v == "s&h" || v == "sh") { out = 2; return true; }
        return false;
    }
    if (t == DspType::Noise && k == "type") {
        if (v == "white") { out = 0; return true; }
        if (v == "pink") { out = 1; return true; }
        if (v == "brown" || v == "red") { out = 2; return true; }
        return false;
    }
    return false;
}
} // namespace

bool parseNodeSpec(const std::string& spec, DspNode& out, std::string& err) {
    auto toks = split(trim(spec), ' ');
    if (toks.empty()) { err = "empty node"; return false; }
    bool enabled = true;
    size_t first = 0;
    // "!node ..." and "! node ..." both disable the node (same for a leading '-').
    if (toks[0] == "!" || toks[0] == "-") {
        enabled = false;
        first = 1;
        if (toks.size() < 2) { err = "missing effect name"; return false; }
    }
    std::string tname = toks[first];
    if (!tname.empty() && (tname[0] == '!' || tname[0] == '-')) { enabled = false; tname = tname.substr(1); }
    int ti = dspTypeFromName(tname);
    if (ti < 0) { err = "unknown effect '" + tname + "'"; return false; }
    DspNode n(static_cast<DspType>(ti));
    n.enabled = enabled;
    for (size_t i = first + 1; i < toks.size(); ++i) {
        auto eq = toks[i].find('=');
        if (eq == std::string::npos) { err = "expected key=value, got '" + toks[i] + "'"; return false; }
        std::string key = toks[i].substr(0, eq), val = toks[i].substr(eq + 1);
        int pi = n.paramIndex(key);
        float fv = 0.0f;
        bool numeric = true;
        {
            char* end = nullptr;
            fv = std::strtof(val.c_str(), &end);
            if (end == val.c_str() || (end && *end != '\0')) numeric = false;
        }
        if (!numeric) {
            if (!enumValue(n.type, key, val, fv)) { err = "bad value '" + val + "' for " + key; return false; }
            n.p[pi < 0 ? 0 : pi] = fv;
            if (pi < 0) { err = "unknown parameter '" + key + "' for " + tname; return false; }
            continue;
        }
        if (pi < 0) { err = "unknown parameter '" + key + "' for " + tname; return false; }
        n.p[pi] = fv;
    }
    n.dirty = true;
    out = std::move(n);
    return true;
}

bool parseChainSpec(const std::string& spec, DspChain& out, std::string& err) {
    out.clear();
    std::string s = trim(spec);
    if (s.empty() || lower(s) == "none" || lower(s) == "off" || lower(s) == "dry") return true;
    // nodes are separated by '|' or newlines
    std::string cur;
    std::vector<std::string> parts;
    for (char c : s) {
        if (c == '|' || c == '\n') { if (!trim(cur).empty()) parts.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    if (!trim(cur).empty()) parts.push_back(trim(cur));
    for (auto& part : parts) {
        DspNode n;
        if (!parseNodeSpec(part, n, err)) {
            err = "'" + part + "': " + err;
            out.clear();
            return false;
        }
        out.add(n);
    }
    return true;
}

struct PresetDef { const char* name; const char* help; const char* spec; };

static const PresetDef kPresets[] = {
    {"none", "без эффектов", ""},
    {"radio", "рация: полоса 300–3400 Гц, клип, шум, лёгкая компрессия",
        "biquad kind=hp freq=300 q=0.9 | biquad kind=lp freq=3400 q=0.9 | distortion mode=hard drive=6 mix=0.55 output=-2 | "
        "biquad kind=peak freq=1500 q=1.2 gain=3 | compressor threshold=-20 ratio=5 attack=4 release=90 makeup=4 | "
        "noise level=-42 type=white | limiter threshold=-1.5"},
    {"walkie", "рация с треском: уже полоса, сильнее клип и шум",
        "biquad kind=hp freq=450 q=1.1 | biquad kind=lp freq=2800 q=1.1 | distortion mode=hard drive=11 mix=0.7 output=-4 | "
        "biquad kind=peak freq=1800 q=1.5 gain=5 | bitcrush bits=8 downsample=3 mix=0.35 | "
        "noise level=-36 type=pink | gate threshold=-52 attack=1 release=60 range=-40 | limiter threshold=-1.5"},
    {"telephone", "телефонный голос: 300–3200 Гц + резонанс",
        "biquad kind=hp freq=300 q=1.2 | biquad kind=lp freq=3200 q=1.2 | biquad kind=peak freq=2100 q=2.0 gain=6 | "
        "distortion mode=soft drive=3 mix=0.4 | compressor threshold=-18 ratio=4 attack=8 release=120 makeup=3"},
    {"megaphone", "громкоговоритель: резкий горб 1–3 кГц и перегруз",
        "biquad kind=hp freq=500 q=1.0 | biquad kind=lp freq=4200 q=1.0 | biquad kind=peak freq=1800 q=1.4 gain=9 | "
        "distortion mode=tube drive=7 mix=0.6 | noise level=-50 type=white"},
    {"pa_system", "уличное PA: полоса + эхо зала + клип",
        "biquad kind=hp freq=180 q=0.8 | biquad kind=lp freq=5200 q=0.8 | compressor threshold=-22 ratio=6 attack=6 release=160 makeup=5 | "
        "distortion mode=soft drive=2.5 mix=0.3 | delay time=140 feedback=0.3 mix=0.22 tone=3500 | reverb size=0.8 damp=0.5 mix=0.3"},
    {"helmet", "шлем/подшлемник: приглушённый верх и резонанс 900 Гц",
        "biquad kind=lp freq=5200 q=0.7 | biquad kind=hp freq=70 q=0.7 | biquad kind=peak freq=900 q=1.2 gain=4 | reverb size=0.25 damp=0.7 mix=0.14 predelay=4"},
    {"lofi", "лоу-фай: узкая полоса, биткраш, шипение ленты",
        "biquad kind=hp freq=220 q=0.7 | biquad kind=lp freq=4200 q=0.7 | bitcrush bits=7 downsample=4 mix=0.6 | "
        "distortion mode=soft drive=2 mix=0.3 | noise level=-46 type=pink | compressor threshold=-18 ratio=3 makeup=2"},
    {"vinyl", "грампластинка: мягкие фильтры, потрескивание, стерео-ширина",
        "biquad kind=hp freq=90 q=0.7 | biquad kind=lp freq=7500 q=0.7 | biquad kind=peak freq=3000 q=1.0 gain=-3 | "
        "distortion mode=soft drive=1.6 mix=0.25 | noise level=-52 type=pink | stereowidth width=1.1"},
    {"tape", "магнитофон: сатурация, лёгкий вихрь и компрессия",
        "biquad kind=hp freq=60 q=0.7 | biquad kind=hs freq=6500 q=0.7 gain=-3 | distortion mode=tube drive=2 mix=0.5 tone=9000 | "
        "chorus rate=0.35 depth=1.2 delay=8 mix=0.25 | compressor threshold=-20 ratio=3 attack=20 release=200 makeup=3 | noise level=-58 type=pink"},
    {"vhs", "VHS-звук: плавающий тон, шум, лоу-фай полоса",
        "biquad kind=lp freq=6500 q=0.7 | vibrato rate=0.7 depth=0.9 mix=0.35 | bitcrush bits=9 downsample=2 mix=0.3 | "
        "noise level=-48 type=white | compressor threshold=-20 ratio=4 makeup=2"},
    {"underwater", "под водой: глубокий ФНЧ и «булькающий» фейзер",
        "biquad kind=lp freq=520 q=0.9 | biquad kind=hp freq=90 q=0.7 | phaser rate=0.25 depth=0.9 feedback=0.4 stages=4 center=320 mix=0.5 | "
        "reverb size=0.9 damp=0.8 mix=0.35 predelay=30"},
    {"muffled", "за стеной: ФНЧ 900 Гц, никакого верха",
        "biquad kind=lp freq=900 q=0.8 | biquad kind=hp freq=80 q=0.7 | compressor threshold=-22 ratio=3 makeup=4 | reverb size=0.4 damp=0.7 mix=0.12"},
    {"small_room", "маленькая комната", "reverb size=0.28 damp=0.45 mix=0.22 predelay=4 width=0.7"},
    {"room", "комната", "reverb size=0.5 damp=0.45 mix=0.3 predelay=10"},
    {"hall", "зал", "reverb size=0.78 damp=0.35 mix=0.36 predelay=18 | biquad kind=hp freq=120 q=0.7"},
    {"cave", "пещера: длинный хвост, тёмный верх", "reverb size=1.0 damp=0.55 mix=0.5 predelay=28 | biquad kind=hp freq=140 q=0.7 | biquad kind=lp freq=6000 q=0.7"},
    {"canyon", "каньон: эхо с большими задержками", "delay time=420 feedback=0.55 mix=0.4 tone=3200 offset=120 pingpong=1 | reverb size=0.9 damp=0.5 mix=0.28"},
    {"warehouse", "склад: металлический хвост + гребёнка", "reverb size=0.86 damp=0.25 mix=0.4 predelay=22 | comb freq=97 feedback=0.5 damp=7000 mix=0.14"},
    {"cathedral", "собор: огромный хвост", "reverb size=1.0 damp=0.2 mix=0.55 predelay=45 width=1.0 | biquad kind=hp freq=100 q=0.7"},
    {"radio_room", "рация из помещения: рация + реверб", "biquad kind=hp freq=300 q=0.9 | biquad kind=lp freq=3400 q=0.9 | distortion mode=hard drive=5 mix=0.5 output=-2 | "
        "noise level=-44 type=white | reverb size=0.3 damp=0.6 mix=0.18"},
    {"robot", "робот: питч вниз, кольцевая модуляция, фейзер", "pitchshift semitones=-7 window=28 | ringmod freq=52 depth=0.85 mix=0.7 | "
        "phaser rate=0.8 depth=0.7 feedback=0.3 stages=6 center=900 mix=0.35 | biquad kind=hp freq=110 q=0.7"},
    {"alien", "чужой: питч вверх + хорус + форманты", "pitchshift semitones=5 window=24 | formant semitones=7 q=9 mix=0.55 | chorus rate=2.2 depth=5 delay=12 mix=0.4 | ringmod freq=180 depth=0.35 mix=0.3"},
    {"chorus_wide", "широкий хорус", "chorus rate=0.6 depth=5 delay=22 mix=0.55 | stereowidth width=1.6 bassmono=140"},
    {"flange_jet", "реактивный фленджер", "flanger rate=0.18 depth=6 feedback=0.85 delay=2 mix=0.6 | biquad kind=hp freq=120 q=0.7"},
    {"phaser_sweep", "фейзер-свип", "phaser rate=0.22 depth=1.0 feedback=0.55 stages=8 center=600 mix=0.6"},
    {"tremolo_deep", "глубокое тремоло", "tremolo rate=6.5 depth=0.85 shape=sine | gain gain=-1"},
    {"bit_arcade", "8-битная аркада", "bitcrush bits=5 downsample=8 mix=0.9 | biquad kind=lp freq=9000 q=0.7 | gain gain=-3"},
    {"dist_metal", "жёсткий драйв для техники/сирен", "biquad kind=hp freq=200 q=0.9 | biquad kind=peak freq=900 q=1.2 gain=6 | "
        "distortion mode=fuzz drive=22 mix=0.8 tone=5000 output=-4 | biquad kind=lp freq=6000 q=0.7 | compressor threshold=-16 ratio=5 makeup=2"},
    {"overdrive", "овердрайв с мягкой сатурацией", "biquad kind=hp freq=160 q=0.7 | distortion mode=tube drive=8 mix=0.6 tone=6500 output=-2 | biquad kind=lp freq=8500 q=0.7"},
    {"autowah_funk", "авто-вау", "autowah low=260 high=2800 sens=4 attack=4 release=90 q=6 mix=0.9 | biquad kind=hp freq=90 q=0.7"},
    {"ambient_swell", "эмбиент: реверб + медленный хорус", "reverb size=0.95 damp=0.4 mix=0.45 predelay=35 | chorus rate=0.15 depth=6 delay=30 mix=0.35"},
    {"voice_comm", "переговоры (нейтральный командный канал)", "biquad kind=hp freq=260 q=0.9 | biquad kind=lp freq=4200 q=0.9 | biquad kind=peak freq=2300 q=1.4 gain=4 | "
        "compressor threshold=-20 ratio=4 attack=5 release=110 makeup=4 | noise level=-48 type=white"},
    // master-bus presets
    {"master_punch", "мастер: компрессор + лимитер (плотный микс)", "compressor threshold=-14 ratio=2.5 attack=18 release=180 knee=8 makeup=2 | limiter threshold=-1.2 release=80"},
    {"master_loud", "мастер: сильная компрессия + лимитер", "compressor threshold=-22 ratio=4 attack=6 release=120 makeup=5 | limiter threshold=-0.8 attack=0.5 release=60"},
    {"master_tape", "мастер: лента (сатурация + мягкий верх)", "distortion mode=tube drive=1.6 mix=0.35 tone=12000 | biquad kind=hs freq=9000 q=0.7 gain=-2 | compressor threshold=-16 ratio=2.2 makeup=1.5 | limiter threshold=-1.2"},
    {"master_wide", "мастер: ширина + кроссфид", "stereowidth width=1.25 bassmono=110 | crossfeed level=-12 cut=800 mix=0.6 | limiter threshold=-1.2"},
    {"master_radio", "мастер: весь микс в «радио»", "biquad kind=hp freq=300 q=0.9 | biquad kind=lp freq=3600 q=0.9 | distortion mode=hard drive=3 mix=0.35 | "
        "compressor threshold=-16 ratio=5 makeup=4 | noise level=-52 type=white | limiter threshold=-1.2"},
};
static const int kPresetCount = int(sizeof(kPresets) / sizeof(kPresets[0]));

std::vector<std::string> presetNames() {
    std::vector<std::string> v;
    for (int i = 0; i < kPresetCount; ++i) v.push_back(kPresets[i].name);
    return v;
}

std::string presetSpec(const std::string& name) {
    std::string n = lower(trim(name));
    for (int i = 0; i < kPresetCount; ++i) if (n == kPresets[i].name) return kPresets[i].spec;
    return std::string();
}

const char* presetHelp(const std::string& name) {
    std::string n = lower(trim(name));
    for (int i = 0; i < kPresetCount; ++i) if (n == kPresets[i].name) return kPresets[i].help;
    return "";
}

bool buildPreset(const std::string& name, DspChain& out) {
    std::string n = lower(trim(name));
    for (int i = 0; i < kPresetCount; ++i) {
        if (n == kPresets[i].name) {
            std::string err;
            return parseChainSpec(kPresets[i].spec, out, err);
        }
    }
    return false;
}

} // namespace dsp

} // namespace enc
