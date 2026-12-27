// =============================================================================
//  Open Grid - the five lab filters, rewritten in V29.35 on SGAnalogFilters.h (stereo)
// =============================================================================
#pragma once
#include "SGAnalogFilters.h"
#include <numbers>

namespace sg::filterlab
{
enum class Model { certifiedSvf, rlc, fractal, temporal, phase };
inline double cutoff (double hz, double rate) noexcept { return std::clamp (hz, 5.0, rate * 0.45); }

struct Svf
{
    double bp = 0, lp = 0;
    std::array<double, 3> tick (double x, double g, double damping) noexcept
    {
        // Cayley transform of A = [-damping,-1;1,0], with midpoint taps.
        const double m = 1.0 / (1.0 + g * (damping + g));
        const double b = (bp + g * (x - lp)) * m;
        const double l = lp + g * b;
        bp = 2 * b - bp; lp = 2 * l - lp;
        return { l, b * damping, x - damping * b - l };
    }
};

// the same filter as a passive wave circuit (reference for the RLC model below in its linear range)
struct Circuit
{
    double cap = 0, ind = 0;
    std::array<double, 3> tick (double x, double g, double resistance) noexcept
    {
        // R = resistance, R_L = 1/g and R_C = g for normalized series RLC.
        // Keep power-normalized waves across coefficient changes.
        const double l = 1.0 / g, c = g;
        const double sl = std::sqrt (l), sc = std::sqrt (c);
        const double aL = -ind * sl, aC = cap * sc;
        const double i = (x - aL - aC) / (resistance + l + c);
        ind = aL / sl + 2 * sl * i;
        cap = aC / sc + 2 * sc * i;
        return { aC + c * i, resistance * i, aL + l * i };
    }
};

using va::D2;

// Series RLC with an inductor whose core saturates: current = flux + a flux^3. Flux and capacitor charge are the
// states, both passive, so the circuit can only lose energy whatever the controls do.
struct SaturatingRlc
{
    D2 s1, s2, flux, cap, res, ind;
    inline void tick (D2 x, D2 g, D2 d, double sat) noexcept
    {
        const D2 one (1.0), a (sat), load = g * (g + d), drive = s1 + g * (x - s2);
        // monotone cubic: start on the far side of the root, Newton then walks in without overshoot
        D2 f = drive / (one + load);
        for (int it = 0; it < 16; ++it)
        {
            const D2 f2 = f * f, i = f * (one + a * f2);
            const D2 step = (drive - f - load * i) / (one + load * (one + a * f2 * D2 (3.0)));
            f += step;
            if (! va::anyGreater (va::vabs (step), D2 (va::kNewtonTol))) break;
        }
        flux = f;
        const D2 i = f * (one + a * f * f);
        cap = s2 + g * i; res = d * i; ind = x - cap - res;
        s1 = flux + flux - s1; s2 = cap + cap - s2;
    }
};

struct Stereo
{
    va::Oversampler os;
    va::Svf svf; va::SvfCoef coef;
    SaturatingRlc rlc;
    va::OtaSvf ota;
    va::Svf bank[5]; va::SvfCoef bankCoef[5]; D2 weight[5];
    va::OnePole ap[6];
    D2 goal[5], g, fast, slow, bend, hz0 = D2 (-1.0), res0, shape0;
    double rate0 = 0; unsigned n = 0; bool pending = true;

    template <Model model>
    D2 process (D2 x, D2 hz, D2 resonance, D2 shape, double rate) noexcept
    {
        const D2 one (1.0);
        hz = va::vclamp (hz, D2 (5.0), D2 (rate * 0.45));
        resonance = va::vclamp (resonance, D2 (0.0), one); shape = va::vclamp (shape, D2 (0.0), one);
        x = va::vclamp (x, D2 (-64.0), D2 (64.0));
        const bool changed = rate != rate0 || va::anyDiffers (hz, hz0) || va::anyDiffers (resonance, res0) || va::anyDiffers (shape, shape0);
        rate0 = rate; hz0 = hz; res0 = resonance; shape0 = shape; pending |= changed;
        const D2 d = va::svfDamping (resonance);
        // low-pass, band-pass, high-pass
        const auto morph = [&] (D2 a, D2 b, D2 c)
        {
            const D2 t = shape + shape;
            return va::vlerp (va::vlerp (a, b, va::vmin (t, one)), c, va::vmax (t - one, D2 (0.0)));
        };
        D2 y;
        if constexpr (model == Model::certifiedSvf)
        {
            if (changed) coef.set (va::warp (hz, rate), d);
            svf.tick (x, coef);
            y = morph (svf.lp, svf.bp * d, svf.hp);
        }
        else if constexpr (model == Model::rlc)
        {
            if (changed) g = va::warp (hz, 2 * rate);
            y = os.x2 (x, [&] (D2 v) { rlc.tick (v, g, d, 0.12); return morph (rlc.cap, rlc.res, rlc.ind); });
        }
        else if constexpr (model == Model::fractal)
        {
            if (pending && (n & 7) == 0)
            {
                // five octaves, the same Q in each
                const D2 k = D2 (1.4) * va::vexp2 (resonance * D2 (-6.5));
                D2 w (1.0), sum, last[5];
                for (int j = 0; j < 5; ++j) last[j] = weight[j];
                for (int j = 0; j < 5; ++j)
                {
                    const D2 f = hz * D2 (std::exp2 (j - 2.0));
                    bankCoef[j].set (va::warp (f, rate), k);
                    weight[j] = va::select (f, D2 (0.44 * rate), D2 (0.0), w);
                    sum += weight[j]; w *= D2 (0.35) + D2 (0.6) * shape;
                }
                const D2 level = D2 (2.6) / (sum * va::vsqrt (va::vsqrt (k)));
                for (int j = 0; j < 5; ++j) { goal[j] = weight[j] * level * k; weight[j] = n ? last[j] : goal[j]; }
                pending = false;
            }
            for (int j = 0; j < 5; ++j) { weight[j] += (goal[j] - weight[j]) * D2 (0.02); bank[j].tick (x, bankCoef[j]); y += bank[j].bp * weight[j]; }
        }
        else if constexpr (model == Model::temporal)
        {
            const D2 a = va::vabs (x);
            fast += (a - fast) * D2 (std::min (1.0, 2400.0 / rate)); slow += (a - slow) * D2 (std::min (1.0, 38.0 / rate));
            const D2 novelty = va::vclamp ((fast - slow) / (D2 (0.02) + slow), D2 (0.0), D2 (2.0));
            bend += (novelty * shape - bend) * D2 (std::min (1.0, 700.0 / rate));       // in octaves, so the sweep is even
            const int over = rate < 70000.0 ? 4 : 2;
            g = va::warp (hz * va::vexp2 (bend * D2 (2.0)), over * rate);
            y = os.run (over, x * D2 (0.6), [&] (D2 v) { ota.tick (v, g, d, 0.8, 0.0); return morph (ota.lp, ota.bp * d, ota.hp); }) * D2 (1.0 / 0.6);
        }
        else
        {
            // six all-pass sections against the dry signal: Phase sweeps the notches over six octaves around the cutoff
            if (changed)
            {
                const D2 w = va::warp (hz * va::vexp2 ((shape - D2 (0.5)) * D2 (6.0)), rate);
                g = w / (one + w); coef.set (va::warp (hz, rate), D2 (1.4142135623730951));
            }
            D2 z = x;
            for (auto& s : ap) { const D2 l = s.lp (z, g); z = l + l - z; }
            z = (x + z) * D2 (0.5);
            svf.tick (z, coef);
            y = va::vlerp (z, svf.lp, resonance);
        }
        ++n;
        if (! va::finite2 (y)) { *this = Stereo {}; return D2 (0.0); }
        return y;
    }
};

// mono access (offline checks)
struct State
{
    Stereo both;
    template <Model model>
    double process (double x, double hz, double resonance, double shape, double rate) noexcept
    {
        const auto ok = [] (double v, double other) { return std::isfinite (v) ? v : other; };
        return both.template process<model> (D2 (ok (x, 0.0)), D2 (ok (hz, 440.0)), D2 (ok (resonance, 0.0)), D2 (ok (shape, 0.0)), rate).l();
    }
};
}
