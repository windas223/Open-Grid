// =============================================================================
//  Open Grid - shared virtual-analog filter core (V29.35)
//
//  Every Filter module except the Spectral Filter runs on the parts in this file:
//    D2              two doubles = the left and the right channel, processed together (SSE2, plain C++ elsewhere)
//    Oversampler     2x / 4x / 8x polyphase all-pass half-band stages, ~99 dB, about 4 samples of delay
//    Ladder          transistor ladder, one tanh per transistor pair plus the input pair ("1 + 4")
//    DiodeLadder     four coupled capacitors, the current of every diode pair depends on both neighbours
//    OtaCascade      four buffered OTA-C stages
//    OtaSvf          two-integrator loop with OTA saturation and diode-limited resonance
//    SallenKey       two-pole positive-feedback filter with a clipped feedback path
//    EqBand          second-order EQ that follows the analog curve up to the top octave
//
//  The circuits are integrated with the trapezoidal rule in state form and the implicit equations are solved with a full
//  Newton step per iteration, so there is no unit delay in any resonance loop.
//
//  Research used:
//    Oyama, DAFx26 paper 29 (ladder filter models against circuit simulation): the distributed tanh ("1 + 4") in a trapezoidal core stays within
//      about 0.1 % of a circuit simulation; saturating only the input of a linear ladder is off by 0.4 - 2.2 %.
//    McClellan, DAFx26 paper 28 (stability of time-varying filters): the trapezoidal rule keeps the stability of the time-varying analog filter. Fixed
//      feedback is stable to k = 4 (transistor) and 18.4 (diode); arbitrarily fast feedback modulation only to 2.88 and
//      8.9. FeedbackGuard therefore passes feedback changes below those values untouched and smooths them above.
//    Vicanek, "Matched second order digital filters": pole and magnitude matching for the EQ band.
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
 #include <emmintrin.h>
 #define SG_VA_SSE2 1
#else
 #define SG_VA_SSE2 0
#endif

namespace sg::va
{
constexpr double kPi2 = 3.14159265358979323846;

//==============================================================================
// Two doubles
struct D2
{
#if SG_VA_SSE2
    __m128d v;
    D2() noexcept : v (_mm_setzero_pd()) {}
    D2 (double x) noexcept : v (_mm_set1_pd (x)) {}
    D2 (double l, double r) noexcept : v (_mm_set_pd (r, l)) {}
    explicit D2 (__m128d x) noexcept : v (x) {}
    double l() const noexcept { return _mm_cvtsd_f64 (v); }
    double r() const noexcept { return _mm_cvtsd_f64 (_mm_unpackhi_pd (v, v)); }
#else
    double a[2];
    D2() noexcept : a { 0, 0 } {}
    D2 (double x) noexcept : a { x, x } {}
    D2 (double l_, double r_) noexcept : a { l_, r_ } {}
    double l() const noexcept { return a[0]; }
    double r() const noexcept { return a[1]; }
#endif
    double operator[] (int i) const noexcept { return i == 0 ? l() : r(); }
    D2& operator+= (D2 o) noexcept; D2& operator-= (D2 o) noexcept; D2& operator*= (D2 o) noexcept;
};

#if SG_VA_SSE2
inline D2 operator+ (D2 a, D2 b) noexcept { return D2 (_mm_add_pd (a.v, b.v)); }
inline D2 operator- (D2 a, D2 b) noexcept { return D2 (_mm_sub_pd (a.v, b.v)); }
inline D2 operator* (D2 a, D2 b) noexcept { return D2 (_mm_mul_pd (a.v, b.v)); }
inline D2 operator/ (D2 a, D2 b) noexcept { return D2 (_mm_div_pd (a.v, b.v)); }
inline D2 operator- (D2 a) noexcept { return D2 (_mm_xor_pd (a.v, _mm_set1_pd (-0.0))); }
inline D2 vmin (D2 a, D2 b) noexcept { return D2 (_mm_min_pd (a.v, b.v)); }
inline D2 vmax (D2 a, D2 b) noexcept { return D2 (_mm_max_pd (a.v, b.v)); }
inline D2 vabs (D2 a) noexcept { return D2 (_mm_andnot_pd (_mm_set1_pd (-0.0), a.v)); }
inline D2 vsqrt (D2 a) noexcept { return D2 (_mm_sqrt_pd (a.v)); }
inline D2 copysign2 (D2 mag, D2 sgn) noexcept { const auto m = _mm_set1_pd (-0.0); return D2 (_mm_or_pd (_mm_andnot_pd (m, mag.v), _mm_and_pd (m, sgn.v))); }
inline bool anyGreater (D2 a, D2 b) noexcept { return _mm_movemask_pd (_mm_cmpgt_pd (a.v, b.v)) != 0; }
inline bool anyDiffers (D2 a, D2 b) noexcept { return _mm_movemask_pd (_mm_cmpneq_pd (a.v, b.v)) != 0; }
// a > b ? x : y, per channel
inline D2 select (D2 a, D2 b, D2 x, D2 y) noexcept { const auto m = _mm_cmpgt_pd (a.v, b.v); return D2 (_mm_or_pd (_mm_and_pd (m, x.v), _mm_andnot_pd (m, y.v))); }
#else
template <class F> inline D2 map2 (D2 a, D2 b, F f) noexcept { return D2 (f (a.a[0], b.a[0]), f (a.a[1], b.a[1])); }
inline D2 operator+ (D2 a, D2 b) noexcept { return D2 (a.a[0] + b.a[0], a.a[1] + b.a[1]); }
inline D2 operator- (D2 a, D2 b) noexcept { return D2 (a.a[0] - b.a[0], a.a[1] - b.a[1]); }
inline D2 operator* (D2 a, D2 b) noexcept { return D2 (a.a[0] * b.a[0], a.a[1] * b.a[1]); }
inline D2 operator/ (D2 a, D2 b) noexcept { return D2 (a.a[0] / b.a[0], a.a[1] / b.a[1]); }
inline D2 operator- (D2 a) noexcept { return D2 (-a.a[0], -a.a[1]); }
inline D2 vmin (D2 a, D2 b) noexcept { return map2 (a, b, [] (double x, double y) { return x < y ? x : y; }); }
inline D2 vmax (D2 a, D2 b) noexcept { return map2 (a, b, [] (double x, double y) { return x > y ? x : y; }); }
inline D2 vabs (D2 a) noexcept { return D2 (std::abs (a.a[0]), std::abs (a.a[1])); }
inline D2 vsqrt (D2 a) noexcept { return D2 (std::sqrt (a.a[0]), std::sqrt (a.a[1])); }
inline D2 copysign2 (D2 m, D2 s) noexcept { return D2 (std::copysign (m.a[0], s.a[0]), std::copysign (m.a[1], s.a[1])); }
inline bool anyGreater (D2 a, D2 b) noexcept { return a.a[0] > b.a[0] || a.a[1] > b.a[1]; }
inline bool anyDiffers (D2 a, D2 b) noexcept { return a.a[0] != b.a[0] || a.a[1] != b.a[1]; }
inline D2 select (D2 a, D2 b, D2 x, D2 y) noexcept { return D2 (a.a[0] > b.a[0] ? x.a[0] : y.a[0], a.a[1] > b.a[1] ? x.a[1] : y.a[1]); }
#endif
inline D2& D2::operator+= (D2 o) noexcept { return *this = *this + o; }
inline D2& D2::operator-= (D2 o) noexcept { return *this = *this - o; }
inline D2& D2::operator*= (D2 o) noexcept { return *this = *this * o; }
// the order of the operands makes a NaN come out as lo
inline D2 vclamp (D2 x, D2 lo, D2 hi) noexcept { return vmin (vmax (x, lo), hi); }
inline D2 vlerp (D2 a, D2 b, D2 t) noexcept { return a + (b - a) * t; }
inline bool finite2 (D2 a) noexcept { return std::isfinite (a.l()) && std::isfinite (a.r()); }

// e^x: reduction to |r| <= ln2 / 2 and a degree 9 polynomial, relative error below 1e-11
inline D2 vexp (D2 x) noexcept
{
    x = vclamp (x, D2 (-700.0), D2 (700.0));
#if SG_VA_SSE2
    const __m128i n = _mm_cvtpd_epi32 (_mm_mul_pd (x.v, _mm_set1_pd (1.4426950408889634074)));
    const D2 nd (_mm_cvtepi32_pd (n));
#else
    const D2 nd (std::nearbyint (x.a[0] * 1.4426950408889634074), std::nearbyint (x.a[1] * 1.4426950408889634074));
#endif
    const D2 r = (x - nd * D2 (6.93147180369123816490e-01)) - nd * D2 (1.90821492927058770002e-10);
    D2 p (1.0 / 362880.0);
    p = p * r + D2 (1.0 / 40320.0); p = p * r + D2 (1.0 / 5040.0); p = p * r + D2 (1.0 / 720.0);
    p = p * r + D2 (1.0 / 120.0);   p = p * r + D2 (1.0 / 24.0);   p = p * r + D2 (1.0 / 6.0);
    p = p * r + D2 (0.5);           p = p * r + D2 (1.0);          p = p * r + D2 (1.0);
#if SG_VA_SSE2
    const __m128i e = _mm_slli_epi64 (_mm_unpacklo_epi32 (_mm_add_epi32 (n, _mm_set1_epi32 (1023)), _mm_setzero_si128()), 52);
    return p * D2 (_mm_castsi128_pd (e));
#else
    return D2 (std::ldexp (p.a[0], (int) nd.a[0]), std::ldexp (p.a[1], (int) nd.a[1]));
#endif
}
inline D2 vexp2 (D2 x) noexcept { return vexp (x * D2 (0.69314718055994530942)); }
inline D2 vtanh (D2 x) noexcept
{
    // own exponential: degree 7 in Estrin form (error below 1e-8), this is the inner loop of every circuit
    x = vclamp (x, D2 (-19.0), D2 (19.0)) * D2 (2.0);
#if SG_VA_SSE2
    const __m128i n = _mm_cvtpd_epi32 (_mm_mul_pd (x.v, _mm_set1_pd (1.4426950408889634074)));
    const D2 nd (_mm_cvtepi32_pd (n));
    const D2 scale (_mm_castsi128_pd (_mm_slli_epi64 (_mm_unpacklo_epi32 (_mm_add_epi32 (n, _mm_set1_epi32 (1023)), _mm_setzero_si128()), 52)));
#else
    const D2 nd (std::nearbyint (x.a[0] * 1.4426950408889634074), std::nearbyint (x.a[1] * 1.4426950408889634074));
    const D2 scale (std::ldexp (1.0, (int) nd.a[0]), std::ldexp (1.0, (int) nd.a[1]));
#endif
    const D2 r = x - nd * D2 (0.69314718055994530942), r2 = r * r, r4 = r2 * r2;
    const D2 e = ((D2 (1.0) + r) + r2 * (D2 (0.5) + r * D2 (1.0 / 6.0))
                  + r4 * ((D2 (1.0 / 24.0) + r * D2 (1.0 / 120.0)) + r2 * (D2 (1.0 / 720.0) + r * D2 (1.0 / 5040.0)))) * scale;
    return D2 (1.0) - D2 (2.0) / (e + D2 (1.0));
}
// tan for 0 .. ~1.5 rad (filter warping)
inline D2 vtan (D2 x) noexcept
{
    const D2 q = x * x;
    return x * (D2 (135135.0) - q * (D2 (17325.0) - q * (D2 (378.0) - q)))
             / (D2 (135135.0) - q * (D2 (62370.0) - q * (D2 (3150.0) - q * D2 (28.0))));
}
inline D2 pitchToHz (D2 pitch) noexcept { return D2 (440.0) * vexp2 ((vclamp (pitch, D2 (-300.0), D2 (300.0)) - D2 (69.0)) * D2 (1.0 / 12.0)); }
// trapezoidal integrator gain for a frequency in Hz. top: highest cutoff as a part of the rate; a circuit run near its Nyquist
// gets huge gains there, and a fast cutoff move then throws its state far above anything the circuit could reach
inline D2 warp (D2 hz, double rate, double top = 0.46) noexcept { return vtan (vclamp (hz, D2 (1.0), D2 (rate * top)) * D2 (kPi2 / rate)); }

//==============================================================================
// Half-band 2x stage: two all-pass chains in polyphase form
template <int N>
struct AllpassChain
{
    D2 x1[N], y1[N];
    inline D2 run (D2 x, const double* c, int stride) noexcept
    {
        for (int i = 0; i < N; ++i)
        {
            const D2 y = (x - y1[i]) * D2 (c[i * stride]) + x1[i];
            x1[i] = x; y1[i] = y; x = y;
        }
        return x;
    }
};

// Kind 0: between 1x and 2x (8 coefficients, pass band to 0.46 fs, 99 dB).  1: 2x - 4x (100 dB).  2: 4x - 8x (90 dB)
template <int Kind>
struct HalfStage
{
    static constexpr int kN = Kind == 0 ? 8 : 4;
    static const double* coefs() noexcept
    {
        static const std::array<double, (std::size_t) kN> c = []
        {
            std::array<double, (std::size_t) kN> r {};
            const double tb = Kind == 0 ? 0.04 : Kind == 1 ? 0.2 : 0.25;
            double k = std::tan ((1.0 - 2.0 * tb) * kPi2 / 4.0); k *= k;
            const double kk = std::pow (1.0 - k * k, 0.25), e = 0.5 * (1.0 - kk) / (1.0 + kk), e4 = e * e * e * e;
            const double q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
            const double order = 2.0 * kN + 1.0;
            for (int i = 0; i < kN; ++i)
            {
                double num = 0, den = 0.5;
                for (int j = 0; j < 8; ++j) num += (j & 1 ? -1.0 : 1.0) * std::pow (q, j * (j + 1)) * std::sin ((2 * j + 1) * (i + 1) * kPi2 / order);
                for (int j = 1; j < 8; ++j) den += (j & 1 ? -1.0 : 1.0) * std::pow (q, j * j) * std::cos (2 * j * (i + 1) * kPi2 / order);
                double w = num * std::pow (q, 0.25) / den; w *= w;
                const double x = std::sqrt ((1.0 - w * k) * (1.0 - w / k)) / (1.0 + w);
                r[(std::size_t) i] = (1.0 - x) / (1.0 + x);
            }
            return r;
        }();
        return c.data();
    }
    AllpassChain<kN / 2> ua, ub, da, db;
    inline void up (D2 x, D2& y0, D2& y1) noexcept { const double* c = coefs(); y0 = ua.run (x, c, 2); y1 = ub.run (x, c + 1, 2); }
    inline D2 down (D2 x0, D2 x1) noexcept { const double* c = coefs(); return (da.run (x1, c, 2) + db.run (x0, c + 1, 2)) * D2 (0.5); }
};

// runs fn at 1, 2, 4 or 8 times the rate; the factor may change between samples (the unused stages simply rest)
struct Oversampler
{
    HalfStage<0> a; HalfStage<1> b; HalfStage<2> d;
    template <class Fn> inline D2 x2 (D2 x, Fn&& fn) noexcept
    {
        D2 p, q; a.up (x, p, q);
        p = fn (p); q = fn (q);
        return a.down (p, q);
    }
    template <class Fn> inline D2 x4 (D2 x, Fn&& fn) noexcept
    {
        return x2 (x, [&] (D2 y) { D2 p, q; b.up (y, p, q); p = fn (p); q = fn (q); return b.down (p, q); });
    }
    template <class Fn> inline D2 x8 (D2 x, Fn&& fn) noexcept
    {
        return x4 (x, [&] (D2 y) { D2 p, q; d.up (y, p, q); p = fn (p); q = fn (q); return d.down (p, q); });
    }
    template <class Fn> inline D2 run (int factor, D2 x, Fn&& fn) noexcept
    {
        return factor >= 8 ? x8 (x, fn) : factor >= 4 ? x4 (x, fn) : factor >= 2 ? x2 (x, fn) : fn (x);
    }
};

//==============================================================================
// Linear building blocks
struct OnePole
{
    D2 s;
    // G = g / (1 + g)
    inline D2 lp (D2 x, D2 G) noexcept { const D2 v = (x - s) * G, y = v + s; s = y + v; return y; }
};

struct SvfCoef
{
    D2 g, k, m;
    void set (D2 g_, D2 k_) noexcept { g = g_; k = k_; m = D2 (1.0) / (D2 (1.0) + g_ * (g_ + k_)); }
};

struct Svf
{
    D2 s1, s2;
    D2 lp, bp, hp;
    inline void tick (D2 x, const SvfCoef& c) noexcept
    {
        bp = (s1 + c.g * (x - s2)) * c.m;
        lp = s2 + c.g * bp;
        hp = x - c.k * bp - lp;
        s1 = bp + bp - s1; s2 = lp + lp - s2;
    }
    inline void tick (D2 x, D2 g, D2 k) noexcept { SvfCoef c; c.set (g, k); tick (x, c); }
};

//==============================================================================
// Feedback that may change at audio rate without leaving the proven stability region (see the header)
struct FeedbackGuard
{
    D2 k; bool init = false;
    inline D2 run (D2 target, double safe, double rate) noexcept
    {
        if (! init) { k = target; init = true; return k; }
        if (! anyGreater (vmax (target, k), D2 (safe))) return k = target;
        const double c = std::min (1.0, 1.0 / (0.002 * rate));
        const D2 slow = k + (target - k) * D2 (c);
        // moves inside the safe region stay instant, only the part above it glides
        k = select (vmax (target, k), D2 (safe), select (target, k, vmax (slow, vmin (target, D2 (safe))), slow), target);
        return k;
    }
};

constexpr double kNewtonTol = 5.0e-4;     // the last step is quadratic: the error left is about the square of this (-130 dB)

//------------------------------------------------------------------------------
// Transistor ladder. C dv/dt ~ tanh (v[i-1]) - tanh (v[i]), voltages in units of 2 Vt
struct Ladder
{
    D2 s[4], y[4], z[4], u;        // state, node voltages, first guess for the next sample, loop input
    inline void tick (D2 x, D2 g, D2 k) noexcept
    {
        const D2 one (1.0), g2 = g + g;
        for (int i = 0; i < 4; ++i) y[i] = vclamp (z[i], s[i] - g2, s[i] + g2);
        for (int it = 0; it < 12; ++it)
        {
            D2 t = vtanh (x - k * y[3]);
            D2 gd = g * (one - t * t);                 // derivative of the stage before, times g
            D2 A, B = -(k * gd);                       // dy[i] = A + B * dy[3]
            D2 a[4], b[4];
            for (int i = 0; i < 4; ++i)
            {
                const D2 ti = vtanh (y[i]), gi = g * (one - ti * ti), m = one / (one + gi);
                const D2 res = s[i] + g * (t - ti) - y[i];
                if (i == 0) { A = res * m; B = B * m; }
                else        { A = (res + gd * A) * m; B = gd * B * m; }
                a[i] = A; b[i] = B; t = ti; gd = gi;
            }
            const D2 d4 = a[3] / (one - b[3]);
            D2 worst = vabs (d4);
            for (int i = 0; i < 4; ++i)
            {
                const D2 d = i == 3 ? d4 : a[i] + b[i] * d4;
                worst = vmax (worst, vabs (d));
                y[i] = vclamp (y[i] + d, s[i] - g2, s[i] + g2);      // |dv/dt| can not exceed 2
            }
            if (! anyGreater (worst, D2 (kNewtonTol))) break;
        }
        u = x - k * y[3];
        for (int i = 0; i < 4; ++i) { s[i] = y[i] + y[i] - s[i]; z[i] = s[i] + s[i] - y[i]; }
    }
};

//------------------------------------------------------------------------------
// Four buffered OTA-C stages: C dv/dt ~ tanh (v[i-1] - v[i])
struct OtaCascade
{
    D2 s[4], y[4], z[4], u;        // state, node voltages, first guess for the next sample, loop input
    inline void tick (D2 x, D2 g, D2 k) noexcept
    {
        const D2 one (1.0);
        for (int i = 0; i < 4; ++i) y[i] = vclamp (z[i], s[i] - g, s[i] + g);
        for (int it = 0; it < 12; ++it)
        {
            D2 prev = x - k * y[3], A, B = -k;
            D2 a[4], b[4];
            for (int i = 0; i < 4; ++i)
            {
                const D2 t = vtanh (prev - y[i]), gi = g * (one - t * t), m = one / (one + gi);
                const D2 res = s[i] + g * t - y[i];
                A = (res + gi * A) * m; B = gi * B * m;
                a[i] = A; b[i] = B; prev = y[i];
            }
            const D2 d4 = a[3] / (one - b[3]);
            D2 worst = vabs (d4);
            for (int i = 0; i < 4; ++i)
            {
                const D2 d = i == 3 ? d4 : a[i] + b[i] * d4;
                worst = vmax (worst, vabs (d));
                y[i] = vclamp (y[i] + d, s[i] - g, s[i] + g);
            }
            if (! anyGreater (worst, D2 (kNewtonTol))) break;
        }
        u = x - k * y[3];
        for (int i = 0; i < 4; ++i) { s[i] = y[i] + y[i] - s[i]; z[i] = s[i] + s[i] - y[i]; }
    }
};

//------------------------------------------------------------------------------
// Diode ladder: i[j] = tanh (v[j-1] - v[j]), C dv[j]/dt ~ i[j] - i[j+1]; every stage loads the one before it.
// H (s) = 1 / (s^4 + 7 s^3 + 15 s^2 + 10 s + 1 + k), self-oscillation would start at k = 901 / 49
struct DiodeLadder
{
    D2 s[4], y[4], z[4], u, dc;
    // the resonance moves with the feedback in this circuit: this keeps it at the Cutoff
    static inline D2 tune (D2 k) noexcept { return D2 (1.0) / (D2 (0.345) + D2 (0.85) * vsqrt ((k + D2 (0.147)) * D2 (1.0 / 18.547))); }
    // fbHp: coefficient of the coupling capacitor in the feedback (0 = none)
    inline void tick (D2 x, D2 g, D2 k, double fbHp) noexcept
    {
        const D2 one (1.0), g2 = g + g;
        x = x + k * dc;
        for (int j = 0; j < 4; ++j) y[j] = vclamp (z[j], s[j] - g2, s[j] + g2);
        for (int it = 0; it < 12; ++it)
        {
            D2 i[5], d[5];
            D2 prev = x - k * y[3];
            for (int j = 0; j < 4; ++j) { const D2 t = vtanh (prev - y[j]); i[j] = t; d[j] = g * (one - t * t); prev = y[j]; }
            // tridiagonal, eliminated from the last stage up; the feedback term stays a function of dy[0]
            D2 m[4], r[4];
            r[3] = s[3] + g * i[3] - y[3];
            m[3] = one / (one + d[3]);
            for (int j = 2; j >= 0; --j)
            {
                const D2 f = d[j + 1] * m[j + 1];
                r[j] = s[j] + g * (i[j] - i[j + 1]) - y[j] + f * r[j + 1];
                m[j] = one / (one + d[j] + d[j + 1] - f * d[j + 1]);
            }
            const D2 p = r[0] * m[0], q = d[0] * k * m[0];
            D2 A, B (1.0);                              // dy[j] = A + B * dy[0]
            for (int j = 1; j < 4; ++j) { A = (r[j] + d[j] * A) * m[j]; B = d[j] * B * m[j]; }
            D2 dy = (p - q * A) / (one + q * B);
            D2 worst = vabs (dy);
            y[0] = vclamp (y[0] + dy, s[0] - g2, s[0] + g2);
            for (int j = 1; j < 4; ++j)
            {
                dy = (r[j] + d[j] * dy) * m[j];
                worst = vmax (worst, vabs (dy));
                y[j] = vclamp (y[j] + dy, s[j] - g2, s[j] + g2);
            }
            if (! anyGreater (worst, D2 (kNewtonTol))) break;
        }
        u = x - k * y[3];
        for (int j = 0; j < 4; ++j) { s[j] = y[j] + y[j] - s[j]; z[j] = s[j] + s[j] - y[j]; }
        dc += (y[3] - dc) * D2 (fbHp);
    }
};

//------------------------------------------------------------------------------
// Two-integrator loop. hp = x - lp - k bp - clip (bp - tanh bp), bp' ~ S (hp), lp' ~ S (bp).
// S is an OTA input pair; bias makes it unequal for the two half waves (unbuffered CMOS inverters, mismatched diodes).
struct OtaSvf
{
    D2 s1, s2, z1, bp, lp, hp;
    inline void tick (D2 x, D2 g, D2 k, double clip, double bias) noexcept
    {
        const D2 one (1.0);
        const double tb = bias == 0.0 ? 0.0 : std::tanh (bias), nb = 1.0 / (1.0 - tb * tb);
        const D2 limit = g * D2 ((1.0 + std::abs (tb)) * nb), lo = s1 - limit, hi = s1 + limit;
        D2 sb, dsb, d;
        bp = vclamp (z1, lo, hi);
        for (int it = 0; it < 14; ++it)
        {
            const D2 t = vtanh (bp), dt = one - t * t;
            if (bias == 0.0) { sb = t; dsb = dt; }
            else { const D2 w = vtanh (bp + D2 (bias)); sb = (w - D2 (tb)) * D2 (nb); dsb = (one - w * w) * D2 (nb); }
            const D2 h = x - s2 - g * sb - k * bp - D2 (clip) * (bp - t);
            const D2 w = vtanh (bias == 0.0 ? h : h + D2 (bias));
            const D2 sh = (w - D2 (tb)) * D2 (nb), dsh = (one - w * w) * D2 (nb);
            d = (s1 + g * sh - bp) / (one + g * dsh * (g * dsb + k + D2 (clip) * (one - dt)));
            bp = vclamp (bp + d, lo, hi);
            if (! anyGreater (vabs (d), D2 (kNewtonTol))) { sb += dsb * d; break; }
        }
        lp = s2 + g * sb;
        hp = x - lp - k * bp - D2 (clip) * (bp - vtanh (bp));
        s1 = bp + bp - s1; s2 = lp + lp - s2; z1 = s1 + s1 - bp;
    }
};

//------------------------------------------------------------------------------
// Sallen-Key low-pass core with OTA resistors and a clipper in the positive feedback. k < 2: below self-oscillation.
// g has to stay below 1 (run it oversampled).
struct SallenKey
{
    D2 s1, s2, z1, z2, v1, lp, bp, hp;
    inline void tick (D2 x, D2 g, D2 k, double bias) noexcept
    {
        const D2 one (1.0);
        const double tb = bias == 0.0 ? 0.0 : std::tanh (bias), nb = 1.0 / (1.0 - tb * tb);
        v1 = vclamp (z1, s1 - g, s1 + g); lp = vclamp (z2, s2 - g, s2 + g);
        D2 node;
        for (int it = 0; it < 14; ++it)
        {
            const D2 c = vtanh (lp + D2 (bias)), fb = k * (c - D2 (tb)) * D2 (nb), dfb = k * (one - c * c) * D2 (nb);
            node = v1 + fb;
            const D2 t1 = vtanh (x - node), t2 = vtanh (node - lp), a = g * (one - t1 * t1), b = g * (one - t2 * t2);
            const D2 r1 = s1 + g * t1 - v1, r2 = s2 + g * t2 - lp;
            const D2 inv = one / vmax (one + a + b + a * b - b * dfb, D2 (0.05));
            const D2 d1 = ((one + b - b * dfb) * r1 - a * dfb * r2) * inv;
            const D2 d2 = (b * r1 + (one + a) * r2) * inv;
            v1 = vclamp (v1 + d1, s1 - g, s1 + g); lp = vclamp (lp + d2, s2 - g, s2 + g);
            if (! anyGreater (vmax (vabs (d1), vabs (d2)), D2 (kNewtonTol))) break;
        }
        const D2 c = vtanh (lp + D2 (bias));
        bp = v1 + k * (c - D2 (tb)) * D2 (nb) - lp;
        hp = x - lp - (D2 (2.0) - k) * bp;
        s1 = v1 + v1 - s1; s2 = lp + lp - s2; z1 = s1 + s1 - v1; z2 = s2 + s2 - lp;
    }
};

//------------------------------------------------------------------------------
// Antiparallel diodes across the capacitor of an RC low-pass: C dv/dt = (x - v) / R - 2 Is sinh (v / Vt)
struct DiodeShunt
{
    D2 s, v;
    inline D2 tick (D2 x, D2 g, D2 k, D2 vt) noexcept
    {
        const D2 one (1.0), ivt = one / vt, rhs = s + g * x, lin = one + g;
        // both bounds are on the far side of the root, where the Newton steps of this convex function never overshoot
        const D2 q = vabs (rhs) / (g * k), asinhQ = [&] { const D2 a = q + vsqrt (q * q + one); return D2 (std::log (a.l()), std::log (a.r())); }();
        v = copysign2 (vmin (vabs (rhs) / lin, vt * asinhQ), rhs);
        for (int it = 0; it < 12; ++it)
        {
            const D2 e = vexp (vclamp (v * ivt, D2 (-60.0), D2 (60.0))), ie = one / e;
            const D2 sh = (e - ie) * D2 (0.5), ch = (e + ie) * D2 (0.5);
            const D2 d = (rhs - v * lin - g * k * sh) / (lin + g * k * ch * ivt);
            v += d;
            if (! anyGreater (vabs (d), D2 (kNewtonTol) * vt)) break;
        }
        s = v + v - s;
        return v;
    }
};

//==============================================================================
// Resonance knob -> loop feedback. The registry stops every resonance control at 80 % of its travel; the laws below keep
// the old values in the lower half and use the upper part up to just below self-oscillation.
inline D2 over (D2 r, double from) noexcept { return vmax (r - D2 (from), D2 (0.0)); }
inline D2 ladderFeedback (D2 r) noexcept { const D2 o = over (r, 0.5); return vmin (r * D2 (4.1) + o * o * D2 (6.2), D2 (3.94)); }      // 3.84 at 0.8
inline D2 diodeFeedback (D2 r) noexcept { const D2 o = over (r, 0.5); return vmin (r * D2 (14.0) + o * o * D2 (58.0), D2 (17.6)); }     // 16.4 at 0.8
inline D2 svfDamping (D2 r) noexcept { const D2 o = over (r, 0.4); return vmax (D2 (2.0) - r * D2 (1.98) - o * o * D2 (2.0), D2 (0.04)); }   // 0.1 (Q 10) at 0.8

// Drive for the linear modules: exact pass-through at 0 dB, otherwise a 4x oversampled tanh with the same loudness
// compensation as before; switching between the two fades over ~5 ms
struct DriveStage
{
    Oversampler os; double wet = 0;
    inline D2 tick (D2 x, double gain, double invNorm, double step) noexcept
    {
        const bool on = gain != 1.0;
        if (! on && wet == 0.0) return x;
        wet = on ? std::min (1.0, wet + step) : std::max (0.0, wet - step);
        const D2 y = os.x4 (x, [&] (D2 v) { return vtanh (v * D2 (gain)); }) * D2 (invNorm);
        return wet >= 1.0 ? y : x + (y - x) * D2 (wet);
    }
};
struct DriveSet
{
    double gain = 1, invNorm = 1, step = 1;
    DriveSet (double db, double rate) noexcept
    {
        if (db > 0.001) gain = std::pow (10.0, std::min (db, 48.0) / 20.0);
        invNorm = 1.0 / std::tanh (gain);
        if (gain == 1.0) invNorm = 1.0 / std::tanh (1.0);
        step = 1.0 / std::max (1.0, 0.005 * rate);
    }
    inline D2 tick (DriveStage& s, D2 x) const noexcept { return s.tick (x, gain, invNorm, step); }
};

// The mixer stage in front of a circuit: scale sets the level inside the circuit, Drive pushes into a soft ceiling.
// post brings the level back (a little more than unity gain is left so Drive can be heard).
struct CircuitDrive
{
    static constexpr double ceiling = 3.0;
    double pre, post;
    CircuitDrive (double gain, double scale) noexcept
        : pre (gain * scale), post (1.0 / (ceiling * std::tanh (gain * scale / ceiling) * std::pow (std::max (1.0, gain), 0.2) * ceilingTrim (scale)))
    { if (gain < 1.0) post = 1.0 / scale; }
    CircuitDrive (double preGain, double postGain, bool) noexcept : pre (preGain), post (postGain) {}      // values already known
    static double ceilingTrim (double scale) noexcept { return scale / (ceiling * std::tanh (scale / ceiling)); }   // 0 dB = unity
    inline D2 in (D2 x) const noexcept { return vtanh (x * D2 (pre / ceiling)) * D2 (ceiling); }
    inline D2 out (D2 y) const noexcept { return y * D2 (post); }
};

// Drive of a circuit across one block: glides from the last block's value, so turning the knob does not click
struct DriveGlide
{
    double pre = -1, post = 1, dpre = 0, dpost = 0;
    void block (const CircuitDrive& to, int n) noexcept
    {
        if (pre < 0) { pre = to.pre; post = to.post; }
        dpre = (to.pre - pre) / std::max (1, n); dpost = (to.post - post) / std::max (1, n);
    }
    inline CircuitDrive next() noexcept { pre += dpre; post += dpost; return { pre, post, true }; }
};
//==============================================================================
// Second-order EQ band matched to its analog curve, as a state-variable structure that tolerates fast modulation
enum class EqType { Peak, LowShelf, HighShelf, LowPass, HighPass, BandPass, Notch, AllPass };

struct EqCoef
{
    double g = 0.1, k = 2, mh = 1, mb = 2, ml = 1;      // the default is a wire

    static void poles (double w0, double q, double& a1, double& a2) noexcept
    {
        const double z = 0.5 / q;
        a2 = std::exp (-2.0 * z * w0);
        a1 = -2.0 * std::exp (-z * w0) * (z <= 1.0 ? std::cos (std::sqrt (1.0 - z * z) * w0) : std::cosh (std::sqrt (z * z - 1.0) * w0));
    }
    // numerator from three magnitudes: H0, H1 at DC and Nyquist, Hm at wm (all squared)
    static void numerator (double a1, double a2, double H0, double H1, double Hm, double wm, double* b) noexcept
    {
        const double A0 = (1 + a1 + a2) * (1 + a1 + a2), A1 = (1 - a1 + a2) * (1 - a1 + a2), A2 = -4 * a2;
        const double s = std::sin (0.5 * wm), p1 = s * s, p0 = 1 - p1, p2 = 4 * p0 * p1;
        const double B0 = H0 * A0, B1 = H1 * A1, B2 = (Hm * (A0 * p0 + A1 * p1 + A2 * p2) - B0 * p0 - B1 * p1) / std::max (p2, 1.0e-12);
        const double r0 = std::sqrt (std::max (B0, 0.0)), r1 = std::sqrt (std::max (B1, 0.0)), W = 0.5 * (r0 + r1);
        b[0] = 0.5 * (W + std::sqrt (std::max (W * W + B2, 0.0)));
        b[1] = 0.5 * (r0 - r1);
        b[2] = -B2 / (4.0 * std::max (b[0], 1.0e-12));
    }
    // squared magnitude of (n2 s^2 + n1 s + n0) / (d2 s^2 + d1 s + d0) at s = j x
    static double mag2 (double x, double n2, double n1, double n0, double d2, double d1, double d0) noexcept
    {
        const double x2 = x * x, nr = n0 - n2 * x2, dr = d0 - d2 * x2;
        return (nr * nr + n1 * n1 * x2) / std::max (dr * dr + d1 * d1 * x2, 1.0e-300);
    }

    static EqCoef make (EqType type, double hz, double q, double db, double rate) noexcept
    {
        q = std::clamp (q, 0.025, 200.0);
        const double w0 = 2.0 * kPi2 * std::clamp (hz, 1.0, rate * 0.49) / rate, ny = kPi2 / w0;
        double a1 = 0, a2 = 0, b[3] { 1, 0, 0 }, gain = 1;
        bool flip = false;
        switch (type)
        {
            case EqType::Peak:
            {
                // a cut is the exact inverse of the boost
                const double A = std::pow (10.0, std::abs (db) / 40.0);
                poles (w0, A * q, a1, a2);
                const double wm = std::min (w0, 0.9 * kPi2);
                auto h = [&] (double x) { return mag2 (x, 1, A / q, 1, 1, 1 / (A * q), 1); };
                numerator (a1, a2, 1.0, h (ny), h (wm / w0), wm, b);
                flip = db < 0;
                break;
            }
            case EqType::LowShelf: case EqType::HighShelf:
            {
                // a high shelf of +x dB is +x dB of gain and a low shelf of -x dB
                if (type == EqType::HighShelf) { gain = std::pow (10.0, db / 20.0); db = -db; }
                const double A = std::pow (10.0, std::abs (db) / 40.0), rA = std::sqrt (A);
                poles (w0 / rA, q, a1, a2);
                const double wm = std::min (w0, 0.75 * kPi2);
                auto h = [&] (double x) { return A * A * mag2 (x, 1, rA / q, A, A, rA / q, 1); };
                numerator (a1, a2, A * A * A * A, h (ny), h (wm / w0), wm, b);
                flip = db < 0;
                break;
            }
            case EqType::LowPass:
            {
                poles (w0, q, a1, a2);
                const double wm = std::min (w0, 0.9 * kPi2);
                auto h = [&] (double x) { return mag2 (x, 0, 0, 1, 1, 1 / q, 1); };
                numerator (a1, a2, 1.0, h (ny), h (wm / w0), wm, b);
                break;
            }
            case EqType::BandPass:
            {
                poles (w0, q, a1, a2);
                const double wm = std::min (w0, 0.9 * kPi2);
                auto h = [&] (double x) { return mag2 (x, 0, 1 / q, 0, 1, 1 / q, 1); };
                numerator (a1, a2, 0.0, h (ny), h (wm / w0), wm, b);
                break;
            }
            case EqType::HighPass:
            {
                poles (w0, q, a1, a2);
                const double s = std::sin (0.5 * w0), p1 = s * s, p0 = 1 - p1;
                const double A = std::sqrt (std::max (0.0, (1 + a1 + a2) * (1 + a1 + a2) * p0 + (1 - a1 + a2) * (1 - a1 + a2) * p1 - 16 * a2 * p0 * p1));
                b[0] = q * A / (4 * p1); b[1] = -2 * b[0]; b[2] = b[0];
                break;
            }
            case EqType::Notch:
            {
                poles (w0, q, a1, a2);
                const double c = std::cos (w0);
                b[0] = (1 + a1 + a2) / (2 - 2 * c); b[1] = -2 * c * b[0]; b[2] = b[0];
                break;
            }
            case EqType::AllPass: poles (w0, q, a1, a2); b[0] = a2; b[1] = a1; b[2] = 1; break;
        }
        if (flip) { const double n = 1.0 / b[0], n1 = a1 * n, n2 = a2 * n; a1 = b[1] * n; a2 = b[2] * n; b[0] = n; b[1] = n1; b[2] = n2; }
        // direct form -> state-variable form
        EqCoef c;
        const double P = std::max (1 + a1 + a2, 1.0e-14), M = std::max (1 - a1 + a2, 1.0e-14), D = 4.0 / M;
        c.g = std::sqrt (P / M);
        c.k = (1 - a2) * D / (2 * c.g);
        c.ml = gain * (b[0] + b[1] + b[2]) / P;
        c.mh = gain * (b[0] - b[1] + b[2]) / M;
        c.mb = gain * (b[0] - b[2]) * D / (2 * c.g);
        return c;
    }
    static double magnitudeDb (EqType type, double f0, double q, double db, double hz) noexcept
    {   // the analog curve itself (peak and shelves), for FFT and drawing code
        const double A = std::pow (10.0, db / 40.0), rA = std::sqrt (A), x = hz / std::max (f0, 1.0); q = std::max (q, 0.025);
        const double m = type == EqType::Peak ? mag2 (x, 1, A / q, 1, 1, 1 / (A * q), 1)
                       : type == EqType::LowShelf ? A * A * mag2 (x, 1, rA / q, A, A, rA / q, 1)
                                                  : A * A * mag2 (x, A, rA / q, 1, 1, rA / q, A);
        return 10.0 * std::log10 (std::max (m, 1.0e-30));
    }
};

struct EqBand
{
    Svf f; EqCoef c, d; bool init = false;
    // glide to new coefficients over n samples
    void target (const EqCoef& t, int n) noexcept
    {
        if (! init) { c = t; d = EqCoef { 0, 0, 0, 0, 0 }; init = true; return; }
        const double i = 1.0 / std::max (1, n);
        d = EqCoef { (t.g - c.g) * i, (t.k - c.k) * i, (t.mh - c.mh) * i, (t.mb - c.mb) * i, (t.ml - c.ml) * i };
    }
    void hold() noexcept { d = EqCoef { 0, 0, 0, 0, 0 }; }
    inline D2 tick (D2 x) noexcept
    {
        c.g += d.g; c.k += d.k; c.mh += d.mh; c.mb += d.mb; c.ml += d.ml;
        f.tick (x, D2 (c.g), D2 (c.k));
        return f.hp * D2 (c.mh) + f.bp * D2 (c.mb) + f.lp * D2 (c.ml);
    }
};
} // namespace sg::va
