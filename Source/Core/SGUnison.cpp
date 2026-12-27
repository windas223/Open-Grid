// =============================================================================
//  Spectra Grid - per-oscillator unison
//
//  Every oscillator module has a dedicated section:
//    Uni Voices 1..32, Uni Detune (cents across the stack), Uni Mode (Linear,
//    Dense Center, Supersaw, Analog Random), Uni Spread (stereo), Uni Blend
//    (side voices vs. the center), Uni Phase (random start phase per voice),
//    Drift (slow analog pitch wander, also with one voice).
//  It works for any oscillator: the module is copied (message thread), each copy
//  plays the same voices with its own state, a pitch offset (and a phase offset
//  through the PM input where there is one); the outputs are panned and mixed.
//  With Uni Voices = 1 and Drift = 0 nothing changes (the module runs as before).
// =============================================================================
#include "SGNode.h"
#include <cstring>
#include <memory>
#include <limits>
#include <atomic>
#include <cmath>

namespace sg
{
struct UniCore
{
    explicit UniCore (Node& n) : o (n)
    {
        auto find = [&n] (const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; };
        pV = find ("Uni Voices"); pDet = find ("Uni Detune"); pMode = find ("Uni Mode"); pSpread = find ("Uni Spread");
        pBlend = find ("Uni Blend"); pPhase = find ("Uni Phase"); pDrift = find ("Uni Drift");
        pReset = find ("Note Reset");
        for (int i = 0; i < (int) n.spec.ins.size(); ++i)
        {
            if (n.spec.ins[(size_t) i].name == "Pitch" && n.spec.ins[(size_t) i].type == SigType::Pitch && pitchPort < 0) pitchPort = i;
            if (n.spec.ins[(size_t) i].name == "PM" && pmPort < 0) pmPort = i;
        }
        uint32_t x = 0x2545F491u;
        for (int k = 0; k < kMaxUnisonVoices; ++k) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; analog[k] = (float) ((x >> 8) * (1.0 / 8388608.0) - 1.0); }
        analog[0] = 0.0f;
        for (int v = 0; v < kMaxVoices; ++v) seed[v] = 0x9E3779B9u * (uint32_t) (v + 7);
    }
    Node& o;
    int pV = -1, pDet = -1, pMode = -1, pSpread = -1, pBlend = -1, pPhase = -1, pDrift = -1, pitchPort = -1, pmPort = -1, pReset = -1;
    bool seeded[kMaxVoices] {};
    struct Set { std::vector<std::shared_ptr<Node>> clones; };
    RTObject<Set> pub;
    Set* cur = nullptr;                       // audio thread (acquired in blockStart)
    // message thread
    size_t uiCount = 0; float uiSr = 0; int uiReserve = 0; uint64_t uiHash = 0; int tick = 0;
    // per voice (each voice runs on one thread at a time)
    float phase[kMaxVoices][kMaxUnisonVoices] {};
    float drift[kMaxVoices][kMaxUnisonVoices] {}, driftTo[kMaxVoices][kMaxUnisonVoices] {};
    // Per-note gain and pitch state lets newly enabled voices fade in and
    // voices removed from the stack fade out over a few milliseconds.
    float gainL[kMaxVoices][kMaxUnisonVoices] {}, gainR[kMaxVoices][kMaxUnisonVoices] {};
    float centsNow[kMaxVoices][kMaxUnisonVoices] {};
    bool gainInitialized[kMaxVoices] {};
    bool stackInit[kMaxVoices] {};
    bool freeRun[kMaxVoices] {};              // v29.20            // v30: fast stack lanes started for this note
    std::atomic<bool> everStack { false };   // written by the voice threads
    std::vector<float> lastParams;            // v30: parameters last copied to the copies (copy only what changed)
    uint32_t seed[kMaxVoices] {};
    float analog[kMaxUnisonVoices] {};
};

void destroyUnison (UniCore* u) noexcept { delete u; }

bool unisonActive (const UniCore& u) noexcept
{
    if (u.pitchPort < 0) return false;
    // Keep the wrapper active after unison has been used so its per-note
    // gains can fade any removed voices to silence. Once allocated, its
    // single-voice path only processes the base oscillator.
    // (a stack oscillator stays in the unison path once used, so lanes that were switched off can fade out)
    const bool voices = u.o.hasUnisonStack() ? (u.pV >= 0 && u.o.pi (u.pV) > 1) || u.everStack.load (std::memory_order_relaxed)
                                             : u.cur != nullptr && ! u.cur->clones.empty();
    return voices || (u.pDrift >= 0 && u.o.p (u.pDrift) > 0.0f);
}

void unisonNoteOn (UniCore& u, int v, const VoiceInfo& vi)
{
    if (v < 0 || v >= kMaxVoices) return;
    if (u.cur == nullptr) u.cur = u.pub.acquire();       // v29.20: the very first note also reaches the unison copies
    u.gainInitialized[v] = false;
    // v60: Note Reset = Free keeps every unison lane running across notes (no phase reset, no new random start
    // phases); Reset restarts them on each note. Both used to restart - Free and Reset sounded the same.
    // v29.20: Free = every lane free-running, caught at a random moment: new random phases on every note (an idle voice's
    // lanes are frozen, so continuing them sounded like Reset). Reset = the same start phases on every note (lane 0 at 0,
    // the others at fixed offsets scaled by Uni Phase): identical attacks.
    const bool freeRun = u.pReset >= 0 && u.o.pi (u.pReset) == 0;
    u.freeRun[v] = freeRun;
    u.stackInit[v] = false;
    u.seeded[v] = true;
    uint32_t x = freeRun ? (u.seed[v] = u.seed[v] * 1664525u + 1013904223u) | 1u : 0x9E3779B9u;
    for (int k = 0; k < kMaxUnisonVoices; ++k) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; u.phase[v][k] = (float) ((x >> 8) * (1.0 / 16777216.0)); }
    if (u.cur != nullptr) for (auto& c : u.cur->clones) c->noteOn (v, vi);
}

void unisonBlock (UniCore& u, float coeff, const GlobalInfo& g)
{
    u.cur = u.pub.acquire();
    if (u.cur == nullptr) return;
    if (u.cur->clones.empty()) return;
    // v30: copy only the parameters that changed since the last block (a stack of 16 copies x 60 parameters every
    // block was a large part of the unison overhead)
    const int np = u.o.numParams();
    if ((int) u.lastParams.size() != np) u.lastParams.assign ((size_t) np, std::numeric_limits<float>::quiet_NaN());
    for (int i = 0; i < np; ++i)
    {
        const float v = u.o.p (i);
        if (v == u.lastParams[(size_t) i]) continue;
        u.lastParams[(size_t) i] = v;
        for (auto& c : u.cur->clones) c->setParam (i, v);
    }
    for (auto& c : u.cur->clones)
    {
        c->advanceParameterRamps (g);
        c->beginBlock (g);
    }
}

static uint64_t hashExtra (const ExtraData& e)
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h] (const void* d, size_t n) { auto* b = static_cast<const unsigned char*> (d); for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } };
    for (auto& [k, v] : e.arrays) { mix (k.data(), k.size()); mix (v.data(), v.size() * sizeof (float)); }
    for (auto& [k, v] : e.strings) { mix (k.data(), k.size()); mix (v.data(), v.size()); }
    return h;
}

void Node::unisonMaintain()
{
    if (pUniVoices < 0) return;
    const int voices = std::clamp (pi (pUniVoices), 1, kMaxUnisonVoices);
    UniCore* u = uni.load();
    if (u == nullptr)
    {
        if (voices <= 1 && p (pUniVoices + 6) <= 0.0f) return;     // nothing to do until Uni Voices > 1 or Drift > 0
        u = new UniCore (*this);
        uni.store (u, std::memory_order_release);
    }
    const size_t need = hasUnisonStack() ? 0 : (size_t) (voices - 1);      // v30: stack oscillators need no copies
    // Keep already allocated voices when Uni Voices is reduced. runUnison
    // fades those lanes out; growing the stack still allocates on this thread.
    bool rebuild = need > u->uiCount || sr != u->uiSr || voiceReserve != u->uiReserve;
    ExtraData ex;
    bool haveEx = false;
    if (! rebuild && need > 0 && (++u->tick % 6) == 0)
    {
        saveExtra (ex); haveEx = true;                 // the module's tables / partials changed: copy them again
        if (hashExtra (ex) != u->uiHash) rebuild = true;
    }
    if (! rebuild) { u->pub.collect(); return; }
    u->lastParams.clear();                                                  // new copies: copy every parameter once
    if (! haveEx) saveExtra (ex);
    const size_t cloneCount = std::max (need, u->uiCount);
    auto set = std::make_unique<UniCore::Set>();
    if (const auto* t = Registry::get().find (spec.id))
        for (size_t k = 0; k < cloneCount; ++k)
        {
            std::shared_ptr<Node> c (t->make (t->spec));
            if (! ex.empty()) c->loadExtra (ex);
            for (int i = 0; i < numParams() && i < c->numParams(); ++i) c->setParam (i, p (i));
            c->prepare (sr);
            c->preparedSr = sr;
            c->setVoiceReserve (voiceReserve);
            c->snapSmoothing();
            set->clones.push_back (std::move (c));
        }
    u->uiCount = cloneCount; u->uiSr = sr; u->uiReserve = voiceReserve; u->uiHash = hashExtra (ex);
    u->pub.publish (std::move (set));
}

// pitch offsets (cents) of the stack, centre voice first, for N voices
static void layout (const UniCore& u, int N, int mode, float detune, float spread, float blend, float* cents, float* gl, float* gr)
{
    float xs[kMaxUnisonVoices];
    for (int k = 0; k < N; ++k) xs[k] = N == 1 ? 0.0f : -1.0f + 2.0f * (float) k / (float) (N - 1);
    std::sort (xs, xs + N, [] (float a, float b) { return std::abs (a) < std::abs (b) || (std::abs (a) == std::abs (b) && a < b); });
    const float inner = std::abs (xs[0]);
    float g2 = 0.0f, g[kMaxUnisonVoices];
    for (int k = 0; k < N; ++k)
    {
        const float x = xs[k], ax = std::abs (x), sg = x < 0.0f ? -1.0f : 1.0f;
        float d = 0.0f;
        switch (mode)
        {
            case 1:  d = sg * ax * ax; break;                                   // dense center (Virus-like)
            case 2:  d = sg * (0.12f * ax + 0.88f * ax * ax * ax); break;       // JP-8000 supersaw curve
            case 3:  d = N == 1 ? 0.0f : u.analog[k]; break;                    // analog: fixed random offsets
            default: d = x; break;                                              // linear
        }
        cents[k] = d * detune * 0.5f;
        g[k] = (ax <= inner + 1.0e-6f) ? 1.0f : blend;
        g2 += g[k] * g[k];
        const float pan = clampf (x * spread, -1.0f, 1.0f);
        gl[k] = std::cos ((pan + 1.0f) * kPi * 0.25f) * 1.41421356f;
        gr[k] = std::sin ((pan + 1.0f) * kPi * 0.25f) * 1.41421356f;
    }
    const float norm = N == 1 ? 1.0f : 1.0f / std::sqrt (std::max (1.0e-6f, g2));
    for (int k = 0; k < N; ++k) { gl[k] *= g[k] * norm; gr[k] *= g[k] * norm; }
}

void runUnison (UniCore& u, const Ctx& c0, const float* const* in, float* const* out)
{
    Node& o = u.o;
    const int nIn = (int) o.spec.ins.size(), nOut = (int) o.spec.outs.size();
    const int v = std::clamp (c0.voice, 0, kMaxVoices - 1);
    const bool stack = o.hasUnisonStack();
    const int avail = stack ? kMaxUnisonVoices : 1 + (u.cur != nullptr ? (int) u.cur->clones.size() : 0);
    const int N = std::clamp (std::min (o.pi (u.pV), avail), 1, kMaxUnisonVoices);
    if (nIn > 64 || nOut > 8) { o.process (c0, in, out); return; }
    float cents[kMaxUnisonVoices], gl[kMaxUnisonVoices], gr[kMaxUnisonVoices];
    layout (u, N, o.pi (u.pMode), o.p (u.pDet), o.p (u.pSpread), o.p (u.pBlend), cents, gl, gr);
    // analog drift: each stack voice wanders slowly (up to +-15 cents), new target every ~0.4 s
    const float driftAmt = u.pDrift >= 0 ? o.p (u.pDrift) * 15.0f : 0.0f;
    if (driftAmt > 0.0f)
    {
        uint32_t& x = u.seed[v];
        const float pChange = (float) c0.n / (0.4f * c0.sr), smooth = 1.0f - std::exp (-(float) c0.n / (0.25f * c0.sr));
        for (int k = 0; k < N; ++k)
        {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            if ((x >> 8) * (1.0f / 16777216.0f) < pChange) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; u.driftTo[v][k] = (float) ((x >> 8) * (2.0 / 16777216.0) - 1.0); }
            u.drift[v][k] += (u.driftTo[v][k] - u.drift[v][k]) * smooth;
        }
    }
    const float phAmt = u.pPhase >= 0 ? o.p (u.pPhase) : 0.0f;
    const bool audio[8] = { nOut > 0 && o.spec.outs[0].type == SigType::Audio, nOut > 1 && o.spec.outs[1].type == SigType::Audio,
                            nOut > 2 && o.spec.outs[2].type == SigType::Audio, nOut > 3 && o.spec.outs[3].type == SigType::Audio,
                            nOut > 4 && o.spec.outs[4].type == SigType::Audio, nOut > 5 && o.spec.outs[5].type == SigType::Audio,
                            nOut > 6 && o.spec.outs[6].type == SigType::Audio, nOut > 7 && o.spec.outs[7].type == SigType::Audio };
    // Bounded stack storage avoids the first-use heap allocation and its
    // possible audio-thread CPU spike. The arrays are written before use.
    struct Scratch { float pitchB[2][kMaxBlock], pmB[2][kMaxBlock], tmp[16][kMaxBlock], acc[16][kMaxBlock]; const float* ip[128]; float* op[16]; float gainB[2][kMaxBlock]; } scratch;
    auto& pitchB = scratch.pitchB; auto& pmB = scratch.pmB; auto& tmp = scratch.tmp; auto& acc = scratch.acc;
    auto& ip = scratch.ip; auto& op = scratch.op; auto& gainB = scratch.gainB;
    int processN = N;
    for (int k = N; k < avail; ++k)
        if (u.gainL[v][k] > 1.0e-5f || u.gainR[v][k] > 1.0e-5f) processN = k + 1;
    if (! u.gainInitialized[v])
    {
        for (int k = 0; k < avail; ++k)
        {
            u.gainL[v][k] = k < N ? gl[k] : 0.0f;
            u.gainR[v][k] = k < N ? gr[k] : 0.0f;
            if (k < N) u.centsNow[v][k] = cents[k];
        }
        u.gainInitialized[v] = true;
    }
    if (stack)
    {
        // v30 fast stack: the oscillator plays every lane itself
        double ratio[kMaxUnisonVoices]; float g0L[kMaxUnisonVoices], g0R[kMaxUnisonVoices], g1L[kMaxUnisonVoices], g1R[kMaxUnisonVoices], ph0[kMaxUnisonVoices];
        const float gainCoeff = 1.0f - std::exp (-(float) c0.n / (0.005f * c0.sr));
        for (int k = 0; k < processN; ++k)
        {
            const float targetCents = k < N ? cents[k] + (driftAmt > 0.0f ? u.drift[v][k] * driftAmt : 0.0f) : u.centsNow[v][k];
            if (u.gainL[v][k] <= 1.0e-5f && u.gainR[v][k] <= 1.0e-5f) u.centsNow[v][k] = targetCents;
            else u.centsNow[v][k] += (targetCents - u.centsNow[v][k]) * gainCoeff;
            ratio[k] = std::exp2 ((double) u.centsNow[v][k] / 1200.0);
            const float targetL = k < N ? gl[k] : 0.0f, targetR = k < N ? gr[k] : 0.0f;
            g0L[k] = u.gainL[v][k]; g0R[k] = u.gainR[v][k];
            u.gainL[v][k] += (targetL - u.gainL[v][k]) * gainCoeff;
            u.gainR[v][k] += (targetR - u.gainR[v][k]) * gainCoeff;
            g1L[k] = u.gainL[v][k]; g1R[k] = u.gainR[v][k];
            ph0[k] = k == 0 ? 0.0f : u.phase[v][k] * (u.freeRun[v] ? 1.0f : phAmt);     // Free: fully random lanes
        }
        u.everStack.store (true, std::memory_order_relaxed);
        const bool reset = ! u.stackInit[v];
        u.stackInit[v] = true;
        if (o.processUnisonStack (c0, in, out, processN, ratio, g0L, g0R, g1L, g1R, ph0, reset)) return;
        o.process (c0, in, out);
        return;
    }
    for (int off = 0; off < c0.n; off += kMaxBlock)
    {
        const int n = std::min (kMaxBlock, c0.n - off);
        const float gainCoeff = 1.0f - std::exp (-(float) n / (0.005f * c0.sr));
        Ctx c = c0; c.n = n;
        for (int k = 0; k < nIn * 2; ++k) ip[k] = in[k] + off;
        for (int k = 0; k < nOut * 2; ++k) { op[k] = tmp[k]; std::fill (acc[k], acc[k] + n, 0.0f); }
        for (int k = 0; k < processN; ++k)
        {
            Node& node = k == 0 ? o : *u.cur->clones[(size_t) k - 1];
            const float targetCents = k < N ? cents[k] + (driftAmt > 0.0f ? u.drift[v][k] * driftAmt : 0.0f) : u.centsNow[v][k];
            const float targetShift = targetCents * 0.01f;
            const float targetL = k < N ? gl[k] : 0.0f, targetR = k < N ? gr[k] : 0.0f;
            if (targetL <= 1.0e-5f && targetR <= 1.0e-5f
                && u.gainL[v][k] <= 1.0e-5f && u.gainR[v][k] <= 1.0e-5f)
                continue; // fully blended-out lanes need no oscillator DSP
            if (u.gainL[v][k] <= 1.0e-5f && u.gainR[v][k] <= 1.0e-5f) u.centsNow[v][k] = targetCents;
            const float shift = u.centsNow[v][k] * 0.01f + (targetShift - u.centsNow[v][k] * 0.01f) * gainCoeff;
            u.centsNow[v][k] += (targetCents - u.centsNow[v][k]) * gainCoeff;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* src = in[u.pitchPort * 2 + ch] + off;
                for (int i = 0; i < n; ++i) pitchB[ch][i] = src[i] + shift;
                ip[u.pitchPort * 2 + ch] = pitchB[ch];
            }
            if (u.pmPort >= 0)
            {
                const float po = k == 0 ? 0.0f : u.phase[v][k] * (u.freeRun[v] ? 1.0f : phAmt);
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float* src = in[u.pmPort * 2 + ch] + off;
                    for (int i = 0; i < n; ++i) pmB[ch][i] = src[i] + po;
                    ip[u.pmPort * 2 + ch] = pmB[ch];
                }
            }
            for (int i = 0; i < n; ++i)
            {
                u.gainL[v][k] += (targetL - u.gainL[v][k]) * gainCoeff;
                u.gainR[v][k] += (targetR - u.gainR[v][k]) * gainCoeff;
                gainB[0][i] = u.gainL[v][k]; gainB[1][i] = u.gainR[v][k];
            }
            node.process (c, ip, op);
            for (int p = 0; p < nOut; ++p)
            {
                float* aL = acc[p * 2]; float* aR = acc[p * 2 + 1];
                const float* tL = tmp[p * 2]; const float* tR = tmp[p * 2 + 1];
                if (audio[p])
                {
                    for (int i = 0; i < n; ++i) { aL[i] += tL[i] * gainB[0][i]; aR[i] += tR[i] * gainB[1][i]; }
                }
                else if (k < N)
                {
                    const float w = 1.0f / (float) N;
                    for (int i = 0; i < n; ++i) { aL[i] += tL[i] * w; aR[i] += tR[i] * w; }
                }
            }
        }
        for (int k = 0; k < nOut * 2; ++k) std::memcpy (out[k] + off, acc[k], sizeof (float) * (size_t) n);
    }
}
} // namespace sg
