// Included once from SGModulesSpectral.cpp (keeps the Visual Studio project unchanged: no new .cpp to add)
#pragma once
// Open Grid v29.17 - Morph Engine (see SGMorphEngine.h)
#include "SGMorphEngine.h"
#include "SGResynthX.h"
#include <cmath>
#include <algorithm>
#include <thread>
#ifndef M_PI
#define M_PI 3.14159265358979323846     // MSVC: not defined without _USE_MATH_DEFINES
#endif

#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

namespace sg
{
namespace morph
{
static void normalise (Source& s)
{
    // loudest frame -> energy 0.5 (so sources morph at matching levels); noise scaled by the same factor
    double mx = 0;
    for (int f = 0; f < s.frames; ++f)
    {
        double e = 0;
        for (int k = 0; k < s.partials; ++k) { const double a = s.amp[(size_t) (f * s.partials + k)]; e += a * a; }
        for (int b = 0; b < NB; ++b) { const double a = s.noise[(size_t) (f * NB + b)]; e += a * a; }
        mx = std::max (mx, e);
    }
    if (mx <= 0) return;
    const float g = (float) std::sqrt (0.5 / mx);
    for (auto& a : s.amp) a *= g;
    for (auto& a : s.noise) a *= g;
}

std::shared_ptr<Source> waveSource (int shape, const std::string& name)
{
    auto s = std::make_shared<Source>();
    s->name = name; s->frames = 1;
    s->partials = shape == 5 ? 6 : (shape == 3 ? 1 : 256);
    s->ratio.assign ((size_t) s->partials, 0.0f); s->amp.assign ((size_t) s->partials, 0.0f); s->noise.assign (NB, 0.0f);
    static const float bell[6] = { 1.0f, 2.76f, 5.40f, 8.93f, 13.34f, 18.64f };
    static const float organ[9] = { 1, 1, 0.8f, 0.6f, 0, 0.5f, 0, 0.4f, 0 };     // 1 2 3 4 . 6 . 8
    for (int k = 1; k <= s->partials; ++k)
    {
        float a = 0;
        switch (shape)
        {
            case 0: a = 1.0f / k; break;
            case 1: a = (k & 1) ? 1.0f / k : 0.0f; break;
            case 2: a = (k & 1) ? 1.0f / ((float) k * k) : 0.0f; break;
            case 3: a = 1.0f; break;
            case 4: a = k <= 8 ? organ[k] : 0.0f; break;
            case 5: a = std::pow (0.6f, (float) (k - 1)); break;
            default:
            {   // vowels: a saw through three formant peaks (Hz at a 130 Hz root)
                const float fA[3] = { 800, 1150, 2900 }, fO[3] = { 450, 800, 2830 }, g3[3] = { 1.0f, 0.5f, 0.25f };
                const float* fm = shape == 6 ? fA : fO; const float hz = 130.0f * k;
                for (int q = 0; q < 3; ++q) { const float d = (hz - fm[q]) / (0.12f * fm[q] + 60.0f); a += g3[q] / (1.0f + d * d); }
                a *= 1.0f / std::sqrt ((float) k);
            }
        }
        s->ratio[(size_t) k - 1] = shape == 5 ? bell[k - 1] : (float) k;
        s->amp[(size_t) k - 1] = a;
    }
    normalise (*s);
    return s;
}

std::shared_ptr<Source> audioSource (const std::vector<float>& mono, float sr, const std::string& name, const std::atomic<bool>* cancel)
{
    auto m = rx::analyzeAudio (mono, sr, name, cancel);
    if (m == nullptr || m->frames <= 0) return nullptr;
    auto s = std::make_shared<Source>();
    s->name = name;
    const int stride = std::max (1, (int) std::lround (m->frameRate / 100.0f));
    s->frameRate = m->frameRate / (float) stride;
    s->frames = std::max (1, m->frames / stride);
    s->rootHz = 440.0f * std::pow (2.0f, (m->rootPitch - 69.0f) / 12.0f);
    // highest harmonic slot used
    std::vector<float> ratio ((size_t) s->frames * H, 0.0f), amp ((size_t) s->frames * H, 0.0f);
    int maxH = 1;
    for (int f = 0; f < s->frames; ++f)
    {
        const int mf = f * stride;
        const float f0 = m->f0[(size_t) mf] > 0 ? m->f0[(size_t) mf] : s->rootHz;
        for (int k = 0; k < rx::K - rx::NC; ++k)
        {
            const size_t i = (size_t) mf * rx::K + (size_t) k;
            const float a = m->am[i], hz = m->fr[i];
            if (a <= 0 || hz <= 0 || (! m->rank.empty() && m->rank[i] == 0xffff)) continue;
            const float r = hz / f0;
            const int h = (int) std::lround (r);
            if (h < 1 || h > H) continue;
            const size_t j = (size_t) f * H + (size_t) h - 1;
            if (a > amp[j]) { amp[j] = a; ratio[j] = r; }
            maxH = std::max (maxH, h);
        }
    }
    s->partials = maxH;
    s->ratio.assign ((size_t) s->frames * maxH, 0.0f); s->amp.assign ((size_t) s->frames * maxH, 0.0f);
    for (int f = 0; f < s->frames; ++f)
        for (int k = 0; k < maxH; ++k)
        {
            const size_t a = (size_t) f * H + (size_t) k, b = (size_t) f * maxH + (size_t) k;
            s->amp[b] = amp[a]; s->ratio[b] = amp[a] > 0 ? ratio[a] : (float) (k + 1);
        }
    s->noise.assign ((size_t) s->frames * NB, 0.0f);
    if (! m->noise.empty())
        for (int f = 0; f < s->frames; ++f)
            for (int b = 0; b < NB; ++b) s->noise[(size_t) (f * NB + b)] = m->noise[(size_t) (f * stride * rx::NB + b)] * m->noiseToRms;
    for (int o : m->onsetFrame) s->onsets.push_back ((float) o / m->frameRate);
    normalise (*s);
    return s;
}
} // namespace morph

using namespace morph;

// params: 0 Tune 1 Fine 2 Level 3 Timbre X 4 Timbre Y 5 Link 6 Freq X 7 Freq Y 8 Noise X 9 Noise Y 10 Sharpness
//         11 Playback 12 Speed 13 Position 14 Time Mode 15 Noise Level 16 Partials, then the 8 detune controls
enum { pTune, pFine, pLevel, pTX, pTY, pLink, pFX, pFY, pNX, pNY, pSharp, pPlay, pSpeed, pPos, pTimeMode, pNoise, pPartials,
       pDV, pDet, pRnd, pLock, pTilt, pDrift, pStretch, pWidth, pField0 };

MorphEngineNode::MorphEngineNode (const NodeSpec& s) : Node (s)
{
    auto set = std::make_unique<Set>();
    set->src.push_back (waveSource (0, "Saw"));
    set->src.push_back (waveSource (6, "Vowel A"));
    set->src.push_back (waveSource (5, "Bell"));
    set->src.push_back (waveSource (2, "Triangle"));
    const float pos[4][2] = { { -0.8f, -0.8f }, { 0.8f, -0.8f }, { 0.8f, 0.8f }, { -0.8f, 0.8f } };
    for (int i = 0; i < 4; ++i) { auto c = std::make_shared<Source> (*set->src[(size_t) i]); c->x = pos[i][0]; c->y = pos[i][1]; set->src[(size_t) i] = c; }
    publish (std::move (set));
    reserveVoices (1);
}

MorphEngineNode::~MorphEngineNode() { for (auto& j : jobs) if (j.joinable()) j.join(); }

void MorphEngineNode::prepare (float s) { Node::prepare (s); reserveVoices (std::max (1, voiceReserve)); }
void MorphEngineNode::reserveVoices (int n) { voices.ensure (n, [] (Voice& v, int vi) { v.bank.seed = 0x51ed270bu + (uint32_t) vi * 2654435761u; v.bank.rng = v.bank.seed | 1u; v.nrng = v.bank.seed ^ 0xabcdefu; }); }

void MorphEngineNode::publish (std::unique_ptr<Set> s)
{
    std::lock_guard<std::mutex> g (setLock);
    cur.store (s.get(), std::memory_order_release);
    keep.push_back (std::move (s));
}
std::unique_ptr<Set> MorphEngineNode::copySet() const
{
    std::lock_guard<std::mutex> g (setLock);
    auto* c = cur.load();
    return std::make_unique<Set> (c ? *c : Set());
}
void MorphEngineNode::addSource (std::shared_ptr<Source> s)
{
    auto set = copySet();
    // place it on a growing spiral so every new source gets its own spot
    const int i = (int) set->src.size();
    const float a = (float) i * 2.39996f, r = std::min (0.95f, 0.35f + 0.08f * (float) i);
    s->x = r * std::cos (a); s->y = r * std::sin (a);
    set->src.push_back (std::move (s));
    publish (std::move (set));
}
void MorphEngineNode::removeSource (int i)
{
    auto set = copySet();
    if (i >= 0 && i < (int) set->src.size() && set->src.size() > 1) set->src.erase (set->src.begin() + i);
    publish (std::move (set));
}
void MorphEngineNode::moveSource (int i, float x, float y)
{
    auto set = copySet();
    if (i < 0 || i >= (int) set->src.size()) return;
    auto c = std::make_shared<Source> (*set->src[(size_t) i]); c->x = std::clamp (x, -1.0f, 1.0f); c->y = std::clamp (y, -1.0f, 1.0f);
    set->src[(size_t) i] = c;
    publish (std::move (set));
}
std::vector<std::string> MorphEngineNode::sourceNames() const
{
    std::lock_guard<std::mutex> g (setLock);
    std::vector<std::string> r; if (auto* c = cur.load()) for (auto& s : c->src) r.push_back (s->name);
    return r;
}
void MorphEngineNode::addAudioSourceAsync (std::vector<float> mono, float sourceRate, std::string name)
{
    ++analysing;
    jobs.emplace_back ([this, mono = std::move (mono), sourceRate, name]
    {
        auto s = audioSource (mono, sourceRate, name, nullptr);
        if (s) addSource (std::move (s));
        --analysing;
    });
}

void MorphEngineNode::noteOn (int vi, const VoiceInfo&)
{
    auto* v = voices.get (vi);
    if (v == nullptr) return;
    v->t = 0;
    v->bank.fresh = true; v->bank.needReset = true; v->bank.rotLive = false;
}

void MorphEngineNode::beginBlock (const GlobalInfo&) { blockSet = cur.load (std::memory_order_acquire); }

namespace
{
inline void weights (const Set& s, float x, float y, float sharp, float* w)
{
    double sum = 0;
    for (size_t i = 0; i < s.src.size(); ++i)
    {
        const float dx = s.src[i]->x - x, dy = s.src[i]->y - y;
        const double d2 = (double) dx * dx + (double) dy * dy;
        w[i] = (float) std::pow (1.0 / (d2 + 1e-4), 0.5 * sharp);
        sum += w[i];
    }
    for (size_t i = 0; i < s.src.size(); ++i) { w[i] = (float) (w[i] / sum); if (w[i] < 1e-4f) w[i] = 0.0f; }
}
// frame position of source s at time t
inline float framePos (const Source& s, double t, int mode, float pos, bool common, double commonLen)
{
    const double dur = std::max (1e-3, (double) s.duration());
    double u;                                                // 0..1 along the source
    if (mode == 2) u = pos;                                  // Freeze
    else
    {
        const double len = common ? commonLen : dur;
        u = pos + t / len;
        if (mode == 1) u -= std::floor (u); else u = std::min (u, 1.0);
    }
    return (float) (u * (double) (s.frames - 1));
}
}

// v29.18 Align Attacks: a reference timeline whose attacks are the weighted average of the sources' attacks; every
// source is warped piecewise-linearly so its n-th attack lands on the n-th reference attack
namespace
{
struct AlignRef { int M = 0; float knot[65] {}; float end = 0; };
inline float alignedTime (const Source& s, const AlignRef& r, double tau)
{
    float xa0 = 0, xb0 = 0;
    for (int j = 0; j <= r.M; ++j)
    {
        const float xa1 = j < r.M ? r.knot[j] : r.end, xb1 = j < r.M ? s.onsets[(size_t) j] : s.duration();
        if (tau <= xa1 || j == r.M)
        {
            const float u = xa1 > xa0 ? std::clamp ((float) (tau - xa0) / (xa1 - xa0), 0.0f, 1.0f) : 0.0f;
            return xb0 + u * (xb1 - xb0);
        }
        xa0 = xa1; xb0 = xb1;
    }
    return s.duration();
}
}

void MorphEngineNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto* vp = voices.get (c.voice);
    const Set* set = blockSet;
    float* L = SG_OUT (0, 0); float* R = SG_OUT (0, 1);
    if (vp == nullptr || set == nullptr || set->src.empty()) { std::fill (L, L + c.n, 0.0f); std::fill (R, R + c.n, 0.0f); return; }
    auto& v = *vp;
    const size_t N = std::min<size_t> (set->src.size(), 1024);
    float localWT[1024], localWF[1024], localWN[1024];
    const float sharp = 1.0f + 7.0f * clampf (p (pSharp), 0.0f, 1.0f);
    const float tx = SG_IN (1, 0)[0], ty = SG_IN (2, 0)[0];
    const bool link = pi (pLink) == 1;
    weights (*set, tx, ty, sharp, localWT);
    if (link) { std::copy (localWT, localWT + N, localWF); std::copy (localWT, localWT + N, localWN); }
    else { weights (*set, SG_IN (3, 0)[0], SG_IN (4, 0)[0], sharp, localWF); weights (*set, p (pNX), p (pNY), sharp, localWN); }
    const int mode = pi (pPlay); const float pos = clampf (SG_IN (5, 0)[0], 0.0f, 1.0f), speed = std::max (0.0f, p (pSpeed));
    const int timeMode = pi (pTimeMode);
    const bool common = timeMode >= 1;
    // v29.18 attack alignment reference (sources with any weight; M = fewest attacks among them, up to 64)
    AlignRef ar;
    if (timeMode == 2)
    {
        int M = 64; double ws = 0;
        for (size_t i = 0; i < N; ++i) if (localWT[i] + localWF[i] + localWN[i] > 0.0f) M = std::min (M, (int) set->src[i]->onsets.size());
        if (M == 64) M = 0;
        for (size_t i = 0; i < N; ++i)
        {
            const float w = localWT[i] + localWF[i] + localWN[i]; if (w <= 0.0f) continue;
            for (int j = 0; j < M; ++j) ar.knot[j] += w * set->src[i]->onsets[(size_t) j];
            ar.end += w * set->src[i]->duration(); ws += w;
        }
        if (ws > 0) { for (int j = 0; j < M; ++j) ar.knot[j] /= (float) ws; ar.end /= (float) ws; }
        ar.M = M;
    }
    pfield::Field field;
    {
        const int b0 = pField0;
        field.amount = clampf (p (b0), 0, 1); field.attack = std::max (0.0f, p (b0 + 1)); field.attackTilt = p (b0 + 2); field.decay = std::max (0.02f, p (b0 + 3));
        field.decayTilt = p (b0 + 4); field.sustain = clampf (p (b0 + 5), 0, 1); field.rate = p (b0 + 6); field.rateSpread = p (b0 + 7); field.phaseSpread = p (b0 + 8);
        field.ampDepth = clampf (p (b0 + 9), 0, 1); field.pitchCents = p (b0 + 10); field.oddEven = p (b0 + 11); field.focus = p (b0 + 12); field.width = p (b0 + 13);
    }
    double commonLen = 0; for (size_t i = 0; i < N; ++i) commonLen = std::max (commonLen, (double) set->src[i]->duration());
    const int limit = std::clamp (pi (pPartials), 1, H);
    pdet::Settings ds; ds.voices = std::clamp (pi (pDV), 1, pdet::kU); ds.detune = clampf (p (pDet), 0, 1); ds.rnd = clampf (p (pRnd), 0, 1);
    ds.lock = clampf (p (pLock), 0, 1); ds.tilt = clampf (p (pTilt), -1, 1); ds.drift = clampf (p (pDrift), 0, 1); ds.stretch = clampf (p (pStretch), -1, 1); ds.width = clampf (p (pWidth), 0, 1);
    const float noiseLvl = std::max (0.0f, p (pNoise)), tune = p (pTune) + p (pFine) * 0.01f;
    auto& b = v.bank;
    float localRatio[H + 1], localAmp[H + 1], localNoise[NB];
    float fbuf[32];
    const float l0 = smoothStart (pLevel), l1 = smoothEnd (pLevel);

    for (int i0 = 0; i0 < c.n; i0 += 32)
    {
        const int m = std::min (32, c.n - i0);
        // ---- mix the sources at this time
        int K = 1;
        std::fill (localAmp, localAmp + H + 1, 0.0f); std::fill (localNoise, localNoise + NB, 0.0f);
        float logSum[H + 1], wSum[H + 1];
        std::fill (logSum, logSum + H + 1, 0.0f); std::fill (wSum, wSum + H + 1, 0.0f);
        for (size_t s = 0; s < N; ++s)
        {
            if (localWT[s] == 0.0f && localWF[s] == 0.0f && localWN[s] == 0.0f) continue;
            const Source& src = *set->src[s];
            float fp;
            if (timeMode == 2 && ar.end > 0.0f)
            {
                double tau = mode == 2 ? (double) pos * ar.end : (double) pos * ar.end + v.t * speed;
                if (mode == 1) tau -= std::floor (tau / ar.end) * ar.end; else tau = std::min (tau, (double) ar.end);
                fp = std::clamp (alignedTime (src, ar, tau) * src.frameRate, 0.0f, (float) (src.frames - 1));
            }
            else fp = framePos (src, v.t * speed, mode, pos, common, commonLen);
            const int f0 = std::min ((int) fp, src.frames - 1), f1 = std::min (f0 + 1, src.frames - 1); const float fr = fp - (float) f0;
            const int partialCount = std::min (src.partials, limit);
            K = std::max (K, partialCount);
            const float* a0 = &src.amp[(size_t) (f0 * src.partials)]; const float* a1 = &src.amp[(size_t) (f1 * src.partials)];
            const float* r0 = &src.ratio[(size_t) (f0 * src.partials)]; const float* r1 = &src.ratio[(size_t) (f1 * src.partials)];
            for (int k = 0; k < partialCount; ++k)
            {
                const float a = a0[k] + (a1[k] - a0[k]) * fr;
                localAmp[k + 1] += localWT[s] * a;
                if (a > 1e-6f && localWF[s] > 0.0f) { const float r = r0[k] + (r1[k] - r0[k]) * fr; logSum[k + 1] += localWF[s] * std::log (std::max (r, 1e-3f)); wSum[k + 1] += localWF[s]; }
            }
            if (localWN[s] > 0.0f)
                for (int q = 0; q < NB; ++q) localNoise[q] += localWN[s] * (src.noise[(size_t) (f0 * NB + q)] * (1 - fr) + src.noise[(size_t) (f1 * NB + q)] * fr);
        }
        for (int k = 1; k <= K; ++k) localRatio[k] = wSum[k] > 0.0f ? std::exp (logSum[k] / wSum[k]) : (float) k;
        if (field.active())                                                  // v29.18 per-partial modulation field
            for (int k = 1; k <= K; ++k) { if (localAmp[k] <= 0.0f) continue; float g, fm; field.eval (localRatio[k], v.t, g, fm); localAmp[k] *= g; localRatio[k] *= fm; }
        // ---- partials
        if (! (ds == b.last) || b.K == 0 || b.lastPartials != K) { b.configure (ds, K); b.lastPartials = K; }
        for (int k = 1; k <= pdet::kK; ++k) b.target[k] = k <= K ? localAmp[k] : 0.0f;
        if (b.needReset) { b.reset (nullptr, true); b.needReset = false; }
        b.applyRatios (localRatio);
        const float pitch0 = SG_IN (0, 0)[i0] + tune;
        for (int q = 0; q < m; ++q) fbuf[q] = pitchToFreq (SG_IN (0, 0)[i0 + q] + tune);
        (void) pitch0;
        float prev = 0.0f;
        b.renderFast (fbuf, nullptr, prev, nullptr, 1.0f, ds.drift, c.sr, m, L + i0, R + i0);
        // ---- noise bands (2-pole resonators on white noise; band amplitude follows the mix)
        if (noiseLvl > 0.0f)
        {
            for (int q = 0; q < NB; ++q)
            {
                const float g = localNoise[q] * noiseLvl;
                if (g <= 1e-6f) continue;
                const float hz = std::min (rx::bandFreq (q), 0.45f * c.sr), bw = 0.35f * hz;
                const float r = std::exp (-(float) M_PI * bw / c.sr), cw = 2.0f * r * std::cos (2.0f * (float) M_PI * hz / c.sr);
                const float gain = g * std::sqrt ((1.0f - r * r) * 2.0f);       // about unit rms per band
                float s1 = v.nz[q][0], s2 = v.nz[q][1];
                for (int i = 0; i < m; ++i)
                {
                    v.nrng = v.nrng * 1664525u + 1013904223u;
                    const float wn = ((float) (v.nrng >> 8) / 8388608.0f - 1.0f) * 1.732f;
                    const float y = wn * (1.0f - r) + cw * s1 - r * r * s2;
                    s2 = s1; s1 = y;
                    L[i0 + i] += y * gain; R[i0 + i] += y * gain;
                }
                v.nz[q][0] = s1; v.nz[q][1] = s2;
            }
        }
        v.t += (double) m / c.sr;
    }
    for (int i = 0; i < c.n; ++i) { const float g = l0 + (l1 - l0) * (float) i / (float) c.n; L[i] *= g; R[i] *= g; }
}

void MorphEngineNode::saveExtra (ExtraData& d) const
{
    std::lock_guard<std::mutex> g (setLock);
    auto* c = cur.load(); if (c == nullptr) return;
    d.arrays["me_count"] = { (float) c->src.size() };
    for (size_t i = 0; i < c->src.size(); ++i)
    {
        const auto& s = *c->src[i]; const std::string pre = "me" + std::to_string (i) + "_";
        d.strings[pre + "name"] = s.name;
        d.arrays[pre + "hdr"] = { s.x, s.y, s.frameRate, s.rootHz, (float) s.frames, (float) s.partials };
        d.arrays[pre + "ratio"] = s.ratio; d.arrays[pre + "amp"] = s.amp; d.arrays[pre + "noise"] = s.noise; d.arrays[pre + "onsets"] = s.onsets;
    }
}
void MorphEngineNode::loadExtra (const ExtraData& d)
{
    auto cnt = d.arrays.find ("me_count");
    if (cnt == d.arrays.end() || cnt->second.empty()) return;
    auto set = std::make_unique<Set>();
    for (int i = 0; i < (int) cnt->second[0]; ++i)
    {
        const std::string pre = "me" + std::to_string (i) + "_";
        auto h = d.arrays.find (pre + "hdr"), r = d.arrays.find (pre + "ratio"), a = d.arrays.find (pre + "amp"), n = d.arrays.find (pre + "noise");
        if (h == d.arrays.end() || h->second.size() < 6 || r == d.arrays.end() || a == d.arrays.end() || n == d.arrays.end()) continue;
        auto s = std::make_shared<Source>();
        s->x = h->second[0]; s->y = h->second[1]; s->frameRate = h->second[2]; s->rootHz = h->second[3]; s->frames = (int) h->second[4]; s->partials = (int) h->second[5];
        s->ratio = r->second; s->amp = a->second; s->noise = n->second;
        if ((int) s->ratio.size() != s->frames * s->partials || s->amp.size() != s->ratio.size() || (int) s->noise.size() != s->frames * NB) continue;
        if (auto on = d.arrays.find (pre + "onsets"); on != d.arrays.end()) s->onsets = on->second;
        auto nm = d.strings.find (pre + "name"); s->name = nm != d.strings.end() ? nm->second : "Source";
        set->src.push_back (std::move (s));
    }
    if (! set->src.empty()) publish (std::move (set));
}
} // namespace sg
