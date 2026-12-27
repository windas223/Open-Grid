// =============================================================================
//  Spectra Grid - v18 modules (original implementations)
//    FFT domain (inside a Spectral Macro): FFT Bins In, FFT Bins Out, Frame Delay
//    Filters:  Analog Filter (seven nonlinear circuit models, oversampled), Tilt EQ, Dynamic EQ
//    FX:       Long Delay (30 s), Diffuser, Pitch Delay (shimmer)
//    Logic:    Probability, Gate Repeat, Gate Length, Clock Quantize, Clock Multiply, Euclid, Shift Register, Burst
//    Analysis: Pitch Track (YIN), Onset, Loudness (BS.1770 LUFS), Zero Cross
//    Voices / wireless: Voice Select, Send, Receive
// =============================================================================
#include "SGEngine.h"
#include "SGAnalogFilters.h"
#include <cmath>
#include <complex>
#include <algorithm>
#include <array>
#include <climits>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

const float kBeats[] = { 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 1.0f / 3.0f, 1.0f / 6.0f, 1.0f / 12.0f, 0.75f, 0.375f, 0.1875f, 0.0625f };
const std::vector<std::string> kSync = { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4T", "1/8T", "1/16T", "1/4.", "1/8.", "1/16.", "1/64" };
inline float beatsOf (int i) noexcept { return kBeats[std::clamp (i, 0, 12)]; }
inline int vix (const Ctx& c) noexcept { return std::clamp (c.voice, 0, kMaxVoices - 1); }
inline void zeroOuts (const NodeSpec& sp, const Ctx& c, float* const* out)
{ for (int o = 0; o < (int) sp.outs.size(); ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f); }
// beats at sample i of this block: host song position while playing, a free-running beat clock otherwise
inline double beatAt (const Ctx& c, int i) noexcept
{
    const double bps = (c.gi ? c.gi->bpm : 120.0) / 60.0;
    if (c.gi && c.gi->playing) return c.gi->ppq + bps * (double) i / (double) c.sr;
    return (double) ((c.gi ? c.gi->sampleCounter : 0) + i) * bps / (double) c.sr;
}

//==============================================================================
// FFT domain
class BinsInNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const auto* g = c.gi;
        const int port = std::clamp (pi (0), 1, 8) - 1;
        if (g == nullptr || g->specIn == nullptr || port >= g->specNumIn || g->specBins <= 0) { zeroOuts (spec, c, out); return; }
        const auto mask = connectedIns.load (std::memory_order_relaxed);
        const auto* src = g->specIn + port * 4;
        for (int i = 0; i < c.n; ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                int k = std::clamp (g->blockOffset + i, 0, g->specBins - 1);
                if (mask & 48u)
                {
                    const float index = (mask & 32u) && g->specBinHz > 0.f
                        ? SG_IN (5, ch)[i] / g->specBinHz
                        : (mask & 16u) ? SG_IN (4, ch)[i] : (float) k;
                    if (std::isfinite (index))
                        k = (int) std::round (std::clamp (index, 0.f, (float) (g->specBins - 1)));
                }
                float re = (mask & 1u) ? SG_IN (0, ch)[i] : src[ch][k];
                float im = (mask & 2u) ? SG_IN (1, ch)[i] : src[2 + ch][k];
                float mag = std::sqrt (re * re + im * im);
                float phase = std::atan2 (im, re);
                if (mask & 12u)
                {
                    if (mask & 4u) mag = std::max (0.f, SG_IN (2, ch)[i]);
                    if (mask & 8u) phase = SG_IN (3, ch)[i];
                    re = mag * std::cos (phase);
                    im = mag * std::sin (phase);
                }
                SG_OUT (0, ch)[i] = re;
                SG_OUT (1, ch)[i] = im;
                SG_OUT (2, ch)[i] = mag;
                SG_OUT (3, ch)[i] = phase;
                SG_OUT (4, ch)[i] = (float) k;
                SG_OUT (5, ch)[i] = (float) k * g->specBinHz;
            }
        }
    }
};

class BinsOutNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        const auto* g = c.gi;
        const int port = std::clamp (pi (0), 1, 8) - 1;
        if (g == nullptr || g->specOut == nullptr || port >= g->specNumOut || g->specBins <= 0) return;
        const bool polar = pi (1) == 1;
        const int off = g->blockOffset;
        for (int i = 0; i < c.n; ++i)
        {
            const int k = off + i;
            if (k >= g->specBins) break;
            for (int ch = 0; ch < 2; ++ch)
            {
                float a = SG_IN (0, ch)[i], b = SG_IN (1, ch)[i];
                if (polar) { const float m = a, ph = b; a = m * std::cos (ph); b = m * std::sin (ph); }
                g->specOut[port * 4 + ch][k] += a;
                g->specOut[port * 4 + 2 + ch][k] += b;
            }
        }
    }
};

// the same bin (or a shifted one) from 1-16 frames ago: spectral delays, freezes, smearing, phase vocoder maths
class FrameDelayNode : public Node
{
public:
    using Node::Node;
    static constexpr int kFrames = 17, kBins = 8193 / 2 + 1;
    void prepare (float s) override { Node::prepare (s); mem.assign ((size_t) kFrames * kBins * 2, 0.0f); }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const auto* g = c.gi;
        if (g == nullptr || g->specBins <= 0 || mem.empty()) { zeroOuts (spec, c, out); return; }
        const int bins = std::min (g->specBins, kBins);
        const int frames = std::clamp (pi (0), 1, kFrames - 1), shift = pi (1);
        const float fb = std::clamp (p (2), 0.0f, 0.999f);
        const size_t wslot = (size_t) (g->specFrame % kFrames), rslot = (size_t) ((g->specFrame + kFrames - (uint64_t) frames) % kFrames);
        for (int i = 0; i < c.n; ++i)
        {
            const int k = g->blockOffset + i;
            if (k >= bins) { SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = 0.0f; continue; }
            const int src = k - shift;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float d = (src >= 0 && src < bins) ? mem[(rslot * kBins + (size_t) src) * 2 + (size_t) ch] : 0.0f;
                SG_OUT (0, ch)[i] = d;
                mem[(wslot * kBins + (size_t) k) * 2 + (size_t) ch] = SG_IN (0, ch)[i] + fb * d;
            }
        }
    }
private:
    std::vector<float> mem;
};

//==============================================================================
// Filters
using va::D2;
inline D2 stereoIn (const float* const* in, int port, int i) noexcept { return D2 (in[port * 2][i], in[port * 2 + 1][i]); }
inline void stereoOut (float* const* out, int port, int i, D2 y) noexcept { out[port * 2][i] = (float) y.l(); out[port * 2 + 1][i] = (float) y.r(); }

// Analog Filter: seven circuits, every nonlinear loop solved per sample (SGAnalogFilters.h)
class AnalogFilterNode : public Node
{
public:
    using Node::Node;
    enum { pCut, pRes, pModel, pMode, pDrive, pKey, pQuality };
    enum { SmoothSvf, SallenKey, DiodeLadder, DiodeSvf, TransistorLadder, OtaCascade, CmosSvf };
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = V {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& v = st[(size_t) vix (c)];
        const int model = std::clamp (pi (pModel), 0, 6), mode = std::clamp (pi (pMode), 0, 3);
        const int osf = 2 << std::clamp (pi (pQuality), 0, 2);
        if (model != v.model) { v = V {}; v.model = model; }
        const float kt = p (pKey);
        const double rate = (double) c.sr * osf, hp = 1.0 - std::exp (-2.0 * kPiD * 25.0 / rate);
        v.glide.block ({ dbToGain (p (pDrive)), model == CmosSvf ? 0.8 : 0.5 }, c.n);
        float lastPitch = 1.0e9f, lastRes = -1.0f;
        D2 hz, g, r;
        const D2 one (1.0), two (2.0), four (4.0);
        for (int i = 0; i < c.n; ++i)
        {
            const float pitch = SG_IN (1, 0)[i] + (SG_IN (3, 0)[i] - 60.0f) * kt, res = std::clamp (SG_IN (2, 0)[i], 0.0f, 1.0f);
            const bool moved = pitch != lastPitch || res != lastRes;
            if (moved)
            {
                lastPitch = pitch; lastRes = res; r = D2 (res);
                hz = D2 (std::clamp (pitchToFreq (pitch), 8.0f, 24000.0f));
                g = va::warp (hz, rate);
            }
            const va::CircuitDrive circuit = v.glide.next();
            const D2 x = stereoIn (in, 0, i); D2 y, lift = one;
            switch (model)
            {
                case SmoothSvf: case DiodeSvf: case CmosSvf:
                {
                    const D2 k = va::svfDamping (r);
                    const double clip = model == SmoothSvf ? 0.6 : 2.0, bias = model == SmoothSvf ? 0.0 : model == DiodeSvf ? 0.35 : 0.6;
                    y = v.os.run (osf, x, [&] (D2 a)
                    {
                        v.svf.tick (circuit.in (a), g, k, clip, bias);
                        return mode == 0 ? v.svf.lp : mode == 1 ? v.svf.bp * k : mode == 2 ? v.svf.hp : v.svf.lp + v.svf.hp;
                    });
                    break;
                }
                case SallenKey:
                {
                    const D2 o = va::over (r, 0.4), k = va::vmin (r * D2 (1.9) + o * o * D2 (2.2), D2 (1.94));
                    y = v.os.run (osf, x, [&] (D2 a)
                    {
                        v.sk.tick (circuit.in (a), g, k, 0.15);
                        return mode == 0 ? v.sk.lp : mode == 1 ? v.sk.bp * (two - k) : mode == 2 ? v.sk.hp : v.sk.lp + v.sk.hp;
                    });
                    break;
                }
                case DiodeLadder:
                {
                    const D2 k = v.guard.run (va::diodeFeedback (r), 8.9, c.sr);
                    if (moved || va::anyDiffers (k, v.k)) { v.k = k; v.g = va::warp (hz * va::DiodeLadder::tune (k), rate); }
                    lift = one + k * D2 (0.42);
                    y = v.os.run (osf, x, [&] (D2 a)
                    {
                        auto& f = v.diode; f.tick (circuit.in (a) * lift, v.g, k, hp);
                        const D2 h = f.u - two * f.y[0] + f.y[1];
                        return mode == 0 ? f.y[3] : mode == 1 ? (f.y[0] - f.y[2]) * two : mode == 2 ? h : h + f.y[3];
                    });
                    break;
                }
                default:
                {
                    const D2 k = v.guard.run (va::ladderFeedback (r), 2.88, c.sr);
                    lift = one + k * D2 (0.45);
                    const auto taps = [&] (D2 u, const D2* q)
                    {
                        const D2 h = u - four * (q[0] + q[2]) + D2 (6.0) * q[1] + q[3];
                        return mode == 0 ? q[3] : mode == 1 ? (q[1] - q[2] - q[2] + q[3]) * four : mode == 2 ? h : h + q[3];
                    };
                    y = model == TransistorLadder ? v.os.run (osf, x, [&] (D2 a) { v.ladder.tick (circuit.in (a) * lift, g, k); return taps (v.ladder.u, v.ladder.y); })
                                                  : v.os.run (osf, x, [&] (D2 a) { v.ota.tick (circuit.in (a) * lift, g, k); return taps (v.ota.u, v.ota.y); });
                    break;
                }
            }
            if (! va::finite2 (y)) { v = V {}; v.model = model; y = D2 (0.0); }
            stereoOut (out, 0, i, circuit.out (y));
        }
    }
private:
    struct V { va::Oversampler os; va::OtaSvf svf; va::SallenKey sk; va::DiodeLadder diode; va::Ladder ladder; va::OtaCascade ota; va::FeedbackGuard guard; va::DriveGlide glide; D2 g, k = D2 (-1.0); int model = -1; };
    std::array<V, kMaxVoices> st {};
};

// RBJ biquad (direct form II transposed), used by the analysis modules below
struct Bq
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1[2] {}, z2[2] {};
    float run (float x, int ch) noexcept { const float y = b0 * x + z1[ch]; z1[ch] = b1 * x - a1 * y + z2[ch]; z2[ch] = b2 * x - a2 * y; return y; }
    void set (int type, float f, float q, float db, float sr) noexcept       // 0 peak, 1 low shelf, 2 high shelf, 3 band pass, 4 high pass
    {
        const float A = std::pow (10.0f, db / 40.0f), w = 2.0f * kPi * std::clamp (f, 5.0f, sr * 0.49f) / sr;
        const float cw = std::cos (w), sw = std::sin (w), al = sw / (2.0f * std::max (0.05f, q));
        float B0, B1, B2, A0, A1, A2;
        if (type == 0) { B0 = 1 + al * A; B1 = -2 * cw; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * cw; A2 = 1 - al / A; }
        else if (type == 1 || type == 2)
        {
            const float sA = 2.0f * std::sqrt (A) * al, sg = type == 1 ? 1.0f : -1.0f;
            B0 = A * ((A + 1) - sg * (A - 1) * cw + sA); B1 = sg * 2 * A * ((A - 1) - sg * (A + 1) * cw); B2 = A * ((A + 1) - sg * (A - 1) * cw - sA);
            A0 = (A + 1) + sg * (A - 1) * cw + sA; A1 = -sg * 2 * ((A - 1) + sg * (A + 1) * cw); A2 = (A + 1) + sg * (A - 1) * cw - sA;
        }
        else if (type == 3) { B0 = al; B1 = 0; B2 = -al; A0 = 1 + al; A1 = -2 * cw; A2 = 1 - al; }
        else { B0 = (1 + cw) * 0.5f; B1 = -(1 + cw); B2 = (1 + cw) * 0.5f; A0 = 1 + al; A1 = -2 * cw; A2 = 1 - al; }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
};

class TiltEqNode : public Node
{
public:
    using Node::Node;
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = V {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& v = st[(size_t) vix (c)];
        const float tilt = std::clamp (SG_IN (1, 0)[c.n - 1], -18.0f, 18.0f), fc = p (1);
        const va::DriveSet drive (p (3), c.sr);
        const double gain = dbToGain (p (2)); if (v.gain < 0) v.gain = gain;
        const double step = (gain - v.gain) / std::max (1, c.n);
        if (tilt != v.lastT || fc != v.lastF)
        {
            v.lo.target (va::EqCoef::make (va::EqType::LowShelf, fc, 0.6, -0.5 * tilt, c.sr), c.n);
            v.hi.target (va::EqCoef::make (va::EqType::HighShelf, fc, 0.6, 0.5 * tilt, c.sr), c.n);
            v.lastT = tilt; v.lastF = fc;
        }
        else { v.lo.hold(); v.hi.hold(); }
        for (int i = 0; i < c.n; ++i)
        {
            v.gain += step;
            stereoOut (out, 0, i, drive.tick (v.drive, v.hi.tick (v.lo.tick (stereoIn (in, 0, i))) * D2 (v.gain)));
        }
    }
private:
    struct V { va::EqBand lo, hi; va::DriveStage drive; double gain = -1; float lastT = 1e9f, lastF = 0; };
    std::array<V, kMaxVoices> st {};
};

// Dynamic EQ: a peak band whose gain follows the level in the band (or the sidechain)
class DynEqNode : public Node
{
public:
    using Node::Node;
    enum { pFreq, pQ, pThr, pRatio, pRange, pAtt, pRel, pSide, pDrive };
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = V {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& v = st[(size_t) vix (c)];
        const float f = p (pFreq), q = p (pQ), thr = p (pThr), ratio = std::max (1.0f, p (pRatio)), range = p (pRange);
        const va::DriveSet drive (p (pDrive), c.sr);
        const float att = std::exp (-1.0f / (std::max (0.1f, p (pAtt)) * 0.001f * c.sr)), rel = std::exp (-1.0f / (std::max (1.0f, p (pRel)) * 0.001f * c.sr));
        const bool side = pi (pSide) == 1;
        if (f != v.lf || q != v.lq) { v.det.target (va::EqCoef::make (va::EqType::BandPass, f, q, 0, c.sr), c.n); v.lf = f; v.lq = q; }
        else v.det.hold();
        for (int i = 0; i < c.n; ++i)
        {
            const D2 x = drive.tick (v.drive, stereoIn (in, 0, i)), level = va::vabs (v.det.tick (side ? stereoIn (in, 1, i) : x));
            const float d = (float) std::max (level.l(), level.r());
            v.env = d > v.env ? att * v.env + (1 - att) * d : rel * v.env + (1 - rel) * d;
            if ((i & 3) == 0)
            {   // v29.23: frequency and gain glide (~3 ms) and the EQ is re-tuned every 4 samples
                const float over = std::max (0.0f, 20.0f * std::log10 (v.env + 1e-9f) - thr) * (1.0f - 1.0f / ratio);
                const float gdb = range < 0 ? std::max (range, -over) : std::min (range, over);
                const float k = 1.0f - std::exp (-4.0f / (0.003f * c.sr));
                const float fs = v.fs <= 0.0f ? f : std::abs (f / v.fs - 1.0f) < 1.0e-5f ? f : v.fs * std::pow (f / v.fs, k);
                const float g = std::abs (gdb - v.gdb) < 1.0e-4f ? gdb : v.gdb + (gdb - v.gdb) * k;
                if (fs != v.fs || g != v.gdb || q != v.eq_q) { v.fs = fs; v.gdb = g; v.eq_q = q; v.eq.target (va::EqCoef::make (va::EqType::Peak, fs, q, g, c.sr), 4); }
                else v.eq.hold();
            }
            stereoOut (out, 0, i, v.eq.tick (x));
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = v.gdb;
        }
    }
private:
    struct V { va::EqBand det, eq; va::DriveStage drive; float env = 0, gdb = 0, lf = 0, lq = 0, fs = 0, eq_q = 0; };
    std::array<V, kMaxVoices> st {};
};
//==============================================================================
// FX
inline float readFrac (const std::vector<float>& b, double pos) noexcept
{
    const size_t n = b.size();
    double p = std::fmod (pos, (double) n); if (p < 0) p += (double) n;
    const size_t i0 = (size_t) p, i1 = (i0 + 1) % n;
    const float f = (float) (p - (double) i0);
    return b[i0] + (b[i1] - b[i0]) * f;
}

class LongDelayNode : public Node
{
public:
    using Node::Node;
    float silentTailSeconds() const noexcept override { return 31.0f; }
    enum { pTime, pSync, pBeats, pFb, pLow, pHigh, pPing, pMix };
    void prepare (float s) override
    {
        Node::prepare (s);
        const size_t n = (size_t) (s * 30.5f) + 8;
        for (auto& b : buf) b.assign (n, 0.0f);
        w = 0; smooth = -1; lpS[0] = lpS[1] = hpS[0] = hpS[1] = 0;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (buf[0].empty()) { zeroOuts (spec, c, out); return; }
        const double target = std::clamp (pi (pSync) == 1 ? (double) p (pBeats) * 60.0 / std::max (20.0, c.gi ? c.gi->bpm : 120.0) * c.sr
                                                         : (double) p (pTime) * 0.001 * c.sr, 1.0, (double) buf[0].size() - 4);
        if (smooth < 0) smooth = target;
        const float fb = std::clamp (p (pFb), 0.0f, 1.1f), mix = p (pMix);
        const float lo = 1.0f - std::exp (-2.0f * kPi * p (pLow) / c.sr), hi = 1.0f - std::exp (-2.0f * kPi * p (pHigh) / c.sr);
        const bool ping = pi (pPing) == 1;
        const size_t n = buf[0].size();
        const double glide = 1.0 - std::exp (-1.0 / (0.045 * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            const bool freeze = SG_IN (1, 0)[i] > 0.5f;
            if (! freeze) smooth += (target - smooth) * glide;
            const double delay = freeze ? std::round (smooth) : smooth;
            const auto d = (size_t) delay;
            const size_t newer = w >= d ? w - d : w + n - d;
            const size_t older = newer == 0 ? n - 1 : newer - 1;
            const size_t oldest = older == 0 ? n - 1 : older - 1;
            const size_t newest = newer + 1 == n ? 0 : newer + 1;
            const float f = (float) (delay - (double) d);
            float y[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto& b = buf[ch];
                if (f == 0.0f) y[ch] = b[newer];
                else if (d < 2) y[ch] = b[newer] + (b[older] - b[newer]) * f;
                else
                {
                    const float x0 = b[newest], x1 = b[newer];
                    const float x2 = b[older], x3 = b[oldest];
                    const float c1 = 0.5f * (x2 - x0);
                    const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
                    const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
                    y[ch] = ((c3 * f + c2) * f + c1) * f + x1;
                }
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float fbSig = ping ? y[1 - ch] : y[ch];
                lpS[ch] += hi * (fbSig - lpS[ch]);                       // high cut
                hpS[ch] += lo * (lpS[ch] - hpS[ch]);                     // low cut
                const float loop = lpS[ch] - hpS[ch];
                const float x = SG_IN (0, ch)[i];
                const float input = ping ? (ch == 0 ? 0.5f * (x + SG_IN (0, 1)[i]) : 0.0f) : x;
                const float next = input + loop * fb;
                const float magnitude = std::abs (next);
                buf[(size_t) ch][w] = freeze ? y[ch] : magnitude <= 1.0f ? next
                    : std::copysign (1.0f + 0.25f * std::tanh (4.0f * (magnitude - 1.0f)), next);
                SG_OUT (0, ch)[i] = x * (1.0f - mix) + y[ch] * mix;
            }
            w = (w + 1) % n;
        }
    }
private:
    std::vector<float> buf[2];
    size_t w = 0; double smooth = -1; float lpS[2] {}, hpS[2] {};
};

class DiffuserNode : public Node
{
public:
    using Node::Node;
    float silentTailSeconds() const noexcept override { return 0.5f; }
    enum { pStages, pSize, pDiff, pMod, pMix };
    static constexpr int kMaxStages = 8;
    void prepare (float s) override
    {
        Node::prepare (s);
        const size_t n = (size_t) (s * 0.25f) + 8;
        for (auto& ch : line) for (auto& b : ch) b.assign (n, 0.0f);
        w = 0; ph = 0;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (line[0][0].empty()) { zeroOuts (spec, c, out); return; }
        static const float ratio[kMaxStages] = { 1.0f, 0.77f, 0.61f, 0.49f, 0.43f, 0.37f, 0.31f, 0.27f };
        const int stages = std::clamp (pi (pStages), 1, kMaxStages);
        const float size = std::clamp (p (pSize), 1.0f, 200.0f) * 0.001f * c.sr, g = std::clamp (p (pDiff), 0.0f, 0.92f);
        const float mod = p (pMod) * 0.002f * c.sr, mix = p (pMix);
        const size_t n = line[0][0].size();
        for (int i = 0; i < c.n; ++i)
        {
            ph += 0.37 / c.sr; if (ph > 1.0) ph -= 1.0;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float dry = SG_IN (0, ch)[i];
                float x = dry;
                for (int s = 0; s < stages; ++s)
                {
                    const float lfo = (float) std::sin (2.0 * kPi * (ph + 0.13 * s + 0.29 * ch));
                    const double d = std::clamp ((double) (size * ratio[s] * (ch ? 1.07f : 1.0f) + mod * lfo), 2.0, (double) n - 4);
                    auto& b = line[ch][s];
                    const float del = readFrac (b, (double) w - d);
                    const float v = x + g * del;                        // Schroeder allpass
                    b[w] = v;
                    x = del - g * v;
                }
                SG_OUT (0, ch)[i] = dry * (1.0f - mix) + x * mix;
            }
            w = (w + 1) % n;
        }
    }
private:
    std::vector<float> line[2][kMaxStages];
    size_t w = 0; double ph = 0;
};

// Pitch Delay: delay line with a two-tap crossfading pitch shifter in the feedback path (shimmer)
class PitchDelayNode : public Node
{
public:
    using Node::Node;
    float silentTailSeconds() const noexcept override { return 2.6f; }
    enum { pPitch, pWin, pTime, pFb, pTone, pMix };
    void prepare (float s) override { Node::prepare (s); for (auto& b : buf) b.assign ((size_t) (s * 2.5f) + 8, 0.0f); w = 0; phase = 0; tone[0] = tone[1] = 0; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (buf[0].empty()) { zeroOuts (spec, c, out); return; }
        const float ratio = std::exp2 ((SG_IN (1, 0)[0]) / 12.0f);
        const float win = std::clamp (p (pWin), 10.0f, 300.0f) * 0.001f * c.sr, base = std::clamp (p (pTime), 0.0f, 2000.0f) * 0.001f * c.sr;
        const float fb = std::clamp (p (pFb), 0.0f, 0.98f), mix = p (pMix), tc = 1.0f - std::exp (-2.0f * kPi * p (pTone) / c.sr);
        const size_t n = buf[0].size();
        const double rate = (1.0 - (double) ratio) / (double) win;
        for (int i = 0; i < c.n; ++i)
        {
            phase += rate; phase -= std::floor (phase);
            const double p2 = std::fmod (phase + 0.5, 1.0);
            const float g1 = (float) std::sin (kPi * phase), g2 = (float) std::sin (kPi * p2);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float a = readFrac (buf[ch], (double) w - (double) base - phase * win - 1.0);
                const float b = readFrac (buf[ch], (double) w - (double) base - p2 * win - 1.0);
                const float y = a * g1 + b * g2;
                tone[ch] += tc * (y - tone[ch]);
                const float x = SG_IN (0, ch)[i];
                buf[(size_t) ch][w] = x + fastTanh (tone[ch] * fb);
                SG_OUT (0, ch)[i] = x * (1.0f - mix) + y * mix;
            }
            w = (w + 1) % n;
        }
    }
private:
    std::vector<float> buf[2];
    size_t w = 0; double phase = 0; float tone[2] {};
};

//==============================================================================
// Logic / rhythm
struct Edge { float prev = 0; bool rise (float x) noexcept { const bool r = x > 0.5f && prev <= 0.5f; prev = x; return r; } };

class ProbabilityNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (0, 0)[i];
            if (s.e.rise (g)) s.toA = s.rng.next01() < std::clamp (SG_IN (1, 0)[i], 0.0f, 1.0f);
            const bool on = g > 0.5f;
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = on && s.toA ? 1.0f : 0.0f;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = on && ! s.toA ? 1.0f : 0.0f;
        }
    }
private:
    struct S { Edge e; bool toA = false; Rng rng { 0x9e3779b9u }; };
    std::array<S, kMaxVoices> st {};
};

// Gate Repeat (ratchet): while the gate is held, repeat it at a rate
class GateRepeatNode : public Node
{
public:
    using Node::Node;
    enum { pSync, pDiv, pHz, pLen, pMax };
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const double period = pi (pSync) == 1 ? beatsOf (pi (pDiv)) * 60.0 / std::max (20.0, c.gi ? c.gi->bpm : 120.0) * c.sr
                                              : (double) c.sr / std::max (0.1f, p (pHz));
        const float len = std::clamp (p (pLen), 0.02f, 0.98f);
        const int maxRep = pi (pMax);
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (0, 0)[i];
            if (s.e.rise (g)) { s.t = 0; s.count = 0; }
            float o = 0.0f;
            if (g > 0.5f && (maxRep == 0 || s.count < maxRep))
            {
                const double ph = s.t / period;
                o = (ph - std::floor (ph)) < len ? 1.0f : 0.0f;
                s.t += 1.0;
                if (s.t >= period) { s.t -= period; ++s.count; }
            }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = o;
        }
    }
private:
    struct S { Edge e; double t = 0; int count = 0; };
    std::array<S, kMaxVoices> st {};
};

class GateLengthNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const double len = pi (1) == 1 ? beatsOf (pi (2)) * 60.0 / std::max (20.0, c.gi ? c.gi->bpm : 120.0) * c.sr
                                       : std::max (1.0, (double) p (0) * 0.001 * c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            if (s.e.rise (SG_IN (0, 0)[i])) s.left = len;
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = s.left > 0 ? 1.0f : 0.0f;
            if (s.left > 0) s.left -= 1.0;
        }
    }
private:
    struct S { Edge e; double left = 0; };
    std::array<S, kMaxVoices> st {};
};

// Clock Quantize: holds triggers until the next grid line (host song position or a free beat clock)
class ClockQuantNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const double grid = beatsOf (pi (0));
        const int pulse = std::max (1, (int) (c.sr * std::clamp (p (1), 0.1f, 500.0f) * 0.001f));
        for (int i = 0; i < c.n; ++i)
        {
            if (s.e.rise (SG_IN (0, 0)[i])) s.armed = true;
            const double b = beatAt (c, i);
            const long long cell = (long long) std::floor (b / grid);
            if (s.armed && cell != s.lastCell && s.lastCell != LLONG_MIN) { s.armed = false; s.left = pulse; }
            s.lastCell = cell;
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = s.left > 0 ? 1.0f : 0.0f;
            if (s.left > 0) --s.left;
        }
    }
private:
    struct S { Edge e; bool armed = false; long long lastCell = LLONG_MIN; int left = 0; };
    std::array<S, kMaxVoices> st {};
};

// Clock Multiply: measures the clock period and fills it with N evenly spaced pulses
class ClockMultNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const int mult = std::clamp (pi (0), 1, 32);
        for (int i = 0; i < c.n; ++i)
        {
            if (s.e.rise (SG_IN (0, 0)[i])) { if (s.since > 0) s.period = static_cast<double> (s.since); s.since = 0; }
            float o = 0.0f;
            if (s.period > 0)
            {
                const double sub = s.period / mult, ph = std::fmod ((double) s.since, sub) / sub;
                o = ph < 0.5 && s.since < s.period * 2 ? 1.0f : 0.0f;
            }
            ++s.since;
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = o;
        }
    }
private:
    struct S { Edge e; double period = 0; long long since = 0; };
    std::array<S, kMaxVoices> st {};
};

// Euclid: Pulses spread as evenly as possible over Steps, rotated; tempo-synced or stepped by a clock
class EuclidNode : public Node
{
public:
    using Node::Node;
    enum { pSteps, pPulses, pRot, pSrc, pRate };
    static bool hit (int i, int steps, int pulses, int rot) noexcept
    {
        if (pulses <= 0) return false;
        const int k = ((i + rot) % steps + steps) % steps;
        return (k * pulses) % steps < pulses;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const int steps = std::clamp (pi (pSteps), 1, 64), pulses = std::clamp (pi (pPulses), 0, steps), rot = pi (pRot);
        const bool clocked = pi (pSrc) == 1;
        const double beats = beatsOf (pi (pRate));
        for (int i = 0; i < c.n; ++i)
        {
            if (s.reset.rise (SG_IN (1, 0)[i])) s.step = -1;
            bool gateHigh;
            if (clocked)
            {
                const float clk = SG_IN (0, 0)[i];
                if (s.clk.rise (clk)) s.step = (s.step + 1) % steps;
                gateHigh = clk > 0.5f && s.step >= 0;
            }
            else
            {
                const double b = beatAt (c, i) / beats;
                const long long k = (long long) std::floor (b);
                s.step = (int) (k % steps);
                gateHigh = (b - std::floor (b)) < 0.5;
            }
            const bool h = s.step >= 0 && hit (s.step, steps, pulses, rot);
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = h && gateHigh ? 1.0f : 0.0f;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = h && gateHigh && s.step == 0 ? 1.0f : 0.0f;
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = (float) std::max (0, s.step);
        }
    }
private:
    struct S { Edge clk, reset; int step = -1; };
    std::array<S, kMaxVoices> st {};
};

// Shift Register (Turing-machine style): a looping random bit pattern that mutates with Change
class ShiftRegisterNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const int len = std::clamp (pi (0), 2, 16);
        const float change = std::clamp (SG_IN (1, 0)[0], 0.0f, 1.0f), range = p (2);
        for (int i = 0; i < c.n; ++i)
        {
            if (s.e.rise (SG_IN (0, 0)[i]))
            {
                uint32_t bit = (s.reg >> (len - 1)) & 1u;
                if (s.rng.next01() < change) bit ^= 1u;
                s.reg = ((s.reg << 1) | bit) & ((1u << len) - 1u);
            }
            const float v = (float) (s.reg & 0xffu) / 255.0f * range;
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = v;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (s.reg & 1u) && SG_IN (0, 0)[i] > 0.5f ? 1.0f : 0.0f;
        }
    }
private:
    struct S { Edge e; uint32_t reg = 0xa5c3u; Rng rng { 0x51ed2701u }; };
    std::array<S, kMaxVoices> st {};
};

class BurstNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const int count = std::clamp (pi (0), 1, 64);
        const double period = (double) c.sr / std::clamp (p (1), 0.5f, 500.0f);
        const float len = std::clamp (p (2), 0.05f, 0.95f);
        for (int i = 0; i < c.n; ++i)
        {
            if (s.e.rise (SG_IN (0, 0)[i])) { s.t = 0; s.active = true; }
            float o = 0.0f, done = 0.0f;
            if (s.active)
            {
                const double k = s.t / period;
                if (k >= count) { s.active = false; done = 1.0f; }
                else o = (k - std::floor (k)) < len ? 1.0f : 0.0f;
                s.t += 1.0;
            }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = o;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = done;
        }
    }
private:
    struct S { Edge e; double t = 0; bool active = false; };
    std::array<S, kMaxVoices> st {};
};

//==============================================================================
// Analysis
// Pitch Track: YIN (cumulative mean normalised difference) computed with FFT correlation every W/4 samples
class PitchTrackNode : public Node
{
public:
    using Node::Node;
    enum { pMin, pMax, pThr, pSmooth };
    void prepare (float s) override
    {
        Node::prepare (s);
        W = 1024; while (W < (int) (2.2f * s / 40.0f) && W < 8192) W <<= 1;
        ring.assign ((size_t) W, 0.0f); w = 0; cnt = 0; pitch = 0; conf = 0; hz = 0; sm = 0;
        A.assign ((size_t) W * 2, {}); B.assign ((size_t) W * 2, {}); d.assign ((size_t) W / 2 + 1, 0.0f);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (ring.empty()) { zeroOuts (spec, c, out); return; }
        const float a = 1.0f - std::exp (-1.0f / (std::max (1.0f, p (pSmooth)) * 0.001f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            ring[(size_t) w] = 0.5f * (SG_IN (0, 0)[i] + SG_IN (0, 1)[i]);
            w = (w + 1) % W;
            if (++cnt >= W / 4) { cnt = 0; analyse (c.sr); }
            if (conf > 0) sm += a * (pitch - sm);
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = sm;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = pitchToFreq (sm);
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = conf;
            SG_OUT (3, 0)[i] = SG_OUT (3, 1)[i] = conf > 0 ? 1.0f : 0.0f;
        }
        displayValue.store (sm, std::memory_order_relaxed);
    }
private:
    void analyse (float sampleRate)
    {
        const int H = W / 2, N2 = W * 2;
        const auto& fft = FFT::get (N2);
        for (int t = 0; t < N2; ++t)
        {
            const float x = t < W ? ring[(size_t) ((w + t) % W)] : 0.0f;
            B[(size_t) t] = { x, 0.0f };
            A[(size_t) t] = { t < H ? x : 0.0f, 0.0f };
        }
        fft.perform (A.data(), false); fft.perform (B.data(), false);
        for (int k = 0; k < N2; ++k) A[(size_t) k] = std::conj (A[(size_t) k]) * B[(size_t) k];
        fft.perform (A.data(), true);                       // A[tau] = N2 * sum_j x[j] x[j + tau], j < H
        // energies over the sliding window
        double e0 = 0; for (int j = 0; j < H; ++j) { const float y = ring[(size_t) ((w + j) % W)]; e0 += (double) y * y; }
        if (e0 < 1e-7 * H) { conf = 0; return; }
        double etau = e0, cum = 0;
        const int tMin = std::max (2, (int) (sampleRate / std::max (p (pMax), 50.0f))), tMax = std::min (H - 1, (int) (sampleRate / std::max (p (pMin), 20.0f)));
        d[0] = 1.0f;
        int best = -1;
        const float thr = p (pThr);
        for (int tau = 1; tau <= tMax + 1 && tau < H; ++tau)
        {
            const float xo = ring[(size_t) ((w + tau - 1) % W)], xn = ring[(size_t) ((w + tau - 1 + H) % W)];
            etau += (double) xn * xn - (double) xo * xo;
            const double dt = e0 + etau - 2.0 * (double) A[(size_t) tau].real() / (double) N2;
            cum += dt;
            d[(size_t) tau] = (float) (cum > 0 ? dt * tau / cum : 1.0);
        }
        for (int tau = tMin; tau <= tMax; ++tau)
            if (d[(size_t) tau] < thr)
            {
                while (tau + 1 <= tMax && d[(size_t) tau + 1] < d[(size_t) tau]) ++tau;
                best = tau; break;
            }
        if (best < 0) { conf = 0; return; }
        float t = (float) best;
        if (best > 1 && best < tMax)
        {
            const float y0 = d[(size_t) best - 1], y1 = d[(size_t) best], y2 = d[(size_t) best + 1];
            const float den = y0 - 2 * y1 + y2;
            if (std::abs (den) > 1e-9f) t += 0.5f * (y0 - y2) / den;
        }
        hz = sampleRate / t;
        pitch = 69.0f + 12.0f * std::log2 (hz / 440.0f);
        conf = std::clamp (1.0f - d[(size_t) best], 0.0f, 1.0f);
    }
    int W = 2048, w = 0, cnt = 0;
    std::vector<float> ring, d;
    std::vector<std::complex<float>> A, B;
    float pitch = 0, conf = 0, hz = 0, sm = 0;
};

class OnsetNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const float fa = std::exp (-1.0f / (0.001f * c.sr)), fr = std::exp (-1.0f / (0.02f * c.sr)), sl = std::exp (-1.0f / (0.3f * c.sr));
        const float ratio = dbToGain (p (0)), floor_ = dbToGain (p (1));
        const int hold = (int) (std::max (5.0f, p (2)) * 0.001f * c.sr), pulse = std::max (1, (int) (0.002f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            const float x = std::max (std::abs (SG_IN (0, 0)[i]), std::abs (SG_IN (0, 1)[i]));
            s.fast = x > s.fast ? fa * s.fast + (1 - fa) * x : fr * s.fast + (1 - fr) * x;
            s.slow = sl * s.slow + (1 - sl) * s.fast;
            float trig = 0;
            if (s.wait > 0) --s.wait;
            else if (s.fast > floor_ && s.fast > s.slow * ratio) { s.left = pulse; s.wait = hold; s.strength = std::min (1.0f, s.fast / std::max (1e-6f, s.slow * ratio) - 1.0f); }
            if (s.left > 0) { trig = 1; --s.left; }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = trig;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = s.strength;
        }
    }
private:
    struct S { float fast = 0, slow = 0, strength = 0; int wait = 0, left = 0; };
    std::array<S, kMaxVoices> st {};
};

// Loudness: ITU-R BS.1770 K-weighting, momentary (400 ms) and short-term (3 s) LUFS, gain to reach a target
class LoudnessNode : public Node
{
public:
    using Node::Node;
    void prepare (float s) override
    {
        Node::prepare (s);
        shelf.set (2, 1681.97f, 0.7072f, 4.0f, s); hp.set (4, 38.13f, 0.5003f, 0, s);
        for (auto& b : { &shelf, &hp }) { b->z1[0] = b->z1[1] = b->z2[0] = b->z2[1] = 0; }
        slot = std::max (1, (int) (s * 0.01f)); slots.assign (300, 0.0); pos = 0; acc = 0; accN = 0;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        if (slots.empty()) { zeroOuts (spec, c, out); return; }
        for (int i = 0; i < c.n; ++i)
        {
            double e = 0;
            for (int ch = 0; ch < 2; ++ch) { const float y = hp.run (shelf.run (SG_IN (0, ch)[i], ch), ch); e += (double) y * y; }
            acc += e; ++accN;
            if (accN >= slot) { slots[pos] = acc / accN; pos = (pos + 1) % slots.size(); acc = 0; accN = 0; recompute(); }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = mom;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = shortT;
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = std::clamp (p (0) - shortT, -40.0f, 40.0f);
        }
        displayValue.store (shortT, std::memory_order_relaxed);
    }
private:
    void recompute()
    {
        auto meanOf = [&] (int n) { double s = 0; for (int k = 1; k <= n; ++k) s += slots[(pos + slots.size() - (size_t) k) % slots.size()]; return s / n; };
        auto lufs = [] (double ms) { return ms > 1e-12 ? (float) (-0.691 + 10.0 * std::log10 (ms)) : -120.0f; };
        mom = lufs (meanOf (40)); shortT = lufs (meanOf (300));
    }
    Bq shelf, hp;
    std::vector<double> slots; size_t pos = 0; int slot = 480, accN = 0; double acc = 0;
    float mom = -120, shortT = -120;
};

class ZeroCrossNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const float a = 1.0f - std::exp (-1.0f / (std::max (1.0f, p (0)) * 0.001f * c.sr));
        const int pulse = std::max (1, (int) (0.001f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, 0)[i];
            ++s.since;
            if (x > 0.0f && s.prev <= 0.0f)
            {
                if (s.since > 1) s.rate = (float) c.sr / (float) s.since;
                s.since = 0; s.left = pulse;
            }
            s.prev = x;
            s.sm += a * (s.rate - s.sm);
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = s.sm;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = s.left > 0 ? 1.0f : 0.0f;
            if (s.left > 0) --s.left;
        }
    }
private:
    struct S { float prev = 0, rate = 0, sm = 0; long long since = 0; int left = 0; };
    std::array<S, kMaxVoices> st {};
};

//==============================================================================
// Voices / wireless
class VoiceSelectNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        bool pass;
        const int idx = pi (1);
        switch (pi (0))
        {
            case 0:  pass = c.vi != nullptr && c.vi->index == idx; break;
            case 1:  pass = c.vi != nullptr && c.gi != nullptr && c.vi->gate && c.vi->note == c.gi->lastKey; break;
            default: pass = c.vi != nullptr && c.vi->stackIndex == idx; break;
        }
        if (! c.perVoice) pass = true;
        for (int ch = 0; ch < 2; ++ch)
            if (pass) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch)); else std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f);
        for (int i = 0; i < c.n; ++i) SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = pass ? 1.0f : 0.0f;
    }
};

// Send / Receive: the compiler connects every Send to every Receive on the same channel (no cable on screen)
class PassNode : public Node
{
public:
    using Node::Node;
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const float g = numParams() > 1 ? dbToGain (p (1)) : 1.0f;
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < c.n; ++i) SG_OUT (0, ch)[i] = SG_IN (0, ch)[i] * g;
    }
};
} // namespace

//==============================================================================
void registerV18Modules (Registry& r)
{
    // ---- FFT domain
    { auto s = mk ("fft_bins_in", "FFT Bins In", Category::FFT,
                   "Inside a Spectral Macro: the spectrum of its input Port, one bin per sample (0 = DC ... N/2 = Nyquist). Re / Im are the complex "
                   "value as two stereo signals; Mag / Phase the same in polar form; Bin is the index and Hz its frequency. Outside a Spectral Macro it is silent. "
                   "Left inputs override each channel per bin. Hz takes priority over Bin (nearest source bin, clamped). "
                   "Re and Im replace components first, then Mag and Phase (radians) override polar values. Right outputs report the result.");
      s.ins = { pin ("Re", SigType::Audio), pin ("Im", SigType::Audio), pin ("Mag", SigType::Audio),
                pin ("Phase", SigType::Audio), pin ("Bin", SigType::Mod), pin ("Hz", SigType::Mod) };
      s.params = { prmInt ("Port", 1, 8, 1) };
      s.outs = { pout ("Re", SigType::Audio), pout ("Im", SigType::Audio), pout ("Mag", SigType::Audio), pout ("Phase", SigType::Audio),
                 pout ("Bin", SigType::Mod), pout ("Hz", SigType::Mod) };
      s.keepDC = true; s.defaultGlobal = true; s.forceGlobal = true;
      reg<BinsInNode> (r, s); }
    { auto s = mk ("fft_bins_out", "FFT Bins Out", Category::FFT,
                   "Inside a Spectral Macro: the bins to resynthesise on output Port (Re / Im, or Mag / Phase). Several Bins Out on one port add up.");
      s.params = { prmInt ("Port", 1, 8, 1), choice ("Format", { "Re / Im", "Mag / Phase" }) };
      s.ins = { pin ("Re / Mag", SigType::Audio), pin ("Im / Phase", SigType::Audio) };
      s.isSink = true; s.defaultGlobal = true; s.forceGlobal = true;
      reg<BinsOutNode> (r, s); }
    { auto s = mk ("fft_frame_delay", "Frame Delay", Category::FFT,
                   "Inside a Spectral Macro: each bin's value from 1-16 frames ago, optionally from a shifted bin (Bin Shift > 0 moves content up), with "
                   "Feedback. Spectral delays and freezes, smearing, and the previous-frame phase for phase-vocoder maths.");
      s.params = { prmInt ("Frames", 1, 16, 1), prmInt ("Bin Shift", -512, 512, 0), prm ("Feedback", 0, 0.999f, 0) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
      s.keepDC = true; s.defaultGlobal = true; s.forceGlobal = true;
      reg<FrameDelayNode> (r, s); }

    // ---- filters
    { auto s = mk ("analog_filter", "Analog Filter", Category::Filter,
                   "Seven classic filter circuits, each solved per sample with its own nonlinearities: a smooth state variable (12 dB), a "
                   "screaming Sallen-Key, a squelchy diode ladder, an asymmetric diode-clipped state variable (gritty), a 24 dB transistor "
                   "ladder, a 24 dB OTA cascade and a dirty CMOS state variable. LP / BP / HP / Notch, 2x to 8x oversampling.");
      s.params = { prm ("Cutoff", -36, 136, 84, "pitchHz"), prm ("Resonance", 0, 1, 0.3f),
                   choice ("Model", { "Smooth SVF", "Sallen-Key", "Diode Ladder", "Diode SVF", "Transistor Ladder", "OTA Cascade", "CMOS SVF" }), choice ("Mode", { "LP", "BP", "HP", "Notch" }),
                   prm ("Drive", 0, 24, 0, "dB"), prm ("Key Track", 0, 1, 0), choice ("Quality", { "HQ 2x", "Ultra 4x", "Ultra 8x" }) };
      s.ins = { pin ("In", SigType::Audio), pin ("Cutoff", SigType::Pitch, 0), pin ("Resonance", SigType::Mod, 1),
                pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<AnalogFilterNode> (r, s); }
    { auto s = mk ("tilt_eq", "Tilt EQ", Category::Filter, "One knob tone control: tilts the spectrum around Center (+ = brighter, - = darker), with compensated output Drive.");
      s.params = { prm ("Tilt", -12, 12, 0, "dB"), prm ("Center", 100, 5000, 800, "Hz", 0.4f), prm ("Output", -24, 24, 0, "dB"), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio), pin ("Tilt", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) };
      s.hidden = true; reg<TiltEqNode> (r, s); }
    { auto s = mk ("dyn_eq", "Dynamic EQ", Category::Filter,
                   "A peak EQ band that only acts when its band (or the Sidechain) gets loud: Range < 0 cuts (de-essing, taming resonances), Range > 0 "
                   "boosts. Gain dB shows what it does.");
      s.params = { prm ("Freq", 20, 20000, 3500, "Hz", 0.3f), prm ("Q", 0.3f, 12, 2), prm ("Threshold", -60, 0, -24, "dB"), prm ("Ratio", 1, 20, 4),
                   prm ("Range", -24, 24, -12, "dB"), prm ("Attack", 0.1f, 100, 2, "ms", 0.5f), prm ("Release", 5, 1000, 80, "ms", 0.5f),
                   choice ("Detector", { "Band", "Sidechain" }) };
      s.params.push_back (prm ("Drive", 0, 24, 0, "dB"));
      s.ins = { pin ("In", SigType::Audio), pin ("Sidechain", SigType::Audio) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Gain dB", SigType::Mod) };
      s.hidden = true; reg<DynEqNode> (r, s); }

    // ---- FX (big buffers: post-voice)
    { auto s = mk ("long_delay", "Long Delay", Category::FX,
                   "Delay up to 30 s (free or tempo-synced in beats) with feedback filters, saturation, ping-pong and a Freeze gate (loops what is "
                   "in the buffer). Time changes glide like tape.");
      s.params = { prm ("Time", 1, 30000, 2000, "ms", 0.3f), choice ("Sync", { "Free", "Tempo" }), prm ("Beats", 0.0625f, 64, 4, "", 0.4f),
                   prm ("Feedback", 0, 1.1f, 0.5f), prm ("Low Cut", 10, 2000, 60, "Hz", 0.4f), prm ("High Cut", 500, 20000, 9000, "Hz", 0.4f),
                   choice ("Ping-Pong", { "Off", "On" }), prm ("Mix", 0, 1, 0.35f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Freeze", SigType::Gate) }; s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true; s.forceGlobal = true;
      reg<LongDelayNode> (r, s); }
    { auto s = mk ("diffuser", "Diffuser", Category::FX,
                   "1-8 modulated allpass stages (decorrelated left / right): smears transients into a wash - the core of a reverb, or a 'cloud' after a delay.");
      s.params = { prmInt ("Stages", 1, 8, 6), prm ("Size", 1, 200, 40, "ms", 0.5f), prm ("Diffusion", 0, 0.92f, 0.7f), prm ("Mod", 0, 1, 0.3f), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true; s.forceGlobal = true;
      reg<DiffuserNode> (r, s); }
    { auto s = mk ("pitch_delay", "Pitch Delay", Category::FX,
                   "Delay with a pitch shifter in its feedback: every repeat moves by Pitch (12 = octave up shimmer, -12 octave down, 7 a fifth...).");
      s.params = { prm ("Pitch", -24, 24, 12, "st"), prm ("Window", 10, 300, 80, "ms"), prm ("Time", 0, 2000, 250, "ms", 0.5f),
                   prm ("Feedback", 0, 0.98f, 0.6f), prm ("Tone", 200, 20000, 7000, "Hz", 0.4f), prm ("Mix", 0, 1, 0.4f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true; s.forceGlobal = true;
      reg<PitchDelayNode> (r, s); }

    // ---- logic / rhythm
    { auto s = mk ("probability", "Probability", Category::Logic,
                   "Each incoming gate goes to A with Probability, otherwise to B (Bernoulli gate): humanised hats, random accents, branching sequences.");
      s.params = { prm ("Probability", 0, 1, 0.5f) };
      s.ins = { pin ("Gate", SigType::Gate), pin ("Probability", SigType::Mod, 0) };
      s.outs = { pout ("A", SigType::Gate), pout ("B", SigType::Gate) };
      reg<ProbabilityNode> (r, s); }
    { auto s = mk ("gate_repeat", "Gate Repeat", Category::Logic,
                   "Ratchets: while the gate is held it repeats at a tempo division or a rate in Hz (Max Repeats 0 = endless).");
      s.params = { choice ("Sync", { "Free", "Tempo" }, 1), choice ("Division", kSync, 4), prm ("Rate", 0.5f, 64, 8, "Hz", 0.5f),
                   prm ("Gate", 0.02f, 0.98f, 0.5f), prmInt ("Max Repeats", 0, 64, 0) };
      s.ins = { pin ("Gate", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate) };
      reg<GateRepeatNode> (r, s); }
    { auto s = mk ("gate_length", "Gate Length", Category::Logic, "Turns every trigger into a gate of a fixed length (ms or a tempo division).");
      s.params = { prm ("Length", 1, 5000, 100, "ms", 0.4f), choice ("Sync", { "Free", "Tempo" }), choice ("Division", kSync, 3) };
      s.ins = { pin ("Trigger", SigType::Gate) }; s.outs = { pout ("Gate", SigType::Gate) };
      reg<GateLengthNode> (r, s); }
    { auto s = mk ("clock_quant", "Clock Quantize", Category::Logic,
                   "Holds each trigger until the next grid line (host position, or a free beat clock when stopped) - lands played or random events on the beat.");
      s.params = { choice ("Grid", kSync, 4), prm ("Pulse", 0.1f, 500, 5, "ms", 0.5f) };
      s.ins = { pin ("Trigger", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate) };
      reg<ClockQuantNode> (r, s); }
    { auto s = mk ("clock_mult", "Clock Multiply", Category::Logic, "Measures the incoming clock and plays N evenly spaced pulses per period.");
      s.params = { prmInt ("Multiply", 1, 32, 2) };
      s.ins = { pin ("Clock", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate) };
      reg<ClockMultNode> (r, s); }
    { auto s = mk ("euclid", "Euclid", Category::Logic,
                   "Euclidean rhythm: Pulses spread as evenly as possible over Steps, rotated. Runs on the host tempo or advances on a Clock input. "
                   "Outputs the gate, an accent on step 1 and the step number.");
      s.params = { prmInt ("Steps", 1, 64, 16), prmInt ("Pulses", 0, 64, 5), prmInt ("Rotate", 0, 63, 0), choice ("Source", { "Tempo", "Clock input" }),
                   choice ("Rate", kSync, 4) };
      s.ins = { pin ("Clock", SigType::Gate), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Gate", SigType::Gate), pout ("Accent", SigType::Gate), pout ("Step", SigType::Mod) };
      reg<EuclidNode> (r, s); }
    { auto s = mk ("shift_register", "Shift Register", Category::Logic,
                   "A looping random pattern (Turing-machine style): on each clock the register shifts; Change is the chance the recycled bit flips "
                   "(0 = locked loop, 1 = always new). Value = the low 8 bits as 0..Range, Gate = bit 1.");
      s.params = { prmInt ("Length", 2, 16, 8), prm ("Change", 0, 1, 0.1f), prm ("Range", 0, 1, 1) };
      s.ins = { pin ("Clock", SigType::Gate), pin ("Change", SigType::Mod, 1) };
      s.outs = { pout ("Value", SigType::Mod), pout ("Gate", SigType::Gate) };
      reg<ShiftRegisterNode> (r, s); }
    { auto s = mk ("burst", "Burst", Category::Logic, "Each trigger fires Count pulses at Rate; Done triggers after the last one.");
      s.params = { prmInt ("Count", 1, 64, 4), prm ("Rate", 0.5f, 500, 16, "Hz", 0.5f), prm ("Gate", 0.05f, 0.95f, 0.5f) };
      s.ins = { pin ("Trigger", SigType::Gate) }; s.outs = { pout ("Out", SigType::Gate), pout ("Done", SigType::Gate) };
      reg<BurstNode> (r, s); }

    // ---- analysis
    { auto s = mk ("pitch_track", "Pitch Track", Category::Envelope,   // v36: hidden (Pitch Follower is its superset); old patches still load it
                   "Monophonic pitch detection (YIN): Pitch (MIDI note, drives oscillators directly), Hz, Confidence and a Voiced gate. Sing or play into an "
                   "audio-effect patch and let it play a synth. Latency about one analysis window.");
      s.params = { prm ("Min Hz", 30, 500, 60, "Hz", 0.5f), prm ("Max Hz", 200, 3000, 1200, "Hz", 0.5f), prm ("Threshold", 0.03f, 0.5f, 0.15f),
                   prm ("Smooth", 1, 5000, 15, "ms", 4.0f) };
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Pitch", SigType::Pitch), pout ("Hz", SigType::Mod), pout ("Confidence", SigType::Mod), pout ("Voiced", SigType::Gate) };
      s.defaultGlobal = true; s.forceGlobal = true; s.editor = "readout";
      s.hidden = true; reg<PitchTrackNode> (r, s); }
    { auto s = mk ("onset", "Onset", Category::Envelope,
                   "Detects attacks (drums, plucks, syllables): a trigger whenever the level jumps by Sensitivity dB above its recent average, plus the "
                   "attack Strength. Hold blocks double triggers.");
      s.params = { prm ("Sensitivity", 1, 24, 6, "dB"), prm ("Floor", -80, -10, -50, "dB"), prm ("Hold", 1, 10000, 40, "ms", 4.0f) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Trigger", SigType::Gate), pout ("Strength", SigType::Mod) };
      reg<OnsetNode> (r, s); }
    { auto s = mk ("loudness", "Loudness", Category::Envelope,
                   "ITU-R BS.1770 loudness: Momentary (400 ms) and Short-term (3 s) LUFS, and the gain in dB that would bring it to Target - for auto-gain "
                   "or meters.");
      s.params = { prm ("Target", -36, 0, -14, "LUFS") };
      s.ins = { pin ("In", SigType::Audio) };
      s.outs = { pout ("Momentary", SigType::Mod), pout ("Short-term", SigType::Mod), pout ("Gain to Target", SigType::Mod) };
      s.defaultGlobal = true; s.forceGlobal = true; s.editor = "readout";
      reg<LoudnessNode> (r, s); }
    { auto s = mk ("zero_cross", "Zero Cross", Category::Envelope, "A trigger at every upward zero crossing and the crossing rate in Hz (a cheap pitch / noisiness estimate).");
      s.params = { prm ("Smooth", 1, 5000, 20, "ms", 4.0f) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Hz", SigType::Mod), pout ("Trigger", SigType::Gate) };
      reg<ZeroCrossNode> (r, s); }

    // ---- voices / wireless
    { auto s = mk ("voice_select", "Voice Select", Category::Note,
                   "Passes its input only in one voice: Voice # (engine voice index), the Newest note, or Stack index (Voice Stack). Sum it into a "
                   "post-voice module to read a single voice; Active is 1 in the selected voice.");
      s.params = { choice ("Mode", { "Voice #", "Newest note", "Stack index" }), prmInt ("Index", 0, 127, 0) };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio), pout ("Active", SigType::Gate) };
      s.keepDC = true;
      reg<VoiceSelectNode> (r, s); }
    { auto s = mk ("send", "Send", Category::Util,
                   "Wireless: everything sent on a Channel arrives at every Receive on that channel - no cable needed (works across Macros and from "
                   "voices into post-voice modules; loops become feedback automatically).");
      s.params = { prmInt ("Channel", 1, 64, 1), prm ("Level", -60, 12, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Bus", SigType::Audio) };
      s.isSink = true; s.keepDC = true;
      reg<PassNode> (r, s); }
    { auto s = mk ("receive", "Receive", Category::Util, "Wireless: the sum of every Send on the same Channel.");
      s.params = { prmInt ("Channel", 1, 64, 1), prm ("Level", -60, 12, 0, "dB") };
      s.ins = { pin ("Bus", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
      s.keepDC = true;
      reg<PassNode> (r, s); }
}
} // namespace sg
