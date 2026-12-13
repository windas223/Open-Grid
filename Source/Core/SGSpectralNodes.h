// =============================================================================
//  Spectra Grid - spectral node classes (exposed for custom editors)
// =============================================================================
#pragma once
#include "SGSpectral.h"
#include "SGCurve.h"
#include "SGPartialDetune.h"

namespace sg
{
class SpectralOscBase : public Node, public CurveHost
{
public:
    explicit SpectralOscBase (const NodeSpec& s);
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    // v29.20 fast unison stack: one spectral table per voice, every unison lane reads it at its own pitch
    // (was: a full copy of the module per lane, each regenerating the same table - CPU spikes with 2+ notes)
    bool hasUnisonStack() const noexcept override { return true; }
    bool processUnisonStack (const Ctx& c, const float* const* in, float* const* out, int lanes, const double* ratio,
                             const float* g0L, const float* g0R, const float* g1L, const float* g1R, const float* phase0, bool reset) override;
    struct StackCall { int lanes; const double* ratio; const float *g0L, *g0R, *g1L, *g1R, *phase0; bool reset; };
    double lanePh[kMaxVoices][kMaxUnisonVoices] {};
    uint32_t freeSeed = 0x2545f491u;
    // v15: drawn spectral mask (x = harmonic 1..2048 on a log axis, y = gain); v16.13: + the drawn warp map (Warp = Custom)
    // v66: + a drawn Custom Mutator (Mutator = Custom Phase: x = phase in, y = phase out; Custom Shape: x = level in, y = level out)
    int numCurves() const override { return 3; }
    std::string curveName (int i) const override
    { return i == 0 ? "Spectral mask (Mask Amt)" : i == 1 ? "Custom spectral warp (Warp = Custom (drawn map))" : "Custom mutator (Mutator = Custom Phase / Custom Shape)"; }
    Curve getCurve (int i) const override { return mask.ui[std::clamp (i, 0, 2)]; }
    void setCurve (int i, const Curve& c) override { i = std::clamp (i, 0, 2); mask.ui[i] = c; mask.ui[i].sanitize(); mask.publish (i); if (i == 2) publishMutator(); }
    std::string xAxisLabel (int i) const override
    { return i == 0 ? "harmonic 1 .. 2048 (log)" : i == 1 ? "source harmonic 1 .. 2048 (log)  ->  y: where it goes" : "phase / level in  ->  y: phase / level out"; }
    bool bipolarDisplay (int i) const override { return i == 2 && mutatorParam >= 0 && pi (mutatorParam) == 2; }
    // live spectrum of the newest voice (64 harmonics, 0..1) for the editor animation
    float uiHarmonic (int k) const noexcept { return k >= 0 && k < 64 ? uiSpec[k].load (std::memory_order_relaxed) : 0.0f; }
protected:
    void beginSpectralBlock() { mask.acquireAll(); mut = mutPub.acquire(); }
    CurveSet<3> mask;
    // v66 Custom Mutator: the drawn curve, its running integral (anti-aliased Custom Shape) and its steepest slope
    // (Custom Phase lowers the partial count by it, so the warped cycle stays band-limited)
    struct MutatorData { CurveTable tab; float F[CurveTable::N + 1] {}; float maxSlope = 1.0f; };
    RTObject<MutatorData> mutPub;
    MutatorData* mut = nullptr;
    void publishMutator()
    {
        auto m = std::make_unique<MutatorData>();
        m->tab.bake (mask.ui[2]);
        constexpr int N = CurveTable::N;
        double acc = 0.0; float slope = 0.0f;
        m->F[0] = 0.0f;
        for (int i = 1; i <= N; ++i)
        {
            acc += 0.5 * ((double) m->tab.v[i - 1] + (double) m->tab.v[i]) / N;
            m->F[i] = (float) acc;
            slope = std::max (slope, std::abs (m->tab.v[i] - m->tab.v[i - 1]) * (float) N);
        }
        m->maxSlope = std::clamp (slope, 1.0f, 64.0f);
        mutPub.publish (std::move (m));
    }
    int mutatorParam = -1, mutatorAmtParam = -1;
    void applyMutator (DynamicSpectralVoice& v, int bandLimit, int mode, float amt);
    int warpP[2][2] { { -1, -1 }, { -1, -1 } }, warpIn[2] { -1, -1 }, maskP = -1;
    std::atomic<float> uiSpec[64] {};
    // returns base amplitudes [0..kMaxPartials], optional phases (radians) and output gain
    virtual const float* getBase (float morph, const float*& phases, float& gain) = 0;
    virtual unsigned int baseRevision() const noexcept { return 0; }
    bool additiveHeadroom = false;
    int frameModeParam = -1, frameTimeParam = -1;
    // v76: per-voice state (about 300-430 KB each) is allocated for the patch's voices only (was all 128 voices up front,
    // 55 MB per module); slots never move, so growing on the message thread is safe while audio runs
    VoiceSlots<DynamicSpectralVoice> voices;
    // v29.16 per-partial detune engine (Spectral Detune / Additive Unison)
    VoiceSlots<pdet::Bank> banks;
    int pdP[8] { -1, -1, -1, -1, -1, -1, -1, -1 };   // Voices, Detune, Randomness, Beat Lock, Detune Tilt, Drift, Stretch, Width
    int detuneIn = -1;
    void bindDetune();
    pdet::Settings detuneSettings() const;
    void reserveVoices (int n) override;
    std::vector<float> phaseTable;
    FMSlot fm;
};

class SpectralOscNode : public SpectralOscBase
{
public:
    explicit SpectralOscNode (const NodeSpec& s);
    void beginBlock (const GlobalInfo&) override { beginSpectralBlock(); drawnCur = drawn.acquire(); }
    void collectGarbage() override { mask.collect(); drawn.collect(); mutPub.collect(); }
    void saveExtra (ExtraData& d) const override;
    void loadExtra (const ExtraData& d) override;
    // v16.13: Source = Drawn - a waveform (or harmonic levels) drawn on the editor's display becomes the source spectrum
    void setDrawnCycle (const std::vector<float>& cycle);                 // one cycle, any length (UI thread)
    void setDrawnHarmonics (const std::vector<float>& levels);            // linear levels of harmonics 1..n (UI thread)
    void setDrawnPartials (std::vector<float> amps, std::vector<float> phases); // indexed by harmonic, phase in radians
    void editorPartials (std::vector<float>& amps, std::vector<float>& phases) const;
    const std::vector<float>& drawnCycle() const noexcept { return uiCycle; }
    int sourceParam = -1;
protected:
    const float* getBase (float morph, const float*& phases, float& gain) override;
private:
    std::array<std::vector<float>, 5> shapes;
    struct Drawn { std::vector<float> amps, phs; };
    RTObject<Drawn> drawn;
    Drawn* drawnCur = nullptr;
    std::vector<float> uiCycle;
    Drawn uiDrawn;
    void fillShape (int frame, float* amps) const noexcept;
    void publishDrawn (std::vector<float> amps, std::vector<float> phs);
};

class AdditiveNode : public SpectralOscBase
{
public:
    explicit AdditiveNode (const NodeSpec& s);
    // UI thread: amplitudes 0..1 and phases 0..1 (cycles), index 1..2048
    void setPartials (int set, const std::vector<float>& amps, const std::vector<float>& phases);
    const std::vector<float>& getAmps (int set) const { return uiFrames[(size_t) set].amps; }
    const std::vector<float>& getPhases (int set) const { return uiFrames[(size_t) set].phases; }
    int frameCount() const noexcept { return (int) uiFrames.size(); }
    static constexpr int maxFrames = 32;
    int insertFrame();
    void removeFrame (int set);
    float framePosition (int set) const noexcept;
    int nearestFrame (float position) const noexcept;
    void beginBlock (const GlobalInfo&) override;
    void collectGarbage() override { partials.collect(); mask.collect(); mutPub.collect(); }
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    int version = 0;
protected:
    const float* getBase (float morph, const float*& phases, float& gain) override;
    unsigned int baseRevision() const noexcept override { return current ? current->revision : 0; }
private:
    struct Frame { std::vector<float> amps, phases; };
    struct PartialSet
    {
        std::vector<Frame> frames;
        unsigned int revision = 0;
    };
    void publishPartials();
    std::vector<Frame> uiFrames { 2 };
    RTObject<PartialSet> partials;
    PartialSet* current = nullptr;
};

// wavetable warp modes (also used by the editor preview)
namespace wtwarp
{
inline float basic (int mode, float ph, float amt) noexcept
{
    switch (mode)
    {
        case 1: { const float e = std::exp2 (amt * 3.0f); return std::pow (ph, e); }                         // bend +
        case 2: { const float e = std::exp2 (-amt * 3.0f); return std::pow (ph, e); }                        // bend -
        case 3: return wrap01 (ph * (1.0f + amt * 7.0f));                                                    // sync
        case 4: { const float m = ph < 0.5f ? ph * 2.0f : 2.0f - ph * 2.0f; return lerpf (ph, m * 0.5f, amt); } // mirror
        case 5: { const float k = 0.5f - 0.49f * amt; return ph < k ? 0.5f * ph / k : 0.5f + 0.5f * (ph - k) / (1.0f - k); } // squeeze
        case 6: { const float steps = std::max (2.0f, 128.0f * (1.0f - amt)); return std::floor (ph * steps) / steps; }   // quantize
        default: return ph;
    }
}

// v15 phase warps: PWM, Asym +, Asym -, Flip, Remap (drawn), Fold. 'gain' carries Flip / PWM silence.
inline float phase (int mode, float ph, float amt, const CurveTable* remap, float& gain, float ratio = 2.0f) noexcept
{
    gain = 1.0f;
    switch (mode)
    {
        case 13: return wrap01 (std::pow (ph, std::exp2 (amt * 1.5f)) * (1.0f + amt * 7.0f));                                     // sync bend
        case 14: { const float h = 0.5f - 0.5f * std::cos (kTwoPi * ph); gain = 1.0f + (h - 1.0f) * std::min (1.0f, amt * 4.0f); // formant: tapered sync
                   return wrap01 (ph * (1.0f + amt * 7.0f)); }
        case 15: return wrap01 (ph + (wrap01 (2.0f * ph) - ph) * amt);                                                             // phase double
        case 17: return wrap01 (ph + amt * 0.35f * std::sin (kTwoPi * ratio * ph));                                                // PM from a sine
        case 18: gain = 1.0f - amt + amt * std::sin (kTwoPi * ratio * ph); return ph;                                              // ring mod with a sine
        case 16: case 19: case 20: case 21: case 22: return ph;                                                                   // need state: in the oscillator
        case 7: { const float pw = 1.0f - 0.98f * amt; if (ph < pw) return ph / pw; gain = 0.0f; return 0.0f; }                  // PWM
        case 8: { if (ph >= 0.5f) return ph; return 0.5f * std::pow (ph * 2.0f, std::exp2 (amt * 3.0f)); }                        // asym +
        case 9: { if (ph < 0.5f) return ph; return 0.5f + 0.5f * std::pow ((ph - 0.5f) * 2.0f, std::exp2 (-amt * 3.0f)); }        // asym -
        case 10: { if (amt > 0.0f && ph >= 1.0f - amt) gain = -1.0f; return ph; }                                                  // flip
        case 11: { const float r = remap ? remap->read (ph) : ph; return clampf (ph + (r - ph) * amt, 0.0f, 0.99999f); }            // remap
        case 12: { const float u = ph * (1.0f + amt * 3.0f); const float t = u - 2.0f * std::floor (u * 0.5f); return clampf (t < 1.0f ? t : 2.0f - t, 0.0f, 0.99999f); } // fold
        default: return basic (mode, ph, amt);
    }
}

inline const std::vector<std::string>& names()
{
    static const std::vector<std::string> n { "None", "Bend +", "Bend -", "Sync", "Mirror", "Squeeze", "Quantize", "PWM", "Asym +", "Asym -", "Flip", "Remap (drawn)", "Fold",
                                              // v42: oscillator inserts in the style of Rapid / Icarus
                                              "Sync Bend", "Formant", "Phase Double", "Feedback PM", "PM Sine", "Ring Sine", "Chaos Phase", "Organic Drift", "Tube", "Noise" };
    return n;
}
} // namespace wtwarp

class WavetableNode : public Node, public CurveHost
{
public:
    // v42 params (after FM Amt / FM Mode)
    static constexpr int kRatio = 14, kStartPhase = 15, kFade = 16, kScan = 17, kScanTime = 18;
    // v15: drawn Remap warp: phase in -> phase out
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "Remap warp (Warp Mode = Remap)"; }
    Curve getCurve (int) const override { return remap.ui[0]; }
    void setCurve (int, const Curve& c) override { remap.ui[0] = c; remap.ui[0].sanitize(); remap.publish (0); }
    std::string xAxisLabel (int) const override { return "phase in"; }
    CurveSet<1> remap;
    explicit WavetableNode (const NodeSpec& s);
    void prepare (float s) override;
    void beginBlock (const GlobalInfo&) override;
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override { user.collect(); remap.collect(); }
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    // UI thread
    void setUserTable (const std::vector<std::vector<float>>& frames, const std::string& name);
    const std::vector<std::vector<float>>& getUserFrames() const { return uiFrames; }
    std::string getUserName() const { return uiName; }
private:
    struct V { double ph[8] {}; float prevSync = 0;
               float fb[8] {}, chaos[8] {}, drift[8] {}, driftTo[8] {}; double scan = 0; Rng rng { 77 }; };   // v42
    std::array<V, kMaxVoices> st;
    Rng rng { 1234 };
    FMSlot fm;
    RTObject<WaveBank> user;
    WaveBank* userBank = nullptr;
    const WaveBank* active = nullptr;
    std::vector<std::vector<float>> uiFrames;
    std::string uiName;
};

} // namespace sg
