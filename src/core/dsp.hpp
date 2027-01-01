#pragma once
#include "common.hpp"

namespace enc {

// =====================================================================================
// Runtime DSP: a modular effect graph for the mixer.
//
// Nothing here touches the sound files: every effect is computed on the samples the mixer
// pulls out of a voice (or out of the final stereo bus) while it plays.  A chain is an
// ordered list of nodes; a node is one effect with a small named parameter block.  The same
// machine serves three places:
//   * the per-voice chain (mono, applied to a voice before the 3D/HRTF stage - so a radio
//     effect on a spoken line still gets placed in space afterwards),
//   * an optional per-voice override (one voice can run "radio" while the rest are dry),
//   * the master chain (stereo, applied to the whole mix before the output limiter).
// Chains come from presets (named, built from a text spec), from a raw spec string
// ("biquad kind=hp freq=300 | distortion drive=6 | limiter thr=-1") or node by node from the
// console / Lua, so a level script can build any chain it wants at runtime.
//
// Effects: biquad filters (LP/HP/BP/notch/peaking/shelves), distortion (soft/hard/tube/fold),
// compressor, limiter, gate, bitcrusher + downsampler, ring modulator, tremolo, vibrato,
// chorus, flanger, phaser, pitch shifter, formant shifter, delay (with ping-pong), reverb
// (4 comb + 2 allpass per channel), noise generator (white/pink/brown), auto-wah, comb
// filter, stereo width, Haas widener and headphone crossfeed.
// Honest limits: 44.1 kHz only (the mixer rate), no oversampling around the waveshapers,
// pitch/formant shifters are granular delay-line shifts (they warble on large intervals),
// the reverb is a Schroeder network without early reflections, the limiter has no
// look-ahead, and everything is block-based (~23 ms) like the rest of the mixer.
// =====================================================================================

enum class DspType : int {
    Gain = 0, Biquad, Distortion, Compressor, Limiter, Gate, Bitcrush, RingMod,
    Tremolo, Delay, Reverb, Chorus, Flanger, Phaser, Vibrato, PitchShift, Formant,
    Noise, AutoWah, Comb, StereoWidth, Haas, Crossfeed, Count
};

struct DspParamDesc {
    const char* name;
    float def, min, max;
};

struct DspTypeDesc {
    const char* name;
    const char* help;
    bool stereoOnly;           // needs two channels: skipped on a mono (voice) chain
    int nparams;
    DspParamDesc p[8];
};

const DspTypeDesc& dspTypeDesc(DspType t);
int dspTypeFromName(const std::string& name);          // -1 unknown
std::string dspTypeList();                              // one line per type for the console

struct DspNode {
    DspType type = DspType::Gain;
    bool enabled = true;
    float p[8]{};
    float coef[24]{};
    float st[2][16]{};         // per-channel scalar state (filter memories, envelopes, phase)
    int ix[2][16]{};           // per-channel integer state (ring indices, counters, offsets)
    std::vector<float> buf[2]; // per-channel delay memory
    int len[2]{};              // per-channel buffer length in samples
    std::vector<float> aux;    // scratch for effects that need the dry signal kept apart
    bool dirty = true;         // parameters changed -> coefficients/buffers need rebuilding

    DspNode() = default;
    explicit DspNode(DspType t);
    void resetState();
    int paramIndex(const std::string& key) const;       // -1 unknown
    void prepare();                                     // rebuild coefficients / buffers
    void process(float* io, int frames, int channels);
};

class DspChain {
public:
    DspChain() = default;
    void clear() { nodes_.clear(); }
    bool empty() const { return nodes_.empty(); }
    size_t size() const { return nodes_.size(); }
    DspNode& node(size_t i) { return nodes_[i]; }
    const DspNode& node(size_t i) const { return nodes_[i]; }
    std::vector<DspNode>& nodes() { return nodes_; }
    const std::vector<DspNode>& nodes() const { return nodes_; }
    void add(const DspNode& n) { nodes_.push_back(n); }
    bool remove(size_t i);
    DspChain clone() const;        // copy of the graph with every node's state cleared
    void resetState();
    void process(float* io, int frames, int channels);
    std::string describe() const;  // "0 biquad(kind=1 freq=300 q=0.7) -> 1 distortion(...)"
    std::string spec() const;      // serialise back into a spec string
    size_t bufferBytes() const;
private:
    std::vector<DspNode> nodes_;
};

namespace dsp {
int typeFromName(const std::string& name);
bool parseNodeSpec(const std::string& spec, DspNode& out, std::string& err);
bool parseChainSpec(const std::string& spec, DspChain& out, std::string& err);
std::vector<std::string> presetNames();
std::string presetSpec(const std::string& name);
bool buildPreset(const std::string& name, DspChain& out);
const char* presetHelp(const std::string& name);
} // namespace dsp

} // namespace enc
