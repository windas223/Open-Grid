// =============================================================================
//  Spectra Grid - spectral oscillator (2048 partials), additive (editable
//  partial editor data, 2048 partials, A/B morph) and wavetable engine
// =============================================================================
#include "SGSpectral.h"
#include "SGSpectralNodes.h"
#include "SGMorphEngine.h"
#include <mutex>

namespace sg
{
static constexpr int kSpectralOscMorphFrames = 256;
static int spectralShapeFrame (float shape) noexcept
{
    return int (std::lround (clampf (shape, 0.0f, 4.0f) * float (kSpectralOscMorphFrames - 1) / 4.0f));
}
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

//==============================================================================
// Built-in wavetables
static void addFrameFromSpectrum (std::vector<std::vector<float>>& frames, const std::vector<float>& amps, const std::vector<float>& phs)
{
    std::vector<float> w (2048);
    std::vector<std::complex<float>> scratch (2048);
    FFT::get (2048).synthHarmonics (amps.data(), phs.data(), 1023, w.data(), scratch.data());
    frames.push_back (std::move (w));
}

static std::vector<float> shapeSpectrum (int shape)   // 0 sine 1 tri 2 saw 3 square 4 narrow pulse
{
    std::vector<float> a (1025, 0.0f);
    for (int k = 1; k <= 1023; ++k)
    {
        const float fk = (float) k;
        switch (shape)
        {
            case 0: a[(size_t) k] = k == 1 ? 1.0f : 0.0f; break;
            case 1: a[(size_t) k] = (k & 1) ? ((((k - 1) / 2) & 1) ? -1.0f : 1.0f) * 8.0f / (kPi * kPi * fk * fk) : 0.0f; break;
            case 2: a[(size_t) k] = 2.0f / (kPi * fk); break;
            case 3: a[(size_t) k] = (k & 1) ? 4.0f / (kPi * fk) : 0.0f; break;
            default: a[(size_t) k] = 2.0f / (kPi * fk) * std::sin (kPi * fk * 0.1f); break;
        }
    }
    return a;
}

static std::vector<std::shared_ptr<WaveBank>> buildBanks()
{
    std::vector<std::shared_ptr<WaveBank>> banks;
    const std::vector<float> zeroPh (1025, 0.0f);
    const int F = 16;
    auto finish = [&] (std::vector<std::vector<float>>& frames, const char* name)
    { banks.push_back (std::shared_ptr<WaveBank> (WaveBank::fromWaveforms (frames, name).release())); };

    { // Basic shapes morph
        std::vector<std::vector<float>> frames;
        std::vector<float> s[5]; for (int i = 0; i < 5; ++i) s[i] = shapeSpectrum (i);
        for (int f = 0; f < F; ++f)
        {
            const float pos = (float) f / (F - 1) * 4.0f;
            const int a = std::min ((int) pos, 3); const float t = pos - (float) a;
            std::vector<float> amps (1025);
            for (int k = 0; k < 1025; ++k) amps[(size_t) k] = s[a][(size_t) k] * (1 - t) + s[a + 1][(size_t) k] * t;
            addFrameFromSpectrum (frames, amps, zeroPh);
        }
        finish (frames, "Basic Shapes");
    }
    { // Harmonic sweep
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            const float n = std::pow (2.0f, (float) f / (F - 1) * 9.0f);
            std::vector<float> amps (1025, 0.0f);
            for (int k = 1; k <= 1023; ++k) amps[(size_t) k] = (float) k <= n ? 1.0f / std::sqrt ((float) k) : 0.0f;
            addFrameFromSpectrum (frames, amps, zeroPh);
        }
        finish (frames, "Harmonic Sweep");
    }
    { // Formant vowels A E I O U
        static const float fm[5][3] = { { 800, 1150, 2900 }, { 400, 1600, 2700 }, { 350, 2300, 3000 }, { 450, 800, 2830 }, { 325, 700, 2530 } };
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            const float pos = (float) f / (F - 1) * 4.0f;
            const int a = std::min ((int) pos, 3); const float t = pos - (float) a;
            std::vector<float> amps (1025, 0.0f);
            for (int k = 1; k <= 1023; ++k)
            {
                const float hz = 110.0f * (float) k;
                float g = 0;
                for (int j = 0; j < 3; ++j)
                {
                    const float fc = fm[a][j] * (1 - t) + fm[a + 1][j] * t;
                    const float r = (hz - fc) / (fc * 0.12f);
                    g += std::exp (-r * r) / (float) (j + 1);
                }
                amps[(size_t) k] = g / (float) k * 4.0f + 0.02f / (float) k;
            }
            addFrameFromSpectrum (frames, amps, zeroPh);
        }
        finish (frames, "Formant Vowels");
    }
    { // PWM
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            const float w = 0.5f - 0.48f * (float) f / (F - 1);
            std::vector<float> amps (1025, 0.0f), ph (1025, 0.0f);
            for (int k = 1; k <= 1023; ++k) { amps[(size_t) k] = 2.0f / (kPi * (float) k) * std::sin (kPi * (float) k * w); ph[(size_t) k] = kPi * 0.5f - kPi * (float) k * w; }
            addFrameFromSpectrum (frames, amps, ph);
        }
        finish (frames, "PWM");
    }
    { // Sync sweep (computed at high resolution, then band-limited)
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            const float ratio = 1.0f + 7.0f * (float) f / (F - 1);
            std::vector<float> w (16384);
            for (int i = 0; i < 16384; ++i) { const float ph = (float) i / 16384.0f; w[(size_t) i] = 2.0f * wrap01 (ph * ratio) - 1.0f; }
            frames.push_back (std::move (w));
        }
        finish (frames, "Sync Sweep");
    }
    { // Spectral noise
        std::vector<std::vector<float>> frames; Rng rng (2024);
        for (int f = 0; f < F; ++f)
        {
            std::vector<float> amps (1025, 0.0f), ph (1025, 0.0f);
            const float tilt = 0.5f + 1.2f * (float) f / (F - 1);
            for (int k = 1; k <= 1023; ++k) { amps[(size_t) k] = rng.next01() / std::pow ((float) k, tilt); ph[(size_t) k] = rng.next01() * kTwoPi; }
            addFrameFromSpectrum (frames, amps, ph);
        }
        finish (frames, "Spectral Noise");
    }
    { // Digital steps
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            const float levels = std::pow (2.0f, 1.0f + (float) (F - 1 - f) * 0.45f);
            std::vector<float> w (8192);
            for (int i = 0; i < 8192; ++i) w[(size_t) i] = std::round (std::sin (kTwoPi * (float) i / 8192.0f) * levels) / levels;
            frames.push_back (std::move (w));
        }
        finish (frames, "Digital Steps");
    }
    { // Organ drawbars
        static const int bars[9] = { 1, 2, 3, 4, 6, 8, 10, 12, 16 };
        std::vector<std::vector<float>> frames;
        for (int f = 0; f < F; ++f)
        {
            std::vector<float> amps (1025, 0.0f);
            for (int b = 0; b < 9; ++b)
            {
                const float t = (float) f / (F - 1);
                amps[(size_t) bars[b]] += std::max (0.0f, 1.0f - std::abs ((float) b / 8.0f - t) * 2.0f) + (b < 3 ? 0.5f : 0.0f);
            }
            addFrameFromSpectrum (frames, amps, zeroPh);
        }
        finish (frames, "Organ Drawbars");
    }
    return banks;
}

const std::vector<std::shared_ptr<WaveBank>>& builtinWaveBanks()
{
    static const std::vector<std::shared_ptr<WaveBank>> banks = buildBanks();
    return banks;
}

std::vector<std::string> builtinWaveBankNames()
{
    return { "Basic Shapes", "Harmonic Sweep", "Formant Vowels", "PWM", "Sync Sweep", "Spectral Noise", "Digital Steps", "Organ Drawbars" };
}

//==============================================================================
// Spectral oscillator / Additive
//
// Shared parameter layout (both modules):
//  0 Tune  1 Fine  2 Level  3 Note Reset
//  4 Shape/Morph  5 Tilt  6 Odd/Even  7 Cutoff  8 Resonance  9 Slope
// 10 Comb Density 11 Comb Depth 12 Comb Phase 13 Formant 14 Formant Amt
// 15 Partials 16 Harm Shift 17 Phase Spread 18 Update (samples)
// v29.16 per-partial detune controls (appended last, so older patches keep their parameter indices)
static void detuneParams (NodeSpec& s, bool additive)
{
    s.params.push_back (prmInt ("Detune Voices", 1, 8, 1));
    s.params.push_back (prm ("Spectral Detune", 0, 1, 0));
    s.params.push_back (prm ("Randomness", 0, 1, additive ? 0.35f : 1.0f));
    s.params.push_back (prm ("Beat Lock", 0, 1, 0));
    s.params.push_back (prm ("Detune Tilt", -1, 1, 0));
    s.params.push_back (prm ("Drift", 0, 1, 0));
    s.params.push_back (prm ("Stretch", -1, 1, 0));
    s.params.push_back (prm ("Width", 0, 1, 0));
    s.ins.push_back (pin ("Spectral Detune", SigType::Mod, (int) s.params.size() - 7));
    s.help += additive
        ? " Additive Unison: Detune Voices copies of every partial; Spectral Detune spreads them (Randomness: even power-law spread "
          "-> per-partial random), Beat Lock 0 = cents (highs beat faster) .. 1 = every partial beats at the same rate, Detune Tilt "
          "weights lows vs highs, Drift animates each partial, Stretch makes partials inharmonic, Width pans every partial-copy."
        : " Spectral Detune: every partial gets its own detune (Randomness 1 = Harmor-style random per partial), optionally in up to "
          "8 copies (Detune Voices), with Beat Lock (cents .. equal beating), Detune Tilt (lows vs highs), Drift (per-partial "
          "motion), Stretch (inharmonic partials) and per-partial stereo Width.";
}

static void spectralParams (NodeSpec& s, bool additive)
{
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f), choice ("Note Reset", { "Free", "Reset" }, 1),
                 additive ? prm ("Morph A/B", 0, 1, 0) : prm ("Shape", 0, 4, 0),
                 prm ("Tilt", -24, 24, 0, "dB/oct"), prm ("Odd/Even", -1, 1, 0), prm ("Cutoff", 1, 2048, 2048, "harm", 0.25f),
                 prm ("Resonance", 0, 1, 0), prm ("Slope", 3, 48, 12, "dB/oct"),
                 prm ("Comb Dens", 0, 1, 0.1f), prm ("Comb Depth", 0, 1, 0), prm ("Comb Phase", 0, 1, 0),
                 prm ("Formant", 20, 20000, 800, "Hz", 0.3f), prm ("Formant Amt", 0, 1, 0),
                 prmInt ("Partials", 1, 2048, 2048), prmInt ("Harm Shift", 0, 64, 0), prm ("Phase Spread", 0, 1, 0),
                 choice ("Update", { "16", "32", "64", "128", "256" }, 2) };
    // v15: two spectral warps in series + a drawn spectral mask
    s.params.push_back (choice ("Warp 1", spwarp::names())); s.params.push_back (prm ("Warp 1 Amt", 0, 1, 0.5f));
    s.params.push_back (choice ("Warp 2", spwarp::names())); s.params.push_back (prm ("Warp 2 Amt", 0, 1, 0.5f));
    s.params.push_back (prm ("Mask Amt", 0, 1, 0));
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("PM", SigType::Audio), pin ("Sync", SigType::Gate),
              pin (additive ? "Morph" : "Shape", SigType::Mod, 4), pin ("Tilt", SigType::Mod, 5), pin ("Cutoff", SigType::Mod, 7),
              pin ("Resonance", SigType::Mod, 8), pin ("Comb", SigType::Mod, 11), pin ("Formant", SigType::Mod, 13), pin ("Partials", SigType::Mod, 15),
              pin ("Warp 1 Amt", SigType::Mod, 20), pin ("Warp 2 Amt", SigType::Mod, 22) };
    s.outs = { pout ("Out", SigType::Audio) };
    addFMPort (s);
}

SpectralOscBase::SpectralOscBase (const NodeSpec& s) : Node (s)
{
    fm.bind (s);
    auto pIdx = [&s] (const char* n) { for (int i = 0; i < (int) s.params.size(); ++i) if (s.params[(size_t) i].name == n) return i; return -1; };
    auto iIdx = [&s] (const char* n) { for (int i = 0; i < (int) s.ins.size(); ++i) if (s.ins[(size_t) i].name == n) return i; return -1; };
    warpP[0][0] = pIdx ("Warp 1"); warpP[0][1] = pIdx ("Warp 1 Amt"); warpP[1][0] = pIdx ("Warp 2"); warpP[1][1] = pIdx ("Warp 2 Amt");
    warpIn[0] = iIdx ("Warp 1 Amt"); warpIn[1] = iIdx ("Warp 2 Amt");
    maskP = pIdx ("Mask Amt");
    frameModeParam = pIdx ("Frame Playback");
    frameTimeParam = pIdx ("Frame Time");
    // default mask: a gentle "smile" (more lows and highs) so Mask Amt does something right away
    mask.ui[0].pts = { { 0.0f, 1.0f, 0.0f }, { 0.35f, 0.55f, 0.0f }, { 0.7f, 0.8f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
    mask.publish (0);
    // the warp map starts as a gentle S: lows stay, the middle moves up, the top stays
    mask.ui[1].pts = { { 0.0f, 0.0f, 0.0f }, { 0.45f, 0.6f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
    mask.publish (1);
    // v66 Custom Mutator: starts as a soft two-step phase stair (a Hydrasynth-like custom phase mutator)
    mask.ui[2].pts = { { 0.0f, 0.0f, 0.0f }, { 0.3f, 0.45f, 0.0f }, { 0.55f, 0.5f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
    mask.publish (2);
    publishMutator();
    mutatorParam = pIdx ("Mutator"); mutatorAmtParam = pIdx ("Mutator Amt");
    reserveVoices (1);
    bindDetune();
    Rng rng (8086);
    phaseTable.assign ((size_t) kMaxPartials + 2, 0.0f);
    for (auto& ph : phaseTable) ph = rng.next01() * kTwoPi;
}

void SpectralOscBase::reserveVoices (int n)
{
    const bool withMutator = mutatorParam >= 0;
    voices.ensure (n, [withMutator] (DynamicSpectralVoice& v, int) { v.init (withMutator); });
    if (pdP[1] >= 0) banks.ensure (n, [] (pdet::Bank& b, int vi) { b.seed = 0x9e3779b9u + (uint32_t) vi * 2654435761u; b.rng = b.seed | 1u; });
}

// v29.16: the per-partial detune parameters are appended by the Spectral Osc / Additive specs (looked up by name)
void SpectralOscBase::bindDetune()
{
    static const char* names[8] = { "Detune Voices", "Spectral Detune", "Randomness", "Beat Lock", "Detune Tilt", "Drift", "Stretch", "Width" };
    for (int q = 0; q < 8; ++q)
        for (int i = 0; i < (int) spec.params.size(); ++i)
            if (spec.params[(size_t) i].name == names[q]) pdP[q] = i;
    for (int i = 0; i < (int) spec.ins.size(); ++i) if (spec.ins[(size_t) i].name == "Spectral Detune") detuneIn = i;
    if (pdP[1] >= 0) reserveVoices (std::max (1, voiceReserve));
}

pdet::Settings SpectralOscBase::detuneSettings() const
{
    pdet::Settings st;
    if (pdP[1] < 0) return st;
    st.voices = pdP[0] >= 0 ? std::clamp (pi (pdP[0]), 1, pdet::kU) : 1;
    st.detune = clampf (p (pdP[1]), 0.0f, 1.0f); st.rnd = clampf (p (pdP[2]), 0.0f, 1.0f); st.lock = clampf (p (pdP[3]), 0.0f, 1.0f);
    st.tilt = clampf (p (pdP[4]), -1.0f, 1.0f); st.drift = clampf (p (pdP[5]), 0.0f, 1.0f); st.stretch = clampf (p (pdP[6]), -1.0f, 1.0f);
    st.width = clampf (p (pdP[7]), 0.0f, 1.0f);
    return st;
}

void SpectralOscBase::noteOn (int vi, const VoiceInfo&)
{
    auto* vp = voices.get (vi);
    if (vp == nullptr) return;
    auto& v = *vp;
    if (pi (3)) v.ph = 0.0;
    else { freeSeed = freeSeed * 1664525u + 1013904223u; v.ph = (double) (freeSeed >> 8) / 16777216.0; }   // v29.20 Free: random phase
    v.frameProgress = 0.0;
    v.countdown = 0;
    v.lastK = -1;   // force regeneration with fresh pitch, no crossfade from old note
    v.size[0] = v.size[1] = 0;
    if (auto* b = banks.get (vi)) { b->fresh = true; b->needReset = true; b->resetPhase = pi (3) != 0; }
}

// v66 Custom Mutator, exactly band-limited: the mutated cycle (drawn phase map or drawn transfer curve applied to the
// freshly synthesised table) is a periodic function of the phase, so it is evaluated 4x oversampled, transformed,
// cut at the voice's band limit (and DC) and written back. No per-sample aliasing, whatever the drawn curve looks like.
void SpectralOscBase::applyMutator (DynamicSpectralVoice& v, int bandLimit, int mode, float amt)
{
    const int n = v.size[v.cur];
    if (n <= 0 || mut == nullptr) return;
    const int M = std::min (16384, n * 4);
    if ((int) v.mutScr.size() < M) return;                  // (allocated in init(), never on the audio thread)
    for (int j = 0; j < M; ++j)
    {
        const float ph = (float) j / (float) M;
        float y;
        if (mode == 1)
        {
            const float r = mut->tab.read (ph);
            y = v.readTab (v.cur, (double) (ph + (r - ph) * amt));
        }
        else
        {
            const float x = v.readTab (v.cur, (double) ph);
            const float shaped = mut->tab.read (clampf (x * 0.5f + 0.5f, 0.0f, 1.0f)) * 2.0f - 1.0f;
            y = x + (shaped - x) * amt;
        }
        v.mutScr[(size_t) j] = { y, 0.0f };
    }
    FFT::get (M).perform (v.mutScr.data(), false);
    const int K = std::min ({ bandLimit, n / 2 - 1, M / 2 - 1 });
    auto& spc = v.scratch;                                   // n <= 16384 (the synth's own scratch, free here)
    std::fill (spc.begin(), spc.begin() + n, std::complex<float> (0.0f, 0.0f));
    const float sc = 1.0f / (float) M;
    for (int k = 1; k <= K; ++k) { spc[(size_t) k] = v.mutScr[(size_t) k] * sc; spc[(size_t) (n - k)] = std::conj (spc[(size_t) k]); }
    FFT::get (n).perform (spc.data(), true);
    auto& t = v.tab[(size_t) v.cur];
    for (int j = 0; j < n; ++j) t[(size_t) j] = spc[(size_t) j].real();
    t[(size_t) n] = t[0];
}

static thread_local const SpectralOscBase::StackCall* tlStack = nullptr;

bool SpectralOscBase::processUnisonStack (const Ctx& c, const float* const* in, float* const* out, int lanes, const double* ratio,
                                          const float* g0L, const float* g0R, const float* g1L, const float* g1R, const float* phase0, bool reset)
{
    if (detuneSettings().active()) return false;            // the per-partial detune engine is its own unison
    StackCall sc { std::clamp (lanes, 1, kMaxUnisonVoices), ratio, g0L, g0R, g1L, g1R, phase0, reset };
    tlStack = &sc;
    process (c, in, out);
    tlStack = nullptr;
    return true;
}

void SpectralOscBase::process (const Ctx& c, const float* const* in, float* const* out)
{
    const StackCall* stk = tlStack; tlStack = nullptr;
    auto* vp = voices.get (c.voice);
    if (vp == nullptr) { for (int ch = 0; ch < 2; ++ch) std::fill (out[ch], out[ch] + c.n, 0.0f); return; }
    auto& v = *vp;
    static const int upd[] = { 16, 32, 64, 128, 256 };
    const int U = upd[std::clamp (pi (18), 0, 4)];
    v.xfadeLen = U;
    const float tune = p (0) + p (1) * 0.01f;
    const float l0 = smoothStart (2), l1 = smoothEnd (2), li = (l1 - l0) / (float) c.n;
    float lvl = l0;
    const int playback = frameModeParam >= 0 ? pi (frameModeParam) : 0;
    const double rate = playback != 0 ? 1000.0 / (c.sr * std::max (10.0f, p (frameTimeParam))) : 0.0;
    const float* base = nullptr; const float* basePh = nullptr; float baseGain = 1.0f;
    const int mutMode = mutatorParam >= 0 ? pi (mutatorParam) : 0;
    const float mutAmt = mutatorAmtParam >= 0 ? clampf (p (mutatorAmtParam), 0.0f, 1.0f) : 0.0f;
    const bool mutOn = mutMode > 0 && mutAmt > 0.0f && mut != nullptr;
    // v29.16 per-partial detune engine
    pdet::Settings dset = detuneSettings();
    if (detuneIn >= 0 && pdP[1] >= 0) dset.detune = clampf (SG_IN (detuneIn, 0)[0], 0.0f, 1.0f);   // block-rate (mod input)
    pdet::Bank* bank = dset.active() ? banks.get (c.voice) : nullptr;
    if (bank != nullptr && ! (dset == bank->last)) v.lastK = -1;          // regenerate -> configure below
    float* outR = out[1];
    int fastN = 0;
    bool slowPath = fm.active();                                          // audio-rate FM / PM -> exact per-sample path
    if (bank != nullptr && ! slowPath) for (int i = 0; i < c.n; ++i) if (SG_IN (1, 0)[i] != 0.0f) { slowPath = true; break; }

    for (int i = 0; i < c.n; ++i, lvl += li)
    {
        const float pitch = SG_IN (0, 0)[i] + tune;
        float f = pitchToFreq (pitch);
        if (fm.active()) f = fmFreq (f, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
        if (playback != 0)
        {
            v.frameProgress += rate;
            if (playback == 2 && v.frameProgress >= 1.0) v.frameProgress -= 1.0;
            else v.frameProgress = std::min (v.frameProgress, 1.0);
        }
        if (--v.countdown <= 0)
        {
            v.countdown = U;
            SpectralShape sh;
            sh.tilt = SG_IN (4, 0)[i]; sh.oddEven = p (6); sh.cutoff = clampf (SG_IN (5, 0)[i], 1.0f, 2048.0f);
            sh.resonance = clampf (SG_IN (6, 0)[i], 0.0f, 1.0f); sh.slope = p (9);
            sh.combDensity = p (10); sh.combDepth = clampf (SG_IN (7, 0)[i], 0.0f, 1.0f); sh.combPhase = p (12);
            sh.formantHz = clampf (SG_IN (8, 0)[i], 50.0f, 12000.0f); sh.formantAmt = p (14);
            sh.partialLimit = std::clamp ((int) SG_IN (9, 0)[i], 1, kMaxPartials);
            sh.harmShift = pi (16); sh.phaseSpread = p (17);
            float morph = SG_IN (3, 0)[i];
            if (playback == 1) morph = clampf (morph + (float) v.frameProgress, 0.0f, 1.0f);
            else if (playback == 2) morph = wrap01 (morph + (float) v.frameProgress);
            const int bandLimit = std::clamp ((int) (0.48f * c.sr / std::max (std::abs (f), 1.0f)), 1, kMaxPartials);
            const int K = additiveHeadroom ? std::min (bandLimit, sh.partialLimit) : bandLimit;
            if (! additiveHeadroom) base = getBase (morph, basePh, baseGain);
            const auto revision = baseRevision();
            float wcur[6] {};
            for (int w = 0; w < 2; ++w)
            {
                wcur[w * 2] = warpP[w][0] >= 0 ? (float) pi (warpP[w][0]) : 0.0f;
                wcur[w * 2 + 1] = warpIn[w] >= 0 ? clampf (SG_IN (warpIn[w], 0)[i], 0.0f, 1.0f) : (warpP[w][1] >= 0 ? p (warpP[w][1]) : 0.0f);
            }
            wcur[4] = maskP >= 0 ? p (maskP) : 0.0f;
            const void* maskNow = mask.cur[0];
            bool warpChanged = maskNow != v.lastMask || (const void*) mask.cur[1] != v.lastMap;
            wcur[5] = mutOn ? (float) mutMode + mutAmt * 0.5f : 0.0f;                    // v66 Custom Mutator state
            warpChanged |= wcur[5] != v.lastWarp[5] || (mutOn && (const void*) mut != v.lastMut);
            for (int q = 0; q < 5; ++q) warpChanged |= wcur[q] != v.lastWarp[q];
            if (K != v.lastK || ! (sh == v.lastShape) || morph != v.lastMorph || (! additiveHeadroom && base != v.lastSrc)
                || revision != v.lastSourceRevision || warpChanged)
            {
                if (additiveHeadroom) base = getBase (morph, basePh, baseGain);
                if (base != nullptr)
                {
                    // spectral warps (and the drawn mask) on the source spectrum, then the spectral shape
                    const bool w1 = wcur[0] > 0.5f, w2 = wcur[2] > 0.5f, msk = wcur[4] > 0.0f && mask.cur[0] != nullptr;
                    const float* src = base;
                    const bool disperse = (w1 && (int) wcur[0] == spwarp::PhaseDisperse) || (w2 && (int) wcur[2] == spwarp::PhaseDisperse);
                    if (w1 || w2 || msk)
                    {
                        const int Kw = std::min (kMaxPartials, 2 * K + 2);
                        std::fill (v.wph.begin(), v.wph.begin() + Kw + 1, 0.0f);
                        float* cur = v.wa.data();
                        for (int k = 0; k <= Kw; ++k) cur[k] = base[k];
                        float* nxt = v.wb.data();
                        for (int w = 0; w < 2; ++w)
                            if (wcur[w * 2] > 0.5f)
                            {
                                spwarp::apply ((int) wcur[w * 2], wcur[w * 2 + 1], cur, nxt, v.wph.data(), Kw, v.wscr.data(), mask.cur[1]);
                                std::swap (cur, nxt);
                            }
                        if (msk)
                        {
                            const float lmax = std::log2 ((float) kMaxPartials);
                            for (int k = 1; k <= Kw; ++k)
                                cur[k] *= (1.0f - wcur[4]) + wcur[4] * mask.cur[0]->read (std::log2 ((float) k) / lmax) * 1.5f;
                        }
                        for (int k = Kw + 1; k <= std::min (kMaxPartials, K + 1); ++k) cur[k] = 0.0f;
                        src = cur;
                    }
                    sh.apply (src, K, f, v.amps.data());
                    int renderPartials = K;
                    if (additiveHeadroom)
                        while (renderPartials > 1 && v.amps[(size_t) renderPartials] == 0.0f) --renderPartials;
                    for (int k = 1; k <= renderPartials; ++k)
                    {
                        const int sk = std::max (1, k - sh.harmShift);
                        v.phs[(size_t) k] = (basePh ? basePh[sk] : 0.0f) + sh.phaseSpread * phaseTable[(size_t) k] + (disperse ? v.wph[(size_t) k] : 0.0f);
                    }
                    if (additiveHeadroom)
                    {
                        double energy = 0.0;
                        for (int k = 1; k <= renderPartials; ++k)
                            energy += (double) v.amps[(size_t) k] * v.amps[(size_t) k];
                        if (energy > 0.0)
                            baseGain = std::min (baseGain, (float) (0.9 / std::sqrt (energy)));
                    }
                    v.synth (renderPartials, baseGain, additiveHeadroom ? 1.4f : 0.0f);
                    if (bank != nullptr)
                    {
                        if (! (dset == bank->last) || bank->K == 0 || renderPartials != bank->lastPartials) { bank->configure (dset, renderPartials); bank->lastPartials = renderPartials; }
                        for (int k = 1; k <= pdet::kK; ++k) bank->target[k] = k <= renderPartials ? v.amps[(size_t) k] : 0.0f;
                        if (bank->needReset) { bank->reset (v.phs.data(), bank->resetPhase); bank->needReset = false; }
                    }
                    if (mutOn) applyMutator (v, std::min (bandLimit, kMaxPartials), mutMode, mutAmt);
                    // live spectrum for the editor (first 64 harmonics, normalised)
                    float mx = 1.0e-9f; for (int k = 1; k <= std::min (K, 64); ++k) mx = std::max (mx, v.amps[(size_t) k]);
                    for (int k = 0; k < 64; ++k) uiSpec[k].store (k + 1 <= K ? v.amps[(size_t) k + 1] / mx : 0.0f, std::memory_order_relaxed);
                }
                v.lastK = K; v.lastShape = sh; v.lastMorph = morph; v.lastSrc = additiveHeadroom ? nullptr : base;
                v.lastSourceRevision = revision;
                for (int q = 0; q < 6; ++q) v.lastWarp[q] = wcur[q];
                v.lastMask = maskNow; v.lastMap = mask.cur[1]; v.lastMut = mut;
            }
        }
        const float syn = SG_IN (2, 0)[i];
        const float pm = SG_IN (1, 0)[i];
        if (bank != nullptr && bank->K > 0)
        {
            if (slowPath)
            {
                if (bank->rotLive) bank->toPhases();
                if (i % 32 == 0) bank->stepDrift (dset.drift, 32, c.sr);
                float l, r;
                bank->render (&f, &pm, &syn, v.prevSync, v.phs.data(), v.lastGain, dset.drift, c.sr, 1, &l, &r);
                SG_OUT (0, 0)[i] = l * lvl; outR[i] = r * lvl;
            }
            else
            {   // fast path: collect the pitch, render in sub-blocks of up to 32 samples (no audio-rate PM / FM)
                bank->fb[(size_t) fastN] = f; bank->lv[(size_t) fastN] = lvl; ++fastN;
                if (fastN == 32 || i == c.n - 1)
                {
                    const int s0 = i - fastN + 1;
                    bank->renderFast (bank->fb, &SG_IN (2, 0)[s0], v.prevSync, v.phs.data(), v.lastGain, dset.drift, c.sr, fastN, SG_OUT (0, 0) + s0, outR + s0);
                    for (int q = 0; q < fastN; ++q) { SG_OUT (0, 0)[s0 + q] *= bank->lv[(size_t) q]; outR[s0 + q] *= bank->lv[(size_t) q]; }
                    fastN = 0;
                }
            }
            continue;
        }
        if (syn > 0.0f && v.prevSync <= 0.0f) { v.ph = 0.0; if (stk) for (int k = 0; k < stk->lanes; ++k) lanePh[c.voice][k] = 0.0; }
        v.prevSync = syn;
        if (stk != nullptr)
        {   // v29.20 unison stack: every lane reads the same table at its own pitch and pan
            double* lp = lanePh[std::clamp (c.voice, 0, kMaxVoices - 1)];
            if (stk->reset && i == 0) for (int k = 0; k < stk->lanes; ++k) { lp[k] = v.ph + (double) stk->phase0[k]; lp[k] -= std::floor (lp[k]); }
            const float t = (float) (i + 1) / (float) c.n;
            float aL = 0.0f, aR = 0.0f;
            for (int k = 0; k < stk->lanes; ++k)
            {
                const float y = v.read (lp[k] + (double) pm);
                aL += y * (stk->g0L[k] + (stk->g1L[k] - stk->g0L[k]) * t);
                aR += y * (stk->g0R[k] + (stk->g1R[k] - stk->g0R[k]) * t);
                advancePhase (lp[k], f * stk->ratio[k] / c.sr);
            }
            SG_OUT (0, 0)[i] = aL * lvl; outR[i] = aR * lvl;
            v.ph = lp[0];
            continue;
        }
        SG_OUT (0, 0)[i] = v.read (v.ph + (double) pm) * lvl;          // double-precision phase (the mutator is in the table)
        outR[i] = SG_OUT (0, 0)[i];
        advancePhase (v.ph, f / c.sr);
    }
}

//------------------------------------------------------------------------------
SpectralOscNode::SpectralOscNode (const NodeSpec& s) : SpectralOscBase (s)
{
    for (int i = 0; i < (int) s.params.size(); ++i) if (s.params[(size_t) i].name == "Source") sourceParam = i;
    for (int sh = 0; sh < 5; ++sh)
    {
        auto& a = shapes[(size_t) sh];
        a.assign ((size_t) kMaxPartials + 2, 0.0f);
        for (int k = 1; k <= kMaxPartials; ++k)
        {
            const float fk = (float) k;
            switch (sh)
            {
                case 0: a[(size_t) k] = 1.0f / fk; break;                                   // saw
                case 1: a[(size_t) k] = (k & 1) ? 1.0f / fk : 0.0f; break;                  // square
                case 2: a[(size_t) k] = (k & 1) ? 1.0f / (fk * fk) : 0.0f; break;           // triangle-ish
                case 3: a[(size_t) k] = 1.0f / std::sqrt (fk); break;                       // bright / buzz
                default: a[(size_t) k] = k == 1 ? 1.0f : 0.0f; break;                       // sine
            }
        }
    }
}

const float* SpectralOscNode::getBase (float morph, const float*& phases, float& gain)
{
    if (sourceParam >= 0 && pi (sourceParam) == 1 && drawnCur != nullptr && ! drawnCur->amps.empty())
    {
        phases = drawnCur->phs.data();
        gain = 0.5f;
        return drawnCur->amps.data();
    }
    // The Shape morph bank has exactly 256 addressable frames (0..255).
    const int q = spectralShapeFrame (morph);
    phases = nullptr;
    // computing on the fly is cheap enough: write into a per-thread scratch
    thread_local std::vector<float> scratch;
    thread_local int scratchQ = -1;
    thread_local const SpectralOscNode* scratchOwner = nullptr;
    if (scratch.size() != (size_t) kMaxPartials + 2) scratch.assign ((size_t) kMaxPartials + 2, 0.0f);
    if (scratchQ != q || scratchOwner != this)
    {
        fillShape (q, scratch.data());
        scratchQ = q; scratchOwner = this;
    }
    gain = 0.5f;
    return scratch.data();
}

void SpectralOscNode::fillShape (int frame, float* amps) const noexcept
{
    const float position = float (frame) * 4.0f / float (kSpectralOscMorphFrames - 1);
    const int first = std::min (int (position), 3);
    const float mix = position - float (first);
    const auto& a = shapes[size_t (first)];
    const auto& b = shapes[size_t (first + 1)];
    for (int k = 1; k <= kMaxPartials; ++k) amps[k] = a[size_t (k)] + (b[size_t (k)] - a[size_t (k)]) * mix;
}

void SpectralOscNode::editorPartials (std::vector<float>& amps, std::vector<float>& phases) const
{
    if (sourceParam >= 0 && pi (sourceParam) == 1 && !uiDrawn.amps.empty())
    {
        amps = uiDrawn.amps;
        phases = uiDrawn.phs;
        return;
    }
    amps.assign (kMaxPartials + 2, 0.0f);
    phases.assign (kMaxPartials + 2, 0.0f);
    fillShape (spectralShapeFrame (p (4)), amps.data());
}

void SpectralOscNode::setDrawnPartials (std::vector<float> amps, std::vector<float> phases)
{
    uiCycle.clear();
    publishDrawn (std::move (amps), std::move (phases));
}

void SpectralOscNode::publishDrawn (std::vector<float> amps, std::vector<float> phs)
{
    auto d = std::make_unique<Drawn>();
    d->amps = std::move (amps); d->phs = std::move (phs);
    d->amps.resize ((size_t) kMaxPartials + 2, 0.0f); d->phs.resize ((size_t) kMaxPartials + 2, 0.0f);
    for (int k = 1; k <= kMaxPartials; ++k)
    {
        d->amps[size_t (k)] = clampf (d->amps[size_t (k)], 0.0f, 1.0f);
        const auto angle = d->phs[size_t (k)];
        d->phs[size_t (k)] = std::isfinite (angle) ? std::remainder (angle, kTwoPi) : 0.0f;
    }
    uiDrawn = *d;
    drawn.publish (std::move (d));
}

void SpectralOscNode::setDrawnCycle (const std::vector<float>& cycleIn)
{
    if (cycleIn.size() < 8) return;
    // Both quadratures of harmonic 2048 must sit below the FFT's Nyquist bin.
    constexpr int N = 8192;
    std::vector<std::complex<float>> b ((size_t) N);
    double mean = 0;
    std::vector<float> y ((size_t) N);
    for (int i = 0; i < N; ++i)
    {
        const float x = (float) i / (float) N * (float) cycleIn.size();
        const int i0 = (int) x; const float t = x - (float) i0;
        y[(size_t) i] = cycleIn[(size_t) i0 % cycleIn.size()] * (1.0f - t) + cycleIn[(size_t) (i0 + 1) % cycleIn.size()] * t;
        mean += y[(size_t) i];
    }
    mean /= N;
    for (int i = 0; i < N; ++i) b[(size_t) i] = { (float) (y[(size_t) i] - mean), 0.0f };
    FFT::get (N).perform (b.data(), false);
    std::vector<float> amps ((size_t) kMaxPartials + 2, 0.0f), phs ((size_t) kMaxPartials + 2, 0.0f);
    float mx = 1.0e-9f;
    for (int k = 1; k < N / 2 && k <= kMaxPartials; ++k)
    {
        amps[(size_t) k] = 2.0f * std::abs (b[(size_t) k]) / (float) N;
        phs[(size_t) k] = std::arg (b[(size_t) k]) + kPi * 0.5f;
        mx = std::max (mx, amps[(size_t) k]);
    }
    for (auto& a : amps) a /= mx;                 // loudest harmonic = 1 (like the built-in shapes' fundamental)
    uiCycle = cycleIn;
    publishDrawn (std::move (amps), std::move (phs));
}

void SpectralOscNode::setDrawnHarmonics (const std::vector<float>& levels)
{
    std::vector<float> amps ((size_t) kMaxPartials + 2, 0.0f), phs ((size_t) kMaxPartials + 2, 0.0f);
    float mx = 1.0e-9f;
    for (size_t k = 0; k < levels.size() && k + 1 <= (size_t) kMaxPartials; ++k) { amps[k + 1] = std::max (0.0f, levels[k]); mx = std::max (mx, amps[k + 1]); }
    for (auto& a : amps) a /= mx;
    setDrawnPartials (std::move (amps), std::move (phs));
}

void SpectralOscNode::saveExtra (ExtraData& d) const
{
    mask.save (d, "specmask");
    if (! uiCycle.empty()) d.arrays["drawnCycle"] = uiCycle;
    if (!uiDrawn.amps.empty()) { d.arrays["drawnAmps"] = uiDrawn.amps; d.arrays["drawnPhases"] = uiDrawn.phs; }
}

void SpectralOscNode::loadExtra (const ExtraData& d)
{
    mask.load (d, "specmask");
    publishMutator();
    if (const auto amps = d.arrays.find ("drawnAmps"), phases = d.arrays.find ("drawnPhases");
        amps != d.arrays.end() && phases != d.arrays.end())
    {
        setDrawnPartials (amps->second, phases->second);
        if (const auto cycle = d.arrays.find ("drawnCycle"); cycle != d.arrays.end()) uiCycle = cycle->second;
    }
    else if (auto it = d.arrays.find ("drawnCycle"); it != d.arrays.end() && it->second.size() >= 8) setDrawnCycle (it->second);
}

//------------------------------------------------------------------------------
AdditiveNode::AdditiveNode (const NodeSpec& s) : SpectralOscBase (s)
{
    additiveHeadroom = true;
    (void) FFT::get (16384);
    for (auto& frame : uiFrames)
    {
        frame.amps.resize ((size_t) kMaxPartials + 2);
        frame.phases.resize ((size_t) kMaxPartials + 2);
    }
    for (int k = 1; k <= 64; ++k) uiFrames[0].amps[(size_t) k] = 1.0f / (float) k;
    for (int k = 1; k <= 63; k += 2) uiFrames[1].amps[(size_t) k] = 1.0f / (float) k;
    publishPartials();
}

void AdditiveNode::setPartials (int set, const std::vector<float>& amps, const std::vector<float>& phases)
{
    if (set < 0 || set >= frameCount()) return;
    auto& frame = uiFrames[(size_t) set];
    frame.amps = amps;
    frame.phases = phases;
    frame.amps.resize ((size_t) kMaxPartials + 2);
    frame.phases.resize ((size_t) kMaxPartials + 2);
    publishPartials();
}

static float morphPhase (float a, float b, float t, float phasePeriod) noexcept
{
    float d = b - a;
    if (d > 0.5f * phasePeriod) d -= phasePeriod;
    else if (d < -0.5f * phasePeriod) d += phasePeriod;
    return a + d * t;
}

float AdditiveNode::framePosition (int set) const noexcept
{
    return set == 0 ? 0.0f : set == 1 ? 1.0f : (float) (set - 1) / (float) (frameCount() - 1);
}

int AdditiveNode::nearestFrame (float position) const noexcept
{
    const int last = frameCount() - 1;
    const int i = (int) std::lround (clampf (position, 0.0f, 1.0f) * (float) last);
    return i == last ? 1 : i == 0 ? 0 : i + 1;
}

int AdditiveNode::insertFrame()
{
    if (frameCount() >= maxFrames) return -1;
    auto frame = uiFrames[frameCount() == 2 ? 0u : uiFrames.size() - 1];
    const auto& end = uiFrames[1];
    for (int k = 1; k <= kMaxPartials; ++k)
    {
        const auto index = (size_t) k;
        const auto a = frame.amps[index], b = end.amps[index];
        frame.amps[index] = 0.5f * (a + b);
        const float phase = a <= 0.0f ? end.phases[index]
            : b <= 0.0f ? frame.phases[index] : morphPhase (frame.phases[index], end.phases[index], 0.5f, 1.0f);
        frame.phases[index] = phase - std::floor (phase);
    }
    uiFrames.push_back (std::move (frame));
    publishPartials();
    return frameCount() - 1;
}

void AdditiveNode::removeFrame (int set)
{
    if (set < 2 || set >= frameCount()) return;
    uiFrames.erase (uiFrames.begin() + set);
    publishPartials();
}

void AdditiveNode::publishPartials()
{
    auto ps = std::make_unique<PartialSet>();
    ps->frames = uiFrames;
    for (auto& frame : ps->frames)
        for (int k = 1; k <= kMaxPartials; ++k)
        {
            auto& a = frame.amps[(size_t) k];
            auto& ph = frame.phases[(size_t) k];
            a = std::isfinite (a) ? clampf (a, 0.0f, 1.0f) : 0.0f;
            ph = std::isfinite (ph) ? (ph - std::floor (ph)) * kTwoPi : 0.0f;
        }
    ps->revision = (unsigned int) ++version;
    partials.publish (std::move (ps));
}

void AdditiveNode::beginBlock (const GlobalInfo&)
{
    current = partials.acquire();
    beginSpectralBlock();
}

const float* AdditiveNode::getBase (float morph, const float*& phases, float& gain)
{
    if (current == nullptr) { phases = nullptr; return nullptr; }
    const auto& frames = current->frames;
    const int last = (int) frames.size() - 1;
    const float position = clampf (morph, 0.0f, 1.0f) * (float) last;
    const int low = std::min ((int) position, last);
    const float t = position - (float) low;
    const auto index = [last] (int i) -> size_t { return (size_t) (i == last ? 1 : i == 0 ? 0 : i + 1); };
    const auto& a = frames[index (low)];
    gain = 0.5f;
    if (t == 0.0f) { phases = a.phases.data(); return a.amps.data(); }
    const auto& b = frames[index (low + 1)];
    thread_local std::array<float, kMaxPartials + 2> amps {}, phs {};
    for (int k = 1; k <= kMaxPartials; ++k)
    {
        const auto i = (size_t) k;
        amps[i] = lerpf (a.amps[i], b.amps[i], t);
        phs[i] = a.amps[i] <= 0.0f ? b.phases[i] : b.amps[i] <= 0.0f ? a.phases[i]
            : morphPhase (a.phases[i], b.phases[i], t, kTwoPi);
    }
    phases = phs.data();
    return amps.data();
}

void AdditiveNode::saveExtra (ExtraData& d) const
{
    mask.save (d, "specmask");
    d.arrays["ampsA"] = uiFrames[0].amps; d.arrays["ampsB"] = uiFrames[1].amps;
    d.arrays["phsA"]  = uiFrames[0].phases; d.arrays["phsB"] = uiFrames[1].phases;
    for (size_t i = 2; i < uiFrames.size(); ++i)
    {
        const auto suffix = std::to_string (i);
        d.arrays["ampsFrame" + suffix] = uiFrames[i].amps;
        d.arrays["phsFrame" + suffix] = uiFrames[i].phases;
    }
}

void AdditiveNode::loadExtra (const ExtraData& d)
{
    mask.load (d, "specmask");
    publishMutator();
    const auto get = [&] (const std::string& key, std::vector<float>& dst)
    {
        if (auto it = d.arrays.find (key); it != d.arrays.end()) dst = it->second;
        dst.resize ((size_t) kMaxPartials + 2, 0.0f);
    };
    uiFrames.resize (2);
    get ("ampsA", uiFrames[0].amps); get ("ampsB", uiFrames[1].amps);
    get ("phsA", uiFrames[0].phases); get ("phsB", uiFrames[1].phases);
    for (int i = 2; i < maxFrames; ++i)
    {
        const auto suffix = std::to_string (i);
        const auto ampsKey = "ampsFrame" + suffix;
        if (d.arrays.find (ampsKey) == d.arrays.end()) break;
        auto& frame = uiFrames.emplace_back();
        get (ampsKey, frame.amps);
        get ("phsFrame" + suffix, frame.phases);
    }
    publishPartials();
}

//==============================================================================
// Wavetable oscillator
// params: 0 Tune 1 Fine 2 Level 3 Phase(Reset/Random) 4 Table 5 Position 6 Warp Mode 7 Warp 8 Unison 9 Detune 10 Stereo 11 Unison Blend
WavetableNode::WavetableNode (const NodeSpec& s) : Node (s)
{
    fm.bind (s);
    remap.ui[0].pts = { { 0.0f, 0.0f, 0.0f }, { 0.25f, 0.6f, 0.0f }, { 0.5f, 0.5f, 0.0f }, { 0.75f, 0.4f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
    remap.publish (0);
}

void WavetableNode::prepare (float s)
{
    Node::prepare (s);
    (void) builtinWaveBanks();   // build on the message thread
}

void WavetableNode::beginBlock (const GlobalInfo&)
{
    userBank = user.acquire();
    remap.acquireAll();
    const int t = pi (4);
    const auto& b = builtinWaveBanks();
    if (t >= (int) b.size() && userBank != nullptr && userBank->numFrames() > 0) active = userBank;
    else active = b[(size_t) std::clamp (t, 0, (int) b.size() - 1)].get();
}

void WavetableNode::noteOn (int v, const VoiceInfo&)
{
    auto& s = st[v];
    const double start = numParams() > kStartPhase ? (double) p (kStartPhase) : 0.0;   // v42: start phase (Rapid-style)
    // v29.20: Unison Phase Reset = the same start every note (lane 0 at Start Phase, the others at fixed offsets from it;
    // they used to get new random offsets, so Reset and Random sounded alike with Unison > 1); Random = random phases
    static const float fixedOff[8] = { 0.0f, 0.618f, 0.236f, 0.854f, 0.472f, 0.09f, 0.708f, 0.326f };
    for (int u = 0; u < 8; ++u) s.ph[u] = pi (3) == 1 ? rng.next01() : wrap01 ((float) (start + fixedOff[u]));
    s.scan = 0.0;
    for (int u = 0; u < 8; ++u) { s.fb[u] = 0.0f; s.chaos[u] = 0.0f; }
}

void WavetableNode::setUserTable (const std::vector<std::vector<float>>& frames, const std::string& name)
{
    uiFrames = frames; uiName = name;
    if (frames.empty()) return;
    auto b = WaveBank::fromWaveforms (frames, name);
    user.publish (std::move (b));
}

void WavetableNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& s = st[c.voice];
    const WaveBank* bank = active;
    if (bank == nullptr || bank->numFrames() == 0)
    {
        for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f);
        return;
    }
    const float tune = p (0) + p (1) * 0.01f;
    const float lvl = p (2);
    const int mode = pi (6);
    const int unisonCount = std::clamp (pi (8), 1, 8);
    const float stereo = p (10), blend = p (11);
    const int F = bank->numFrames();
    // v42: insert ratio, frame fade (0 = hard steps .. 1 = smooth morph), automatic scan (wavetable envelope /
    //      Icarus-style resynthesis playback: the frames play over Scan Time, independent of pitch)
    const bool v42 = numParams() > kScanTime;
    const float ratio = v42 ? p (kRatio) : 2.0f, fade = v42 ? p (kFade) : 1.0f;
    const int scanMode = v42 ? pi (kScan) : 0;
    const double scanStep = v42 ? 1.0 / std::max (1.0, (double) p (kScanTime) * 0.001 * c.sr) : 0.0;
    const float driftCoef = 1.0f - std::exp (-1.0f / (0.35f * c.sr)), chaosCoef = 1.0f - std::exp (-1.0f / (0.0015f * c.sr));
    for (int i = 0; i < c.n; ++i)
    {
        const float syn = SG_IN (2, 0)[i];
        if (syn > 0.0f && s.prevSync <= 0.0f) for (auto& ph : s.ph) ph = 0.0;
        s.prevSync = syn;
        float baseF = pitchToFreq (SG_IN (0, 0)[i] + tune);
        if (fm.active()) baseF = fmFreq (baseF, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
        float scanV = 0.0f;
        if (scanMode != 0)
        {
            const double t = s.scan;
            scanV = scanMode == 1 ? (float) std::min (1.0, t) : scanMode == 2 ? (float) (t - std::floor (t))
                                  : (float) (1.0 - std::abs (1.0 - 2.0 * (t * 0.5 - std::floor (t * 0.5))));
            s.scan += scanStep;
        }
        const float pos = clampf (SG_IN (3, 0)[i] + scanV, 0.0f, 1.0f) * (float) (F - 1);
        const int f0 = std::min ((int) pos, F - 1), f1 = std::min (f0 + 1, F - 1);
        float ft = pos - (float) f0;
        if (fade < 0.999f) ft = clampf ((ft - 0.5f) / std::max (0.001f, fade) + 0.5f, 0.0f, 1.0f);   // Icarus-style wave fade
        const float warp = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
        const float det = clampf (SG_IN (5, 0)[i], 0.0f, 1.0f);
        const float pm = SG_IN (1, 0)[i];
        float l = 0, r = 0;
        for (int u = 0; u < unisonCount; ++u)
        {
            const float spreadPos = unisonCount == 1 ? 0.0f : ((float) u / (float) (unisonCount - 1)) * 2.0f - 1.0f;
            float fu = baseF * std::exp2 (spreadPos * det * det * 0.5f / 12.0f * 4.0f);
            if (mode == 20)                                                    // organic drift: slow random pitch wander
            {
                if (std::abs (s.drift[u] - s.driftTo[u]) < 0.02f || s.rng.next01() < 0.00002f) s.driftTo[u] = s.rng.nextBi();
                s.drift[u] += (s.driftTo[u] - s.drift[u]) * driftCoef;
                fu *= std::exp2 (warp * 0.35f * s.drift[u] / 12.0f);
            }
            // mip level for the fastest part of the warped cycle (keeps warps band-limited)
            const float speed = mode == 3 ? 1.0f + warp * 7.0f : mode == 7 ? 1.0f / (1.0f - 0.98f * warp)
                              : (mode == 8 || mode == 9) ? std::exp2 (warp * 3.0f) : mode == 11 ? 1.0f + 3.0f * warp : mode == 12 ? 1.0f + warp * 3.0f
                              : (mode == 13 || mode == 14) ? 1.0f + warp * 7.0f : mode == 15 ? 1.0f + warp : mode == 16 ? 1.0f + warp * 3.0f
                              : mode == 17 ? 1.0f + warp * 0.35f * kTwoPi * ratio : 1.0f;
            const float effF = std::abs (fu * speed);
            float wR = 0.0f;
            const int lev = bank->frames[(size_t) f0].levelForXF (effF, c.sr, wR);      // v65: smooth level crossfade
            // double-precision phase; a warp bends it (warps are deliberate phase distortion, float is enough there)
            double phd = s.ph[u] + (double) pm;
            if (mode == 16) phd += (double) (warp * 0.3f * s.fb[u]);              // feedback PM: the wave modulates its own phase
            if (mode == 19)                                                        // chaos phase: random pitch and phase jitter
            {
                s.chaos[u] += (s.rng.nextBi() - s.chaos[u]) * chaosCoef;
                phd += (double) (warp * 0.15f * s.chaos[u]);
                fu *= 1.0f + warp * 0.08f * s.chaos[u];
            }
            float wg = 1.0f;
            if (mode != 0) phd = (double) wtwarp::phase (mode, wrap01 ((float) (phd - std::floor (phd))), warp, remap.cur[0], wg, ratio);
            const auto& FA = bank->frames[(size_t) f0]; const auto& FB = bank->frames[(size_t) f1];
            const int la = std::min (lev, FA.numLevels() - 1), lb = std::min (lev, FB.numLevels() - 1);
            float a, b;
            if (FA.sizeOf (la) == FB.sizeOf (lb))
            {
                // both frames at one position: compute the sinc coefficients once
                const int n = FA.sizeOf (la);
                hq::Coeffs k; k.set ((phd - std::floor (phd)) * (double) n);
                a = k.apply (FA.dataOf (la), n - 1); b = k.apply (FB.dataOf (lb), n - 1);
            }
            else { a = FA.read (phd, la); b = FB.read (phd, lb); }
            if (wR > 0.0f && la > 0 && lb > 0 && la == lev && lb == lev)
            {   // v65: blend toward the next richer level (brightness follows the pitch without steps)
                const float a2 = FA.read (phd, la - 1), b2 = FB.read (phd, lb - 1);
                a += (a2 - a) * wR; b += (b2 - b) * wR;
            }
            float y = (a + (b - a) * ft) * wg;
            if (mode == 16) s.fb[u] = 0.5f * (s.fb[u] + y);
            else if (mode == 21 && warp > 0.0f)                                    // tube: warm asymmetric saturation
            {
                const float d = 1.0f + warp * 8.0f, bias = 0.25f * warp;
                y = (std::tanh (d * y + bias) - std::tanh (bias)) / std::tanh (d);
            }
            else if (mode == 22) y = y * (1.0f - 0.5f * warp) + warp * 0.5f * s.rng.nextBi();   // noise blend
            const float g = (unisonCount == 1) ? 1.0f : (std::abs (spreadPos) < 0.34f ? 1.0f : blend) / std::sqrt ((float) unisonCount) * 1.6f;
            y *= g;
            const float pan = spreadPos * stereo;
            l += y * (1.0f - pan); r += y * (1.0f + pan);
            advancePhase (s.ph[u], fu / c.sr);
        }
        SG_OUT (0, 0)[i] = l * 0.5f * lvl * 1.4f; SG_OUT (0, 1)[i] = r * 0.5f * lvl * 1.4f;
    }
}

void WavetableNode::saveExtra (ExtraData& d) const
{
    remap.save (d, "wtremap");
    if (uiFrames.empty()) return;
    std::vector<float> flat;
    for (auto& f : uiFrames) { flat.push_back ((float) f.size()); flat.insert (flat.end(), f.begin(), f.end()); }
    d.arrays["frames"] = std::move (flat);
    d.strings["tableName"] = uiName;
}

void WavetableNode::loadExtra (const ExtraData& d)
{
    remap.load (d, "wtremap");
    auto it = d.arrays.find ("frames");
    if (it == d.arrays.end()) return;
    std::vector<std::vector<float>> frames;
    const auto& flat = it->second;
    size_t i = 0;
    while (i < flat.size())
    {
        const size_t n = (size_t) flat[i++];
        if (n == 0 || i + n > flat.size()) break;
        frames.emplace_back (flat.begin() + (long) i, flat.begin() + (long) (i + n));
        i += n;
    }
    auto nm = d.strings.find ("tableName");
    setUserTable (frames, nm != d.strings.end() ? nm->second : "User");
}

//==============================================================================
void registerSpectralModules (Registry& r)
{
    { auto s = mk ("spectral_osc", "Spectral Osc", Category::Spectral,
                   "Resynthesizes up to 2048 harmonic partials per voice. Shape morphs Saw > Square > Triangle > Buzz > Sine; "
                   "tilt, resonant spectral cutoff, comb, formant, odd/even, partial limit and harmonic shift are applied in the "
                   "spectral domain and re-rendered band-limited via inverse FFT.");
      spectralParams (s, false);
      s.params.push_back (choice ("Source", { "Shape", "Drawn" }));      // v16.13: draw the wave / harmonics on the editor's display
      s.params.push_back (choice ("Mutator", { "Off", "Custom Phase", "Custom Shape" }));   // v66: drawn custom mutator
      s.params.push_back (prm ("Mutator Amt", 0, 1, 0.5f));
      detuneParams (s, false);
      s.editor = "osc";
      reg<SpectralOscNode> (r, s); }
    { auto s = mk ("additive", "Additive", Category::Spectral,
                   "Additive oscillator with up to 2048 band-limited partials and editable harmonic frames between A and B. "
                   "Morph scans the frames and interpolates amplitude and phase. Output headroom follows the audible spectrum.");
      spectralParams (s, true);
      s.params.push_back (choice ("Frame Playback", { "Manual", "One Shot", "Loop" }));
      s.params.push_back (prm ("Frame Time", 10, 10000, 1000, "ms", 0.35f));
      detuneParams (s, true);
      s.editor = "partials";
      reg<AdditiveNode> (r, s); }
    { auto s = mk ("morph_engine", "Morph Engine", Category::Spectral,
                   "v29.17 Alchemy + Morphine style morphing additive engine, without their limits: any number of sources (waveforms or "
                   "resynthesised audio: right-click > Add source), each a timeline of up to 1024 partials plus 32 noise bands, placed "
                   "anywhere on a 2D morph plane. Timbre, Frequency and Noise each have their own XY position (Link = all follow Timbre); "
                   "frequencies morph by gliding each partial (geometric mean of the ratios) instead of cross-fading. Every source plays "
                   "its own timeline (One Shot / Loop / Freeze; absolute or common length). Detune Voices .. Width: spectral detune / "
                   "additive unison per partial.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f),
                   prm ("Timbre X", -1, 1, 0), prm ("Timbre Y", -1, 1, 0), choice ("Link", { "Separate", "Linked" }, 1),
                   prm ("Freq X", -1, 1, 0), prm ("Freq Y", -1, 1, 0), prm ("Noise X", -1, 1, 0), prm ("Noise Y", -1, 1, 0),
                   prm ("Sharpness", 0, 1, 0.3f), choice ("Playback", { "One Shot", "Loop", "Freeze" }, 1), prm ("Speed", 0, 4, 1),
                   prm ("Position", 0, 1, 0), choice ("Time Mode", { "Absolute", "Common Length", "Align Attacks" }, 0), prm ("Noise Level", 0, 2, 1),
                   prmInt ("Partials", 1, 1024, 1024),
                   prmInt ("Detune Voices", 1, 8, 1), prm ("Spectral Detune", 0, 1, 0), prm ("Randomness", 0, 1, 0.35f), prm ("Beat Lock", 0, 1, 0),
                   prm ("Detune Tilt", -1, 1, 0), prm ("Drift", 0, 1, 0), prm ("Stretch", -1, 1, 0), prm ("Width", 0, 1, 0),
                   // v29.18 per-partial modulation field
                   prm ("Field Amount", 0, 1, 0), prm ("Field Attack", 0, 4, 0, "s", 0.4f), prm ("Attack Tilt", -1, 1, 0), prm ("Field Decay", 0.02f, 30, 2, "s", 0.3f),
                   prm ("Decay Tilt", -1, 1, 0), prm ("Field Sustain", 0, 1, 1), prm ("Field Rate", 0.02f, 20, 1, "Hz", 0.4f), prm ("Rate Spread", 0, 1, 0),
                   prm ("Phase Spread", 0, 1, 0), prm ("Field Amp LFO", 0, 1, 0), prm ("Field Pitch LFO", 0, 100, 0, "ct"), prm ("Field Odd/Even", -1, 1, 0),
                   prm ("Field Focus", 1, 1024, 1, "harm", 0.25f), prm ("Field Width", 0.1f, 10, 10, "oct") };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Timbre X", SigType::Mod, 3), pin ("Timbre Y", SigType::Mod, 4),
                pin ("Freq X", SigType::Mod, 6), pin ("Freq Y", SigType::Mod, 7), pin ("Position", SigType::Mod, 13) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<MorphEngineNode> (r, s); }
    { auto s = mk ("wavetable", "Wavetable", Category::Spectral,
                   "Mip-mapped wavetable engine with frame morphing, 22 warp / insert modes, 8-voice unison and stereo spread. "
                   "Warps: Bend, Sync, Mirror, Squeeze, Quantize, PWM, Asym, Flip, drawn Remap, Fold; Rapid-style inserts: Sync Bend, Formant "
                   "(tapered sync), Phase Double, Feedback PM, PM Sine and Ring Sine (Ratio), Chaos Phase, Organic Drift, Tube, Noise. "
                   "Fade sets hard steps (0) to smooth morphing (1) between frames; Scan plays the frames over Scan Time (One Shot, Loop, "
                   "Ping-Pong) - drop any sample on it for Icarus-style resynthesis: pitch-synchronous single-cycle frames that replay the "
                   "sound at any pitch and any speed. Start Phase sets the note-on phase.");
      auto names = builtinWaveBankNames(); names.push_back ("User");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f), choice ("Unison Phase", { "Reset", "Random" }, 1),
                   choice ("Table", names), prm ("Position", 0, 1, 0), choice ("Warp Mode", wtwarp::names()),
                   prm ("Warp", 0, 1, 0), prmInt ("Unison", 1, 8, 1), prm ("Detune", 0, 1, 0.25f), prm ("Stereo", 0, 1, 0.7f), prm ("Unison Blend", 0, 1, 0.8f) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("PM", SigType::Audio), pin ("Sync", SigType::Gate),
                pin ("Position", SigType::Mod, 5), pin ("Warp", SigType::Mod, 7), pin ("Detune", SigType::Mod, 9) };
      s.outs = { pout ("Out", SigType::Audio) };
      addFMPort (s);
      // v42 (after the FM params so their indices stay): Rapid / Icarus / Avenger style controls
      s.params.push_back (prm ("Ratio", 0.5f, 16, 2, "x", 0.5f));             // PM Sine / Ring Sine modulator ratio
      s.params.push_back (prm ("Start Phase", 0, 1, 0));                      // phase at note-on (Unison Phase = Reset)
      s.params.push_back (prm ("Fade", 0, 1, 1));                             // 0 = hard frame steps, 1 = smooth morph
      s.params.push_back (choice ("Scan", { "Off", "One Shot", "Loop", "Ping-Pong" }));
      s.params.push_back (prm ("Scan Time", 10, 60000, 2000, "ms", 0.3f));
      s.editor = "wavetable";
      reg<WavetableNode> (r, s); }
}

} // namespace sg

// v29.22.2: the Morph Engine implementation is compiled here (no separate .cpp in the project)
#include "SGMorphEngineImpl.h"
