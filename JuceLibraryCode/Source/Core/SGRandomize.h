// =============================================================================
//  Open Grid - per-module randomisation (v36), header-only and UI-free so it is unit-tested
//    amount 0..1      - how far from the current settings (continuous: blend in normalised space; choices: change
//                       with that probability)
//    locks            - parameters that never change
//    smart            - musically useful ranges per parameter kind (no 100 % resonance + feedback, envelopes biased
//                       towards playable times, cutoffs away from the extremes, moderate detune / drive)
//    seed             - deterministic: the same seed + settings give the same result
//    morph            - blend between two states (the one before and the random one)
//    keepByDefault    - level / volume / tuning / routing parameters stay unless explicitly unlocked
// =============================================================================
#pragma once
#include "SGNode.h"
#include <vector>
#include <string>
#include <algorithm>
#include <cmath>
#include <cctype>

namespace sg::rnd
{
struct Options
{
    float amount = 1.0f;                 // 0..1
    uint32_t seed = 1;
    bool smart = true;
    std::vector<uint8_t> locked;         // per parameter (missing = unlocked)
};

inline std::string lower (std::string s) { for (auto& c : s) c = (char) std::tolower ((unsigned char) c); return s; }
inline bool nameHas (const std::string& lname, std::initializer_list<const char*> keys)
{ for (auto* k : keys) if (lname.find (k) != std::string::npos) return true; return false; }

// parameters that change the patch's level, tuning or routing: kept unless the user unlocks them
inline bool keepByDefault (const ParamSpec& p)
{
    static const char* exact[] = { "Level", "Volume", "Output", "Gain", "Master", "Tune", "Fine", "Transpose", "Root", "Chain", "Send To",
                                   "Note Reset", "Quality", "Wave Source", "Sync", "Mix", "Polyphony", "Voices", "Channel", "Seed", "Range" };
    for (auto* e : exact) if (p.name == e) return true;
    // v29.23: Random changes the sound's shape, never its tuning: pitch, unison and detune settings stay
    const auto n = lower (p.name);
    for (const char* w : { "tune", "oct", "semi", "cents", "coarse", "ratio", "pitch", "transpose", "glide", "porta", "bend", "key track",
                           "keytrack", "uni ", "unison", "detune", "beat lock", "stretch", "drift", "voices", "root" })
        if (n.find (w) != std::string::npos) return true;
    return false;
}

enum class Kind { Generic, Cutoff, Resonance, Feedback, Envelope, Drive, Detune, Amount };
inline Kind kindOf (const ParamSpec& p)
{
    const auto n = lower (p.name);
    const bool wordQ = n == "q" || n.rfind ("q ", 0) == 0 || (n.size() > 2 && n.compare (n.size() - 2, 2, " q") == 0);
    if (wordQ || nameHas (n, { "reso", "emphasis" })) return Kind::Resonance;
    if (nameHas (n, { "feedback", "fb", "regen" })) return Kind::Feedback;
    if (nameHas (n, { "cutoff", "freq", "frequency", "formant" })) return Kind::Cutoff;
    if (nameHas (n, { "attack", "decay", "release", "hold", "time" })) return Kind::Envelope;
    if (nameHas (n, { "drive", "dist", "fold", "saturat", "crush" })) return Kind::Drive;
    if (nameHas (n, { "detune", "spread", "drift", "jitter" })) return Kind::Detune;
    if (nameHas (n, { "amount", "depth", "index", "mod" })) return Kind::Amount;
    return Kind::Generic;
}

// maps a uniform 0..1 to a musically useful normalised value for the parameter kind
inline float smartShape (Kind k, float u)
{
    switch (k)
    {
        case Kind::Cutoff:    return 0.25f + 0.70f * u;
        case Kind::Resonance: return 0.75f * u;
        case Kind::Feedback:  return 0.80f * u;
        case Kind::Envelope:  return 0.05f + 0.75f * std::pow (u, 1.6f);       // short-to-medium times more often
        case Kind::Drive:     return 0.65f * u;
        case Kind::Detune:    return 0.45f * u;
        case Kind::Amount:    return 0.80f * u;
        default:              return 0.05f + 0.90f * u;
    }
}

struct Rng32
{
    uint32_t s;
    explicit Rng32 (uint32_t seed) : s (seed ? seed : 0x9e3779b9u) {}
    uint32_t next() noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float u01() noexcept { return (float) (next() >> 8) * (1.0f / 16777216.0f); }
};

// new parameter values (actual units) from the current ones
inline std::vector<float> randomize (const NodeSpec& spec, const std::vector<float>& cur, const Options& o)
{
    std::vector<float> out = cur;
    Rng32 r (o.seed * 2654435761u + 12345u);
    const float amt = std::clamp (o.amount, 0.0f, 1.0f);
    if (amt <= 0.0f) return out;
    const int np = (int) std::min (spec.params.size(), cur.size());
    for (int i = 0; i < np; ++i)
    {
        const auto& p = spec.params[(size_t) i];
        const float u = r.u01(), u2 = r.u01();                 // always draw: results stay stable when locks change
        const bool locked = (i < (int) o.locked.size() && o.locked[(size_t) i]) || (i >= (int) o.locked.size() && keepByDefault (p));
        if (locked) continue;
        if (p.isChoice())
        {
            const int nc = (int) p.choices.size();
            if (nc > 1 && u2 < amt) out[(size_t) i] = (float) std::min (nc - 1, (int) (u * (float) nc));
            continue;
        }
        const float target = o.smart ? smartShape (kindOf (p), u) : u;
        const float now = p.toNorm (cur[(size_t) i]);
        out[(size_t) i] = amt >= 1.0f ? p.fromNorm (target) : p.fromNorm (std::clamp (now + (target - now) * amt, 0.0f, 1.0f));
    }
    // unsafe combinations: strong resonance together with strong feedback screams -> pull the later one back
    if (o.smart)
    {
        float worst = 0.0f; int worstIdx = -1, count = 0;
        for (int i = 0; i < np; ++i)
        {
            const auto& p = spec.params[(size_t) i];
            if (p.isChoice()) continue;
            const auto k = kindOf (p);
            if (k != Kind::Resonance && k != Kind::Feedback) continue;
            const float nv = p.toNorm (out[(size_t) i]);
            if (nv > 0.6f) { ++count; if (nv > worst) { worst = nv; worstIdx = i; } }
        }
        if (count >= 2 && worstIdx >= 0)
        {
            const auto& p = spec.params[(size_t) worstIdx];
            const bool locked = worstIdx < (int) o.locked.size() && o.locked[(size_t) worstIdx];
            if (! locked) out[(size_t) worstIdx] = p.fromNorm (0.5f);
        }
    }
    return out;
}

// blend two states: continuous parameters in normalised space, choices switch at the midpoint
inline std::vector<float> morph (const NodeSpec& spec, const std::vector<float>& a, const std::vector<float>& b, float t)
{
    t = std::clamp (t, 0.0f, 1.0f);
    if (t <= 0.0f) return a;                                    // exact end points (no normalise round trip)
    if (t >= 1.0f) return b;
    std::vector<float> out = a;
    const size_t np = std::min ({ spec.params.size(), a.size(), b.size() });
    for (size_t i = 0; i < np; ++i)
    {
        const auto& p = spec.params[i];
        if (p.isChoice() || p.isInt) out[i] = t < 0.5f ? a[i] : b[i];
        else out[i] = p.fromNorm (p.toNorm (a[i]) + (p.toNorm (b[i]) - p.toNorm (a[i])) * t);
    }
    return out;
}
} // namespace sg::rnd
