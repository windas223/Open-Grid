// =============================================================================
//  Spectra Grid - Resonator: modal synthesis with up to 512 modes per body
//  (Chromaphone / Rippler style): mallet + filtered noise + audio input excite two
//  resonating bodies (12 acoustic models + a hand-drawn one) that run in parallel,
//  in series or coupled (B feeds energy back into A).
// =============================================================================
#pragma once
#include "SGNode.h"

namespace sg
{
namespace reso
{
constexpr int kMaxModes = 512;
constexpr int kManual = 512;                 // drawn partials of the Manual model (one per mode)
constexpr int kNumModels = 13;
const char* const* modelNames();             // String ... Closed Tube, Manual
bool modelIs2D (int model);
// mode frequency ratios of a model (sorted, ratio of the played note), kMaxModes entries
const std::vector<float>& modelRatios (int model);
// mode index along the body for the hit-position shape (1D: n, 2D: angular order m and radial k)
struct ModeIndex { uint16_t a = 1, b = 0; };
const std::vector<ModeIndex>& modelIndices (int model);

// parameter layout of one body (A starts at kA, B at kB)
enum BodyParam { Model, Partials, Decay, Damping, Tone, Hit, Inharm, Release, Tune, Fine, Cutoff, LowCut, Level, kBodyParams };
constexpr int kA = 13, kB = kA + kBodyParams;
constexpr int kStructure = kB + kBodyParams, kCoupling = kStructure + 1, kMix = kStructure + 2, kWidth = kStructure + 3, kGain = kStructure + 4;
}

class ResonatorNode : public Node
{
public:
    explicit ResonatorNode (const NodeSpec& s);
    void prepare (float sampleRate) override;
    void reserveVoices (int n) override;
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    const FloatRing* displayRing() const override { return &scope; }
    FloatRing scope { 4096 };

    // ---- for the editor (UI thread)
    struct ModeView { std::vector<float> ratio, gain, t60, edit; std::vector<int> index; float f0 = 261.6f; int model = 0; };
    ModeView describe (int body, float notePitch = 60.0f) const;    // the modes as the current parameters make them
    float liveAmp (int body, int mode) const noexcept { return live[body][(size_t) mode].load (std::memory_order_relaxed); }
    int liveCount (int body) const noexcept { return liveN[body].load (std::memory_order_relaxed); }
    float manualGain (int body, int k) const noexcept { return manual[body][(size_t) k].load (std::memory_order_relaxed); }
    void setManualGain (int body, int k, float g) noexcept;
    // per-mode level edits for every material (x 0 .. x 8, 1 = as the model makes it); the Manual model uses manualGain
    float modeEdit (int body, int k) const noexcept { return edit[body][(size_t) k].load (std::memory_order_relaxed); }
    void setModeEdit (int body, int k, float g) noexcept;
    void resetModeEdits (int body) noexcept;
    bool hasModeEdits (int body) const noexcept;
    std::atomic<int> manualVersion { 0 };

private:
    struct Body
    {
        alignas (32) float re[reso::kMaxModes], im[reso::kMaxModes], pr[reso::kMaxModes], pi[reso::kMaxModes];
        alignas (32) float gl[reso::kMaxModes], gr[reso::kMaxModes];      // gains in use (base x body band filter)
        alignas (32) float bgl[reso::kMaxModes], bgr[reso::kMaxModes];    // base gains
        alignas (32) float gm[reso::kMaxModes];                          // mono gain = mode shape at the contact point
        alignas (32) float w1[reso::kMaxModes], R[reso::kMaxModes];     // w1: frequency ratio (radians per Hz of f0), R: per-sample decay
        int n = 0;                 // modes in use (multiple of 8)
        float f0 = -1.0f;          // fundamental used for the poles
        uint64_t key = 0;          // parameters the gains / decays were built from
        bool released = false, asleep = true;
        float yPrev = 0;
        float gmNorm = 0;          // |gm|
    };
    struct Voice
    {
        Body b[2];
        // exciter
        int pulsePos = -1, pulseLen = 1; float pulseAmp = 0;
        float nEnv = 0; int nStage = 0;    // 0 off 1 attack 2 decay 3 sustain 4 release
        float svfIc1 = 0, svfIc2 = 0;
        uint32_t rng = 1;
        float prevGate = 0, prevTrig = 0, vel = 0.8f;
        bool fresh = true;
        float lastPitch = -1000.0f;
    };
    VoiceSlots<Voice> slots;
    std::atomic<float> live[2][reso::kMaxModes];
    std::atomic<int> liveN[2] {};
    std::atomic<uint64_t> liveStamp { ~uint64_t (0) };  // frame id or sample-clock fallback for UI meter publication
    std::atomic<float> manual[2][reso::kManual];
    std::atomic<float> edit[2][reso::kMaxModes];
    std::atomic<uint64_t> newestAge { 0 };

    void strike (Voice& v, float vel) const;
    void buildBody (Body& b, int body, float decay, float damping, float tone, float hit, float inharm, bool released) const;
    void setPoles (Body& b, int body, float f0) const;
    float bodyParam (int body, int p) const noexcept { return Node::p ((body == 0 ? reso::kA : reso::kB) + p); }
};
} // namespace sg
