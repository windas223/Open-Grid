// =============================================================================
//  Open Grid v29.17 - Morph Engine: Alchemy + Morphine ideas without their limits (phase 1 + 2 core)
//   - any number of sources (not 4), each a timeline of partial frames (frequency ratio + amplitude per partial,
//     up to 1024 partials, not 128) plus 32 noise-band levels; made from waveforms or by resynthesis of any audio
//   - every source sits anywhere on a 2D morph plane; the mix is a smooth inverse-distance weighting of all of them
//     (Morphine's morph square / Alchemy's XY generalised to N points)
//   - element morphing: timbre (amplitudes), frequency (partial ratios) and noise each have their own XY position
//     ("Link" makes frequency / noise follow timbre)
//   - frequency morphing is displacement interpolation (weighted geometric mean of the partial ratios among the sources
//     where that partial sounds): inharmonic partials glide to their new places instead of cross-fading
//   - every source plays its own timeline (One Shot / Loop / Freeze), in absolute time or stretched to a common length
//   - output through the v29.16 partial engine: Spectral Detune / Additive Unison / Drift / Stretch / Width all apply
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGPartialDetune.h"
#include "SGPartialField.h"
#include <vector>
#include <string>
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>

namespace sg
{
namespace morph
{
constexpr int H = pdet::kK;          // partial slots
constexpr int NB = 32;               // noise bands

struct Source
{
    std::string name;
    float x = 0, y = 0;              // position on the morph plane (-1..1)
    float frameRate = 100, rootHz = 261.63f;
    int frames = 1, partials = 1;    // partials used (<= H)
    std::vector<float> ratio, amp;   // [f * partials + k]  frequency / f0 (k+1 when harmonic), linear amplitude
    std::vector<float> noise;        // [f * NB + b] noise band amplitude (relative to the partials)
    std::vector<float> onsets;       // v29.18: detected attacks (seconds) for Align Attacks
    float duration() const { return (float) frames / frameRate; }
};

struct Set
{
    std::vector<std::shared_ptr<const Source>> src;
};

// built-in waveform sources (single frame)
std::shared_ptr<Source> waveSource (int shape, const std::string& name);    // 0 saw 1 square 2 triangle 3 sine 4 organ 5 bell (inharmonic) 6 vowel A 7 vowel O
// analysis of audio into a source (worker thread): uses the Spectra X partial tracker
std::shared_ptr<Source> audioSource (const std::vector<float>& mono, float sr, const std::string& name, const std::atomic<bool>* cancel);
} // namespace morph

class MorphEngineNode : public Node
{
public:
    explicit MorphEngineNode (const NodeSpec& s);
    void prepare (float s) override;
    void reserveVoices (int n) override;
    void noteOn (int v, const VoiceInfo&) override;
    void beginBlock (const GlobalInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void saveExtra (ExtraData& d) const override;
    void loadExtra (const ExtraData& d) override;

    // message thread
    void addSource (std::shared_ptr<morph::Source> s);           // placed automatically around the plane
    void removeSource (int i);
    void moveSource (int i, float x, float y);
    std::vector<std::string> sourceNames() const;
    void addAudioSourceAsync (std::vector<float> mono, float sr, std::string name);   // analysis on a worker thread
    std::atomic<int> analysing { 0 };

private:
    struct Voice
    {
        pdet::Bank bank;
        double t = 0;                           // seconds since note on (x Speed)
        uint32_t nrng = 1;
        float nz[morph::NB][2] {};              // noise band filter states
    };
    void publish (std::unique_ptr<morph::Set> s);
    std::unique_ptr<morph::Set> copySet() const;
    std::atomic<const morph::Set*> cur { nullptr };
    const morph::Set* blockSet = nullptr;
    std::vector<std::unique_ptr<morph::Set>> keep;      // published sets stay alive (sets are small: shared sources)
    mutable std::mutex setLock;
    VoiceSlots<Voice> voices;
    std::vector<std::thread> jobs;
    int P[32] {};
    std::vector<float> wT, wF, wN;              // weights scratch (message-thread sized, audio reads up to size)
    float mixRatio[morph::H + 1] {}, mixAmp[morph::H + 1] {}, mixNoise[morph::NB] {};
public:
    ~MorphEngineNode() override;
};
} // namespace sg
