// =============================================================================
//  Spectra Grid - oscillators (virtual analog, phase distortion, FM, physical)
// =============================================================================
#include "SGSpectralSync.h"
#include "SGNode.h"
#include "SGOscTools.h"
#include "SGBandLimited.h"
#include "SGCurve.h"
#include "SGBeyondPhysics.h"
#include "SGTrueBlackBox.h"
#include "SGInstrumentModels.h"
#include <thread>
#include <condition_variable>
#include <mutex>
#include <atomic>
#include <chrono>
#include <type_traits>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

template <class S>
struct VNode : Node { using Node::Node; S st[kMaxVoices] {}; };

static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

// common oscillator ports: 0 Pitch, 1 PM, 2 Sync ; params: 0 Tune, 1 Fine, 2 Level, 3 Phase Reset
static void oscCommon (NodeSpec& s)
{
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("PM", SigType::Audio), pin ("Sync", SigType::Gate) };
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.8f), choice ("Note Reset", { "Free", "Reset" }, 1) };
    s.outs = { pout ("Out", SigType::Audio) };
}

// v29.15 alias-free phase modulation: sin() of the (phase-modulated) phase treated as a nonlinearity of the phase
// signal and band-limited by second-order antiderivative anti-aliasing (F1 = -cos, F2 = -sin, exact). Works for any
// modulator (no spectrum needed). One sample of delay. State: the last two phases (kept within one turn of each other).
struct PMAdaa
{
    double t1 = 0.0, t2 = 0.0; int primed = 0;
    void reset() { primed = 0; }
    // theta: the new total phase in radians (any value; continuity is taken from its difference to the last one)
    double step (double theta) noexcept
    {
        if (primed < 2) { t2 = t1; t1 = theta; ++primed; return std::sin (theta); }
        // keep the three phases close: shift the history by whole turns towards theta
        const double k = std::round ((t1 - theta) / 6.283185307179586);
        if (k != 0.0) { t1 -= k * 6.283185307179586; t2 -= k * 6.283185307179586; }
        const double a = theta, b = t1, c = t2;
        auto D = [] (double x, double y) { const double d = x - y; return std::abs (d) < 1e-5 ? -std::cos (0.5 * (x + y)) : (std::sin (y) - std::sin (x)) / d; };
        double out;
        if (std::abs (a - c) < 1e-5) { const double m = 0.5 * (a + c), d = m - b; out = std::abs (d) < 1e-5 ? std::sin (0.5 * (m + b)) : (std::cos (b) - std::cos (m)) / d; }
        else out = 2.0 / (a - c) * (D (a, b) - D (b, c));
        t2 = t1; t1 = theta;
        return out;
    }
};
struct OscState { PMAdaa aa; double unwrap = 0.0; double ph = 0; float prevSync = 0; float tri = 0; float rnd = 0; bool syncOn = false; int syncIdle = 0; double pend = 0;
                  double lane[kMaxUnisonVoices] {}; };                // v30: fast unison lanes

// Four-times oversampled folded-sine oscillator. The half-band stages keep the
// bright fold settings usable without putting a large nonlinear kernel at base rate.
struct FoldOscState
{
    double ph = 0.0;
    float prevSync = 0.0f, dcIn = 0.0f, dc = 0.0f;
    Decimator2x decim2, decim4a, decim4b, decim4;
    BlepBuffer blep2, blep4;                 // v27: minBLEP for sync jumps at the oversampled rate
};

struct WavefolderOscNode : VNode<FoldOscState>, DrawnSource
{
    using VNode::VNode;
    FMSlot fm;
    explicit WavefolderOscNode (const NodeSpec& sp) : VNode (sp) { fm.bind (sp); bindDrawn (*this); }
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "foldDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "foldDrawn"); }
    void prepare (float sampleRate) override
    {
        Node::prepare (sampleRate);
        for (auto& v : st) { v.ph = 0.0; v.prevSync = v.dcIn = v.dc = 0.0f; v.decim2.reset(); v.decim4a.reset(); v.decim4b.reset(); v.decim4.reset(); v.blep2.reset(); v.blep4.reset(); }
    }
    void noteOn (int v, const VoiceInfo&) override { if (pi (3)) st[v].ph = 0.0; }
    static float fold (float dry, float amount, float symmetry, float bias, float mix) noexcept
    {
        float x = dry * amount + symmetry;
        x = std::fmod (x + 1.0f, 4.0f);
        if (x < 0.0f) x += 4.0f;
        const float wet = 1.0f - std::abs (x - 2.0f) + bias * 0.5f;
        return dry + (wet - dry) * mix;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[std::clamp (c.voice, 0, kMaxVoices - 1)];
        const float tune = p (0) + p (1) * 0.01f;
        const float level0 = smoothStart (2), levelStep = (smoothEnd (2) - level0) / (float) std::max (1, c.n);
        const bool dr = useDrawn();
        float level = level0;
        for (int i = 0; i < c.n; ++i, level += levelStep)
        {
            float hz = pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fm.active()) hz = fmFreq (hz, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
            hz = std::clamp (hz, -0.45f * c.sr, 0.45f * c.sr);
            const double inc = std::clamp ((double) hz / (double) c.sr, -0.48, 0.48);
            // v27 hard sync: the edge resets the phase at its exact sub-sample time inside this sample's span (sub-samples
            // before it keep the old phase), and the jump it makes is band-limited with a minBLEP at the oversampled rate
            const float sync = SG_IN (2, 0)[i];
            double ev = -1.0;
            if (sync > 0.0f && s.prevSync <= 0.0f) ev = std::clamp ((double) -s.prevSync / ((double) sync - (double) s.prevSync), 0.0, 0.999);
            s.prevSync = sync;
            const double pmv = (double) SG_IN (1, 0)[i];
            const float foldAmt = std::clamp (SG_IN (3, 0)[i], 1.0f, 16.0f);
            const float symmetry = std::clamp (SG_IN (4, 0)[i], -1.0f, 1.0f);
            const float bias = std::clamp (SG_IN (5, 0)[i], -1.0f, 1.0f);
            const float mix = std::clamp (SG_IN (6, 0)[i], 0.0f, 1.0f);
            const double ph0 = s.ph;
            auto dryAt = [&] (double ph) { return dr ? drawn.read (ph, (double) hz, (double) c.sr) : (float) std::sin (ph * 6.2831853071795864769); };
            auto foldAt = [&] (double t) { const double ph = (ev >= 0.0 && t >= ev) ? (t - ev) * inc + pmv : ph0 + t * inc + pmv;
                                           return fold (dryAt (ph), foldAmt, symmetry, bias, mix); };
            const float jump = ev >= 0.0 ? fold (dryAt (pmv), foldAmt, symmetry, bias, mix) - fold (dryAt (ph0 + ev * inc + pmv), foldAmt, symmetry, bias, mix) : 0.0f;
            float raw = 0.0f;
            if (pi (8) == 0)
            {
                static const double ts[2] = { 0.125, 0.625 };
                float xs[2]; bool added = false;
                for (int k = 0; k < 2; ++k)
                {
                    if (ev >= 0.0 && ! added && ts[k] >= ev) { s.blep2.addStep (jump, (ts[k] - ev) * 2.0); added = true; }
                    xs[k] = s.blep2.process (foldAt (ts[k]));
                }
                if (ev >= 0.0 && ! added) s.blep2.addStep (jump, (1.0 + ts[0] - ev) * 2.0);
                raw = s.decim2.process (xs[0], xs[1]);
            }
            else
            {
                static const double ts[4] = { 0.125, 0.375, 0.625, 0.875 };
                float xs[4]; bool added = false;
                for (int k = 0; k < 4; ++k)
                {
                    if (ev >= 0.0 && ! added && ts[k] >= ev) { s.blep4.addStep (jump, (ts[k] - ev) * 4.0); added = true; }
                    xs[k] = s.blep4.process (foldAt (ts[k]));
                }
                if (ev >= 0.0 && ! added) s.blep4.addStep (jump, (1.0 + ts[0] - ev) * 4.0);
                raw = s.decim4.process (s.decim4a.process (xs[0], xs[1]), s.decim4b.process (xs[2], xs[3]));
            }
            const float hp = raw - s.dcIn + 0.995f * s.dc;
            s.dcIn = raw; s.dc = hp;
            SG_OUT (0, 0)[i] = hp * level;
            s.ph = ev >= 0.0 ? (1.0 - ev) * inc : s.ph + inc;
            s.ph -= std::floor (s.ph);
        }
        copyToRight (out, 0, c.n);
    }
};

struct BasicOscNode : VNode<OscState>, DrawnWaveTarget
{
    struct UserWave
    {
        struct Level { int partials = 1; std::vector<float> data; };
        std::vector<Level> levels;
    };
    explicit BasicOscNode (const NodeSpec& sp) : VNode (sp)
    {
        fm.bind (sp);
        for (int i = 0; i < numParams(); ++i)
        {
            if (spec.params[(size_t) i].name == "Wave Source") sourceParam = i;
            if (spec.params[(size_t) i].name == "Sync Mode") syncModeParam = i;
            if (spec.params[(size_t) i].name == "PM Anti-alias") pmAaParam = i;
        }
    }
    // v29.14 alias-free spectral sync (SGSpectralSync.h): per-voice state, allocated on the UI thread
    int syncModeParam = -1, pmAaParam = -1;
    VoiceSlots<ssync::Voice> syncSlots;
    void prepare (float s) override { Node::prepare (s); if (syncModeParam >= 0) syncSlots.ensure (std::max (1, voiceReserve), [] (ssync::Voice&, int) {}); }
    void reserveVoices (int n) override { if (syncModeParam >= 0) syncSlots.ensure (n, [] (ssync::Voice&, int) {}); }
    float followerCycle[ssync::kTab] {};
    // one free-running cycle of this oscillator (its own naive waveform / drawn wave) for the spectral sync
    uint32_t followerId (double w) const noexcept
    {
        return (uint32_t) wave * 2654435761u ^ (uint32_t) std::lround (w * 256.0) * 40503u ^ (uint32_t) (uintptr_t) (usesDrawn() ? userWaveCur : nullptr);
    }
    void refreshFollower (ssync::Voice& v, double w)
    {
        for (int i = 0; i < ssync::kTab; ++i) followerCycle[i] = (float) naive ((double) i / ssync::kTab, w, 20.0);
        v.setFollower (followerCycle);
    }
    FMSlot fm;
    int wave = 0;   // 0 sine, 1 saw, 2 pulse, 3 triangle
    int sourceParam = -1;
    RTObject<UserWave> userWave;
    UserWave* userWaveCur = nullptr;
    std::vector<float> uiCycle;
    void beginBlock (const GlobalInfo&) override { userWaveCur = userWave.acquire(); }
    void collectGarbage() override { userWave.collect(); }
    void setDrawnCycle (const std::vector<float>& cycle) override
    {
        if (cycle.size() < 8) return;
        constexpr int N = 4096;
        std::vector<std::complex<float>> spectrum ((size_t) N);
        double mean = 0.0;
        for (int i = 0; i < N; ++i)
        {
            const double x = (double) i * (double) cycle.size() / (double) N;
            const int ix = (int) x; const float t = (float) (x - ix);
            mean += cycle[(size_t) ix % cycle.size()] * (1.0f - t) + cycle[(size_t) (ix + 1) % cycle.size()] * t;
        }
        mean /= N;
        for (int i = 0; i < N; ++i)
        {
            const double x = (double) i * (double) cycle.size() / (double) N;
            const int ix = (int) x; const float t = (float) (x - ix);
            const float y = cycle[(size_t) ix % cycle.size()] * (1.0f - t) + cycle[(size_t) (ix + 1) % cycle.size()] * t;
            spectrum[(size_t) i] = { y - (float) mean, 0.0f };
        }
        FFT::get (N).perform (spectrum.data(), false);
        std::vector<float> amps (N / 2, 0.0f), phases (N / 2, 0.0f);
        for (int k = 1; k < N / 2; ++k)
        {
            amps[(size_t) k] = 2.0f * std::abs (spectrum[(size_t) k]) / (float) N;
            phases[(size_t) k] = std::arg (spectrum[(size_t) k]) + kPi * 0.5f;
        }
        auto bank = std::make_unique<UserWave>();
        std::vector<float> table ((size_t) N);
        for (int partials : hq::mipPartialCounts (1024, 12))         // v65: semitone levels (was one per octave)
        {
            const int n = std::min (N, std::max (256, hq::tableSizeFor (partials)));
            std::vector<std::complex<float>> scr ((size_t) n);
            table.assign ((size_t) n, 0.0f);
            FFT::get (n).synthHarmonics (amps.data(), phases.data(), partials, table.data(), scr.data());
            UserWave::Level level; level.partials = partials; level.data = table;
            bank->levels.push_back (std::move (level));
        }
        uiCycle = cycle;
        userWave.publish (std::move (bank));
    }
    void saveExtra (ExtraData& d) const override { if (! uiCycle.empty()) d.arrays["basicDrawnCycle"] = uiCycle; }
    void loadExtra (const ExtraData& d) override
    {
        if (auto it = d.arrays.find ("basicDrawnCycle"); it != d.arrays.end() && it->second.size() >= 8) setDrawnCycle (it->second);
    }
    float readUser (double freq, double sampleRate, double phase) const noexcept
    {
        if (userWaveCur == nullptr || userWaveCur->levels.empty()) return 0.0f;
        const double allowed = 0.5 * sampleRate / std::max (std::abs (freq), 1.0);
        const auto& levels = userWaveCur->levels;
        size_t l = 0;
        while (l + 1 < levels.size() && (double) levels[l].partials > allowed) ++l;
        return hq::readPeriodic (levels[l].data.data(), (int) levels[l].data.size(), phase);
    }
    bool usesDrawn() const noexcept { return sourceParam >= 0 && pi (sourceParam) != 0 && userWaveCur != nullptr; }
    // v29.20: Free = a free-running oscillator caught at a random moment (random phase each note); before, an idle
    // voice kept its frozen phase, which sounded like Reset
    uint32_t freeSeed = 0x68e31da4u;
    void noteOn (int v, const VoiceInfo&) override
    {
        if (pi (3)) st[v].ph = 0.0;
        else { freeSeed = freeSeed * 1664525u + 1013904223u; st[v].ph = (double) (freeSeed >> 8) / 16777216.0; }
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float tune = p (0) + p (1) * 0.01f;
        const float l0 = smoothStart (2), l1 = smoothEnd (2), li = (l1 - l0) / (float) c.n;
        float lvl = l0;
        const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        // Tables (saw / pulse / triangle, >= 110 dB clean) or the analytic sine while no hard sync arrives.
        // Once a sync edge is seen the voice switches to the sync path (event-based PolyBLEP with one sample
        // of look-ahead: every jump, natural or from a sync reset at its exact sub-sample time, is band-limited);
        // after a second without sync edges it goes back. Both paths keep the same phase, so the switch is seamless.
        if (! s.syncOn)
        {
            float prev = s.prevSync;
            for (int i = 0; i < c.n; ++i)
            {
                const float v = SG_IN (2, 0)[i];
                if (v > 0.0f && prev <= 0.0f)
                {
                    const double f0 = (double) pitchToFreq (SG_IN (0, 0)[0] + tune);
                    s.syncOn = true; s.syncIdle = 0;
                    s.pend = naive (s.ph + (double) SG_IN (1, 0)[0], (double) widthAt (in, 0), f0);
                    break;
                }
                prev = v;
            }
        }
        if (! s.syncOn)
        {
            const bool pmAa = pmAaParam >= 0 && pi (pmAaParam) == 1;
            const auto& T = hq::ClassicTables::get();
            for (int i = 0; i < c.n; ++i, lvl += li)
            {
                double f = (double) pitchToFreq (SG_IN (0, 0)[i] + tune);
                if (fmAmt != 0.0f) f = (double) fmFreq ((float) f, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
                const double dt = std::clamp (f / (double) c.sr, -0.49, 0.49);
                s.prevSync = SG_IN (2, 0)[i];
                const double ph = s.ph + (double) SG_IN (1, 0)[i];
                float y;
                if (usesDrawn()) y = readUser (f, c.sr, ph);
                else if (wave == 0) y = pmAa ? (float) s.aa.step (2.0 * kPiD * (s.unwrap + ph)) : (float) std::sin (ph * (2.0 * kPiD));   // v29.15
                else if (wave == 1) y = hq::ClassicTables::read (T.levelFor (hq::ClassicTables::Saw, std::abs (f), c.sr), ph);
                else if (wave == 2)
                {
                    const double w = (double) widthAt (in, i);
                    const auto& L = T.levelFor (hq::ClassicTables::Saw, std::abs (f), c.sr);
                    y = hq::ClassicTables::read (L, ph - w) - hq::ClassicTables::read (L, ph) + (float) (2.0 * w - 1.0);
                }
                else y = hq::ClassicTables::read (T.levelFor (hq::ClassicTables::Triangle, std::abs (f), c.sr), ph);
                SG_OUT (0, 0)[i] = y * lvl;
                s.ph += dt;
                { const double w = std::floor (s.ph); s.ph -= w; s.unwrap += w; if (std::abs (s.unwrap) > 1e6) { s.unwrap = 0.0; s.aa.reset(); } }
            }
            copyToRight (out, 0, c.n);
            return;
        }
        // v29.14 spectral sync modes: the synchronised waveform's own Fourier series, band-limited at the leader's pitch
        const int smode = syncModeParam >= 0 ? pi (syncModeParam) : 0;
        if (ssync::Voice* sv = smode > 0 ? syncSlots.get (c.voice) : nullptr)
        {
            bool edgeS = false;
            const auto& T = hq::ClassicTables::get();
            for (int i = 0; i < c.n; ++i, lvl += li)
            {
                double f = (double) pitchToFreq (SG_IN (0, 0)[i] + tune);
                if (fmAmt != 0.0f) f = (double) fmFreq ((float) f, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
                const double dt = std::clamp (f / (double) c.sr, -0.49, 0.49);
                const float syn = SG_IN (2, 0)[i];
                double a = -1.0;
                if (syn > 0.0f && s.prevSync <= 0.0f) { a = std::clamp ((double) -s.prevSync / ((double) syn - (double) s.prevSync), 0.0, 0.999999); edgeS = true; }
                s.prevSync = syn;
                const double w = (double) widthAt (in, i);
                const uint32_t id = followerId (w);
                if (id != sv->builtWave && (sv->sinceBuild >= 64 || sv->N == 0)) refreshFollower (*sv, w);
                float y = 0.0f;
                const bool ok = ssync::process (*sv, smode, a, std::abs (f), c.sr, sv->N == 0 ? 0u : id, y);
                // the follower phase keeps running (hard reset at the edge) for the start-up and a later fallback
                if (a >= 0.0) s.ph = (1.0 - a) * dt; else s.ph += dt;
                s.ph -= std::floor (s.ph);
                if (! ok)
                {   // leader period not known yet (first two edges): the band-limited tables
                    if (usesDrawn()) y = readUser (f, c.sr, s.ph);
                    else if (wave == 0) y = (float) std::sin (s.ph * (2.0 * kPiD));
                    else if (wave == 2) { const auto& L = T.levelFor (hq::ClassicTables::Saw, std::abs (f), c.sr); y = hq::ClassicTables::read (L, s.ph - w) - hq::ClassicTables::read (L, s.ph) + (float) (2.0 * w - 1.0); }
                    else y = hq::ClassicTables::read (T.levelFor (wave == 1 ? hq::ClassicTables::Saw : hq::ClassicTables::Triangle, std::abs (f), c.sr), s.ph);
                }
                SG_OUT (0, 0)[i] = y * lvl;
            }
            s.pend = 0.0;
            if (edgeS) s.syncIdle = 0;
            else if ((s.syncIdle += c.n) > (int) c.sr) { s.syncOn = false; sv->reset(); }
            copyToRight (out, 0, c.n);
            return;
        }
        bool edge = false;
        for (int i = 0; i < c.n; ++i, lvl += li)
        {
            double f = (double) pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fmAmt != 0.0f) f = (double) fmFreq ((float) f, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
            const double dt = std::clamp (f / (double) c.sr, -0.49, 0.49);
            const double w = (double) widthAt (in, i), pm = (double) SG_IN (1, 0)[i];
            double cPrev = 0, cCur = 0;
            // a jump J at time t (0..1) after the pending sample: band-limit both neighbours
            auto step = [&] (double J, double t) { cPrev += J * 0.5 * (1.0 - t) * (1.0 - t); cCur -= J * 0.5 * t * t; };
            // natural jumps while the phase moves from 'from' by 'delta' during [t0, t0 + span]
            auto natural = [&] (double from, double delta, double t0, double span)
            {
                if (wave != 1 && wave != 2) return;
                if (delta == 0.0) return;
                const double to = from + delta;
                auto cross = [&] (double thr, double J)        // J for an upward crossing
                {
                    if (delta > 0 ? (from < thr && to >= thr) : (from >= thr && to < thr))
                        step (delta > 0 ? J : -J, t0 + span * (thr - from) / delta);
                };
                if (wave == 1) { cross (1.0, -2.0); cross (0.0, -2.0); }
                else { cross (w, -2.0); cross (1.0, 2.0); cross (1.0 + w, -2.0); cross (0.0, 2.0); cross (w - 1.0, -2.0); }
            };
            const float syn = SG_IN (2, 0)[i];
            double a = -1.0;
            if (syn > 0.0f && s.prevSync <= 0.0f) a = std::clamp ((double) -s.prevSync / ((double) syn - (double) s.prevSync), 0.0, 0.999999);
            s.prevSync = syn;
            if (a >= 0.0)
            {
                edge = true;
                natural (s.ph, a * dt, 0.0, a);
                const double phc = s.ph + a * dt;
                step (naive (pm, w, f) - naive (phc - std::floor (phc) + pm, w, f), a);    // the reset itself
                natural (0.0, (1.0 - a) * dt, a, 1.0 - a);
                s.ph = (1.0 - a) * dt;
            }
            else
            {
                natural (s.ph, dt, 0.0, 1.0);
                s.ph += dt;
            }
            s.ph -= std::floor (s.ph);
            SG_OUT (0, 0)[i] = (float) (s.pend + cPrev) * lvl;
            s.pend = naive (s.ph + pm, w, f) + cCur;
        }
        if (edge) s.syncIdle = 0;
        else if ((s.syncIdle += c.n) > (int) c.sr) s.syncOn = false;        // no sync for a second: back to the tables
        copyToRight (out, 0, c.n);
    }
    float widthAt (const float* const* in, int i) const noexcept { return wave == 2 ? clampf (SG_IN (3, 0)[i], 0.01f, 0.99f) : 0.5f; }
    // v30 fast unison: one pitch -> frequency per sample for the whole stack; every lane is a phase and a band-limited
    // table read (its table level chosen for the lane's own frequency), panned straight into the stereo output.
    // About 6x cheaper than running a copy of the module per lane, and every lane keeps the full table quality.
    bool hasUnisonStack() const noexcept override { return true; }
    bool processUnisonStack (const Ctx& c, const float* const* in, float* const* out, int lanes, const double* ratio,
                             const float* g0L, const float* g0R, const float* g1L, const float* g1R, const float* phase0, bool reset) override
    {
        auto& s = st[c.voice];
        lanes = std::clamp (lanes, 1, kMaxUnisonVoices);
        const float tune = p (0) + p (1) * 0.01f;
        const float l0 = smoothStart (2), l1 = smoothEnd (2);
        const float fmAmt = fm.active() ? p (fm.amt) : 0.0f;
        const int fmMode = fm.mode >= 0 ? pi (fm.mode) : 0;
        if (reset) for (int k = 0; k < lanes; ++k) { s.lane[k] = s.ph + (double) phase0[k]; s.lane[k] -= std::floor (s.lane[k]); }
        const auto& T = hq::ClassicTables::get();
        const bool drawn = usesDrawn();
        const int tw = wave == 3 ? hq::ClassicTables::Triangle : hq::ClassicTables::Saw;
        // table level per lane for this block, from the block's highest pitch (re-chosen per sample under FM)
        const hq::ClassicTables::Level* lv[kMaxUnisonVoices] {};
        const double fTop = (double) pitchToFreq (std::max (SG_IN (0, 0)[0], SG_IN (0, 0)[c.n - 1]) + tune);
        if (wave != 0 && ! drawn) for (int k = 0; k < lanes; ++k) lv[k] = &T.levelFor (tw, fTop * ratio[k], c.sr);
        float* outL = SG_OUT (0, 0);
        float* outR = SG_OUT (0, 1);
        const float inv = 1.0f / (float) c.n;
        for (int i = 0; i < c.n; ++i)
        {
            double f = (double) pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fmAmt != 0.0f) f = (double) fmFreq ((float) f, SG_IN (fm.port, 0)[i], fmAmt, fmMode);
            const float syn = SG_IN (2, 0)[i];
            if (syn > 0.0f && s.prevSync <= 0.0f) for (int k = 0; k < lanes; ++k) s.lane[k] = 0.0;    // hard sync restarts the stack
            s.prevSync = syn;
            const double pm = (double) SG_IN (1, 0)[i];
            const double w = (double) widthAt (in, i);
            const float t = (float) (i + 1) * inv;
            float accL = 0.0f, accR = 0.0f;
            for (int k = 0; k < lanes; ++k)
            {
                const double fk = f * ratio[k];
                const double ph = s.lane[k] + pm;
                float y;
                if (drawn) y = readUser (fk, c.sr, ph);
                else if (wave == 0) y = (float) std::sin (ph * (2.0 * kPiD));
                else
                {
                    const auto& L = fmAmt != 0.0f ? T.levelFor (tw, fk, c.sr) : *lv[k];
                    if (wave == 2) y = hq::ClassicTables::read (L, ph - w) - hq::ClassicTables::read (L, ph) + (float) (2.0 * w - 1.0);
                    else y = hq::ClassicTables::read (L, ph);
                }
                accL += y * (g0L[k] + (g1L[k] - g0L[k]) * t);
                accR += y * (g0R[k] + (g1R[k] - g0R[k]) * t);
                s.lane[k] += std::clamp (fk / (double) c.sr, -0.49, 0.49);
                s.lane[k] -= std::floor (s.lane[k]);
            }
            const float lvl = l0 + (l1 - l0) * t;
            outL[i] = accL * lvl; outR[i] = accR * lvl;
        }
        s.ph = s.lane[0];                                               // the single-voice path continues from lane 0
        return true;
    }
    // the waveform without band-limiting (same phase convention as the tables)
    double naive (double ph, double w, double freq) const noexcept
    {
        if (usesDrawn()) return readUser (freq, sr, ph);
        ph -= std::floor (ph);
        switch (wave)
        {
            case 0:  return std::sin (ph * (2.0 * kPiD));
            case 1:  return 2.0 * ph - 1.0;
            case 2:  return ph < w ? 1.0 : -1.0;
            default: return 1.0 - 4.0 * std::abs (ph - 0.5);
        }
    }
};
template <int W> struct WaveOsc : BasicOscNode { WaveOsc (const NodeSpec& s) : BasicOscNode (s) { wave = W; } };

//------------------------------------------------------------------------------
struct SuperSawState { std::array<double, 7> ph {}, start {}; float prevSync = 0; double pendL = 0, pendR = 0; BlepBuffer bl, br; };
struct SuperSawNode : VNode<SuperSawState>, DrawnSource
{
    explicit SuperSawNode (const NodeSpec& sp) : VNode (sp) { fm.bind (sp); bindDrawn (*this); }
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "superDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "superDrawn"); }
    FMSlot fm;
    Rng rng { 31337 };
    // v29.20: Note Reset is honoured (it was ignored - always random): Reset = the same 7 start phases every note, Free = random
    void noteOn (int v, const VoiceInfo&) override
    {
        static const double fixedPh[7] = { 0.0, 0.618, 0.236, 0.854, 0.472, 0.09, 0.708 };
        const bool reset = pi (3) == 1;
        for (size_t k = 0; k < 7; ++k) st[v].ph[k] = st[v].start[k] = reset ? fixedPh[k] : rng.next01();
    }
    // 7 saws; every jump (wrap or hard-sync reset, at its exact sub-sample time) is band-limited with one sample of look-ahead.
    // Sync restarts every saw at its note-on phase, so the detuned chorus survives the sync.
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        static const float off[7] = { 0.0f, -0.11002f, 0.10973f, -0.06292f, 0.06289f, -0.01953f, 0.01991f };
        static const float pan[7] = { 0.0f, -1.0f, 1.0f, -0.66f, 0.66f, -0.33f, 0.33f };
        auto& s = st[c.voice];
        const float tune = p (0) + p (1) * 0.01f;
        const float lvl = p (2);
        const float spread = p (6);
        const bool dr = useDrawn();
        for (int i = 0; i < c.n; ++i)
        {
            const float det = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float mix = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
            float f = pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fm.active()) f = fmFreq (f, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
            const float syn = SG_IN (2, 0)[i];
            double a = -1.0;
            if (syn > 0.0f && s.prevSync <= 0.0f) a = std::clamp ((double) -s.prevSync / ((double) syn - (double) s.prevSync), 0.0, 0.999999);
            s.prevSync = syn;
            if (dr)
            {
                // v27: 7 detuned copies of the drawn wave (band-limited tables); sync jumps get a minBLEP
                double dl = 0, drr = 0; float jl = 0, jr = 0;
                for (int k = 0; k < 7; ++k)
                {
                    const double fk = f * (1.0f + off[k] * det * det * 1.2f);
                    const double dt = std::clamp (fk / c.sr, -0.49, 0.49);
                    const double g = k == 0 ? 1.0f - mix * 0.6f : mix * 0.45f;
                    const double pk = pan[k] * spread, gl = g * (1.0 - pk) * 0.5, gr = g * (1.0 + pk) * 0.5;
                    double& ph = s.ph[(size_t) k];
                    if (a >= 0.0)
                    {
                        const float before = drawn.read (ph + a * dt, fk, c.sr), after = drawn.read (s.start[(size_t) k], fk, c.sr);
                        jl += (after - before) * (float) gl; jr += (after - before) * (float) gr;
                        ph = s.start[(size_t) k] + (1.0 - a) * dt;
                    }
                    else ph += dt;
                    ph -= std::floor (ph);
                    const double y = drawn.read (ph, fk, c.sr);
                    dl += y * gl; drr += y * gr;
                }
                if (a >= 0.0) { s.bl.addStep (jl, 1.0 - a); s.br.addStep (jr, 1.0 - a); }
                SG_OUT (0, 0)[i] = s.bl.process ((float) dl) * lvl; SG_OUT (0, 1)[i] = s.br.process ((float) drr) * lvl;
                continue;
            }
            double cPl = 0, cPr = 0, cCl = 0, cCr = 0, yl = 0, yr = 0;
            for (int k = 0; k < 7; ++k)
            {
                const double fk = f * (1.0f + off[k] * det * det * 1.2f);
                const double dt = std::clamp (fk / c.sr, -0.49, 0.49);
                const double g = k == 0 ? 1.0f - mix * 0.6f : mix * 0.45f;
                const double pk = pan[k] * spread, gl = g * (1.0 - pk) * 0.5, gr = g * (1.0 + pk) * 0.5;
                auto step = [&] (double J, double t)
                {
                    const double pre = J * 0.5 * (1.0 - t) * (1.0 - t), post = -J * 0.5 * t * t;
                    cPl += pre * gl; cPr += pre * gr; cCl += post * gl; cCr += post * gr;
                };
                auto wraps = [&] (double from, double delta, double t0, double span)
                {
                    const double to = from + delta;
                    if (delta > 0 && to >= 1.0) step (-2.0, t0 + span * (1.0 - from) / delta);
                    if (delta < 0 && to < 0.0) step (2.0, t0 + span * from / -delta);
                };
                double& ph = s.ph[(size_t) k];
                if (a >= 0.0)
                {
                    wraps (ph, a * dt, 0.0, a);
                    double phc = ph + a * dt; phc -= std::floor (phc);
                    step ((2.0 * s.start[(size_t) k] - 1.0) - (2.0 * phc - 1.0), a);
                    wraps (s.start[(size_t) k], (1.0 - a) * dt, a, 1.0 - a);
                    ph = s.start[(size_t) k] + (1.0 - a) * dt;
                }
                else { wraps (ph, dt, 0.0, 1.0); ph += dt; }
                ph -= std::floor (ph);
                const double y = 2.0 * ph - 1.0;
                yl += y * gl; yr += y * gr;
            }
            SG_OUT (0, 0)[i] = (float) (s.pendL + cPl) * lvl; SG_OUT (0, 1)[i] = (float) (s.pendR + cPr) * lvl;
            s.pendL = yl + cCl; s.pendR = yr + cCr;
        }
    }
};

//------------------------------------------------------------------------------
struct NoiseNode : VNode<std::array<float, 16>>
{
    using VNode::VNode;
    Rng rng[kMaxVoices];
    void prepare (float s) override { Node::prepare (s); for (int i = 0; i < kMaxVoices; ++i) rng[i] = Rng (1000u + (uint32_t) i * 7919u); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice]; auto& g = rng[c.voice];
        const int type = pi (0);
        const bool stereo = pi (2) == 1;
        for (int ch = 0; ch < 2; ++ch)
        {
            if (ch == 1 && ! stereo) { copyToRight (out, 0, c.n); break; }
            float* b = &s[(size_t) ch * 7];
            for (int i = 0; i < c.n; ++i)
            {
                const float w = g.nextBi();
                float y = w;
                if (type == 1)
                {
                    b[0] = 0.99886f * b[0] + w * 0.0555179f; b[1] = 0.99332f * b[1] + w * 0.0750759f;
                    b[2] = 0.96900f * b[2] + w * 0.1538520f; b[3] = 0.86650f * b[3] + w * 0.3104856f;
                    b[4] = 0.55000f * b[4] + w * 0.5329522f; b[5] = -0.7616f * b[5] - w * 0.0168980f;
                    y = (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362f) * 0.11f;
                    b[6] = w * 0.115926f;
                }
                else if (type == 2) { b[0] = (b[0] + 0.02f * w) / 1.02f; y = b[0] * 3.5f; }
                else if (type == 3) { y = (g.next01() < 0.002f) ? g.nextBi() * 4.0f : 0.0f; }   // crackle
                SG_OUT (0, ch)[i] = y * SG_IN (0, ch)[i];
            }
        }
    }
};

//------------------------------------------------------------------------------
// Casio CZ style phase distortion oscillator
// v15: two Mutator slots in series (after the ASM Hydrasynth): FM Linear, Osc Sync, PW-Orig, PW-Squeeze,
// PW-Warp (drawn warp points), Harmonic, PhazDiz and WaveStack, each with Ratio / Depth / Feedback / Window / Mix,
// plus a "Custom" wave whose phase map is drawn in the editor.
namespace pdm
{
// v16.8: CustomPhase / CustomShape - your own mutators, drawn per slot (curves 2 and 3)
enum Type { Off, FMLinear, Sync, PWOrig, PWSqueeze, PWWarp, Harmonic, PhazDiz, WaveStack, CustomPhase, CustomShape, NumTypes };
inline bool phaseType (int t) noexcept { return t == FMLinear || t == Sync || t == PWOrig || t == PWSqueeze || t == PWWarp || t == PhazDiz || t == CustomPhase; }
static const float stackDet[7] = { 0.0f, -1.0f, 1.0f, -0.62f, 0.62f, -0.29f, 0.29f };
}

struct PDSlotState { double mph = 0; float ic1 = 0, ic2 = 0; };
struct PDState
{
    double ph = 0; float prevSync = 0; Oversampler2x os; Oversampler8x os8; double ph2 = 0;
    PDSlotState m[2];
    double stack[7] {};
    float lastY = 0;
};

struct PhaseDistNode : VNode<PDState>, CurveHost
{
    explicit PhaseDistNode (const NodeSpec& sp) : VNode (sp)
    {
        fm.bind (sp);
        auto pIdx = [&sp] (const std::string& n) { for (int i = 0; i < (int) sp.params.size(); ++i) if (sp.params[(size_t) i].name == n) return i; return -1; };
        auto iIdx = [&sp] (const std::string& n) { for (int i = 0; i < (int) sp.ins.size(); ++i) if (sp.ins[(size_t) i].name == n) return i; return -1; };
        for (int k = 0; k < 2; ++k)
        {
            const std::string m = "M" + std::to_string (k + 1) + " ";
            mp[k][0] = pIdx (m + "Type"); mp[k][1] = pIdx (m + "Ratio"); mp[k][2] = pIdx (m + "Depth");
            mp[k][3] = pIdx (m + "Feedback"); mp[k][4] = pIdx (m + "Window"); mp[k][5] = pIdx (m + "Mix");
            depthIn[k] = iIdx (m + "Depth");
        }
        // custom phase map: a CZ-like knee; warp points: 8 segments, gently bent
        curves.ui[0].pts = { { 0.0f, 0.0f, 0.0f }, { 0.12f, 0.5f, 0.0f }, { 1.0f, 1.0f, 0.0f } };
        curves.ui[1].pts.clear();
        for (int i = 0; i <= 8; ++i) { const float x = (float) i / 8.0f; curves.ui[1].pts.push_back ({ x, x + 0.06f * std::sin (x * 6.2832f * 2.0f), 0.0f }); }
        curves.ui[1].sanitize();
        // custom mutators: phase map (a two-step stair, softened) and shaper (a soft S, a little asymmetric)
        for (int k = 2; k <= 3; ++k)
        {
            curves.ui[k].pts.clear();
            for (int i = 0; i <= 8; ++i)
            {
                const float x = (float) i / 8.0f;
                const float y = k == 2 ? x + 0.18f * std::sin (x * 6.2832f) : 0.5f + 0.5f * std::tanh (2.2f * (2.0f * x - 1.0f) + 0.25f) / std::tanh (2.45f);
                curves.ui[k].pts.push_back ({ x, clampf (y, 0.0f, 1.0f), 0.0f });
            }
            curves.ui[k].sanitize();
        }
        for (int k = 0; k < 4; ++k) curves.publish (k);
    }
    FMSlot fm;
    int mp[2][6] {};
    int depthIn[2] { -1, -1 };
    CurveSet<4> curves;

    // CurveHost
    int numCurves() const override { return 4; }
    std::string curveName (int i) const override
    {
        switch (i)
        {
            case 0:  return "Custom wave: phase map (Wave = Custom)";
            case 1:  return "PW-Warp mutator: warp points";
            case 2:  return "Mutator 1 custom: draw your own (Custom Phase / Custom Shape)";
            default: return "Mutator 2 custom: draw your own (Custom Phase / Custom Shape)";
        }
    }
    Curve getCurve (int i) const override { return curves.ui[std::clamp (i, 0, 3)]; }
    bool bipolarDisplay (int i) const override
    {
        return i >= 2 && i < 4 && mp[i - 2][0] >= 0 && pi (mp[i - 2][0]) == pdm::CustomShape;
    }
    void setCurve (int i, const Curve& c) override { i = std::clamp (i, 0, 3); curves.ui[i] = c; curves.ui[i].sanitize(); curves.publish (i); }
    std::string xAxisLabel (int i) const override
    {
        if (i >= 2)
        {
            const int t = mp[i - 2][0] >= 0 ? pi (mp[i - 2][0]) : 0;
            return t == pdm::CustomShape ? "level in (-1..1) -> level out" : "phase in -> phase out (repeats Ratio times)";
        }
        return "phase in";
    }
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); }
    void collectGarbage() override { curves.collect(); }
    void saveExtra (ExtraData& d) const override { curves.save (d, "pdcurve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "pdcurve"); }

    void noteOn (int v, const VoiceInfo&) override
    {
        auto& s = st[v];
        if (pi (3)) { s.ph = 0.0; for (auto& m : s.m) m.mph = 0.0; }
        for (int k = 0; k < 7; ++k) s.stack[k] = pi (3) ? (double) k * 0.137 : s.stack[k];
    }

    static float pdWave (int type, float ph, float d, const CurveTable* custom) noexcept
    {
        d = clampf (d, 0.0f, 0.995f);
        switch (type)
        {
            case 0: { const float m = 0.5f - 0.5f * d; const float w = ph < m ? 0.5f * ph / m : 0.5f + 0.5f * (ph - m) / (1.0f - m);
                      return -std::cos (w * kTwoPi); }                                                         // saw
            case 1: { const float h = ph < 0.5f ? ph * 2.0f : ph * 2.0f - 1.0f; const float k = 1.0f - d;
                      const float w = std::min (h / std::max (k, 0.005f), 1.0f) * 0.5f;
                      return -std::cos ((ph < 0.5f ? w : 0.5f + w) * kTwoPi); }                                 // square
            case 2: { const float k = 1.0f - d; const float w = ph < k ? ph / k : 1.0f;
                      return -std::cos (w * kTwoPi); }                                                          // pulse
            case 3: { const float h = ph < 0.5f ? ph * 2.0f : ph * 2.0f - 1.0f;
                      const float m = 0.5f - 0.5f * d; const float w = h < m ? 0.5f * h / m : 0.5f + 0.5f * (h - m) / (1.0f - m);
                      return -std::cos (w * kTwoPi); }                                                          // double saw
            case 4: { const float k = 1.0f - d; const float w = ph < 0.5f ? ph : (ph - 0.5f < k * 0.5f ? 0.5f + (ph - 0.5f) / k : 1.0f);
                      return -std::cos (w * kTwoPi); }                                                          // saw-pulse
            case 5: { const float res = 1.0f + d * 15.0f; return (1.0f - ph) * (1.0f - std::cos (ph * res * kTwoPi)) - 1.0f + ph; }   // reso saw
            case 6: { const float res = 1.0f + d * 15.0f; const float win = 1.0f - std::abs (2.0f * ph - 1.0f);
                      return win * (1.0f - std::cos (ph * res * kTwoPi)) - win; }                               // reso triangle
            case 7: { const float res = 1.0f + d * 15.0f; const float win = ph < 0.5f ? 1.0f : 2.0f - 2.0f * ph;
                      return win * (1.0f - std::cos (ph * res * kTwoPi)) - win; }                               // reso trapezoid
            default:{ const float c = custom ? custom->read (ph) : ph;                                          // custom: drawn phase map, DCW = amount
                      return -std::cos ((ph + (c - ph) * (d / 0.995f)) * kTwoPi); }
        }
    }

    // per-sample settings of one mutator slot
    struct Slot { int type = 0; float ratio = 1, depth = 0, fb = 0, win = 0, mix = 1, mod = 0; int idx = 0; };

    // the phase map of a phase-type mutator
    float mapPhase (const Slot& m, float ph, float lastY) const noexcept
    {
        if (m.fb != 0.0f) ph = wrap01 (ph + m.fb * lastY * 0.15f);
        const float d = m.depth;
        switch (m.type)
        {
            case pdm::FMLinear: return wrap01 (ph + d * 0.6f * m.mod);
            case pdm::Sync:     return wrap01 (ph * m.ratio * (1.0f + 3.0f * d));
            case pdm::PWOrig:
            {
                const float pw = 0.5f + 0.48f * d * std::sin (kTwoPi * ph * m.ratio);
                return ph < pw ? 0.5f * ph / pw : 0.5f + 0.5f * (ph - pw) / (1.0f - pw);
            }
            case pdm::PWSqueeze:
            {
                const float e = std::exp2 (d * 3.0f * (0.5f + 0.5f * std::cos (kTwoPi * ph * m.ratio)));
                return std::pow (ph, e);
            }
            case pdm::PWWarp:
            {
                const float R = std::max (1.0f, std::round (m.ratio));
                const float u = ph * R, seg = std::floor (u);
                const auto* t = curves.cur[1];
                const float w = (seg + (t ? t->read (u - seg) : u - seg)) / R;
                return clampf (ph + (w - ph) * d, 0.0f, 0.99999f);
            }
            case pdm::CustomPhase:
            {
                // your own phase map, repeated Ratio times per cycle, Depth blends it in
                const float R = std::max (1.0f, std::round (m.ratio));
                const float u = ph * R, seg = std::floor (u);
                const auto* t = curves.cur[2 + std::clamp (m.idx, 0, 1)];
                const float w = (seg + (t ? clampf (t->read (u - seg), 0.0f, 0.99999f) : u - seg)) / R;
                return clampf (ph + (w - ph) * d, 0.0f, 0.99999f);
            }
            case pdm::PhazDiz:
            {
                const float R = std::max (1.0f, std::round (m.ratio));
                const float u = ph * R, seg = std::floor (u), f = u - seg;
                const float k = 0.5f - 0.49f * d;
                const float w = f < k ? 0.5f * f / k : 0.5f + 0.5f * (f - k) / (1.0f - k);
                return (seg + w) / R;
            }
            default: return ph;
        }
    }

    float evalChain (int level, float ph, const Slot* sl, int w, float dcw, float lastY) const noexcept
    {
        if (level == 0) return pdWave (w, ph, dcw, curves.cur[0]);
        const Slot& m = sl[level - 1];
        if (! pdm::phaseType (m.type)) return evalChain (level - 1, ph, sl, w, dcw, lastY);
        float wet = evalChain (level - 1, mapPhase (m, ph, lastY), sl, w, dcw, lastY);
        if (m.type == pdm::Sync && m.win > 0.0f) wet *= std::pow (1.0f - ph, m.win * 4.0f);       // window: fade out the sync burst
        if (m.mix >= 0.999f) return wet;
        return wet * m.mix + evalChain (level - 1, ph, sl, w, dcw, lastY) * (1.0f - m.mix);
    }

    // one output sample at the (over)sampling rate 'sr', master frequency f, then advance by f / sr
    float tick (PDState& s, float f, float sampleRate, float pm, float dcw, Slot* sl, int w1, int w2) noexcept
    {
        const float dt = f / sampleRate;
        const int w = ((int) s.ph2 & 1) ? w2 : w1;
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::FMLinear)
            {
                const float mph = (float) s.m[k].mph;
                const float sine = std::sin (kTwoPi * mph), tri = 1.0f - 4.0f * std::abs (mph - 0.5f);
                sl[k].mod = sine + (tri - sine) * sl[k].win;                                 // Window blends the modulator sine -> triangle
            }
        const float ph = wrap01 ((float) s.ph + pm);
        float y = evalChain (2, ph, sl, w, dcw, s.lastY);
        // WaveStack: detuned copies of the whole chain
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::WaveStack && sl[k].depth > 0.0f)
            {
                float acc = 0.0f;
                for (int c = 0; c < 7; ++c) acc += evalChain (2, wrap01 ((float) s.stack[c] + pm), sl, w, dcw, s.lastY);
                const float stackY = acc * (1.0f / 2.6f);
                y = y + (stackY - y) * sl[k].mix;
            }
        // Harmonic: band-pass at harmonic 'ratio' (TPT SVF); Depth widens the band
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::Harmonic)
            {
                auto& m = s.m[k];
                const float fc = std::min (std::abs (f) * std::max (0.5f, sl[k].ratio), sr * 0.45f);
                const float g = std::tan (kPi * fc / sr);
                const float q = 0.6f + (1.0f - sl[k].depth) * 24.0f;
                const float kk = 1.0f / q;
                const float a1 = 1.0f / (1.0f + g * (g + kk)), a2 = g * a1;
                const float v3 = y - m.ic2;
                const float v1 = a1 * m.ic1 + a2 * v3, v2 = m.ic2 + g * v1;
                m.ic1 = 2.0f * v1 - m.ic1; m.ic2 = 2.0f * v2 - m.ic2;
                if (! std::isfinite (m.ic1) || ! std::isfinite (m.ic2)) m.ic1 = m.ic2 = 0.0f;
                const float bp = v1 * kk * 2.0f;
                y = y + (bp - y) * sl[k].mix;
            }
        if (! std::isfinite (y)) y = 0.0f;                                  // never let a NaN reach the tables / the state
        // Custom Shape: your own transfer curve on the output (-1..1 -> -1..1), Depth = amount, Mix = dry / wet
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::CustomShape)
                if (const auto* t = curves.cur[2 + k])
                {
                    const float x = clampf (0.5f + 0.5f * y, 0.0f, 1.0f);
                    const float shaped = t->read (x) * 2.0f - 1.0f;
                    const float wet = y + (shaped - y) * sl[k].depth;
                    y = y + (wet - y) * sl[k].mix;
                }
        s.lastY = y;
        // advance
        s.ph += dt; if (s.ph >= 1.0) { s.ph -= 1.0; s.ph2 += 1.0; } else if (s.ph < 0.0) { s.ph += 1.0; s.ph2 += 1.0; }
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::FMLinear)
            {
                double& mph = s.m[k].mph;
                mph += (double) (dt * sl[k].ratio);
                mph -= std::floor (mph);
            }
        for (int k = 0; k < 2; ++k)
            if (sl[k].type == pdm::WaveStack)
            {
                for (int c = 0; c < 7; ++c)
                {
                    double& p = s.stack[c];
                    p += (double) dt * (1.0 + (double) (pdm::stackDet[c] * sl[k].depth * 0.03f * sl[k].ratio));
                    p -= std::floor (p);
                }
                break;
            }
        return y;
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float tune = p (0) + p (1) * 0.01f;
        const float lvl = p (2);
        const int w1 = pi (4), w2 = pi (5);
        const int quality = pi (7);                 // 0 Normal, 1 HQ 2x, 2 Ultra 8x
        Slot sl[2];
        bool any = false;
        for (int k = 0; k < 2; ++k)
        {
            if (mp[k][0] < 0) continue;
            sl[k].type = std::clamp (pi (mp[k][0]), 0, pdm::NumTypes - 1);
            sl[k].idx = k;
            sl[k].ratio = p (mp[k][1]); sl[k].fb = p (mp[k][3]); sl[k].win = p (mp[k][4]); sl[k].mix = p (mp[k][5]);
            any |= sl[k].type != pdm::Off;
        }
        for (int i = 0; i < c.n; ++i)
        {
            float f = pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fm.active()) f = fmFreq (f, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
            const float syn = SG_IN (2, 0)[i];
            if (syn > 0.0f && s.prevSync <= 0.0f) { s.ph = 0.0; for (auto& m : s.m) m.mph = 0.0; }
            s.prevSync = syn;
            const float dcw = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float pm = SG_IN (1, 0)[i];
            if (any)
                for (int k = 0; k < 2; ++k)
                    sl[k].depth = clampf (depthIn[k] >= 0 ? SG_IN (depthIn[k], 0)[i] : (mp[k][2] >= 0 ? p (mp[k][2]) : 0.0f), 0.0f, 1.0f);
            float y;
            if (quality == 2) y = s.os8.process (0.0f, [&] (float) { return tick (s, f, c.sr * 8.0f, pm, dcw, sl, w1, w2); });
            else if (quality == 1) y = s.os.process (0.0f, [&] (float) { return tick (s, f, c.sr * 2.0f, pm, dcw, sl, w1, w2); });
            else y = tick (s, f, c.sr, pm, dcw, sl, w1, w2);
            if (s.ph2 > 1.0e6) s.ph2 = 0.0;
            if (! std::isfinite (y)) { y = 0.0f; s = PDState(); }
            SG_OUT (0, 0)[i] = y * lvl;
        }
        copyToRight (out, 0, c.n);
    }
};

//------------------------------------------------------------------------------

struct FMOpState { double ph = 0; float fb[2] {}; float prevSync = 0; BlepBuffer blep; PMAdaa aa; double unwrap = 0.0; };
struct FMOpNode : VNode<FMOpState>, DrawnSource
{
    explicit FMOpNode (const NodeSpec& sp) : VNode (sp)
    {
        fm.bind (sp); bindDrawn (*this);
        for (int i = 0; i < numParams(); ++i) if (spec.params[(size_t) i].name == "Anti-alias") aaParam = i;
    }
    int aaParam = -1;
    FMSlot fm;
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "fmOpDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "fmOpDrawn"); }
    float shapeAt (double ph, double f, double rate, bool dr) const noexcept { return dr ? drawn.read (ph, f, rate) : (float) std::sin (ph * 6.2831853071795864769); }
    void noteOn (int v, const VoiceInfo&) override { if (pi (3)) st[v].ph = 0.0; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float lvl = p (2);
        const bool fixed = pi (6) == 1;
        const float fixedHz = p (7);
        const bool dr = useDrawn();
        const bool aaOn = aaParam >= 0 && pi (aaParam) == 1;
        for (int i = 0; i < c.n; ++i)
        {
            const float ratio = SG_IN (3, 0)[i];
            float f = fixed ? fixedHz : pitchToFreq (SG_IN (0, 0)[i] + p (0) + p (1) * 0.01f) * ratio;
            if (fm.active()) f = fmFreq (f, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
            const float fbAmt = SG_IN (4, 0)[i];
            const float pmIdx = p (5);
            // v27 hard sync: the operator restarts at the edge's exact sub-sample time and the jump is band-limited (minBLEP)
            const float syn = SG_IN (2, 0)[i];
            const double off = (double) (SG_IN (1, 0)[i] * pmIdx + fbAmt * 0.5f * (s.fb[0] + s.fb[1]));
            if (syn > 0.0f && s.prevSync <= 0.0f)
            {
                const double a = clampf (-s.prevSync / (syn - s.prevSync), 0.0f, 1.0f);
                const double inc = (double) f / c.sr;
                const float before = shapeAt (s.ph - (1.0 - a) * inc + off, f, c.sr, dr);
                s.ph = (1.0 - a) * inc;
                const float after = shapeAt (off, f, c.sr, dr);
                s.blep.addStep (after - before, 1.0 - a);
            }
            s.prevSync = syn;
            const float y = shapeAt (s.ph + off, f, c.sr, dr);
            s.fb[1] = s.fb[0]; s.fb[0] = y;
            float yo = y;
            if (aaOn && ! dr)
            {   // v29.15: the output band-limited (ADAA on the phase); the feedback path keeps the plain value
                yo = (float) s.aa.step (6.283185307179586 * (s.unwrap + s.ph + off));
            }
            SG_OUT (0, 0)[i] = s.blep.process (yo) * lvl;
            s.ph += f / c.sr;
            if (s.ph >= 1.0 || s.ph < 0.0) { const double w = std::floor (s.ph); s.ph -= w; s.unwrap += w; if (std::abs (s.unwrap) > 1e6) { s.unwrap = 0.0; s.aa.reset(); } }
        }
        copyToRight (out, 0, c.n);
    }
};

//------------------------------------------------------------------------------
// Karplus-Strong plucked string / resonator
struct KSState { DelayLine dl; float lp = 0; float prevGate = 0; int burst = 0; float ap = 0; float dc = 0, dcIn = 0; Rng rng; double bph = 0;
                 DelayLine pick; float strike = 0; };   // v29.19: pick-position comb + strike (dynamics) filter on the excitation
struct KarplusNode : VNode<KSState>, DrawnSource
{
    explicit KarplusNode (const NodeSpec& sp) : VNode (sp)
    {
        fm.bind (sp); bindDrawn (*this);
        for (int i = 0; i < (int) sp.params.size(); ++i)
        {
            if (sp.params[(size_t) i].name == "Pick Position") pickP = i;
            if (sp.params[(size_t) i].name == "Strike") strikeP = i;
            if (sp.params[(size_t) i].name == "Exact Tuning") exactP = i;
        }
    }
    int pickP = -1, strikeP = -1, exactP = -1;
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "pluckDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "pluckDrawn"); }
    FMSlot fm;
    void prepare (float s) override
    {
        Node::prepare (s);
        for (int i = 0; i < kMaxVoices; ++i) { st[i].dl.resize ((int) (s / 15.0f) + 8); st[i].pick.resize ((int) (s / 30.0f) + 8); st[i].rng = Rng (555u + (uint32_t) i); }
    }
    void noteOn (int v, const VoiceInfo&) override { st[v].burst = (int) (p (4) * 0.001f * sr) + 1; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float tune = p (0) + p (1) * 0.01f;
        const float lvl = p (2);
        const bool dr = useDrawn();
        // v29.19 (DAFx26 extended Karplus-Strong): pick position comb H_P = 1 - z^-(p L), strike filter H_D = (1-R)/(1-R z^-1),
        // exact tuning = the loop filter's phase delay taken out of the delay (D = L - P_L(f0))
        const float pickPos = pickP >= 0 ? clampf (p (pickP), 0.0f, 0.5f) : 0.0f;
        const float strike = strikeP >= 0 ? clampf (p (strikeP), 0.0f, 1.0f) : 1.0f;
        const bool exact = exactP >= 0 && pi (exactP) == 1;
        for (int i = 0; i < c.n; ++i)
        {
            float fr = pitchToFreq (SG_IN (0, 0)[i] + tune);
            if (fm.active()) fr = std::abs (fmFreq (fr, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode)));
            const float f = clampf (fr, 16.0f, c.sr * 0.45f);
            const float g = SG_IN (2, 0)[i];
            if (g > 0.0f && s.prevGate <= 0.0f) s.burst = (int) (p (4) * 0.001f * c.sr) + 1;
            s.prevGate = g;
            const float damp = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float decaySec = std::max (0.01f, p (5));
            const float fbGain = std::pow (0.001f, 1.0f / (decaySec * f));
            float exc = SG_IN (1, 0)[i];
            if (s.burst > 0)
            {
                // v27: Wave Source Drawn plucks the string with the drawn shape (one cycle per period) instead of noise
                if (dr) { exc += drawn.shape (s.bph) * (0.5f + 0.5f * p (6)); s.bph += (double) f / c.sr; }
                else exc += s.rng.nextBi() * (0.5f + 0.5f * p (6));
                --s.burst;
            }
            else s.bph = 0.0;
            const float period = c.sr / f;
            if (strike < 1.0f)
            {   // softer strike: low-pass on the excitation, cutoff from f0 (bright at 1 .. about the fundamental at 0)
                const float fc = f * (1.0f + 60.0f * strike * strike), R = std::exp (-6.2831853f * std::min (fc, 0.45f * c.sr) / c.sr);
                s.strike = exc * (1.0f - R) + R * s.strike; exc = s.strike;
            }
            if (pickPos > 0.0f)
            {
                s.pick.push (exc);
                exc -= s.pick.readCubic (std::max (1.0f, pickPos * period) + 1.0);          // (readCubic (d) is a delay of d - 1 after push)
            }
            float rd = period - 0.5f;
            if (exact)
            {   // phase delay of the loop low-pass (1-a)/(1 - a z^-1) at f0
                const float a = damp * 0.95f, w = 6.2831853f * f / c.sr;
                rd = period - std::atan2 (a * std::sin (w), 1.0f - a * std::cos (w)) / w;
            }
            const float delayed = s.dl.readCubic (std::max (2.0f, rd));
            s.lp += (delayed - s.lp) * (1.0f - damp * 0.95f);
            const float y = s.lp * fbGain + exc;
            s.dl.push (fastTanh (y * 0.7f) * 1.4286f);
            const float hp = y - s.dcIn + 0.995f * s.dc; s.dcIn = y; s.dc = hp;
            SG_OUT (0, 0)[i] = hp * lvl;
        }
        copyToRight (out, 0, c.n);
    }
};

//==============================================================================
struct BeyondPhysicsNode : VNode<beyond::Voice>
{
    using VNode::VNode;
    void prepare(float rate) override { Node::prepare(rate); for(auto& v:st)v.reset(); }
    void noteOn(int v,const VoiceInfo&) override { if(v>=0&&v<kMaxVoices)st[v].reset(); }
    void process(const Ctx& c,const float* const* in,float* const* out) override {
        auto& v=st[std::clamp(c.voice,0,kMaxVoices-1)];
        for(int i=0;i<c.n;++i){
            beyond::Matter m;
            double* fields[]={&m.mass,&m.size,&m.shape,&m.density,&m.elasticity,&m.tension,&m.friction,&m.damping,&m.pressure,&m.temperature,&m.viscosity,&m.gravity,&m.porosity,&m.anisotropy,&m.nonlinear,&m.coupling,&m.deformation,&m.position,&m.spread,&m.excitation};
            for(int j=0;j<20;++j){const auto& ps=spec.params[j+3]; *fields[j]=beyond::safe(SG_IN(j+3,0)[i],ps.minV,ps.maxV,ps.defV);}
            m.lock=pi(23)==0;
            const double hz=pitchToFreq((float)beyond::safe(SG_IN(0,0)[i]+p(0)+p(1)*.01f,-100,150,60));
            auto y=v.tick(m,hz,c.sr,SG_IN(1,0)[i],SG_IN(2,0)[i],16*(1+pi(24)),pi(25)==0);
            const double level=beyond::safe(SG_IN(23,0)[i],0,1,.8);
            SG_OUT(0,0)[i]=(float)(y[0]*level); SG_OUT(0,1)[i]=(float)(y[1]*level);
        }
    }
};

struct BlackBoxVoice { blackbox::Network a,b,ar,br; blackbox::Guardian l,r; Decimator2x dl,dr; double fade=1; unsigned generation=0; blackbox::DNA old=blackbox::initial(), current=old; };
struct TrueBlackBoxNode : VNode<BlackBoxVoice> {
    std::array<std::atomic<float>,48> published{}; std::atomic<unsigned> generation{0}; std::atomic<bool> stop{false}, evolve{true}, rollback{false}; std::atomic<float> mutation{.2f}; std::thread worker; std::mutex writer; blackbox::DNA block=blackbox::initial(); unsigned blockGen=0;
    std::mutex wakeMutex;
    std::condition_variable wake;
    explicit TrueBlackBoxNode(const NodeSpec& s):VNode(s)
    {
        publish(block);
        worker=std::thread([this, stable=block]() mutable {
            uint32_t seed=9876543;
            while (!stop.load()) {
                std::unique_lock<std::mutex> lock(wakeMutex);
                if (wake.wait_for(lock,std::chrono::milliseconds(500),[this]{return stop.load();})) break;
                lock.unlock();
                if (rollback.exchange(false)) { publish(stable); continue; }
                if (!evolve.load()) continue;
                auto d=read();
                auto candidate=blackbox::mutate(d,seed,mutation.load());
                if (blackbox::validate(candidate)) { stable=d; publish(candidate); }
            }
        });
    }
    ~TrueBlackBoxNode() override
    {
        { std::lock_guard<std::mutex> lock(wakeMutex); stop=true; }
        wake.notify_one();
        if (worker.joinable()) worker.join();
    }
    void publish(const blackbox::DNA& d){std::lock_guard<std::mutex> lock(writer);generation.fetch_add(1);for(int i=0;i<48;++i)published[i].store(d.w[i]);generation.fetch_add(1);}
    blackbox::DNA read() const {blackbox::DNA d;for(int i=0;i<48;++i)d.w[i]=published[i].load();return d;}
    void beginBlock(const GlobalInfo&) override {evolve=pi(8)==0;mutation=p(0)*p(1);auto g=generation.load();if(!(g&1)){auto d=read();if(g==generation.load()){block=d;blockGen=g;}}}
    void prepare(float rate) override {Node::prepare(rate);for(auto& v:st)v=BlackBoxVoice{};}
    void saveExtra(ExtraData& d) const override {blackbox::DNA x;unsigned g;do{g=generation.load();x=read();}while((g&1)||g!=generation.load());d.arrays["blackBoxDNA"]={x.w.begin(),x.w.end()};}
    void loadExtra(const ExtraData& d) override {auto it=d.arrays.find("blackBoxDNA");if(it==d.arrays.end()||it->second.size()!=48)return;blackbox::DNA x;for(int i=0;i<48;++i)x.w[i]=(float)blackbox::bound(it->second[i],-1,1);if(blackbox::validate(x)){publish(x);}}
    void process(const Ctx& c,const float* const* in,float* const* out) override {auto& v=st[std::clamp(c.voice,0,kMaxVoices-1)];if(v.generation!=blockGen&&v.fade>=1){v.old=v.current;v.current=block;v.a=v.b;v.ar=v.br;v.fade=0;v.generation=blockGen;}for(int i=0;i<c.n;++i){double hz=pitchToFreq((float)blackbox::bound(SG_IN(0,0)[i],-100,150));hz=blackbox::bound(hz,0,c.sr*.2);double a=blackbox::bound(SG_IN(1,0)[i],-1,1),b=blackbox::bound(SG_IN(2,0)[i],-1,1),mem=blackbox::bound(SG_IN(3,0)[i],0,1),free=blackbox::bound(SG_IN(4,0)[i],0,1),vol=blackbox::bound(SG_IN(5,0)[i],0,1);int count=std::clamp(int(p(2)*7)+1,1,8);double l[2],r[2];
        for(int k=0;k<2;++k){
            if (v.fade>=1.) {
                l[k]=v.b.tick(v.current,hz,c.sr*2,a,b,mem,free,count);
                r[k]=v.br.tick(v.current,hz,c.sr*2,b,a,mem,free,count);
                continue;
            }
            double x=v.a.tick(v.old,hz,c.sr*2,a,b,mem,free,count),y=v.b.tick(v.current,hz,c.sr*2,a,b,mem,free,count);l[k]=x+(y-x)*v.fade;double xr=v.ar.tick(v.old,hz,c.sr*2,b,a,mem,free,count),yr=v.br.tick(v.current,hz,c.sr*2,b,a,mem,free,count);r[k]=xr+(yr-xr)*v.fade;}double previous=v.fade;v.fade=std::min(1.,v.fade+1./(c.sr*(.05+.45*p(7))));if(previous<1&&v.fade>=1){v.a=v.b;v.ar=v.br;v.old=v.current;}double voices=c.perVoice?(c.gi?kMaxVoices:kMaxVoices):1.;SG_OUT(0,0)[i]=(float)v.l.tick(v.dl.process(static_cast<float>(l[0]),static_cast<float>(l[1])),c.sr,vol,voices);SG_OUT(0,1)[i]=(float)v.r.tick(v.dr.process(static_cast<float>(r[0]),static_cast<float>(r[1])),c.sr,vol,voices);if(v.l.fault||v.r.fault){rollback=true;v.l.fault=v.r.fault=false;}SG_OUT(1,0)[i]=(float)blackbox::bound(v.b.h[0],-1,1);SG_OUT(1,1)[i]=(float)blackbox::bound(v.br.h[0],-1,1);SG_OUT(2,0)[i]=SG_OUT(2,1)[i]=(float)v.l.gain;}}
};

// Dedicated polyphonic, audio-rate controlled instrument models.
template<bool Brass>
struct PhysicalInstrumentNode : VNode<std::conditional_t<Brass,instrument::BrassVoice,instrument::AcousticVoice>>
{
    using State = std::conditional_t<Brass,instrument::BrassVoice,instrument::AcousticVoice>;
    using Base = VNode<State>;
    explicit PhysicalInstrumentNode (const NodeSpec& sp) : Base (sp) {}
    void prepare (float rate) override
    {
        Node::prepare (rate);
        for(auto& voice:this->st) voice=State{};
    }
    void noteOn (int voice,const VoiceInfo&) override
    {
        if constexpr(!Brass) this->st[std::clamp(voice,0,kMaxVoices-1)].retrigger();
    }
    void process (const Ctx& c,const float* const* in,float* const* out) override
    {
        auto& v=this->st[std::clamp(c.voice,0,kMaxVoices-1)];
        const int profile=this->pi(0), modes=this->pi(5);
        for(int i=0;i<c.n;++i)
        {
            const double hz=pitchToFreq(SG_IN(0,0)[i]);
            const bool gate=SG_IN(1,0)[i]>.5f;
            const double vel=SG_IN(2,0)[i];
            const double drive=SG_IN(3,0)[i], bright=SG_IN(4,0)[i], body=SG_IN(5,0)[i];
            const double level=instrument::bounded(SG_IN(6,0)[i],0,4,.8);
            double result;
            if constexpr(Brass) result=v.tick(hz,c.sr,gate,vel,drive,bright,body,profile,modes);
            else result=v.tick(hz,c.sr,gate,vel,drive,bright,body,SG_IN(7,0)[i],profile,modes);
            SG_OUT(0,0)[i]=SG_OUT(0,1)[i]=(float)(result*level);
        }
    }
};

void registerOscModules (Registry& r)
{
    {
        auto s=mk("brass_model","Brass Model",Category::Osc,
            "Band-limited lip-inspired periodic flow and bore radiation model. Six brass profiles, audio-rate pressure, brightness and body.");
        s.params={choice("Profile",std::vector<std::string>(instrument::brassNames.begin(),instrument::brassNames.end())),
                  prm("Pressure",0,1,.65f),prm("Brightness",0,1,.55f),prm("Body",0,1,.55f),
                  prm("Level",0,1,.9f),prmInt("Modes",4,24,16)};
        s.ins={pin("Pitch",SigType::Pitch,-1,InMode::Add,DefSrc::NotePitch),
               pin("Gate",SigType::Gate,-1,InMode::Replace,DefSrc::NoteGate),
               pin("Velocity",SigType::Mod,-1,InMode::Replace,DefSrc::Velocity),
               pin("Pressure",SigType::Mod,1),pin("Brightness",SigType::Mod,2),
               pin("Body",SigType::Mod,3),pin("Level",SigType::Mod,4)};
        s.outs={pout("Out",SigType::Audio)};
        reg<PhysicalInstrumentNode<true>>(r,s);
    }
    {
        auto s=mk("acoustic_model","Acoustic Model",Category::Osc,
            "Damped modal instrument model with stiffness, strike coupling and body radiation. Plucked, struck and sustained profiles. Nyquist-guarded partials.");
        s.params={choice("Profile",std::vector<std::string>(instrument::acousticNames.begin(),instrument::acousticNames.end())),
                  prm("Strike",0,1,.65f),prm("Brightness",0,1,.55f),prm("Body",0,1,.55f),
                  prm("Level",0,1,.9f),prmInt("Modes",4,24,16),prm("Decay",.08f,8,1.4f,"s",.5f)};
        s.ins={pin("Pitch",SigType::Pitch,-1,InMode::Add,DefSrc::NotePitch),
               pin("Gate",SigType::Gate,-1,InMode::Replace,DefSrc::NoteGate),
               pin("Velocity",SigType::Mod,-1,InMode::Replace,DefSrc::Velocity),
               pin("Strike",SigType::Mod,1),pin("Brightness",SigType::Mod,2),
               pin("Body",SigType::Mod,3),pin("Level",SigType::Mod,4),pin("Decay",SigType::Mod,6)};
        s.outs={pout("Out",SigType::Audio)};
        reg<PhysicalInstrumentNode<false>>(r,s);
    }
    {auto s=mk("true_black_box","True Black Box",Category::Osc,"Bounded recurrent neural oscillator. Evolve or Freeze; independent attenuation and frequency guard. Experimental.");s.params={prm("Evolution",0,1,.2f),prm("Freedom",0,1,.5f),prm("Complexity",0,1,.5f),prm("Memory",0,1,.5f),prm("Volume",0,1,.063f),prm("Input A",-1,1,0),prm("Input B",-1,1,0),prm("Continuity",0,1,.5f),choice("Mode",{"Evolve","Freeze"})};s.ins={pin("Pitch",SigType::Pitch,-1,InMode::Add,DefSrc::NotePitch),pin("Neural A",SigType::Mod,5),pin("Neural B",SigType::Mod,6),pin("Memory",SigType::Mod,3),pin("Freedom",SigType::Mod,1),pin("Volume",SigType::Mod,4)};s.outs={pout("Out",SigType::Audio),pout("Neural CV",SigType::Mod),pout("Safety Gain",SigType::Mod)};reg<TrueBlackBoxNode>(r,s);}
    { auto s=mk("beyond_physics", "Beyond Physics", Category::Osc,
      "FP64 modal matter oscillator. Morph string, membrane, plate, shell, crystal and fluid-inspired spectra. Pitch Lock preserves the fundamental; Free Matter allows physical detuning. Force and Strike excite the modal bank. Expand MF for all material controls and audio-rate ports.");
      s.params={prm("Tune",-24,24,0,"st"),prm("Fine",-100,100,0,"ct"),prm("Level",0,1,.8f),
      prm("Mass",.1f,8,1,"x"),prm("Size",.1f,8,1,"x"),prm("Shape",0,5,0),prm("Density",.1f,8,1,"x"),prm("Elasticity",.1f,8,1,"x"),prm("Tension",.1f,8,1,"x"),
      prm("Friction",0,1,.15f),prm("Damping",0,1,.25f),prm("Pressure",.1f,4,1,"x"),prm("Temperature",-100,200,20,"C"),prm("Viscosity",0,1,.1f),prm("Gravity",0,4,1,"x"),prm("Porosity",0,1,.1f),prm("Anisotropy",0,1,.1f),prm("Nonlinearity",0,2,.2f),prm("Coupling",0,1,.2f),prm("Deformation",0,1,.1f),prm("Position",.01f,.99f,.25f),prm("Spread",0,1,.5f),prm("Excitation",0,1,.5f),choice("Pitch Mode",{"Pitch Lock","Free Matter"}),choice("Modes",{"16","32","48","64"},1),choice("Exciter",{"Sustain","Strike"})};
      s.ins={pin("Pitch",SigType::Pitch,-1,InMode::Add,DefSrc::NotePitch),pin("Force",SigType::Audio),pin("Strike",SigType::Gate)};
      for(int j=3;j<23;++j)s.ins.push_back(pin(s.params[j].name,SigType::Mod,j));
      s.ins.push_back(pin("Level",SigType::Mod,2)); s.outs={pout("Out",SigType::Audio)};
      reg<BeyondPhysicsNode>(r,s); }

    auto basic = [&r] (auto tag, std::string id, std::string name, std::string help)
    {
        auto s = mk (std::move (id), std::move (name), Category::Osc, std::move (help));
        oscCommon (s);
        if (decltype (tag)::value == 2)
        {
            s.params.push_back (prm ("Width", 0.01f, 0.99f, 0.5f));
            s.ins.push_back (pin ("Width", SigType::Mod, 4));
        }
        addFMPort (s);
        s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0));
        // v29.14: Edge = the classic reset (PolyBLEP); the others are alias-free (DAFx 2026 spectral resampling)
        s.params.push_back (choice ("Sync Mode", { "Edge", "Spectral Hard", "Mirrored", "Pulsar" }, 0));
        if (decltype (tag)::value == 0) s.params.push_back (choice ("PM Anti-alias", { "Off", "ADAA" }, 0));   // v29.15
        reg<WaveOsc<decltype (tag)::value>> (r, s);
    };
    basic (std::integral_constant<int, 0> {}, "sine", "Sine", "Pure sine oscillator with phase modulation input and an editable drawn-wave source.");
    basic (std::integral_constant<int, 1> {}, "saw", "Saw", "Band-limited sawtooth with an editable drawn-wave source.");
    basic (std::integral_constant<int, 2> {}, "pulse", "Pulse", "Band-limited pulse with PWM and an editable drawn-wave source.");
    basic (std::integral_constant<int, 3> {}, "triangle", "Triangle", "Band-limited triangle with an editable drawn-wave source.");

    { auto s = mk ("wavefolder_osc", "Wavefolder Osc", Category::Osc,
                   "Sine wavefolder with selectable 2x / 4x oversampling, pitch, phase and hard-sync inputs. Fold, symmetry, bias and wet mix have dedicated modulation ports.");
      oscCommon (s);
      s.params.push_back (prm ("Fold", 1, 16, 1, "x", 0.45f));
      s.params.push_back (prm ("Symmetry", -1, 1, 0));
      s.params.push_back (prm ("Bias", -1, 1, 0));
      s.params.push_back (prm ("Mix", 0, 1, 1));
      s.params.push_back (choice ("Quality", { "2x", "4x" }, 0));
      s.ins.push_back (pin ("Fold", SigType::Mod, 4));
      s.ins.push_back (pin ("Symmetry", SigType::Mod, 5));
      s.ins.push_back (pin ("Bias", SigType::Mod, 6));
      s.ins.push_back (pin ("Mix", SigType::Mod, 7));
      addFMPort (s);
      s.editor = "osc";
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0));   // v27: free draw
      reg<WavefolderOscNode> (r, s); }

    { auto s = mk ("supersaw", "Super Saw", Category::Osc, "7 detuned saws with stereo spread.");
      oscCommon (s);
      s.params.push_back (prm ("Detune", 0, 1, 0.35f)); s.params.push_back (prm ("Mix", 0, 1, 0.6f)); s.params.push_back (prm ("Stereo", 0, 1, 0.8f));
      s.params[3] = choice ("Note Reset", { "Random", "Random" });
      s.ins.push_back (pin ("Detune", SigType::Mod, 4)); s.ins.push_back (pin ("Mix", SigType::Mod, 5));
      // param indices: 0 tune 1 fine 2 level 3 reset 4 detune 5 mix 6 stereo
      addFMPort (s);
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0));   // v27: free draw
      reg<SuperSawNode> (r, s); }
    { auto s = mk ("noise", "Noise", Category::Osc, "White / pink / brown / crackle noise.");
      s.params = { choice ("Color", { "White", "Pink", "Brown", "Crackle" }), prm ("Level", 0, 1, 0.5f), choice ("Stereo", { "Mono", "Stereo" }, 1) };
      s.ins = { pin ("Level", SigType::Mod, 1) }; s.outs = { pout ("Out", SigType::Audio) };
      reg<NoiseNode> (r, s); }
    { auto s = mk ("phase_dist", "Phase Distortion", Category::Osc, "Phase distortion oscillator: 8 waves + a drawn Custom wave, alternating wave pairs, DCW, 2x oversampling, "
                   "and two Mutators in series (FM Linear, Osc Sync, PW-Orig, PW-Squeeze, PW-Warp, Harmonic, Phase Dist, WaveStack).");
      oscCommon (s);
      const std::vector<std::string> waves = { "Saw", "Square", "Pulse", "Double Saw", "Saw-Pulse", "Reso Saw", "Reso Tri", "Reso Trap", "Custom (drawn)" };
      s.params.push_back (choice ("Wave 1", waves)); s.params.push_back (choice ("Wave 2", waves));
      s.params.push_back (prm ("DCW", 0, 1, 0.5f)); s.params.push_back (choice ("Quality", { "Normal", "HQ 2x", "Ultra 8x" }, 2));
      s.ins.push_back (pin ("DCW", SigType::Mod, 6));
      addFMPort (s);
      // v15: two Mutators in series (ASM Hydrasynth style)
      const std::vector<std::string> mut = { "Off", "FM Linear", "Osc Sync", "PW-Orig", "PW-Squeeze", "PW-Warp (drawn)", "Harmonic", "Phase Dist", "WaveStack",
                                             "Custom Phase (drawn)", "Custom Shape (drawn)" };
      for (int k = 1; k <= 2; ++k)
      {
          const std::string m = "M" + std::to_string (k) + " ";
          s.params.push_back (choice (m + "Type", mut));
          s.params.push_back (prm (m + "Ratio", 0.25f, 16, 1, "x", 0.4f));
          s.params.push_back (prm (m + "Depth", 0, 1, 0.5f));
          s.params.push_back (prm (m + "Feedback", 0, 1.5f, 0));
          s.params.push_back (prm (m + "Window", 0, 1, 0));
          s.params.push_back (prm (m + "Mix", 0, 1, 1));
          s.ins.push_back (pin (m + "Depth", SigType::Mod, (int) s.params.size() - 4));
      }
      s.editor = "osc";
      reg<PhaseDistNode> (r, s); }
    { auto s = mk ("fm_op", "FM Operator", Category::Osc, "Sine operator with ratio, PM index and self-feedback. Chain several for FM synthesis.");
      oscCommon (s);
      s.params.push_back (prm ("Ratio", 0.125f, 32, 1, "x", 0.4f)); s.params.push_back (prm ("PM Index", 0, 8, 1));
      s.params.push_back (choice ("Freq Mode", { "Ratio", "Fixed" })); s.params.push_back (prm ("Fixed", 0, 20000, 440, "Hz", 0.25f));
      s.params.push_back (prm ("Feedback", 0, 1, 0));
      s.ins.push_back (pin ("Ratio", SigType::Mod, 4)); s.ins.push_back (pin ("Feedback", SigType::Mod, 8));
      addFMPort (s);
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0));   // v27: free draw
      s.params.push_back (choice ("Anti-alias", { "Off", "ADAA (PM)" }, 0));       // v29.15
      reg<FMOpNode> (r, s); }
    { auto s = mk ("karplus", "Pluck", Category::Osc, "Karplus-Strong string: internal noise burst or external exciter.");
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.8f),
                   prm ("Damping", 0, 1, 0.4f), prm ("Burst", 0.1f, 50, 4, "ms", 0.5f), prm ("Decay", 0.05f, 30, 3, "s", 0.4f), prm ("Brightness", 0, 1, 0.7f) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Exciter", SigType::Audio),
                pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Damping", SigType::Mod, 3) };
      s.outs = { pout ("Out", SigType::Audio) };
      addFMPort (s);
      s.params.push_back (choice ("Wave Source", { "Built-in", "Drawn" }, 0));   // v27: free draw
      // v29.19 extended Karplus-Strong (DAFx26 "Sound Matching with a Differentiable Karplus-Strong Algorithm")
      s.params.push_back (prm ("Pick Position", 0, 0.5f, 0));                       // 0 = off; 0.5 = middle of the string
      s.params.push_back (prm ("Strike", 0, 1, 1));                                 // 1 = off (bright); lower = softer, darker pluck
      s.params.push_back (choice ("Exact Tuning", { "Off", "On" }, 0));            // compensate the loop filter's phase delay
      reg<KarplusNode> (r, s); }
}

} // namespace sg
