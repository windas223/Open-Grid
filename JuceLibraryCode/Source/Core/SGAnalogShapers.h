// =============================================================================
//  Open Grid - shared waveshaping core (V29.36)
//
//  Every Shaper module runs on the parts in this file:
//    CurveTable2 / PeriodicTable2   a static curve with its first and second antiderivative, exact to each other
//    Segment2                       second-order antiderivative anti-aliasing (triangular kernel), one lookup per sample
//    FirLane                        linear-phase 2x / 4x / 8x oversampling whose last filter undoes the droop of the kernel
//    BlepTable                      band-limited steps for sample-and-hold outputs
//    circuit parts                  asymmetric clipper, triode stage, Jiles-Atherton tape
//
//  The shaper is treated as a continuous-time system: the input is taken as straight lines between the (oversampled)
//  samples, the curve is applied exactly, and the result is averaged with a triangular window two samples wide. Because
//  the integrals are split per line segment there is no division by v[n] - v[n-2], the usual weak spot of second-order
//  ADAA. Hard clipping at +18 dB, 3.5 kHz, 8x: -63 dB of aliasing without, -94 dB with first and -125 dB with this method.
//
//  Research used:
//    Gabrielli & Squartini, "Simplifying Antiderivative Antialiasing with Lookup Table Integration", DAFx25 paper 30.
//    "PolyADAA", DAFx26 paper 47: kernel and input interpolation seen separately, linear interpolation is the limit of
//      plain ADAA at 1x. Here the oversampler supplies the better interpolation.
//    Giampiccolo et al., DAFx26 paper 24: MOSFET and germanium clippers grouped into one explicit element.
//    Chowdhury, "Real-time physical modelling for analog tape machines", DAFx 2019 (Jiles-Atherton hysteresis).
//    Esqueda et al., "Virtual Analog Buchla 259 Wavefolder", DAFx 2017, and the Lockhart wavefolder papers.
// =============================================================================
#pragma once

#include "SGAnalogFilters.h"
#include <cstdint>
#include <limits>
#include <vector>

#if SG_VA_SSE2
 #include <xmmintrin.h>
#endif

namespace sg::shp
{
constexpr double kPi2 = va::kPi2;

struct Val { double f = 0, F = 0, G = 0; };      // curve, first and second antiderivative

// one cell of a curve: a parabola and its exact integrals
struct Cell
{
    double F = 0, G = 0;
    float c0 = 0, c1 = 0, c2 = 0, pad = 0;
    template <class Fn> void fit (Fn&& fn, double x, double h)
    {   // both ends are read just inside the cell, so a jump that falls on a node stays a jump
        const double e = h * 1.0e-6, a = fn (x + e), m = fn (x + 0.5 * h), b = fn (x + h - e);
        c0 = (float) a; c1 = (float) (4.0 * m - 3.0 * a - b); c2 = (float) (2.0 * (a - 2.0 * m + b));
    }
    double gainF (double h) const noexcept { return h * (c0 + c1 * 0.5 + c2 / 3.0); }
    double gainG (double h) const noexcept { return h * h * (c0 * 0.5 + c1 / 6.0 + c2 / 12.0); }
    inline Val at (double s, double h) const noexcept
    {
        const double q0 = c0, q1 = c1, q2 = c2, hs = h * s;
        return { q0 + s * (q1 + s * q2),
                 F + hs * (q0 + s * (q1 * 0.5 + s * q2 * (1.0 / 3.0))),
                 G + hs * (F + hs * (q0 * 0.5 + s * (q1 * (1.0 / 6.0) + s * q2 * (1.0 / 12.0)))) };
    }
};

//==============================================================================
// Curve on the whole real line: fine cells on -R .. R, optional coarse cells out to 512 (for curves that never quite
// reach their limit), straight lines beyond
class CurveTable2
{
public:
    static constexpr double mean = 0.0;
    template <class Fn> void build (Fn&& fn, double range = 16.0, int perUnit = 128, bool farCells = false, double tailSlope = 0.0)
    {
        R = range; inv = perUnit; h = 1.0 / perUnit; N = (int) std::lround (2.0 * R * perUnit);
        Nc = farCells ? (int) std::lround ((kFar - R) / kFarH) : 0;
        c.assign ((std::size_t) (N + 2 * Nc), Cell {});
        edge = farCells ? kFar : R; slope = tailSlope;
        for (int i = 0; i < (int) c.size(); ++i) c[(std::size_t) i].fit (fn, left (i), width (i));
        const int mid = Nc + N / 2;
        for (int i = mid; i + 1 < (int) c.size(); ++i)
        {
            const auto& a = c[(std::size_t) i]; auto& b = c[(std::size_t) i + 1]; const double w = width (i);
            b.F = a.F + a.gainF (w); b.G = a.G + w * a.F + a.gainG (w);
        }
        double F1 = 0, G1 = 0;
        for (int i = mid - 1; i >= 0; --i)
        {
            auto& a = c[(std::size_t) i]; const double w = width (i);
            a.F = F1 - a.gainF (w); a.G = G1 - w * a.F - a.gainG (w);
            F1 = a.F; G1 = a.G;
        }
        lo = c.front().at (0.0, width (0));
        hi = c.back().at (1.0, width ((int) c.size() - 1));
    }
    bool ready() const noexcept { return N > 0; }
    inline Val at (double v) const noexcept
    {
        const double x = (v + R) * inv;
        if (x >= 0.0 && x < (double) N) { const int i = (int) x; return c[(std::size_t) (Nc + i)].at (x - i, h); }
        return outside (v);
    }
private:
    static constexpr double kFar = 512.0, kFarH = 0.125;
    double left (int i) const noexcept { return i < Nc ? -kFar + i * kFarH : i < Nc + N ? -R + (i - Nc) * h : R + (i - Nc - N) * kFarH; }
    double width (int i) const noexcept { return i >= Nc && i < Nc + N ? h : kFarH; }
    Val outside (double v) const noexcept
    {
        if (Nc > 0 && v > -kFar && v < kFar)
        {
            const double x = (v < 0.0 ? v + kFar : v - R) * (1.0 / kFarH);
            const int i = std::clamp ((int) x, 0, Nc - 1);
            return c[(std::size_t) (v < 0.0 ? i : Nc + N + i)].at (x - i, kFarH);
        }
        const Val& e = v < 0.0 ? lo : hi; const double d = v < 0.0 ? v + edge : v - edge;
        return { e.f + slope * d, e.F + d * (e.f + 0.5 * slope * d), e.G + d * (e.F + d * (0.5 * e.f + slope * d * (1.0 / 6.0))) };
    }
    std::vector<Cell> c; Val lo, hi;
    double R = 0, h = 1, inv = 1, edge = 0, slope = 0; int N = 0, Nc = 0;
};

// Periodic curve. The mean is kept apart, so the antiderivatives stay bounded however far the input goes
class PeriodicTable2
{
public:
    double mean = 0.0;
    template <class Fn> void build (Fn&& fn, double period, int log2Cells = 10)
    {
        N = 1 << log2Cells; h = period / N; inv = N / period; mean = 0.0;
        c.assign ((std::size_t) N, Cell {});
        for (int i = 0; i < N; ++i) { c[(std::size_t) i].fit (fn, i * h, h); mean += c[(std::size_t) i].gainF (h); }
        mean /= period;
        for (auto& k : c) k.c0 = (float) (k.c0 - mean);
        double F = 0, G = 0;
        for (auto& k : c) { k.F = F; k.G = G; G += h * F + k.gainG (h); F += k.gainF (h); }
        const double drift = G / period;                 // makes the first antiderivative free of DC
        for (int i = 0; i < N; ++i) { c[(std::size_t) i].G -= drift * h * i; c[(std::size_t) i].F -= drift; }
    }
    inline Val at (double v) const noexcept
    {
        const double x = v * inv; std::int64_t i = (std::int64_t) x; if ((double) i > x) --i;
        return c[(std::size_t) (i & (N - 1))].at (x - (double) i, h);
    }
private:
    std::vector<Cell> c; double h = 1, inv = 1; int N = 0;
};

//==============================================================================
// Second-order ADAA per line segment a -> b, d = b - a:
//   rise = integral of t f(a + t d), fall = integral of (1 - t) f(a + t d), t = 0 .. 1;   y = rise (last) + fall (this)
// Short segments use Simpson's rule, which is exact inside one cell. Delay: one sample.
struct Segment2
{
    double v = 0, rise = 0; Val a; const void* from = nullptr;
    void reset() noexcept { *this = Segment2 {}; }
    template <class Curve> static inline void halves (const Curve& t, double v0, const Val& p, double v1, const Val& q, double& r, double& f) noexcept
    {
        const double d = v1 - v0;
        if (std::abs (d) > 1.0e-3 + 2.0e-4 * std::abs (v1))
        {
            const double i = 1.0 / d, m = (q.G - p.G) * i;
            r = (q.F - m) * i; f = (m - p.F) * i;
        }
        else { const double m = t.at (0.5 * (v0 + v1)).f * (1.0 / 3.0); r = m + q.f * (1.0 / 6.0); f = m + p.f * (1.0 / 6.0); }
    }
    template <class Curve> inline double step (const Curve& t, double v1) noexcept
    {
        if (from != &t) { const bool first = from == nullptr; a = t.at (v); from = &t; if (first) rise = 0.5 * a.f; }
        const Val b = t.at (v1);
        double r, f; halves (t, v, a, v1, b, r, f);
        const double y = rise + f + t.mean;
        v = v1; a = b; rise = r;
        return y;
    }
    // curves whose shape changes while they run: both ends are read again
    template <class Curve> inline double stepFresh (const Curve& t, double v1) noexcept { a = t.at (v); from = &t; return step (t, v1); }
};
// The mode without oversampling keeps the three-point form of the older versions (Bilbao, Esqueda, Parker, Valimaki 2017): it
// trades some treble for less aliasing, which is the better deal at 1x. One sample of delay
struct ThreePoint
{
    double v1 = 0, v0 = 0;
    void reset() noexcept { *this = ThreePoint {}; }
    template <class Curve> inline double step (const Curve& t, double v2) noexcept
    {
        const double eps = 1.0e-4 + 2.0e-5 * std::abs (v2), w = v2 - v0;
        auto D = [&] (double a, const Val& p, double b, const Val& q) noexcept { const double d = a - b; return std::abs (d) < eps ? t.at (0.5 * (a + b)).F : (p.G - q.G) / d; };
        const Val b = t.at (v1); double y;
        if (std::abs (w) < eps) { const double m = 0.5 * (v2 + v0), d = m - v1; y = std::abs (d) < eps ? t.at (0.5 * (m + v1)).f : (t.at (m).F - b.F) / d; }
        else { const Val a = t.at (v2), c = t.at (v0); y = 2.0 / w * (D (v2, a, v1, b) - D (v1, b, v0, c)); }
        v0 = v1; v1 = v2;
        return y + t.mean;
    }
};// the same kernel on a straight wire, for the dry signal and for curves that have to be evaluated directly
struct Wire2
{
    double a = 0, b = 0;
    inline double step (double x) noexcept { const double y = (a + 4.0 * b + x) * (1.0 / 6.0); a = b; b = x; return y; }
};
// undoes most of the droop where no decimation filter can do it: three taps, one more sample of delay
struct Lift3
{
    double a = 0, b = 0;
    inline double step (double x) noexcept { const double y = b + (2.0 * b - a - x) * (1.0 / 6.0); a = b; b = x; return y; }
};

//==============================================================================
// Linear-phase half-band stages with the taps of sg::HalfbandStage, vectorised
inline float dot (const float* a, const float* b, int n) noexcept
{
#if SG_VA_SSE2
    __m128 s = _mm_setzero_ps(), t = _mm_setzero_ps(); int i = 0;
    for (; i + 8 <= n; i += 8)
    {
        s = _mm_add_ps (s, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));
        t = _mm_add_ps (t, _mm_mul_ps (_mm_loadu_ps (a + i + 4), _mm_loadu_ps (b + i + 4)));
    }
    for (; i < n; i += 4) s = _mm_add_ps (s, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));
    s = _mm_add_ps (s, t); s = _mm_add_ps (s, _mm_movehl_ps (s, s)); s = _mm_add_ss (s, _mm_shuffle_ps (s, s, 1));
    return _mm_cvtss_f32 (s);
#else
    float s = 0; for (int i = 0; i < n; ++i) s += a[i] * b[i]; return s;
#endif
}
inline double kaiser (double r, double beta) noexcept
{
    auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 300; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-21 * s) break; } return s; };
    return i0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0 (beta);
}
// history of the last n values, newest first, always contiguous
template <int n> struct History
{
    float x[2 * n] {}; int p = 0;
    inline const float* push (float v) noexcept { p = (p == 0 ? n : p) - 1; x[p] = x[p + n] = v; return x + p; }
    void reset() noexcept { *this = History {}; }
};

// even / odd taps of a 4M - 1 tap low-pass at a quarter of the high rate. droop > 0: the pass band is raised by
// 3 / (2 + cos (w / droop)), the exact inverse of the triangular kernel running at droop times the lower of the two rates / 2
template <int M> struct Taps
{
    static constexpr int kC = 2 * M - 1, kN = 2 * M;
    float even[kN] {}, odd[kN] {};
    explicit Taps (int droop)
    {
        double h[4 * M] {}, sum = 0;
        for (int i = 0; i < 4 * M - 1; ++i)
        {
            const int k = i - kC; double s;
            if (droop == 0) s = k == 0 ? 0.5 : std::sin (kPi2 * 0.5 * k) / (kPi2 * k);
            else
            {
                constexpr int n = 600; s = 0;
                for (int q = 0; q <= n; ++q)
                {
                    const double w = 0.5 * kPi2 * q / n;
                    s += (q == 0 || q == n ? 1.0 : q & 1 ? 4.0 : 2.0) * std::cos (w * k) * 3.0 / (2.0 + std::cos (w / droop));
                }
                s *= 0.5 / (3.0 * n);
            }
            h[i] = s * kaiser ((double) k / kC, 12.3); sum += h[i];
        }
        for (int i = 0; i < 4 * M - 1; ++i) (i & 1 ? odd : even)[i / 2] = (float) (h[i] / sum);
    }
};
// built when the program starts, so the inner loops read them without a check
template <int M> inline const Taps<M> plainTaps { 0 };
template <int M> inline const Taps<M> liftedTaps[3] { Taps<M> (1), Taps<M> (2), Taps<M> (4) };

template <int M> struct Up
{
    History<2 * M> x;
    inline void run (float v, float& y0, float& y1) noexcept
    {
        const float* h = x.push (v); const auto& t = plainTaps<M>;
        y0 = 2.0f * dot (t.even, h, 2 * M); y1 = 2.0f * t.odd[M - 1] * h[M - 1];
    }
};
template <int M> struct Down
{
    History<2 * M> e, o;
    inline float run (float a, float b) noexcept       // a earlier, b later
    {
        const float* he = e.push (b); const float* ho = o.push (a); const auto& t = plainTaps<M>;
        return dot (t.even, he, 2 * M) + t.odd[M - 1] * ho[M - 1];
    }
    inline float runLifted (float a, float b, const Taps<M>& t) noexcept
    {
        const float* he = e.push (b); const float* ho = o.push (a);
        return dot (t.even, he, 2 * M) + dot (t.odd, ho, 2 * M);
    }
};

// Oversampling of one channel. lane 0 = 1x, 1 = 2x, 2 = 4x, 3 = 8x. Kernel: the function delays by one high-rate sample and
// has the triangular droop (Segment2 / Wire2). The delay is a whole number of samples either way: 0 / 79 / 86 / 89
constexpr float kLaneLatency[4] = { 0.0f, 79.0f, 86.0f, 89.0f };
struct FirLane
{
    Up<40> u1; Up<8> u2; Up<6> u3; Down<40> d1; Down<8> d2; Down<6> d3;
    float pad[8] {}; int w = 0;
    void reset() noexcept { *this = FirLane {}; }
    // high-rate samples of one input sample
    inline void up (int lane, float x, float* a) noexcept
    {
        if (lane == 0) { a[0] = x; return; }
        float s[2]; u1.run (x, s[0], s[1]);
        if (lane == 1) { a[0] = s[0]; a[1] = s[1]; return; }
        float q[4]; u2.run (s[0], q[0], q[1]); u2.run (s[1], q[2], q[3]);
        if (lane == 2) { std::copy (q, q + 4, a); return; }
        for (int j = 0; j < 4; ++j) u3.run (q[j], a[2 * j], a[2 * j + 1]);
    }
    template <bool Kernel> inline float down (int lane, const float* in) noexcept
    {
        if (lane == 0) return in[0];
        const int extra = (lane == 3 ? 5 : 1) - (Kernel ? 1 : 0), m = 1 << lane;
        float a[8];
        for (int j = 0; j < m; ++j) { pad[w] = in[j]; a[j] = pad[(w - extra) & 7]; w = (w + 1) & 7; }
        if (lane == 3) for (int j = 0; j < 4; ++j) a[j] = d3.run (a[2 * j], a[2 * j + 1]);
        if (lane >= 2) { a[0] = d2.run (a[0], a[1]); a[1] = d2.run (a[2], a[3]); }
        return Kernel ? d1.runLifted (a[0], a[1], liftedTaps<40>[lane - 1]) : d1.run (a[0], a[1]);
    }
    template <bool Kernel, class Fn> inline float run (int lane, float x, Fn&& fn) noexcept
    {
        float a[8]; up (lane, x, a);
        for (int j = 0; j < (1 << lane); ++j) a[j] = (float) fn ((double) a[j], j);
        return down<Kernel> (lane, a);
    }
};

// DC removal with the corner of the old blocker at 48 kHz (3.8 Hz), at any sample rate
struct DcBlock
{
    double x = 0, y = 0;
    inline double run (double in, double r) noexcept { y = in - x + r * y; x = in; return y; }
    static double pole (double rate) noexcept { return 1.0 - 0.0005 * 48000.0 / std::max (rate, 8000.0); }
};
inline float finiteOr0 (float x) noexcept { return std::abs (x) <= 1.0e6f ? x : 0.0f; }

//==============================================================================
// Band-limited step and the matching interpolation kernel: 16 samples, 256 positions between them
struct BlepTable
{
    static constexpr int kHalf = 8, kTaps = 2 * kHalf, kPhases = 256;
    float step[kPhases + 1][kTaps], sinc[kPhases + 1][kTaps];
    BlepTable()
    {
        constexpr int sub = kPhases, n = kTaps * sub;
        std::vector<double> k ((std::size_t) n + 1), s ((std::size_t) n + 1);
        auto f = [] (double x) { return (std::abs (x) < 1e-12 ? 1.0 : std::sin (kPi2 * x) / (kPi2 * x)) * kaiser (std::min (1.0, std::abs (x) / kHalf), 6.0); };
        for (int i = 0; i <= n; ++i) k[(std::size_t) i] = f (-kHalf + (double) i / sub);
        for (int i = 1; i <= n; ++i) s[(std::size_t) i] = s[(std::size_t) i - 1] + (k[(std::size_t) i - 1] + 4.0 * f (-kHalf + (i - 0.5) / sub) + k[(std::size_t) i]) / (6.0 * sub);
        const double total = s.back();
        for (int p = 0; p <= kPhases; ++p)
        {
            double sum = 0;
            for (int j = 0; j < kTaps; ++j)
            {   // position of tap j relative to an event that happened p / kPhases of a sample ago
                const int i = std::min (n, j * sub + p);
                step[p][j] = (float) (s[(std::size_t) i] / total - 1.0);       // the part missing from a step that is already on
                sinc[p][j] = (float) k[(std::size_t) i]; sum += k[(std::size_t) i];
            }
            for (float& v : sinc[p]) v = (float) (v / sum);
        }
    }
    static const BlepTable& get() { static const BlepTable t; return t; }
};

//==============================================================================
// Circuit parts. Voltages are volts, processed for both channels at once
using va::D2;

// C dv/dt = (x - v) / R - i(v); i rises above a different threshold on each side (MOSFET square law with a soft knee)
struct MosClipper
{
    D2 s, v;
    static inline void current (D2 v, D2 tp, D2 tn, D2& i, D2& di) noexcept
    {
        const D2 one (1.0), phi (0.08), a = vabs (v), th = va::select (v, D2 (0.0), tp, tn), z = va::vclamp ((a - th) / phi, D2 (-40.0), D2 (200.0));
        const D2 e = va::vexp (z), p = one + e, sp = va::select (z, D2 (30.0), z, D2 (std::log (p.l()), std::log (p.r()))) * phi, sl = va::select (z, D2 (30.0), one, e / p);
        i = va::copysign2 (sp * sp, v); di = (sp + sp) * sl;
    }
    inline D2 tick (D2 x, D2 g, D2 k, D2 tp, D2 tn) noexcept
    {
        const D2 one (1.0), rhs = s + g * x, lin = one + g, gk = g * k, th = va::select (rhs, D2 (0.0), tp, tn);
        // start beyond the root: the smaller of "no clipper" and "clipper takes everything"
        v = va::copysign2 (va::vmin (vabs (rhs) / lin, th + D2 (0.3) + va::vsqrt (vabs (rhs) / gk)), rhs);
        for (int it = 0; it < 14; ++it)
        {
            D2 i, di; current (v, tp, tn, i, di);
            const D2 d = (rhs - v * lin - gk * i) / (lin + gk * di);
            v += d;
            if (! va::anyGreater (vabs (d), D2 (1.0e-5))) break;
        }
        s = v + v - s;
        return v;
    }
};

// 12AX7 stage on its load line (Koren's plate current, 300 V, 100 k): plate current in mA against grid-cathode voltage
inline const CurveTable2& triodeTable()
{
    static const CurveTable2 t = []
    {
        auto ip = [] (double vg, double vp)
        {
            vp = std::max (vp, 0.0);
            const double z = 600.0 * (1.0 / 100.0 + vg / std::sqrt (300.0 + vp * vp)), e = vp / 600.0 * (z > 40.0 ? z : std::log1p (std::exp (z)));
            return 2000.0 * std::pow (e, 1.4) / 1060.0;                      // mA
        };
        CurveTable2 r;
        r.build ([&] (double vg)
        {
            double lo = 0.0, hi = 3.0;                                          // the current that the load allows
            for (int k = 0; k < 50; ++k) { const double m = 0.5 * (lo + hi); (ip (vg, 300.0 - 100.0 * m) > m ? lo : hi) = m; }
            return 0.5 * (lo + hi);
        }, 16.0, 64);
        return r;
    }();
    return t;
}
struct Triode
{
    Segment2 seg; double vk = 1.2, cg = 0; bool init = false;
    // x in volts at the coupling capacitor, T = 1 / rate, bias moves the cathode resistor. Returns the plate swing / 100 V
    inline double tick (double x, double T, double rk) noexcept
    {
        const auto& t = triodeTable();
        if (! init) { init = true; for (int i = 0; i < 60; ++i) vk += 0.3 * (t.at (-vk).f * rk - vk); }
        double vg = x - cg - vk;
        // grid current: 68 k in front of a grid that conducts above about 0 V and charges the coupling capacitor
        const double over = vg + 0.2, on = over > 4.0 ? over : 0.12 * std::log1p (std::exp (std::min (over, 4.0) / 0.12));
        vg -= on * 0.96;
        cg += T * (on * 0.96 / (68.0e3 * 22.0e-9) * 0.25 - cg / (1.0e6 * 22.0e-9));
        const double i = seg.step (t, vg);
        vk += T * (i * rk - vk) / (rk * 1.0e3 * 22.0e-6);                       // 22 uF across the cathode resistor (k)
        return i - vk / rk;                                                     // the plate inverts; taken in phase with the input, so Mix blends
    }
};

// Jiles-Atherton magnetisation, integrated over the field H with RK4 (the model does not depend on time). Ms = 1
struct TapeCore
{
    D2 H, M;
    static inline D2 slope (D2 h, D2 m, D2 dir, double a, double k, double c) noexcept
    {
        constexpr double alpha = 1.6e-3; const D2 one (1.0), zero (0.0);
        const D2 q = (h + D2 (alpha) * m) * D2 (1.0 / a), aq = vabs (q), q2 = q * q, small (0.3);
        // Langevin function and its slope: a series near zero, coth q - 1 / q elsewhere
        const D2 w = va::copysign2 (va::vmax (aq, small), q), ct = one / va::vtanh (w), iw = one / w;
        const D2 L = va::select (aq, small, ct - iw, q * (D2 (1.0 / 3.0) - q2 * (D2 (1.0 / 45.0) - q2 * (D2 (2.0 / 945.0) - q2 * D2 (1.0 / 4725.0)))));
        const D2 dL = va::select (aq, small, iw * iw - ct * ct + one, D2 (1.0 / 3.0) - q2 * (D2 (1.0 / 15.0) - q2 * (D2 (2.0 / 189.0) - q2 * D2 (1.0 / 675.0)))) * D2 (c / a);
        const D2 diff = L - m, irr = va::select (diff * dir, zero, D2 (1.0 - c) * diff / (D2 ((1.0 - c) * k) * dir - D2 (alpha) * diff), zero);
        return (irr + dL) / (one - D2 (alpha) * dL);
    }
    inline D2 tick (D2 h, double a, double k, double c) noexcept
    {
        const D2 d = h - H, half (0.5), dir = va::copysign2 (D2 (1.0), d), mid = H + half * d;
        const D2 k1 = slope (H, M, dir, a, k, c), k2 = slope (mid, M + half * d * k1, dir, a, k, c);
        const D2 k3 = slope (mid, M + half * d * k2, dir, a, k, c), k4 = slope (h, M + d * k3, dir, a, k, c);
        M = va::vclamp (M + d * (k1 + k2 + k2 + k3 + k3 + k4) * D2 (1.0 / 6.0), D2 (-1.0), D2 (1.0));
        H = h;
        return M;
    }
};} // namespace sg::shp
