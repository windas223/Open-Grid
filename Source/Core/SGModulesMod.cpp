// =============================================================================
//  Spectra Grid - phase, LFO, envelope and modulation modules
// =============================================================================
#include "SGNode.h"
#include "SGCurve.h"
#include <type_traits>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

template <class S>
struct VNode : Node { using Node::Node; S st[kMaxVoices] {}; };

static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

static const float kSyncBeats[] = { 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f, 0.75f, 0.375f, 0.1875f, 0.0625f, 8.0f, 16.0f };
static const std::vector<std::string> kSyncNames = { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4T", "1/8T", "1/16T", "1/4.", "1/8.", "1/16.", "1/64", "2/1", "4/1" };

//==============================================================================
// Phase
struct PhasorNode : VNode<std::array<double, 2>>
{
    explicit PhasorNode (const NodeSpec& sp) : VNode (sp) { fm.bind (sp); }
    FMSlot fm;
    void noteOn (int v, const VoiceInfo&) override { if (pi (1)) st[v][0] = p (2); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float ratio = p (0);
        for (int i = 0; i < c.n; ++i)
        {
            float f = pitchToFreq (SG_IN (0, 0)[i]) * ratio;
            if (fm.active()) f = fmFreq (f, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode));
            const float r = SG_IN (1, 0)[i];
            if (r > 0.0f && s[1] <= 0.0f) s[0] = p (2);
            s[1] = r;
            SG_OUT (0, 0)[i] = (float) s[0];
            advancePhase (s[0], f / c.sr);
        }
        copyToRight (out, 0, c.n);
    }
};

struct TempoPhasorNode : Node
{
    using Node::Node;
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        const double beats = kSyncBeats[std::clamp (pi (0), 0, 14)];
        const double pps = c.gi->bpm / 60.0 / (double) c.sr;
        for (int i = 0; i < c.n; ++i)
        {
            const double q = (c.gi->ppq + pps * i) / beats + p (1);
            SG_OUT (0, 0)[i] = (float) (q - std::floor (q));
        }
        copyToRight (out, 0, c.n);
    }
};

struct PhaseOpNode : Node
{
    using Node::Node;
    int op = 0;   // 0 scale, 1 offset, 2 mirror, 3 steps, 4 bend, 5 window(pulse)
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < c.n; ++i)
            {
                const float x = SG_IN (0, ch)[i], a = SG_IN (1, ch)[i];
                float y = x;
                switch (op)
                {
                    case 0: y = wrap01 (x * a); break;
                    case 1: y = wrap01 (x + a); break;
                    case 2: { const float t = wrap01 (x); y = 1.0f - std::abs (2.0f * t - 1.0f); break; }
                    case 3: { const float n = std::max (1.0f, std::round (a)); y = std::floor (wrap01 (x) * n) / n; break; }
                    case 4: { const float t = wrap01 (x); const float k = clampf (a, 0.01f, 0.99f);
                              y = t < k ? 0.5f * t / k : 0.5f + 0.5f * (t - k) / (1.0f - k); break; }
                    default: { const float t = wrap01 (x); y = t < clampf (a, 0.0f, 1.0f) ? 1.0f : 0.0f; break; }
                }
                SG_OUT (0, ch)[i] = y;
            }
    }
};
template <int OP> struct PhaseOp : PhaseOpNode { PhaseOp (const NodeSpec& s) : PhaseOpNode (s) { op = OP; } };

//==============================================================================
// LFO
struct LFONode : VNode<std::array<float, 8>>, CurveHost
{
    // LFO: classic shapes or a freely drawn shape (Shape = Custom)
    // params: 0 Shape 1 Sync 2 Mode 3 Phase 4 Rate 5 Polarity 6 Stereo 7 Sync Rate 8 Depth 9 Smooth 10 Skew
    FMSlot fm;
    LivingCurve living { spec };
    explicit LFONode (const NodeSpec& sp) : VNode (sp)
    {
        fm.bind (sp);
        curves.ui[0] = Curve::preset (Curve::Sine);
        curves.publish (0);
    }
    Rng rngs[kMaxVoices];
    CurveSet<1> curves;
    std::atomic<float> head { 0.0f };
    void prepare (float sr_) override { Node::prepare (sr_); for (int i = 0; i < kMaxVoices; ++i) rngs[i] = Rng (777u + 131u * (uint32_t) i); }
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); }
    void collectGarbage() override { curves.collect(); }
    // st: phase, held, prevHeld, smoothL, retrigPrev, smoothR
    void noteOn (int v, const VoiceInfo&) override
    {
        if (pi (2) == 1) { st[v][0] = p (3); st[v][1] = rngs[v].nextBi(); st[v][2] = st[v][1]; }
    }
    float shape (int sh, float ph, float held, float prev) const noexcept
    {
        switch (sh)
        {
            case 0: return std::sin (ph * kTwoPi);
            case 1: return 1.0f - 4.0f * std::abs (ph - 0.5f) ;
            case 2: return 2.0f * ph - 1.0f;
            case 3: return 1.0f - 2.0f * ph;
            case 4: return ph < 0.5f ? 1.0f : -1.0f;
            case 5: return held;
            case 6: { const float t = ph * ph * (3.0f - 2.0f * ph); return prev + (held - prev) * t; }
            case 7: { const float x = ph < 0.5f ? ph * 2.0f : 2.0f - ph * 2.0f; return x * x * 2.0f - 1.0f; }
            default: return curves.cur[0] ? curves.cur[0]->read (ph) * 2.0f - 1.0f : 0.0f;
        }
    }
    static inline float skewPhase (float ph, float k) noexcept
    {
        if (k == 0.0f) return ph;
        const float m = 0.5f + 0.49f * k;    // move the mid point
        return ph < m ? 0.5f * ph / m : 0.5f + 0.5f * (ph - m) / (1.0f - m);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int sh = pi (0), mode = pi (2);
        int selected[4] {}; for(int k=0;k<4;++k) if(living.selectors[k]>=0) selected[k]=pi(living.selectors[k]);
        const bool unipolar = pi (5) == 1;
        const float stereo = p (6);
        const bool sync = pi (1) == 1;
        const float syncHz = (float) (c.gi->bpm / 60.0 / kSyncBeats[std::clamp (pi (7), 0, 14)]);
        const float smoothMs = p (9), skew = p (10);
        const float ks = smoothMs > 0.05f ? 1.0f - std::exp (-1.0f / (smoothMs * 0.001f * c.sr)) : 1.0f;
        for (int i = 0; i < c.n; ++i)
        {
            float rate = sync ? syncHz : std::max (0.0f, SG_IN (0, 0)[i]);
            if (fm.active()) rate = std::max (0.0f, fmFreq (rate, SG_IN (fm.port, 0)[i], p (fm.amt), pi (fm.mode)));
            const float r = SG_IN (2, 0)[i];
            if (r > 0.0f && s[4] <= 0.0f) s[0] = p (3);
            s[4] = r;
            float ph = s[0];
            if (mode == 2) // tempo locked to song position
            {
                const double q = (c.gi->ppq + c.gi->bpm / 60.0 / c.sr * i) * (sync ? 1.0 / kSyncBeats[std::clamp (pi (7), 0, 14)] : 1.0);
                ph = (float) (q - std::floor (q)) + p (3); ph = wrap01 (ph);
            }
            const float depth = SG_IN (1, 0)[i];
            float yl = shape (sh, skewPhase (ph, skew), s[1], s[2]);
            float yr = stereo != 0.0f ? shape (sh, skewPhase (wrap01 (ph + stereo), skew), s[1], s[2]) : yl;
            if (sh == 8 && curves.cur[0]) {
                const auto left = living.frame(selected,in,i,0), right = living.frame(selected,in,i,1);
                if (left.active) yl = left.read(*curves.cur[0],skewPhase(ph,skew))*2-1;
                if (right.active) yr = right.read(*curves.cur[0],skewPhase(stereo != 0 ? wrap01(ph+stereo) : ph,skew))*2-1;
            }
            // audio-rate LFO: band-limit the jumps of saw / square (PolyBLEP) so it can be used as an oscillator
            const float dt = rate / c.sr;
            if (dt > 0.0004f && dt < 0.5f && skew == 0.0f && mode != 2 && sh >= 2 && sh <= 4)
            {
                auto blep = [dt] (float t) { if (t < dt) { t /= dt; return t + t - t * t - 1.0f; } if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; } return 0.0f; };
                auto fix = [&] (float phase)
                {
                    if (sh == 2) return -blep (phase);
                    if (sh == 3) return blep (phase);
                    return blep (phase) - blep (wrap01 (phase + 0.5f));
                };
                yl += fix (ph);
                yr += stereo != 0.0f ? fix (wrap01 (ph + stereo)) : fix (ph);
            }
                if (unipolar) { yl = yl * 0.5f + 0.5f; yr = yr * 0.5f + 0.5f; }
            s[3] += (yl - s[3]) * ks; s[5] += (yr - s[5]) * ks;
            SG_OUT (0, 0)[i] = s[3] * depth; SG_OUT (0, 1)[i] = s[5] * depth;
            float np = s[0] + rate / c.sr;
            if (np >= 1.0f) { np -= std::floor (np); s[2] = s[1]; s[1] = rngs[c.voice].nextBi(); }
            s[0] = np;
        }
        head.store (s[0], std::memory_order_relaxed);
    }
    // CurveHost
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "LFO Shape"; }
    Curve getCurve (int) const override { return curves.ui[0]; }
    void setCurve (int, const Curve& cv) override { curves.ui[0] = cv; curves.ui[0].sanitize(); curves.publish (0); setParam (0, 8.0f); }
    float playhead (int) const override { return head.load(); }
    std::string xAxisLabel (int) const override { return "cycle"; }
    bool bipolarDisplay (int) const override { return true; }
    void saveExtra (ExtraData& d) const override { curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "curve"); }
};

//==============================================================================
// MSEG (multi-segment envelope / LFO)
// params: 0 Mode 1 Sync 2 Length 3 Beats 4 Loop 5 Loop Start 6 Loop End 7 Depth 8 Polarity 9 Smooth 10 Retrigger 11 Velocity 12 Speed
// MSEG - a Function generator (v16.4): up to 72 breakpoints with per-segment curves,
// Play Mode Envelope (hold at a sustain point) / Loop / One-Shot / Envelope Loop (loop markers while held),
// Retrig Free / Poly / Mono / Legato (Mono and Legato share one phase across voices), Rate in ms / tempo / Hz.
// Parameter indices 0..12 are unchanged from v16.3 (patches, macros and panel bindings keep working); 13.. are new.
struct MSEGNode : Node, CurveHost
{
    static constexpr int kMaxPoints = 72;
    enum { pMode = 0, pSync, pLength, pBeats, pLoop, pLoopStart, pLoopEnd, pDepth, pPolarity, pSmooth, pRetrig, pVelocity, pSpeed,
           pRate, pSustainPt, pGridX, pGridY, pSnap, pDrawCurve };
    enum PlayMode { Envelope = 0, Loop = 1, OneShot = 2, EnvelopeLoop = 3 };
    enum Retrig { Free = 0, Poly = 1, Mono = 2, Legato = 3 };
    struct V { double ph = 1.0; bool running = false, released = false; float prevGate = 0, y = 0, vel = 1; uint32_t seenEpoch = 0; int eoc = 0; };
    V st[kMaxVoices];
    CurveSet<1> curves;
    LivingCurve living { spec };
    std::atomic<float> head { -1.0f };
    // breakpoint x positions for the audio thread (sustain point lookup)
    std::array<std::atomic<float>, kMaxPoints> ptX {};
    std::atomic<int> numPts { 0 };
    // Mono / Legato: one shared phase
    std::atomic<uint32_t> epoch { 1 };
    std::atomic<double> sharedPh { 0.0 };
    std::atomic<int> heldAtBlock { 0 };
    std::atomic<bool> sustaining { false };

    explicit MSEGNode (const NodeSpec& sp) : Node (sp)
    {
        curves.ui[0] = Curve::preset (Curve::ADSR);
        curves.publish (0);
        publishPoints();
    }
    void publishPoints()
    {
        const auto& pts = curves.ui[0].pts;
        const int n = std::min ((int) pts.size(), kMaxPoints);
        for (int i = 0; i < n; ++i) ptX[(size_t) i].store (pts[(size_t) i].x, std::memory_order_relaxed);
        numPts.store (n, std::memory_order_release);
    }
    void beginBlock (const GlobalInfo& g) override { curves.acquireAll(); heldAtBlock.store (g.numHeld, std::memory_order_relaxed); }
    void collectGarbage() override { curves.collect(); }
    void noteOn (int v, const VoiceInfo& vi) override
    {
        st[v].vel = vi.velocity;
        const int rt = pi (pRetrig);
        // Mono: every new note restarts the shared function; Legato: only a note played with no other key held
        if (rt == Mono || (rt == Legato && heldAtBlock.load (std::memory_order_relaxed) <= 1)) epoch.fetch_add (1, std::memory_order_relaxed);
        if (pi (pMode) == Loop && rt == Poly) st[v].ph = 0.0;
    }
    double lengthSeconds (const Ctx& c) const
    {
        const int sm = pi (pSync);
        if (sm == 0) return (double) p (pLength) * 0.001;                                   // Time (ms)
        if (sm == 2) return 1.0 / std::max (0.001, (double) p (pRate));                     // Hz
        // tempo: Straight / Triplet / Dotted turn the chosen value into that kind (1/8 -> 1/8T or 1/8.), Tempo uses it as is
        const int bi = std::clamp (pi (pBeats), 0, 14);
        double beats = kSyncBeats[bi];
        if (sm >= 3)
        {
            const bool trip = bi >= 6 && bi <= 8, dot = bi >= 9 && bi <= 11;
            const double straight = trip ? beats * 1.5 : dot ? beats / 1.5 : beats;
            beats = sm == 3 ? straight : sm == 4 ? straight * 2.0 / 3.0 : straight * 1.5;
        }
        return beats * 60.0 / std::max (1.0, c.gi->bpm);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const CurveTable* tab = curves.cur[0];
        int selected[4] {}; for(int k=0;k<4;++k) if(living.selectors[k]>=0) selected[k]=pi(living.selectors[k]);
        const int mode = std::clamp (pi (pMode), 0, 3);
        const int rt = pi (pRetrig);
        const double lenSamples = std::max (1.0, lengthSeconds (c) * (double) c.sr);
        const int legacyLoop = pi (pLoop);
        double ls = p (pLoopStart), le = p (pLoopEnd);
        if (le < ls) std::swap (ls, le);
        const bool regionOk = le - ls > 1.0e-3;
        const bool bip = pi (pPolarity) == 1;
        const float ks = p (pSmooth) > 0.05f ? 1.0f - std::exp (-1.0f / (p (pSmooth) * 0.001f * c.sr)) : 1.0f;
        const float velAmt = p (pVelocity);
        // sustain point (Envelope mode): x of breakpoint (Sustain Point - 1)
        double susX = -1.0;
        { const int k = pi (pSustainPt) - 1, n = numPts.load (std::memory_order_acquire); if (k >= 0 && k < n) susX = ptX[(size_t) k].load (std::memory_order_relaxed); }
        // Mono / Legato: a new epoch restarts this voice's function too
        const bool shared = rt == Mono || rt == Legato;
        const uint32_t ep = epoch.load (std::memory_order_relaxed);
        if (shared && s.running && s.seenEpoch != ep) { s.ph = 0.0; s.seenEpoch = ep; s.released = false; }
        const int eocLen = std::max (1, (int) (c.sr * 0.002f));
        bool anySus = false;
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (0, 0)[i];
            if (g > 0.0f && s.prevGate <= 0.0f)
            {
                if (shared) { s.ph = s.seenEpoch != ep ? 0.0 : sharedPh.load (std::memory_order_relaxed); s.seenEpoch = ep; }
                else if (mode != Loop || rt != Free) s.ph = 0.0;          // Free only matters in Loop mode (keeps running)
                s.running = true; s.released = false;
            }
            if (g <= 0.0f && s.prevGate > 0.0f) s.released = true;
            s.prevGate = g;
            const double inc = std::max (0.0f, SG_IN (1, 0)[i]) / lenSamples;
            bool ended = false;
            switch (mode)
            {
                case Loop:
                {
                    s.running = true;
                    s.ph += inc;
                    const bool region = legacyLoop != 0 && regionOk;
                    const double a = region ? ls : 0.0, b = region ? le : 1.0;
                    if (s.ph >= b) { s.ph = a + std::fmod (s.ph - b, std::max (1.0e-6, b - a)); ended = true; }
                    break;
                }
                case OneShot:
                    if (s.running) { s.ph += inc; if (s.ph >= 1.0) { s.ph = 1.0; s.running = false; ended = true; } }
                    break;
                case EnvelopeLoop:
                    if (s.running)
                    {
                        s.ph += inc;
                        if (! s.released && regionOk && s.ph >= le) s.ph = ls + std::fmod (s.ph - le, std::max (1.0e-6, le - ls));
                        if (s.ph >= 1.0) { s.ph = 1.0; s.running = false; ended = true; }
                    }
                    break;
                default:    // Envelope
                    if (s.running)
                    {
                        if (susX >= 0.0 && ! s.released && s.ph <= susX && s.ph + inc >= susX) { s.ph = susX; anySus = true; }   // hold until note-off
                        else
                        {
                            s.ph += inc;
                            // v16.3 patches: the old Loop setting (Sustain / Always) still loops the region
                            const bool holdLoop = susX < 0.0 && regionOk && (legacyLoop == 2 || (legacyLoop == 1 && ! s.released));
                            if (holdLoop && s.ph >= le) s.ph = ls + std::fmod (s.ph - le, std::max (1.0e-6, le - ls));
                        }
                        if (s.ph >= 1.0) { s.ph = 1.0; s.running = false; ended = true; }
                    }
                    break;
            }
            if (ended) s.eoc = eocLen;
            float v = tab ? living.frame(selected,in,i,0).read (*tab, (float) std::min (s.ph, 1.0)) : 0.0f;
            if (bip) v = v * 2.0f - 1.0f;
            v *= (1.0f - velAmt) + velAmt * s.vel;
            s.y += (v - s.y) * ks;
            SG_OUT (0, 0)[i] = s.y * SG_IN (2, 0)[i];
            SG_OUT (1, 0)[i] = s.eoc > 0 ? 1.0f : 0.0f;          // End: a short gate at the end of each cycle / run
            if (s.eoc > 0) --s.eoc;
            SG_OUT (2, 0)[i] = (float) std::min (s.ph, 1.0);
        }
        for (int p_ = 0; p_ < 3; ++p_) copyToRight (out, p_, c.n);
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (3, ch)[i] = SG_IN (3, ch)[i] * SG_OUT (0, 0)[i];   // built-in VCA
        if (shared && s.running) sharedPh.store (s.ph, std::memory_order_relaxed);
        head.store ((float) std::min (s.ph, 1.0), std::memory_order_relaxed);
        sustaining.store (anySus, std::memory_order_relaxed);
    }
    // CurveHost
    int numCurves() const override { return 1; }
    std::string curveName (int) const override { return "MSEG"; }
    Curve getCurve (int) const override { return curves.ui[0]; }
    void setCurve (int, const Curve& cv) override
    {
        curves.ui[0] = cv;
        if (curves.ui[0].pts.size() > (size_t) kMaxPoints) curves.ui[0].pts.resize ((size_t) kMaxPoints);
        curves.ui[0].sanitize(); curves.publish (0); publishPoints();
    }
    int loopStartParam (int) const override { return pLoopStart; }
    int loopEndParam (int) const override { return pLoopEnd; }
    float playhead (int) const override { return head.load(); }
    void saveExtra (ExtraData& d) const override { curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "curve"); publishPoints(); }
};

//==============================================================================
// Envelopes
struct EnvelopeState
{
    enum Stage { Idle, Attack, Decay, Hold, Sustain, Release } stage = Idle;
    float level = 0, start = 0, velocity = 1;
    double progress = 0;
    bool gate = false;
};

struct ADSRNode : VNode<EnvelopeState>
{
    using VNode::VNode;
    void prepare (float rate) override { Node::prepare (rate); for (auto& state : st) state = {}; }
    void noteOn (int v, const VoiceInfo& vi) override { st[v].velocity = vi.velocity; st[v].gate = false; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        using E = EnvelopeState;
        auto& state = st[c.voice];
        const bool analog = pi (5) != 0;
        const float velocityGain = lerpf (1.0f, state.velocity, p (6));
        const double samplesPerMs = c.sr * 0.001;
        const auto enter = [&] (E::Stage stage)
        {
            state.stage = stage;
            state.start = state.level;
            state.progress = 0.0;
        };
        for (int i = 0; i < c.n; ++i)
        {
            const bool gate = SG_IN (0, 0)[i] > 0.0f;
            if (gate && ! state.gate) enter (E::Attack);
            if (! gate && state.gate && state.stage != E::Idle && state.stage != E::Hold)
                enter (E::Release);
            state.gate = gate;
            const float sustain = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const auto advance = [&] (float ms)
            {
                state.progress = std::min (1.0, state.progress + 1.0 / std::max (1.0, ms * samplesPerMs));
                return (float) state.progress;
            };
            switch (state.stage)
            {
                case E::Attack:
                {
                    const float t = advance (SG_IN (1, 0)[i]);
                    state.level = lerpf (state.start, 1.0f, analog ? t * (2.0f - t) : t);
                    if (t >= 1.0f) enter (E::Decay);
                    break;
                }
                case E::Decay:
                {
                    const float t = advance (SG_IN (2, 0)[i]);
                    const float remaining = 1.0f - t;
                    state.level = lerpf (sustain, state.start, remaining * remaining * remaining);
                    if (t >= 1.0f) enter (SG_IN (6, 0)[i] > 0.0f ? E::Hold : E::Sustain);
                    break;
                }
                case E::Hold:
                    if (advance (SG_IN (6, 0)[i]) >= 1.0f) enter (gate ? E::Sustain : E::Release);
                    break;
                case E::Sustain: state.level = sustain; break;
                case E::Release:
                {
                    const float remaining = 1.0f - advance (SG_IN (4, 0)[i]);
                    state.level = state.start * remaining * remaining * remaining;
                    if (remaining <= 0.0f) enter (E::Idle);
                    break;
                }
                default: state.level = 0.0f; break;
            }
            const float env = state.level * velocityGain;
            SG_OUT (0, 0)[i] = env;
            SG_OUT (1, 0)[i] = state.stage == E::Idle ? 1.0f : 0.0f;
            for (int ch = 0; ch < 2; ++ch) SG_OUT (2, ch)[i] = SG_IN (5, ch)[i] * env;
        }
        copyToRight (out, 0, c.n); copyToRight (out, 1, c.n);
    }
};

struct ADNode : VNode<std::array<float, 3>>   // one-shot AD (trigger) or AR (gate)
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];  // level, stage, prev
        const bool ar = pi (3) == 1;
        const float A = std::max (0.05f, SG_IN (1, 0)[0]), D = std::max (0.05f, SG_IN (2, 0)[0]);
        const float ka = 1.0f / (A * 0.001f * c.sr);
        const float kd = 1.0f - std::exp (-4.6f / (D * 0.001f * c.sr));
        const float curve = p (4);
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (0, 0)[i];
            if (g > 0.0f && s[2] <= 0.0f) s[1] = 1;
            if (ar && g <= 0.0f && s[1] == 1) s[1] = 2;
            s[2] = g;
            if (s[1] == 1) { s[0] += ka; if (s[0] >= 1.0f) { s[0] = 1.0f; s[1] = ar ? 1.5f : 2.0f; } }
            else if (s[1] == 1.5f) { s[0] = 1.0f; if (g <= 0.0f) s[1] = 2; }
            else if (s[1] == 2) { s[0] += (0.0f - s[0]) * kd; if (s[0] < 1e-5f) { s[0] = 0; s[1] = 0; } }
            const float y = s[0];
            SG_OUT (0, 0)[i] = curve == 0.0f ? y : std::pow (y, 1.0f + curve * 3.0f);
        }
        copyToRight (out, 0, c.n);
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (1, ch)[i] = SG_IN (3, ch)[i] * SG_OUT (0, 0)[i];
    }
};

struct EnvFollowNode : VNode<std::array<float, 2>>
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float ka = 1.0f - std::exp (-1.0f / (std::max (0.01f, p (0)) * 0.001f * c.sr));
        const float kr = 1.0f - std::exp (-1.0f / (std::max (0.01f, p (1)) * 0.001f * c.sr));
        const bool rms = pi (2) == 1;
        const float gain = dbToGain (p (3));
        for (int i = 0; i < c.n; ++i)
        {
            float x = std::max (std::abs (SG_IN (0, 0)[i]), std::abs (SG_IN (0, 1)[i]));
            if (rms) x = x * x;
            s[0] += (x - s[0]) * (x > s[0] ? ka : kr);
            SG_OUT (0, 0)[i] = (rms ? std::sqrt (s[0]) : s[0]) * gain;
        }
        copyToRight (out, 0, c.n);
    }
};

struct SlewNode : VNode<std::array<float, 2>>
{
    using VNode::VNode;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool lin = pi (2) == 1;
        for (int ch = 0; ch < 2; ++ch)
        {
            float& y = st[c.voice][(size_t) ch];
            const float up = std::max (0.01f, SG_IN (1, 0)[0]) * 0.001f * c.sr, dn = std::max (0.01f, SG_IN (2, 0)[0]) * 0.001f * c.sr;
            const float ku = 1.0f - std::exp (-1.0f / up), kd = 1.0f - std::exp (-1.0f / dn);
            for (int i = 0; i < c.n; ++i)
            {
                const float x = SG_IN (0, ch)[i];
                if (lin)
                {
                    const float d = x - y;
                    y += d > 0 ? std::min (d, 1.0f / up) : std::max (d, -1.0f / dn);
                }
                else y += (x - y) * (x > y ? ku : kd);
                SG_OUT (0, ch)[i] = y;
            }
        }
    }
};

//==============================================================================
// Random
struct RandomNode : VNode<std::array<float, 4>>
{
    using VNode::VNode;
    Rng rngs[kMaxVoices];
    void prepare (float sr_) override { Node::prepare (sr_); for (int i = 0; i < kMaxVoices; ++i) rngs[i] = Rng (4242u + 97u * (uint32_t) i); }
    void noteOn (int v, const VoiceInfo&) override { st[v][1] = pi (0) == 0 ? rngs[v].next01() : rngs[v].nextBi(); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];  // prevTrig, value, smooth
        const bool bip = pi (0) == 1;
        const float k = 1.0f - std::exp (-1.0f / (std::max (0.01f, p (1)) * 0.001f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            const float t = SG_IN (0, 0)[i];
            if (t > 0.0f && s[0] <= 0.0f) s[1] = bip ? rngs[c.voice].nextBi() : rngs[c.voice].next01();
            s[0] = t;
            s[2] += (s[1] - s[2]) * k;
            SG_OUT (0, 0)[i] = s[2];
        }
        copyToRight (out, 0, c.n);
    }
};

struct SmoothRandomNode : VNode<std::array<float, 6>>
{
    using VNode::VNode;
    Rng rngs[kMaxVoices];
    void prepare (float sr_) override { Node::prepare (sr_); for (int i = 0; i < kMaxVoices; ++i) rngs[i] = Rng (99u + 7919u * (uint32_t) i); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];  // phase, a, b, c, d (cubic points)
        for (int i = 0; i < c.n; ++i)
        {
            const float rate = std::max (0.0f, SG_IN (0, 0)[i]);
            s[0] += rate / c.sr;
            if (s[0] >= 1.0f) { s[0] -= std::floor (s[0]); s[1] = s[2]; s[2] = s[3]; s[3] = s[4]; s[4] = rngs[c.voice].nextBi(); }
            const float t = s[0];
            const float y0 = s[1], y1 = s[2], y2 = s[3], y3 = s[4];
            const float c0 = y1, c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            SG_OUT (0, 0)[i] = (((c3 * t + c2) * t + c1) * t + c0) * SG_IN (1, 0)[i];
        }
        copyToRight (out, 0, c.n);
    }
};

struct ChaosNode : VNode<std::array<float, 3>>   // Lorenz attractor
{
    using VNode::VNode;
    void prepare (float s) override { Node::prepare (s); for (auto& a : st) a = { 0.1f, 0.0f, 0.0f }; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const float sigma = 10.0f, beta = 8.0f / 3.0f, rho = p (1);
        for (int i = 0; i < c.n; ++i)
        {
            const float dt = clampf (SG_IN (0, 0)[i], 0.0f, 50.0f) / c.sr;
            const float dx = sigma * (s[1] - s[0]), dy = s[0] * (rho - s[2]) - s[1], dz = s[0] * s[1] - beta * s[2];
            s[0] += dx * dt; s[1] += dy * dt; s[2] += dz * dt;
            if (! std::isfinite (s[0])) s = { 0.1f, 0.0f, 0.0f };
            SG_OUT (0, 0)[i] = s[0] * 0.05f; SG_OUT (1, 0)[i] = s[1] * 0.04f; SG_OUT (2, 0)[i] = (s[2] - 25.0f) * 0.04f;
        }
        for (int p = 0; p < 3; ++p) copyToRight (out, p, c.n);
    }
};

//==============================================================================
// Step sequencer
struct StepSeqState
{
    int index = 0, elapsed = 0, period = 0;
    float value = 0;
    bool clock = false, reset = false, fired = false;
    double origin = 0;
};

struct StepSeqNode : VNode<StepSeqState>
{
    using VNode::VNode;
    void prepare (float rate) override { Node::prepare (rate); for (auto& state : st) state = {}; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[c.voice];
        const int steps = std::clamp (pi (0), 1, 16);
        const bool external = pi (3) == 1;
        const auto wires = connectedIns.load (std::memory_order_relaxed);
        const bool armed = external ? (wires & 1u) != 0 : (wires & 4u) != 0;
        if (!armed || (!external && !c.gi->playing))
        {
            s = {};
            for (int j=0; j<6; ++j) std::fill_n(out[j], c.n, 0.f);
            displayValue.store(-1.f, std::memory_order_relaxed);
            return;
        }
        const float gateLen = p (2);
        const float glide = p (4);
        const float slew = glide > 0.01f ? 1.0f - std::exp (-1000.0f / (glide * c.sr)) : 1.0f;
        const double beats = kSyncBeats[std::clamp (pi (1), 0, 14)];
        const double bpm = std::isfinite (c.gi->bpm) ? std::clamp (c.gi->bpm, 1.0, 1000.0) : 120.0;
        const double beatPerSample = bpm / (60.0 * c.sr);
        const double ppq = std::isfinite (c.gi->ppq) ? c.gi->ppq : 0.0;
        for (int i = 0; i < c.n; ++i)
        {
            const bool clock = SG_IN (0, 0)[i] > 0.0f;
            const bool reset = SG_IN (1, 0)[i] > 0.0f;
            const bool run = !(wires & 4u) || SG_IN (2, 0)[i] > 0.0f;
            const double hostBeat = ppq + (c.gi->playing ? beatPerSample * i : 0.0);
            if (reset && ! s.reset)
            {
                s.index = s.elapsed = s.period = 0;
                s.fired = false;
                s.origin = hostBeat;
            }
            s.reset = reset;
            bool open = false;
            if (external)
            {
                if (run && clock && ! s.clock)
                {
                    s.period = s.fired ? std::max (1, s.elapsed) : (int) (beats / beatPerSample);
                    s.index = s.fired ? (s.index + 1) % steps : 0;
                    s.elapsed = 0;
                    s.fired = true;
                }
                open = run && s.fired && (float) s.elapsed < gateLen * (float) s.period;
                if (! run) { s.fired = false; s.index = 0; }
                s.elapsed = std::min (s.elapsed + 1, 1000000000);
            }
            else if (run && c.gi->playing)
            {
                const double pos = (hostBeat - s.origin) / beats;
                const double whole = std::floor (pos);
                s.index = (int) std::fmod (std::fmod (whole, steps) + steps, steps);
                open = pos - whole < gateLen;
            }
            s.clock = clock;
            if (!run || (external && !s.fired))
            {
                s.value = 0.f;
                for (int j=0; j<3; ++j) SG_OUT(j, 0)[i] = 0.f;
                continue;
            }
            const int idx = s.index % steps;
            s.value += (p (5 + idx) - s.value) * slew;
            SG_OUT (0, 0)[i] = s.value;
            SG_OUT (1, 0)[i] = open && p (21 + idx) > 0.5f ? 1.0f : 0.0f;
            SG_OUT (2, 0)[i] = (float) idx;
        }
        displayValue.store ((float) (s.index % steps), std::memory_order_relaxed);
        for (int port = 0; port < 3; ++port) copyToRight (out, port, c.n);
    }
};

//==============================================================================
void registerModModules (Registry& r)
{
    { auto s = mk ("phasor", "Phasor", Category::Phase, "Ramp 0..1 at the given pitch: the phase source for phase-driven modules.");
      s.params = { prm ("Ratio", 0.01f, 32, 1, "x", 0.4f), choice ("Note Reset", { "Off", "On" }, 1), prm ("Start", 0, 1, 0) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Phase", SigType::Phase) }; addFMPort (s); reg<PhasorNode> (r, s); }
    { auto s = mk ("tempo_phasor", "Tempo Phasor", Category::Phase, "Phase locked to host song position.");
      s.params = { choice ("Length", kSyncNames, 2), prm ("Offset", 0, 1, 0) };
      s.outs = { pout ("Phase", SigType::Phase) }; reg<TempoPhasorNode> (r, s); }
    auto phaseOp = [&r] (auto tag, std::string id, std::string name, std::string pn, float mn, float mx, float df, std::string help)
    {
        using T = PhaseOp<decltype (tag)::value>;
        auto s = mk (std::move (id), std::move (name), Category::Phase, std::move (help));
        s.params = { prm (pn, mn, mx, df) };
        s.ins = { pin ("Phase", SigType::Phase), pin (pn, SigType::Mod, 0) };
        s.outs = { pout ("Phase", SigType::Phase) };
        reg<T> (r, s);
    };
    phaseOp (std::integral_constant<int, 0> {}, "phase_scale", "Phase Scale", "Ratio", -16, 16, 2, "Multiplies and wraps phase (sync-like)");
    phaseOp (std::integral_constant<int, 1> {}, "phase_offset", "Phase Offset", "Offset", -1, 1, 0.25f, "Adds to phase and wraps");
    phaseOp (std::integral_constant<int, 2> {}, "phase_mirror", "Phase Mirror", "Unused", 0, 1, 0, "Triangle-folds the phase");
    phaseOp (std::integral_constant<int, 3> {}, "phase_steps", "Phase Steps", "Steps", 1, 64, 8, "Quantizes phase into N steps");
    phaseOp (std::integral_constant<int, 4> {}, "phase_bend", "Phase Bend", "Knee", 0.01f, 0.99f, 0.5f, "Phase-distortion style knee bend");
    phaseOp (std::integral_constant<int, 5> {}, "phase_pulse", "Phase Pulse", "Width", 0, 1, 0.5f, "Phase to pulse gate with width");

    { auto s = mk ("lfo", "LFO", Category::LFO, "LFO: classic shapes or a freely drawn shape (double-click to edit; editing switches Shape to Custom), skew, smoothing, tempo sync, retrigger, song-locked mode and stereo offset.");
      s.params = { choice ("Shape", { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H", "Smooth Rnd", "Parabola", "Custom" }),
                   choice ("Sync", { "Hz", "Tempo" }), choice ("Mode", { "Free", "Retrigger", "Song" }, 1),
                   prm ("Phase", 0, 1, 0), prm ("Rate", 0, 20000, 2, "Hz", 0.18f), choice ("Polarity", { "Bipolar", "Unipolar" }),
                   prm ("Stereo", -0.5f, 0.5f, 0), choice ("Sync Rate", kSyncNames, 2), prm ("Depth", -1, 1, 1),
                   prm ("Smooth", 0, 200, 0, "ms", 0.4f), prm ("Skew", -1, 1, 0) };
      s.ins = { pin ("Rate", SigType::Mod, 4), pin ("Depth", SigType::Mod, 8), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Mod) }; s.editor = "curve"; addFMPort (s); reg<LFONode> (r, s); }
    { auto s = mk ("mseg", "MSEG", Category::Envelope, "Function generator: up to 72 breakpoints with curved segments; Envelope (sustain point), Loop, One-Shot and Envelope Loop modes; "
                   "Free / Poly / Mono / Legato retrigger; rate in ms, tempo (straight / triplet / dotted) or Hz; scale, polarity, smoothing. Double-click for the editor: "
                   "draw modes (Free, Steps, Ramp Up / Down), grid and snap, shift, x2, basic shapes and presets.");
      // indices 0..12 as in v16.3 (choice lists only grew: "LFO" is now "Loop", "On Note" is "Poly"); 13.. new
      s.params = { choice ("Mode", { "Envelope", "Loop", "One-Shot", "Envelope Loop" }), choice ("Sync", { "Time", "Tempo", "Hz", "Straight", "Triplet", "Dotted" }),
                   prm ("Length", 5, 600000, 1200, "ms", 4.0f),
                   choice ("Beats", kSyncNames, 0), choice ("Loop", { "Off", "Sustain", "Always" }, 0), prm ("Loop Start", 0, 1, 0.35f),
                   prm ("Loop End", 0, 1, 0.7f), prm ("Depth", -1, 1, 1), choice ("Polarity", { "Unipolar", "Bipolar" }),
                   prm ("Smooth", 0, 5000, 0, "ms", 4.0f), choice ("Retrigger", { "Free", "Poly", "Mono", "Legato" }, 1), prm ("Velocity", 0, 1, 0),
                   prm ("Speed", 0.01f, 64, 1, "x", 4.0f),
                   prm ("Rate", 0.001f, 500, 1, "Hz", 4.0f), prmInt ("Sustain Point", 0, 72, 4), prmInt ("Grid X", 1, 64, 16), prmInt ("Grid Y", 1, 32, 8),
                   choice ("Snap", { "Off", "On" }, 1), choice ("Draw Curve", { "Off", "On" }, 0) };
      s.ins = { pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Speed", SigType::Mod, 12), pin ("Depth", SigType::Mod, 7),
                pin ("In", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Mod), pout ("End", SigType::Gate), pout ("Phase", SigType::Phase), pout ("VCA", SigType::Audio) };
      s.editor = "curve"; reg<MSEGNode> (r, s); }
    { auto s = mk ("adsr", "ADHSR", Category::Envelope, "Attack, Decay, Hold, Sustain and Release envelope with built-in stereo VCA. Hold sets the minimum time at the decay endpoint before release.");
      s.params = { prm ("Attack", 0.05f, 600000, 5, "ms", 4.0f), prm ("Decay", 1, 600000, 300, "ms", 4.0f), prm ("Sustain", 0, 1, 0.7f),
                   prm ("Release", 0, 600000, 400, "ms", 4.0f), prm ("Hold", 0, 600000, 0, "ms", 4.0f), choice ("Attack Shape", { "Linear", "Analog" }, 1),
                   prm ("Velocity", 0, 1, 0.5f) };
      s.ins = { pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Attack", SigType::Mod, 0),
                pin ("Decay", SigType::Mod, 1), pin ("Sustain", SigType::Mod, 2), pin ("Release", SigType::Mod, 3), pin ("In", SigType::Audio),
                pin ("Hold", SigType::Mod, 4) };
      s.outs = { pout ("Env", SigType::Mod), pout ("Idle", SigType::Gate), pout ("Out", SigType::Audio) }; reg<ADSRNode> (r, s); }
    { auto s = mk ("ad", "AD / AR", Category::Envelope, "Simple one-shot AD or gated AR envelope with a built-in VCA (In -> Out), e.g. for plucks and drums.");
      s.params = { prm ("Attack", 0.05f, 600000, 2, "ms", 4.0f), prm ("Decay", 0.05f, 600000, 200, "ms", 4.0f), prm ("Unused", 0, 1, 0),
                   choice ("Mode", { "AD", "AR" }), prm ("Curve", 0, 1, 0) };
      s.ins = { pin ("Trig", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Attack", SigType::Mod, 0), pin ("Decay", SigType::Mod, 1), pin ("In", SigType::Audio) };
      s.outs = { pout ("Env", SigType::Mod), pout ("Out", SigType::Audio) }; reg<ADNode> (r, s); }
    { auto s = mk ("env_follow", "Env Follower", Category::Envelope, "Amplitude follower (peak / RMS).");
      s.params = { prm ("Attack", 0.01f, 600000, 5, "ms", 4.0f), prm ("Release", 1, 600000, 120, "ms", 4.0f), choice ("Detect", { "Peak", "RMS" }), prm ("Gain", -24, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Env", SigType::Mod) }; reg<EnvFollowNode> (r, s); }
    { auto s = mk ("slew", "Slew / Lag", Category::Envelope, "Smooths jumps of modulation signals with separate Rise / Fall times. For pitch portamento use the Glide module (one knob, keyboard-style).");
      s.params = { prm ("Rise", 0.01f, 600000, 50, "ms", 4.0f), prm ("Fall", 0.01f, 600000, 50, "ms", 4.0f), choice ("Shape", { "Exponential", "Linear" }) };
      s.ins = { pin ("In", SigType::Mod), pin ("Rise", SigType::Mod, 0), pin ("Fall", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<SlewNode> (r, s); }

    { auto s = mk ("random", "Random", Category::LFO, "New random value per trigger / note.");
      s.params = { choice ("Range", { "0..1", "-1..1" }), prm ("Smooth", 0.01f, 2000, 1, "ms", 0.35f) };
      s.ins = { pin ("Trig", SigType::Gate) }; s.outs = { pout ("Out", SigType::Mod) }; reg<RandomNode> (r, s); }
    { auto s = mk ("smooth_random", "Drift", Category::LFO, "Smooth cubic random motion (analog drift).");
      s.params = { prm ("Rate", 0, 20000, 0.5f, "Hz", 0.18f), prm ("Depth", 0, 1, 1) };
      s.ins = { pin ("Rate", SigType::Mod, 0), pin ("Depth", SigType::Mod, 1) };
      s.outs = { pout ("Out", SigType::Mod) }; reg<SmoothRandomNode> (r, s); }
    { auto s = mk ("chaos", "Chaos", Category::LFO, "Lorenz attractor (3 correlated chaotic outputs).");
      s.params = { prm ("Speed", 0, 50, 1, "x", 0.4f), prm ("Rho", 10, 60, 28) };
      s.ins = { pin ("Speed", SigType::Mod, 0) };
      s.outs = { pout ("X", SigType::Mod), pout ("Y", SigType::Mod), pout ("Z", SigType::Mod) }; reg<ChaosNode> (r, s); }

    { auto s = mk ("step_seq", "Step Sequencer", Category::LFO, "Draw 16 values and gates in the full editor. Connect Clock for external pulses. Host Transport requires a high Run input. Reset returns to step one.");
      s.params = { prmInt ("Steps", 1, 16, 8), choice ("Rate", kSyncNames, 4), prm ("Gate Len", 0.01f, 1, 0.5f),
                   choice ("Clock", { "Host Transport", "External Clock" }, 1), prm ("Glide", 0, 1000, 0, "ms", 0.4f) };
      for (int i = 0; i < 16; ++i) s.params.push_back (prm ("Step " + std::to_string (i + 1), -1, 1, (i % 4 == 0) ? 0.5f : 0.0f));
      for (int i = 0; i < 16; ++i) s.params.push_back (choice ("Gate " + std::to_string (i + 1), { "Off", "On" }, 1));
      s.ins = { pin ("Clock", SigType::Gate), pin ("Reset", SigType::Gate),
                pin ("Run", SigType::Gate, -1, InMode::Replace, DefSrc::Constant, 0.0f) };
      s.outs = { pout ("Value", SigType::Mod), pout ("Gate", SigType::Gate), pout ("Step", SigType::Mod) };
      s.editor = "steps"; reg<StepSeqNode> (r, s); }
}

} // namespace sg
