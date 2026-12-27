// =============================================================================
//  Open Grid - the forty character filters (ids "ultimate_*"), rewritten in V29.35
//
//  One small struct per model, stereo, on the shared parts in SGAnalogFilters.h. Circuit models solve their nonlinear
//  equations per sample at twice the rate; the linear and adaptive ones use trapezoidal sections with real cutoff and Q.
//  Parameter meaning: hz = Cutoff, r = first knob, sh = second knob (both 0..1).
// =============================================================================
#pragma once
#include "SGAnalogFilters.h"
#include <memory>
#include <new>
#include <type_traits>

namespace sg::ultimate
{
enum class Model { fractal, attractor, diffusion, memory, optical, diode, ota, transistor, cmos, twin, dispersion, mobius, cellular, interference, fractional, gravity, elastic, ecosystem, diodeLadder, otaCascade, dualSection, topology, organism, morphogenic, sallen, twinT, tube, zplane, lattice, resonantFIR, bridged, ladderTap, stateMorph, thermalRC, cheby, median, wavelet, prediction, combBank, diffusive };

using namespace sg::va;

inline double inputDrive (double x, double db) noexcept
{
    if (! std::isfinite (x)) return 0.0;
    db = std::clamp (std::isfinite (db) ? db : 0.0, 0.0, 24.0);
    return std::clamp (x * std::exp2 (db / 6.020599913279624), -8.0, 8.0);
}

// what a model gets every sample. changed: a control moved since the last sample; slow: the same, but at most every
// 8 samples (for models that have to re-tune many sections); n: running sample count
struct Ctl
{
    D2 hz, r, sh; double sr = 48000; bool changed = true, slow = true; unsigned n = 0;
    D2 amount;        // sh without steps (~2 ms), for levels
    int over = 4;     // oversampling of the circuits
    D2 g1 (D2 f) const noexcept { const D2 g = warp (f, sr); return g / (D2 (1.0) + g); }        // one-pole coefficient
    double pole (double f) const noexcept { return 1.0 - std::exp (-2.0 * kPi2 * f / sr); }      // control smoothing
};

inline D2 perLane (D2 a, double (*f) (double)) noexcept { return D2 (f (a.l()), f (a.r())); }
template <class F> inline D2 lanes (F&& f) noexcept { return D2 (f (0), f (1)); }

// band-pass sections with unity gain at their centres
template <int N>
struct Bank
{
    Svf f[N]; SvfCoef c[N];
    void tune (int j, D2 hz, D2 k, double sr) noexcept { c[j].set (warp (hz, sr), k); }
    inline D2 band (int j, D2 x) noexcept { f[j].tick (x, c[j]); return f[j].bp * c[j].k; }
    // keeps the sum of evenly spaced bands near unity
    static double norm (double octaves, double k) noexcept { return std::min (1.0, octaves * 0.6931 * 2.0 / (kPi2 * k)); }
};

template <Model M> struct Core;

//==============================================================================
// circuits
template <> struct Core<Model::diode>
{
    Oversampler os; DiodeShunt d; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 k = D2 (0.0001) + c.r * D2 (0.025), vt = D2 (0.08) + c.sh * D2 (0.32);
        return os.run (c.over, x, [&] (D2 v) { return d.tick (v, g, k, vt); });
    }
};
template <> struct Core<Model::thermalRC>
{
    Oversampler os; DiodeShunt d; D2 g, heat;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        // the junction warms up with the power in it: more leakage, a higher thermal voltage
        const D2 in = x * (D2 (1.0) + c.amount * D2 (2.0)), k = D2 (0.001) * vexp (heat * D2 (1.5)), vt = D2 (0.10) + heat * D2 (0.06);
        const D2 y = os.run (c.over, in, [&] (D2 v) { return d.tick (v, g, k, vt); });
        heat += (vmin (c.r * D2 (4.0) * vabs (y * (in - y)), D2 (2.0)) - heat) * D2 (c.pole (3.0));
        return y / (D2 (1.0) + c.amount);
    }
};
template <> struct Core<Model::ota>
{
    Oversampler os; OtaSvf f; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 d = D2 (0.4) + c.amount * D2 (2.0), k = svfDamping (c.r);
        return os.run (c.over, x * d, [&] (D2 v) { f.tick (v, g, k, 0.8, 0.0); return f.lp; }) / d;
    }
};
template <> struct Core<Model::cmos>
{
    Oversampler os; OtaSvf f; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 k = svfDamping (c.r);
        const double bias = 0.15 + 0.9 * (0.5 * (c.sh.l() + c.sh.r()) - 0.5);       // unequal switching thresholds
        return os.run (c.over, x * D2 (1.5), [&] (D2 v) { f.tick (v, g, k, 2.0, bias); return f.lp; }) * D2 (1.0 / 1.5);
    }
};
template <> struct Core<Model::transistor>
{
    Oversampler os; Ladder f; FeedbackGuard fb; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 d = D2 (0.5) / (D2 (0.15) + D2 (0.85) * (D2 (1.0) - c.amount)), k = fb.run (ladderFeedback (c.r), 2.88, c.sr);
        const D2 in = x * d * (D2 (1.0) + k * D2 (0.45));
        return os.run (c.over, in, [&] (D2 v) { f.tick (v, g, k); return f.y[3]; }) / d;
    }
};
template <> struct Core<Model::diodeLadder>
{
    Oversampler os; DiodeLadder f; FeedbackGuard fb; D2 g, kl;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const D2 k = fb.run (diodeFeedback (c.r), 8.9, c.sr);
        if (c.changed || anyDiffers (k, kl)) { g = warp (c.hz * DiodeLadder::tune (k), c.over * c.sr); kl = k; }
        const D2 d = D2 (0.5) / (D2 (0.18) + D2 (0.5) * (D2 (1.0) - c.amount));
        const double hp = c.pole (25.0) / c.over;
        const D2 in = x * d * (D2 (1.0) + k * D2 (0.42));
        return os.run (c.over, in, [&] (D2 v) { f.tick (v, g, k, hp); return f.y[3]; }) / d;
    }
};
template <> struct Core<Model::otaCascade>
{
    Oversampler os; OtaCascade f; FeedbackGuard fb; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 d = D2 (0.4) + c.amount * D2 (2.0), k = fb.run (ladderFeedback (c.r), 2.88, c.sr);
        const D2 in = x * d * (D2 (1.0) + k * D2 (0.45));
        return os.run (c.over, in, [&] (D2 v) { f.tick (v, g, k); return f.y[3]; }) / d;
    }
};
inline D2 sallenFeedback (D2 r) noexcept { const D2 o = over (r, 0.4); return vmin (r * D2 (1.9) + o * o * D2 (2.0), D2 (1.94)); }
template <> struct Core<Model::sallen>
{
    Oversampler os; SallenKey f; D2 g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 d = D2 (0.4) + c.amount * D2 (2.0), k = sallenFeedback (c.r);
        return os.run (c.over, x * d, [&] (D2 v) { f.tick (v, g, k, 0.1); return f.lp; }) / d;
    }
};
template <> struct Core<Model::dualSection>
{
    // a high-pass and a low-pass Sallen-Key section in series, drawn apart by Separation
    Oversampler os; SallenKey hp, lp; D2 gh, gl;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) { const D2 o = vexp2 (c.sh * D2 (2.0)); gh = warp (c.hz / o, c.over * c.sr); gl = warp (c.hz * o, c.over * c.sr); }
        const D2 k = sallenFeedback (c.r);
        return os.run (c.over, x * D2 (0.7), [&] (D2 v) { hp.tick (v, gh, k, 0.0); lp.tick (hp.hp, gl, k, 0.15); return lp.lp; }) * D2 (1.0 / 0.7);
    }
};
template <> struct Core<Model::tube>
{
    Oversampler os; Svf plate; SvfCoef pc; D2 cath;
    static D2 current (D2 e) noexcept
    {   // 3/2 power law with a soft cut-off region and grid conduction at the top
        e = e - D2 (0.5) * (e - D2 (1.4) + vsqrt ((e - D2 (1.4)) * (e - D2 (1.4)) + D2 (0.05))) * D2 (0.8);
        const D2 s = D2 (0.5) * (e + vsqrt (e * e + D2 (0.02)));
        return s * vsqrt (s);
    }
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) pc.set (warp (c.hz, c.over * c.sr), D2 (1.3));
        const D2 bias = D2 (0.4) + c.sh * D2 (0.8), drive = D2 (0.7) + c.r * D2 (4.0), rest = current (bias), kc (c.pole (15.0) / c.over);
        return os.run (c.over, x * drive, [&] (D2 v)
        {
            const D2 i = current (bias + v - cath) - rest;
            cath += (i * D2 (0.25) - cath) * kc;                    // cathode resistor and capacitor
            plate.tick (-i, pc);
            return plate.lp;
        }) / (D2 (1.2) * vsqrt (drive));
    }
};
template <> struct Core<Model::bridged>
{
    Oversampler os; D2 s1, s2, t, g;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) g = warp (c.hz, c.over * c.sr);
        const D2 one (1.0), br = D2 (0.1) + c.r * D2 (2.0), dr = one + c.sh * D2 (4.0), m = one / (one + g * (one + br));
        return os.run (c.over, x, [&] (D2 v)
        {
            D2 q, d;
            for (int it = 0; it < 12; ++it)
            {
                const D2 th = vtanh (dr * t);
                q = (s1 + g * (v + br * t)) * m;
                d = (s2 + g * (br * (q - t) - th / dr) - t) / (one + g * (br * (one - g * br * m) + one - th * th));
                t += d;
                if (! anyGreater (vabs (d), D2 (kNewtonTol))) break;
            }
            q = (s1 + g * (v + br * t)) * m;
            s1 = q + q - s1; s2 = t + t - s2;
            const D2 y = q - t;
            t = s2 + s2 - t;                                         // first guess for the next sample
            return y;
        }) * D2 (1.4);
    }
};
template <> struct Core<Model::optical>
{
    // vactrol low-pass gate: light rises in ~4 ms and fades slower the darker it gets
    Svf f; SvfCoef c2; D2 u, cond = D2 (0.005), gain, step;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const D2 target = vmin (c.sh + c.r * vabs (x), D2 (1.0));
        const D2 up (c.pole (40.0)), down = D2 (c.pole (2.0)) * (D2 (0.35) + u * D2 (1.3));
        u += (target - u) * select (target, u, up, down);
        if ((c.n & 7) == 0)
        {
            const D2 to = lanes ([&] (int ch) { return 0.005 + 0.995 * std::pow (std::max (u[ch], 0.0), 1.6); });
            cond = to; const D2 g2 = vsqrt (to);
            step = (g2 - gain) * D2 (0.125);
            c2.set (warp (c.hz * cond, c.sr), D2 (1.15));
        }
        gain += step;
        f.tick (x, c2);
        return f.lp * gain;
    }
};

//==============================================================================
// linear sections
template <> struct Core<Model::twin>
{
    Bank<2> b;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const D2 k = svfDamping (c.r);
        if (c.changed) { const D2 o = vexp2 (c.sh * D2 (2.0)); b.tune (0, c.hz / o, k, c.sr); b.tune (1, c.hz * o, k, c.sr); }
        // between constant peak and constant skirt gain
        return (b.band (0, x) + b.band (1, x)) / vsqrt (vsqrt (k)) * D2 (0.75);
    }
};
template <> struct Core<Model::twinT>
{
    Svf f; SvfCoef k;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) k.set (warp (c.hz, c.sr), D2 (4.0) - c.r * D2 (3.7));
        f.tick (x, k);
        return x - k.k * f.bp * (D2 (0.5) + D2 (0.5) * c.sh);
    }
};
template <> struct Core<Model::ladderTap>
{
    OnePole p[4]; D2 G;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) G = c.g1 (c.hz);
        const D2 one (1.0), k = vmin (ladderFeedback (c.r), D2 (3.8)), q = one - G;
        const D2 S = ((p[0].s * G + p[1].s) * G + p[2].s) * G + p[3].s, G2 = G * G;
        const D2 u = (x * (one + k * D2 (0.3)) - k * S * q) / (one + k * G2 * G2);
        const D2 a = p[0].lp (u, G), b = p[1].lp (a, G), d = p[2].lp (b, G), e = p[3].lp (d, G);
        return vlerp (e, u - (a + d) * D2 (4.0) + b * D2 (6.0) + e, c.sh) * D2 (0.6);
    }
};
template <> struct Core<Model::cheby>
{
    Svf lp[2], hp[2]; SvfCoef cl[2], ch[2]; D2 norm;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            const D2 eps = D2 (0.05) + c.r * D2 (0.85);
            const D2 mu = lanes ([&] (int l) { return std::asinh (1.0 / eps[l]) / 4.0; });
            const D2 e = vexp (mu), sh = (e - D2 (1.0) / e) * D2 (0.5), cs = (e + D2 (1.0) / e) * D2 (0.5);
            for (int j = 0; j < 2; ++j)
            {
                const double th = kPi2 * (2 * j + 1) / 8.0;
                const D2 re = sh * D2 (std::sin (th)), im = cs * D2 (std::cos (th)), wn = vsqrt (re * re + im * im), k = re * D2 (2.0) / wn;
                cl[j].set (warp (c.hz * wn, c.sr), k); ch[j].set (warp (c.hz / wn, c.sr), k);
            }
            norm = D2 (1.0) / vsqrt (D2 (1.0) + eps * eps);
        }
        lp[0].tick (x, cl[0]); lp[1].tick (lp[0].lp, cl[1]);
        hp[0].tick (x, ch[0]); hp[1].tick (hp[0].hp, ch[1]);
        return vlerp (lp[1].lp, hp[1].hp, c.sh) * norm;
    }
};
template <> struct Core<Model::memory>
{
    OnePole p[16]; D2 G[16], w[16];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            D2 sum; const D2 f = vexp2 (-(D2 (0.1) + c.sh)); D2 v (1.0);
            for (int j = 0; j < 16; ++j) { G[j] = c.g1 (c.hz * D2 (std::exp2 (-0.65 * j))); w[j] = v; sum += v; v *= f; }
            for (auto& i : w) i = i / sum;
        }
        D2 y; for (int j = 0; j < 16; ++j) y += p[j].lp (x, G[j]) * w[j];
        return vlerp (y, x - y, c.r);
    }
};
template <> struct Core<Model::fractional>
{
    // pole / zero pairs one octave apart: a straight slope of 6 * order dB per octave above the cutoff
    OnePole p[10]; D2 G[10], h[10];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            const D2 hf = vexp2 (-(D2 (0.1) + c.sh * D2 (0.8)));
            for (int j = 0; j < 10; ++j)
            {
                const D2 f = c.hz * D2 (std::exp2 ((double) j));
                G[j] = c.g1 (f); h[j] = select (f, D2 (0.42 * c.sr), D2 (1.0), hf);
            }
        }
        D2 y = x;
        for (int j = 0; j < 10; ++j) { const D2 l = p[j].lp (y, G[j]); y = l + (y - l) * h[j]; }
        return vlerp (y, x - y, c.r);
    }
};
template <> struct Core<Model::topology>
{
    OnePole p[8]; D2 G[8];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 8; ++j) G[j] = c.g1 (c.hz * vexp2 (c.r * D2 ((j - 3.5) * 0.5)));
        D2 z = x, y;
        for (int j = 0; j < 8; ++j)
        {
            const D2 in = vlerp (x, z, c.sh), l = p[j].lp (in, G[j]);
            z = vlerp (l, in - l, c.r); y += z;
        }
        return vlerp (y * D2 (0.125), z, c.sh);
    }
};
template <> struct Core<Model::fractal>
{
    // every node splits its input into a low and a high part for its two children: 32 leaves that add up to the input,
    // weighted by a rule that repeats on every level
    OnePole p[31]; D2 G[31], w[32];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            D2 f[31]; const D2 left = D2 (0.35) + c.sh * D2 (0.3), right = D2 (1.5) + c.sh;
            f[0] = c.hz;
            for (int j = 0; j < 31; ++j) { if (j) f[j] = f[(j - 1) / 2] * (j & 1 ? left : right); G[j] = c.g1 (f[j]); }
            const D2 cut = D2 (1.0) - D2 (0.9) * (D2 (0.4) + c.r * D2 (0.6));
            for (int leaf = 0; leaf < 32; ++leaf)
            {
                D2 v (1.0);
                for (int level = 0; level < 5; ++level) if (((leaf >> (4 - level)) & 1) != (level & 1)) v *= cut;
                w[leaf] = v;
            }
        }
        D2 b[63]; b[0] = x;
        for (int j = 0; j < 31; ++j) { const D2 l = p[j].lp (b[j], G[j]); b[2 * j + 1] = l; b[2 * j + 2] = b[j] - l; }
        D2 y; for (int j = 0; j < 32; ++j) y += b[31 + j] * w[j];
        return y * D2 (1.3);
    }
};
template <> struct Core<Model::zplane>
{
    Bank<4> b; D2 gain;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            const D2 k = D2 (1.5) * vexp2 (c.r * D2 (-5.0));
            for (int j = 0; j < 4; ++j) b.tune (j, c.hz * vexp2 ((D2 (0.5) + c.sh) * D2 (j - 1.5)), k, c.sr);
            gain = D2 (0.6) / vsqrt (vsqrt (k));
        }
        // Spread also turns the sign of every second pair: the zeros between the peaks fill up
        const D2 alt = D2 (1.0) - c.sh * D2 (2.0);
        return (b.band (0, x) + b.band (2, x) + (b.band (1, x) + b.band (3, x)) * alt) * gain;
    }
};
template <> struct Core<Model::mobius>
{
    D2 re, im, pr, pi, in;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            double a[2], b[2], g[2];
            for (int l = 0; l < 2; ++l)
            {
                // the pole of a plain resonator, moved by (p + m) / (1 + m p), then set to the wanted ring time
                const double w = 2 * kPi2 * std::min (c.hz[l], 0.45 * c.sr) / c.sr, zr = 0.8 * std::cos (w), zi = 0.8 * std::sin (w), m = (c.sh[l] - 0.5) * 1.6;
                const double den = (1 + m * zr) * (1 + m * zr) + m * m * zi * zi;
                const double ang = std::atan2 (zi * (1 - m * m) / den, ((zr + m) * (1 + m * zr) + m * zi * zi) / den);
                const double rho = std::exp (-kPi2 * std::min (c.hz[l] * std::exp2 (1.0 - 6.5 * c.r[l]), 0.3 * c.sr) / c.sr);
                a[l] = rho * std::cos (ang); b[l] = rho * std::sin (ang); g[l] = 1 - rho;
            }
            pr = D2 (a[0], a[1]); pi = D2 (b[0], b[1]); in = D2 (g[0], g[1]);
        }
        const D2 n = pr * re - pi * im + in * x;
        im = pi * re + pr * im; re = n;
        return re * (D2 (1.8) + c.r * D2 (3.0));
    }
};

//==============================================================================
// phase
template <> struct Core<Model::dispersion>
{
    Svf f[8]; SvfCoef k[8];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 8; ++j) k[j].set (warp (c.hz * vexp2 (c.sh * D2 (j - 3.5)), c.sr), D2 (1.2));
        D2 y = x;
        for (int j = 0; j < 8; ++j) { f[j].tick (y, k[j]); y = y - k[j].k * f[j].bp * D2 (2.0); }
        return vlerp (x, y, c.r);
    }
};
template <> struct Core<Model::interference>
{
    OnePole p[8]; D2 G[8];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            const D2 s = D2 (1.2) + c.sh; D2 f = c.hz * D2 (0.25);
            for (int j = 0; j < 8; ++j) { G[j] = c.g1 (f); f = vmin (f * s, D2 (0.45 * c.sr)); }
        }
        D2 z = x, y = x;
        for (int j = 0; j < 8; ++j) { const D2 l = p[j].lp (z, G[j]); z = l + l - z; y += (j & 1) ? z : -z; }
        return vlerp (x, y * D2 (0.27), c.r);
    }
};
template <> struct Core<Model::stateMorph>
{
    D2 a, b, k, t, cs, sn;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            { const D2 g = warp (c.hz, c.sr); k = (D2 (1.0) - g) / (D2 (1.0) + g); } t = vsqrt (vmax (D2 (1.0) - k * k, D2 (0.0)));
            cs = lanes ([&] (int l) { return std::cos (c.r[l] * kPi2 * 0.5); }); sn = vsqrt (vmax (D2 (1.0) - cs * cs, D2 (0.0)));
        }
        const D2 z = t * a - k * x, na = t * x + k * a, q = t * b - k * z, nb = t * z + k * b;      // two normalised all-passes
        a = cs * na - sn * nb; b = sn * na + cs * nb;                // a rotation: the coupling adds no energy
        return vlerp (x, q, c.sh);
    }
};
template <> struct Core<Model::lattice>
{
    D2 s[12], k[12], t[12], w[12], norm;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            D2 v (1.0), sum;
            for (int j = 0; j < 12; ++j)
            {
                k[j] = lanes ([&] (int l) { return std::clamp ((2 * c.sh[l] - 1) * std::cos (j * 1.7 + c.hz[l] / c.sr * kPi2), -0.95, 0.95); });
                t[j] = vsqrt (D2 (1.0) - k[j] * k[j]); w[j] = v; sum += v; v *= c.r;
            }
            norm = D2 (0.8) / vsqrt (sum);
        }
        D2 z = x, y;
        for (int j = 0; j < 12; ++j) { const D2 q = k[j] * z + t[j] * s[j]; s[j] = t[j] * z - k[j] * s[j]; z = q; y += q * w[j]; }
        return y * norm + z * D2 (0.3);
    }
};

//==============================================================================
// adaptive and control-driven banks
template <> struct Core<Model::attractor>
{
    Svf f; SvfCoef k; double u[2] {}, v[2] {}, w[2] {}; D2 oct;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        for (int l = 0; l < 2; ++l)
            if ((w[l] += std::min (1.0, c.hz[l] * 0.02 / c.sr)) >= 1.0)
            {   // Henon map
                w[l] -= 1.0;
                const double next = 1 - 1.4 * u[l] * u[l] + v[l];
                v[l] = 0.3 * u[l]; u[l] = std::clamp (next, -1.5, 1.5);
            }
        if ((c.n & 7) == 0)
        {
            const D2 to = D2 (u[0], u[1]) * c.sh * D2 (2.0);
            oct += (to - oct) * D2 (c.pole (30.0) * 8.0);
            k.set (warp (c.hz * vexp2 (oct), c.sr), D2 (0.6));
        }
        f.tick (x, k);
        return vlerp (f.lp, f.hp, c.r);
    }
};
// shared by the two models that grow a spectral mask: gains relative to the average, so the level stays put
template <int N>
struct MaskBank
{
    Bank<N> b; D2 q[N], env[N], gain[N], goal[N];
    template <class Rule>
    D2 run (D2 x, const Ctl& c, double octaves, double k, double contrast, Rule&& rule) noexcept
    {
        if (c.slow) for (int j = 0; j < N; ++j) b.tune (j, c.hz * D2 (std::exp2 ((j - 0.5 * (N - 1)) * octaves)), D2 (k), c.sr);
        const double ke = c.pole (25.0);
        D2 y;
        for (int j = 0; j < N; ++j) { const D2 v = b.band (j, x); env[j] += (vabs (v) - env[j]) * D2 (ke); gain[j] += (goal[j] - gain[j]) * D2 (0.02); y += v * gain[j]; }
        if ((c.n & 31) == 0)
        {
            D2 next[N], mean (1.0e-9);
            for (int j = 0; j < N; ++j) next[j] = vclamp (rule (j), D2 (0.0), D2 (1.0));
            for (int j = 0; j < N; ++j) { q[j] = next[j]; mean += q[j] + D2 (contrast); }
            for (int j = 0; j < N; ++j) goal[j] = (q[j] + D2 (contrast)) * D2 ((double) N) / mean;
        }
        return y * D2 (0.6 * Bank<N>::norm (octaves, k));
    }
};
template <> struct Core<Model::diffusion>
{
    MaskBank<16> m;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const double dt = std::min (0.4, 640.0 / c.sr * 24.0);
        return m.run (x, c, 0.4, 0.5, 0.04, [&] (int j)
        {
            const D2 q = m.q[j], l = m.q[(j + 15) % 16], h = m.q[(j + 1) % 16];
            return q + D2 (dt) * (c.sh * D2 (0.8) * (l + h - q - q) + c.r * D2 (6.0) * q * (D2 (1.0) - q) * (q - D2 (0.3)) + vmin (m.env[j] * D2 (2.0), D2 (1.0)) - q);
        });
    }
};
template <> struct Core<Model::morphogenic>
{
    MaskBank<12> m;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const double dt = std::min (0.4, 640.0 / c.sr * 16.0);
        return m.run (x, c, 0.5, 0.6, 0.05, [&] (int j)
        {
            const D2 q = m.q[j], near = (m.q[(j + 11) % 12] + m.q[(j + 1) % 12]) * D2 (0.5), far = (m.q[(j + 9) % 12] + m.q[(j + 3) % 12]) * D2 (0.5);
            return q + D2 (dt) * (m.env[j] * D2 (2.5) + c.sh * near - c.r * D2 (1.5) * far - q);
        });
    }
};
template <> struct Core<Model::cellular>
{
    Bank<16> b; unsigned bits[2] { 0x1u, 0x1u }; double w[2] {}; D2 m[16];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 16; ++j) b.tune (j, c.hz * D2 (std::exp2 ((j - 7.5) * 0.4)), D2 (0.5), c.sr);
        for (int l = 0; l < 2; ++l)
            if ((w[l] += c.hz[l] * 0.01 / c.sr) >= 1.0)
            {
                w[l] -= 1.0; unsigned s = bits[l] ? bits[l] : 1u, next = 0; const unsigned rule = (unsigned) (c.sh[l] * 255.0);
                for (unsigned j = 0; j < 16; ++j)
                {
                    const unsigned n = (((s >> ((j + 15) % 16)) & 1u) << 2) | (((s >> j) & 1u) << 1) | ((s >> ((j + 1) % 16)) & 1u);
                    next |= ((rule >> n) & 1u) << j;
                }
                bits[l] = next;
            }
        const D2 s (c.pole (40.0));
        D2 y;
        for (int j = 0; j < 16; ++j)
        {
            m[j] += (D2 ((double) ((bits[0] >> j) & 1u), (double) ((bits[1] >> j) & 1u)) - m[j]) * s;
            y += b.band (j, x) * vlerp (D2 (1.0), m[j], c.r);
        }
        return y * D2 (Bank<16>::norm (0.4, 0.5));
    }
};
template <> struct Core<Model::gravity>
{
    Bank<8> probe, b; D2 e[8], centre = D2 (3.5), gain;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 8; ++j) probe.tune (j, c.hz * D2 (std::exp2 ((j - 3.5) * 0.5)), D2 (0.7), c.sr);
        const D2 ke (c.pole (20.0));
        D2 total (1.0e-9), sum (3.5e-9), y;
        for (int j = 0; j < 8; ++j) { const D2 v = probe.band (j, x); e[j] += (v * v - e[j]) * ke; total += e[j]; sum += e[j] * D2 ((double) j); }
        centre += (sum / total - centre) * D2 (c.pole (4.0));
        if ((c.n & 15) == 0)
        {
            const D2 k = D2 (1.2) * vexp2 (c.r * D2 (-5.0));
            for (int j = 0; j < 8; ++j) b.tune (j, c.hz * vexp2 (vlerp (D2 (j - 3.5), centre - D2 (3.5), c.sh) * D2 (0.5)), k, c.sr);
            gain = D2 (0.22) / vsqrt (k);
        }
        for (int j = 0; j < 8; ++j) y += b.band (j, x);
        return y * gain;
    }
};
template <> struct Core<Model::elastic>
{
    Bank<8> b; D2 pos[8], vel[8], push; double clock = 1;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        push += (x - push) * D2 (c.pole (300.0));
        if ((clock += 1500.0 / c.sr) >= 1.0)
        {   // damped spring chain, 1500 steps per second at any sample rate
            clock -= 1.0;
            D2 f[8];
            for (int j = 0; j < 8; ++j)
            {
                const D2 left = j ? pos[j - 1] : D2 (0.0), right = j < 7 ? pos[j + 1] : D2 (0.0);
                f[j] = c.sh * D2 (0.12) * (left + right - pos[j] - pos[j]) - pos[j] * D2 (0.03);
            }
            f[0] += push * D2 (0.12);
            for (int j = 0; j < 8; ++j)
            {
                vel[j] = vel[j] * D2 (0.97) + f[j]; pos[j] = vclamp (pos[j] + vel[j], D2 (-2.0), D2 (2.0));
                b.tune (j, c.hz * vexp2 (pos[j] + D2 ((j - 3.5) * 0.5)), D2 (0.35), c.sr);
            }
        }
        D2 y; for (int j = 0; j < 8; ++j) y += b.band (j, x);
        return vlerp (x, y * D2 (0.8), c.r);
    }
};
template <> struct Core<Model::ecosystem>
{
    OnePole p[7]; D2 G[7], e[8], gain[8], goal[8];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 7; ++j) G[j] = c.g1 (c.hz * D2 (std::exp2 ((j - 3.0) * 0.7)));
        const D2 ke (c.pole (12.0));
        D2 rest = x, y;
        for (int j = 0; j < 8; ++j)
        {
            D2 band = rest;
            if (j < 7) { band = p[j].lp (rest, G[j]); rest -= band; }            // the bands add up to the input
            e[j] += (vabs (band) - e[j]) * ke; gain[j] += (goal[j] - gain[j]) * D2 (0.02);
            y += band * gain[j];
        }
        if ((c.n & 31) == 0)
            for (int l = 0; l < 2; ++l)
            {
                double w[8], sum = 1.0e-12;
                for (int j = 0; j < 8; ++j) { w[j] = 1.0e-4 + std::pow (std::max (e[j][l], 0.0), 0.5 + 3 * c.sh[l]); sum += w[j]; }
                for (int j = 0; j < 8; ++j)
                {
                    const double t = 1.0 + c.r[l] * (std::min (8.0 * w[j] / sum, 3.0) - 1.0);
                    const double level = 0.5 * t;
                    goal[j] = l == 0 ? D2 (level, goal[j].r()) : D2 (goal[j].l(), level);
                }
            }
        return y;
    }
};
template <> struct Core<Model::organism>
{
    Bank<8> b; D2 out[8], level[8], gain;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if ((c.n & 7) == 0)
        {
            const D2 k = D2 (0.6) * vexp2 (c.r * D2 (-6.0));
            for (int j = 0; j < 8; ++j)
            {
                const D2 near = vclamp ((level[(j + 1) & 7] - level[(j + 7) & 7]) * D2 (3.0), D2 (-1.0), D2 (1.0));
                b.tune (j, c.hz * D2 (j + 1.0) * vexp2 (c.sh * near * D2 (0.5)), k, c.sr);
            }
            gain = D2 (0.45) / vsqrt (vsqrt (k));
        }
        D2 now[8], y;
        for (int j = 0; j < 8; ++j)
        {
            const D2 near = (out[(j + 7) & 7] + out[(j + 1) & 7]) * D2 (0.5);
            const D2 v = b.band (j, x * D2 (0.85) + near * D2 (0.15));
            now[j] = select (c.hz * D2 (j + 1.0), D2 (0.42 * c.sr), D2 (0.0), v);
            y += now[j] * D2 (1.0 / std::sqrt (j + 1.0));
        }
        const D2 kl (c.pole (12.0));
        for (int j = 0; j < 8; ++j) { out[j] = now[j]; level[j] += (vabs (now[j]) - level[j]) * kl; }
        return y * gain;
    }
};

//==============================================================================
// finite, rank order, wavelet, prediction, delay
template <> struct Core<Model::resonantFIR>
{
    static constexpr int N = 128;
    D2 ring[2 * N], h[N]; int w = 0;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            double a[2][N];
            for (int l = 0; l < 2; ++l)
            {
                const double om = 2 * kPi2 * std::min (c.hz[l], 0.45 * c.sr) / c.sr, ph = c.sh[l] * kPi2 * 0.5, dec = std::exp (-(0.012 + 0.15 * (1 - c.r[l])) * 48000.0 / c.sr);
                const double co = std::cos (om), si = std::sin (om);
                double cr = std::cos (ph), ci = std::sin (ph), win = 1, er = 1, ei = 0, sr_ = 0, si_ = 0;
                for (int j = 0; j < N; ++j)
                {
                    const double edge = (double) (N - j) / N;
                    a[l][j] = win * edge * cr; sr_ += a[l][j] * er; si_ -= a[l][j] * ei;
                    win *= dec;
                    double t = cr * co - ci * si; ci = cr * si + ci * co; cr = t;
                    t = er * co - ei * si; ei = er * si + ei * co; er = t;
                }
                const double n = 1.0 / std::max (std::hypot (sr_, si_), 0.5);     // unity gain at the cutoff
                for (int j = 0; j < N; ++j) a[l][j] *= n;
            }
            for (int j = 0; j < N; ++j) h[j] = D2 (a[0][j], a[1][j]);
        }
        w = (w == 0 ? N : w) - 1; ring[w] = x; ring[w + N] = x;
        D2 y0, y1; const D2* z = ring + w;
        for (int j = 0; j < N; j += 2) { y0 += h[j] * z[j]; y1 += h[j + 1] * z[j + 1]; }
        return y0 + y1;
    }
};
template <> struct Core<Model::median>
{
    // the part above the cutoff goes through the rank filter (it removes clicks and flattens peaks), the rest stays
    OnePole split; D2 G; double hist[2][32] {}, sorted[2][32] {}; int len[2] {}, pos = 0;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.changed) G = c.g1 (c.hz);
        const D2 low = split.lp (x, G), high = x - low;
        double out[2];
        pos = (pos + 1) & 31;
        for (int l = 0; l < 2; ++l)
        {
            double* s = sorted[l]; double* h = hist[l];
            const int n = 3 + 2 * (int) (14.0 * c.r[l]);
            const double in = high[l];
            h[pos] = in;
            if (len[l] != n) { for (int j = 0; j < n; ++j) s[j] = h[(pos - j) & 31]; std::sort (s, s + n); len[l] = n; }
            else
            {
                const double old = h[(pos - n) & 31];
                int j = 0; while (j < n - 1 && s[j] != old) ++j;
                while (j < n - 1 && s[j + 1] < in) { s[j] = s[j + 1]; ++j; }
                while (j > 0 && s[j - 1] > in) { s[j] = s[j - 1]; --j; }
                s[j] = in;
            }
            const double at = c.sh[l] * (n - 1); const int i = std::min ((int) at, n - 2);
            out[l] = s[i] + (s[i + 1] - s[i]) * (at - i);
        }
        return low + D2 (out[0], out[1]);
    }
};
template <> struct Core<Model::wavelet>
{
    // dyadic smoothing pyramid; the differences between neighbouring levels are the details
    Svf f[5]; SvfCoef k[5];
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) for (int j = 0; j < 5; ++j) k[j].set (warp (c.hz * D2 (std::exp2 (2.0 - j)), c.sr), D2 (1.8));
        D2 prev = x, y, g = c.r; const D2 tilt = D2 (0.2) + c.sh * D2 (0.8);
        for (int j = 0; j < 5; ++j) { f[j].tick (x, k[j]); y += (prev - f[j].lp) * g; g *= tilt; prev = f[j].lp; }
        return y + prev;
    }
};
template <> struct Core<Model::prediction>
{
    // normalised LMS on a warped delay line: the all-pass taps put the resolution of the predictor around the cutoff
    static constexpr int N = 12;
    D2 tap[N], wt[N], last, lam;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow) { const D2 g = warp (c.hz, c.sr); lam = vclamp ((D2 (1.0) - g) / (D2 (1.0) + g), D2 (-0.5), D2 (0.9)); }
        D2 in = last, y = tap[0];                                    // all-pass chain behind one unit delay
        tap[0] = in;
        for (int j = 1; j < N; ++j) { const D2 o = y - lam * in + lam * tap[j]; y = tap[j]; tap[j] = o; in = o; }
        last = x;
        D2 pred, power (1.0e-3);
        for (const auto& t : tap) power += t * t;
        for (int j = 0; j < N; ++j) pred += tap[j] * wt[j];
        const D2 err = x - pred, step = c.r * D2 (0.5) * err / power;
        for (int j = 0; j < N; ++j) wt[j] = vclamp (wt[j] * D2 (0.99998) + step * tap[j], D2 (-4.0), D2 (4.0));
        // in the middle the predictable (tonal) part leads; a plain crossfade would just give the input back
        const D2 rest = D2 (1.0) - c.sh;
        return err * rest * rest + pred * c.sh * (D2 (1.0) + rest);
    }
};
template <> struct Core<Model::combBank>
{
    static constexpr int N = 2048;
    float ring[4][2][N] {}; D2 lp[4], len; int w = 0; bool init = false;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        const D2 target = vclamp (D2 (c.sr) / c.hz, D2 (2.0), D2 ((N - 8) / 1.9));
        if (! init) { len = target; init = true; }
        len += (target - len) * D2 (c.pole (30.0));
        const D2 fb = c.r * D2 (0.94);
        D2 y;
        for (int j = 0; j < 4; ++j)
        {
            const D2 d = len * (D2 (1.0) + c.sh * D2 (0.3 * j));
            double t[2];
            for (int l = 0; l < 2; ++l)
            {
                const double at = d[l]; const int i = (int) at; const float f = (float) (at - i); const float* r = ring[j][l];
                const auto z = [&] (int n) { return r[(w - n) & (N - 1)]; };
                const float a = z (i - 1), b = z (i), e = z (i + 1), g = z (i + 2);
                const float c1 = 0.5f * (e - a), c2 = a - 2.5f * b + 2.0f * e - 0.5f * g, c3 = 0.5f * (g - a) + 1.5f * (b - e);
                t[l] = ((c3 * f + c2) * f + c1) * f + b;
            }
            lp[j] += (D2 (t[0], t[1]) - lp[j]) * D2 (0.75);
            const D2 in = x + fb * lp[j];
            ring[j][0][w] = (float) in.l(); ring[j][1][w] = (float) in.r();
            y += in;
        }
        w = (w + 1) & (N - 1);
        return y * D2 (0.25) * (D2 (1.0) - fb * D2 (0.5));
    }
};
template <> struct Core<Model::diffusive>
{
    // eight capacitors in a resistor chain, trapezoidal, with a movable tap
    D2 s[8], e[8], m[8], g, off, gain, goal;
    D2 tick (D2 x, const Ctl& c) noexcept
    {
        if (c.slow)
        {
            g = warp (c.hz, c.sr);
            const D2 k = D2 (0.1) + c.r * D2 (4.0), one (1.0); off = g * k;
            auto factor = [&] (D2 unit, D2 gg, D2 o)
            {
                for (int j = 0; j < 8; ++j)
                {
                    const D2 den = unit + gg * (one + k * D2 (j == 0 || j == 7 ? 1.0 : 2.0)) - (j ? o * e[j - 1] : D2 (0.0));
                    m[j] = one / den; e[j] = o * m[j];
                }
            };
            factor (D2 (0.0), one, k);                               // resting voltages: level of every tap
            D2 v[8]; solve (v, [&] (int j) { return j == 0 ? one : D2 (0.0); }, k);
            goal = vmin (one / vmax (tapOf (v, c.sh), D2 (1.0e-3)), D2 (30.0));
            if (c.n == 0) gain = goal;
            factor (one, g, off);
        }
        D2 v[8];
        solve (v, [&] (int j) { return j == 0 ? s[0] + g * x : s[j]; }, off);
        for (int j = 0; j < 8; ++j) s[j] = v[j] + v[j] - s[j];
        gain += (goal - gain) * D2 (c.pole (80.0));
        return tapOf (v, c.amount) * gain;
    }
    template <class R> void solve (D2* v, R&& rhs, D2 o) noexcept
    {
        D2 p; for (int j = 0; j < 8; ++j) { p = (rhs (j) + (j ? o * p : D2 (0.0))) * m[j]; v[j] = p; }
        for (int j = 6; j >= 0; --j) v[j] += e[j] * v[j + 1];
    }
    static D2 tapOf (const D2* v, D2 sh) noexcept
    {
        return lanes ([&] (int l) { const double p = sh[l] * 7.0; const int j = std::min ((int) p, 6); return v[j][l] + (v[j + 1][l] - v[j][l]) * (p - j); });
    }
};

//==============================================================================
// a model with its control bookkeeping, DC removal and output safety
template <Model M>
struct Voice
{
    Core<M> core; Ctl c; D2 dc; bool pending = true; double glide = 0;
    // level: gain behind the filter, in front of the output shoulder
    D2 tick (D2 x, D2 hz, D2 r, D2 sh, double sr, D2 level = D2 (1.0)) noexcept
    {
        hz = vclamp (hz, D2 (5.0), D2 (sr * 0.45)); r = vclamp (r, D2 (0.0), D2 (1.0)); sh = vclamp (sh, D2 (0.0), D2 (1.0));
        c.changed = c.n == 0 || sr != c.sr || anyDiffers (hz, c.hz) || anyDiffers (r, c.r) || anyDiffers (sh, c.sh);
        if (c.n == 0) c.amount = sh;
        if (sr != c.sr || c.n == 0) { c.over = sr < 70000.0 ? 4 : 2; glide = c.n == 0 && sr == c.sr && glide > 0 ? glide : 1.0 - std::exp (-2.0 * kPi2 * 80.0 / sr); }
        c.hz = hz; c.r = r; c.sh = sh; c.sr = sr;
        c.amount += (sh - c.amount) * D2 (glide);
        pending |= c.changed;
        c.slow = pending && (c.n & 7) == 0;
        if (c.slow) pending = false;
        x = vclamp (x, D2 (-16.0), D2 (16.0));
        D2 y = core.tick (x, c) * level;
        ++c.n; if (c.n == 0) c.n = 8;
        if (! finite2 (y)) { std::destroy_at (this); std::construct_at (this); return D2 (0.0); }
        dc += (y - dc) * D2 (2.0 * kPi2 * 5.0 / sr);
        y -= dc;
        // clean up to 1.4, then a soft shoulder that ends at 2
        const D2 a = vabs (y);
        if (anyGreater (a, D2 (1.4))) y = select (a, D2 (1.4), copysign2 (D2 (1.4) + D2 (0.6) * vtanh ((a - D2 (1.4)) * D2 (1.0 / 0.6)), y), y);
        return y;
    }
};

// Mono, sample-by-sample access to any model (offline checks). Keep one State per model.
struct State
{
    template <Model M> double tick (double x, double hz, double r, double shape, double sr) noexcept
    {
        struct Box final : Base { Voice<M> v; double run (double a, double b, double d, double e, double f) noexcept override { return v.tick (D2 (a), D2 (b), D2 (d), D2 (e), f).l(); } };
        if (! std::isfinite (x)) x = 0;
        if (model != (int) M) { box = std::make_unique<Box>(); model = (int) M; }
        return box->run (x, std::isfinite (hz) ? hz : 440.0, std::isfinite (r) ? r : 0.0, std::isfinite (shape) ? shape : 0.0, sr);
    }
private:
    struct Base { virtual ~Base() = default; virtual double run (double, double, double, double, double) noexcept = 0; };
    std::unique_ptr<Base> box; int model = -1;
};
} // namespace sg::ultimate
