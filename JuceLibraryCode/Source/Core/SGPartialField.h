// =============================================================================
//  Open Grid v29.18 - per-partial modulation field (Morph Engine and Spectra X)
//  Every partial gets its own envelope and its own LFO. Their settings come from a field over the harmonic number
//  instead of hundreds of knobs, so one gesture shapes the whole spectrum:
//    envelope   attack_k = Attack * k^(2 * AttackTilt),  decay_k = Decay * k^(-2 * DecayTilt), floor = Sustain
//               (DecayTilt +1: partial 16 decays 256x faster than partial 1 - a plucked string; -1: the highs ring on)
//    LFO        rate_k  = Rate * (1 + RateSpread * h(k))        h = fixed per-partial random -1..1 (every partial its own speed)
//               phase_k = PhaseSpread * k * 0.618 cycles        (a ripple that travels through the spectrum)
//               amplitude: 1 - AmpDepth * (0.5 - 0.5 sin), pitch: +- PitchDepth cents
//    where      Focus / Width: a bell over log harmonic number limits the field to a region (Width 10 = everywhere)
//               Odd/Even: -1 only odd partials, +1 only even partials, 0 both
//  Amount 0 = off (the modules are bit-identical to before). Stateless: needs only the time since note-on.
// =============================================================================
#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>

namespace sg
{
namespace pfield
{
struct Field
{
    float amount = 0, attack = 0, attackTilt = 0, decay = 2, decayTilt = 0, sustain = 1;
    float rate = 1, rateSpread = 0, phaseSpread = 0, ampDepth = 0, pitchCents = 0, oddEven = 0, focus = 1, width = 10;
    bool active() const { return amount > 0.0f; }

    static float hash11 (uint32_t x)
    {
        x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
        return (float) (x & 0xffffff) / (float) 0x7fffff - 1.0f;
    }
    // gain and frequency multiplier of partial (harmonic number) h >= 1 at time t (s since note-on)
    inline void eval (float h, double t, float& gain, float& fmul) const noexcept
    {
        gain = 1.0f; fmul = 1.0f;
        if (amount <= 0.0f) return;
        h = std::max (h, 1.0f);
        const int k = (int) std::lround (h);
        float w = amount;
        if (width < 9.99f) { const float d = std::log2 (h / std::max (focus, 1.0f)) / std::max (width, 0.05f); w *= std::exp (-0.5f * d * d * 4.0f); }
        if (oddEven != 0.0f) w *= (k & 1) ? std::min (1.0f, 1.0f - oddEven) : std::min (1.0f, 1.0f + oddEven);
        if (w <= 1e-5f) return;
        const float lh = std::log2 (h);
        // envelope
        float env = 1.0f;
        const float att = attack * std::exp2 (2.0f * attackTilt * lh);
        if (att > 1e-4f && t < att) env = (float) (t / att);
        const float dec = std::max (1e-3f, decay * std::exp2 (-2.0f * decayTilt * lh));
        const double td = std::max (0.0, t - (double) att);
        env *= sustain + (1.0f - sustain) * (float) std::exp (-td / dec);
        // LFO
        float g = env, pm = 0.0f;
        if (ampDepth > 0.0f || pitchCents > 0.0f)
        {
            const float rk = rate * std::max (0.02f, 1.0f + rateSpread * hash11 (0x2545f491u + (uint32_t) k * 7919u));
            double ph = t * rk + phaseSpread * k * 0.618;
            ph -= std::floor (ph);
            const float s = std::sin (6.2831853f * (float) ph);
            g *= 1.0f - ampDepth * (0.5f - 0.5f * s);
            pm = pitchCents * s;
        }
        gain = 1.0f + w * (g - 1.0f);
        if (pm != 0.0f) fmul = std::exp2 (w * pm / 1200.0f);
    }
};

// parameter names, appended in this order by both modules
inline const char* const* names()
{
    static const char* n[14] = { "Field Amount", "Field Attack", "Attack Tilt", "Field Decay", "Decay Tilt", "Field Sustain",
                                 "Field Rate", "Rate Spread", "Phase Spread", "Field Amp LFO", "Field Pitch LFO", "Field Odd/Even",
                                 "Field Focus", "Field Width" };
    return n;
}
constexpr int kParams = 14;
} // namespace pfield
} // namespace sg
