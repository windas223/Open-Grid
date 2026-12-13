// =============================================================================
//  Open Grid v29.21 - swing / groove detector for loops (Sampler)
//  Uses the warp analysis: the beat grid (tracked beats, so slow tempo drift is followed) and the onsets.
//  Every onset gets a position in beats; its fraction within the beat is compared with two swing models:
//     8th swing   grid {0, s}                      s = where the off-beat 8th lands (0.5 straight, 0.667 triplet)
//     16th swing  grid {0, s/2, 0.5, 0.5 + s/2}    the same for 16th pairs
//  s is searched from 0.5 to 0.8 (strength-weighted squared distance to the nearest grid point, a robust cap so a
//  stray hit does not pull the fit). 16ths are chosen only if they explain the hits clearly better (otherwise a swung 8th
//  groove would be mistaken for 16ths). Also measured: the groove template - the median timing offset of every 16th
//  slot of the bar (the "feel": pushed snares, laid-back hats ...) - and a confidence.
//  Uses: show the swing, straighten it / quantize it / re-swing to any amount by warp markers (the stretch engine then
//  moves the hits without touching the pitch), and give the metronome the loop's swing.
// =============================================================================
#pragma once
#include "SGStretch.h"
#include <vector>
#include <array>
#include <cmath>
#include <algorithm>
#include <string>
#include <cstdio>

namespace sg
{
namespace groove
{
struct Result
{
    bool ok = false;
    int subdivision = 8;              // 8 or 16
    double swing = 0.5;               // position of the swung note within its pair (0.5 straight .. 0.8)
    double confidence = 0.0;          // share of the (weighted) hits that sit on the fitted grid
    double center = 0.0;              // offset (beats) of the played on-beats from the tracked grid
    int hits = 0;
    int slots = 16;                   // 16th slots per bar (beatsPerBar x 4, at most 32)
    std::array<float, 32> slotOffset {};   // median offset of every 16th slot (in 16ths, + = late), NaN-free (0 if no hits)
    std::array<int, 32> slotCount {};
    double percent() const { return swing * 100.0; }
    // v29.22 rhythm content (counted over the onsets, see classify): what the loop uses besides the plain grid
    int onBeat = 0, eighths = 0, sixteenths = 0, triplets8 = 0, triplets16 = 0, thirtySeconds = 0, unmatched = 0;
    int dottedIoi = 0, iois = 0;
    bool dotted = false;
    bool tripletFeel = false;         // the loop is in 8th triplets (1/3 and 2/3 used)              // dotted rhythms (3:1 pairs = 75 % swing, or many dotted-8th / dotted-quarter gaps)
    int matched() const { return onBeat + eighths + sixteenths + triplets8 + triplets16 + thirtySeconds; }
    bool hasTriplets() const { return triplets8 + triplets16 >= std::max (3, matched() / 10); }
    bool has32nds() const { return thirtySeconds >= std::max (3, matched() / 12); }
    std::string describe() const
    {
        std::string d;
        if (triplets16 >= std::max (3, matched() / 4) && triplets8 >= triplets16 / 2 && sixteenths <= triplets16 / 5) d = "16th triplets";   // 1/6 and 1/3 places in use
        else if (tripletFeel) d = "8th triplets";
        else if (swing >= 0.72) d = subdivision == 16 ? "dotted 16ths" : "dotted 8ths";
        else if (swing > 0.52) { char b[48]; std::snprintf (b, sizeof b, "%s swing %.0f%%", subdivision == 16 ? "16th" : "8th", swing * 100.0); d = b; }
        else d = subdivision == 16 ? "straight 16ths" : "straight 8ths";
        if (d == "16th triplets") {}
        else if (hasTriplets() && ! tripletFeel) d += " + triplets";
        else if (tripletFeel && triplets16 >= 2) d += " + 16th triplets";
        if (has32nds()) d += " + 32nds";
        if (dotted && swing < 0.72) d += " + dotted";
        return d;
    }
};

// beat position (in beats from the first grid beat) of a source sample position
// The reference is an even grid: a least-squares line through the tracked beats (the tracker may snap single beats onto
// swung hits - those uneven beats would hide the swing), or period / first beat when there are too few tracked beats.
struct Grid { double first = 0, period = 1; };
inline Grid gridOf (const stretch::BeatInfo& b)
{
    Grid g { b.firstBeat, std::max (1.0, b.period) };
    const auto& B = b.beats;
    if (B.size() >= 4)
    {
        // index of every tracked beat on the nominal period (robust to missing beats), then a line fit
        double sx = 0, sy = 0, sxx = 0, sxy = 0; const double n = (double) B.size();
        std::vector<double> k (B.size());
        for (size_t i = 0; i < B.size(); ++i) k[i] = std::round ((B[i] - B[0]) / g.period);
        for (size_t i = 0; i < B.size(); ++i) { sx += k[i]; sy += B[i]; sxx += k[i] * k[i]; sxy += k[i] * B[i]; }
        const double den = n * sxx - sx * sx;
        if (den > 0) { g.period = (n * sxy - sx * sy) / den; g.first = (sy - g.period * sx) / n; }
    }
    return g;
}
inline double beatPos (const stretch::BeatInfo& b, double t) { const Grid g = gridOf (b); return (t - g.first) / g.period; }
inline double beatTime (const stretch::BeatInfo& b, double u) { const Grid g = gridOf (b); return g.first + u * g.period; }

inline double gridDist (double f, int sub, double s, double* nearest = nullptr)
{
    double pts[5]; int n = 0;
    if (sub == 8) { pts[n++] = 0.0; pts[n++] = s; pts[n++] = 1.0; }
    else { pts[n++] = 0.0; pts[n++] = 0.5 * s; pts[n++] = 0.5; pts[n++] = 0.5 + 0.5 * s; pts[n++] = 1.0; }
    double best = 1e9, at = 0;
    for (int i = 0; i < n; ++i) { const double d = std::abs (f - pts[i]); if (d < best) { best = d; at = pts[i]; } }
    if (nearest) *nearest = at;
    return best;
}

inline void analyseRhythm (Result& r, const stretch::BeatInfo& beat, const std::vector<double>& onsets, const std::vector<float>& strength);
inline Result detect (const stretch::BeatInfo& beat, const std::vector<double>& onsets, const std::vector<float>& strength)
{
    Result r;
    if (beat.bpm <= 0 || beat.period <= 0 || onsets.size() < 6) return r;
    std::vector<double> frac, w, u;
    for (size_t i = 0; i < onsets.size(); ++i)
    {
        const double b = beatPos (beat, onsets[i]);
        if (b < -0.25) continue;
        u.push_back (b); frac.push_back (b - std::floor (b));
        w.push_back (i < strength.size() ? std::max (0.05, (double) strength[i]) : 1.0);
    }
    if (frac.size() < 6) return r;
    // the beat tracker's grid can sit a few ms off the played on-beats (it fits all hits): re-centre on the on-beat hits
    // (weighted median of their offsets) so the swing is measured from where the beats are actually played
    {
        std::vector<std::pair<double, double>> d;
        for (size_t i = 0; i < frac.size(); ++i) { const double f = frac[i] > 0.5 ? frac[i] - 1.0 : frac[i]; if (std::abs (f) < 0.08) d.push_back ({ f, w[i] }); }
        if (d.size() >= 3)
        {
            std::sort (d.begin(), d.end());
            double tot = 0; for (auto& x : d) tot += x.second;
            double acc = 0, med = 0; for (auto& x : d) { acc += x.second; if (acc >= 0.5 * tot) { med = x.first; break; } }
            r.center = med;
            for (size_t i = 0; i < frac.size(); ++i) { u[i] -= med; frac[i] = u[i] - std::floor (u[i]); }
        }
    }
    auto err = [&] (int sub, double s)
    {
        double e = 0, ws = 0;
        for (size_t i = 0; i < frac.size(); ++i) { const double d = std::min (gridDist (frac[i], sub, s), 0.06); e += w[i] * d * d; ws += w[i]; }   // hits far from this grid (32nds, triplets) do not pull it
        return e / ws;
    };
    double e8 = 1e9, s8 = 0.5, e16 = 1e9, s16 = 0.5;
    for (int k = 0; k <= 60; ++k)
    {
        const double s = 0.5 + 0.005 * k;
        const double a = err (8, s), b = err (16, s);
        if (a < e8 - 1e-12) { e8 = a; s8 = s; }
        if (b < e16 - 1e-12) { e16 = b; s16 = s; }
    }
    // 16ths only if the 16th positions are really used (they explain the hits clearly better)
    bool use16 = e16 < 0.5 * e8;
    double sw = use16 ? s16 : s8;
    // a 3:1 (dotted 8th + 16th) groove fits straight 16ths exactly (0 and 0.75) - but its other 16th places (0.25, 0.5)
    // stay empty: then it is an 8th groove with 75 % swing (dotted), not straight 16ths
    if (use16)
    {
        int at25 = 0, at50 = 0, at75 = 0;
        for (double f : frac) { if (std::abs (f - 0.25) < 0.04) ++at25; if (std::abs (f - 0.5) < 0.04) ++at50; if (std::abs (f - 0.75) < 0.04) ++at75; }
        if (at75 >= 3 && at25 + at50 <= at75 / 5) { use16 = false; sw = 0.75; }
    }
    r.subdivision = use16 ? 16 : 8;
    r.swing = sw;
    // confidence: weighted share of hits within 0.05 beat (16ths: 0.03) of the fitted grid
    double on = 0, ws = 0;
    const double tol = use16 ? 0.03 : 0.05;
    for (size_t i = 0; i < frac.size(); ++i) { ws += w[i]; if (gridDist (frac[i], r.subdivision, r.swing) < tol) on += w[i]; }
    r.hits = (int) frac.size();
    r.confidence = ws > 0 ? on / ws : 0.0;
    // the evidence for swing must come from off-beat hits; with none, the loop is (only) straight quarters
    int offbeats = 0;
    for (double f : frac) { double at; gridDist (f, r.subdivision, r.swing, &at); if (at > 0.01 && at < 0.99) ++offbeats; }
    if (offbeats < 2) r.swing = 0.5;
    // groove template: median offset per 16th slot of the bar
    const int bpb = std::clamp (beat.beatsPerBar, 1, 8);
    r.slots = std::min (32, bpb * 4);
    std::vector<std::vector<float>> per ((size_t) r.slots);
    for (double b : u)
    {
        const double q = b * 4.0; const long k = std::lround (q);
        if (std::abs (q - (double) k) > 0.45) continue;
        const int slot = (int) (((k % r.slots) + r.slots) % r.slots);
        per[(size_t) slot].push_back ((float) (q - (double) k));
    }
    for (int sl = 0; sl < r.slots; ++sl)
    {
        auto& v = per[(size_t) sl];
        r.slotCount[(size_t) sl] = (int) v.size();
        if (v.size() >= 2) { std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end()); r.slotOffset[(size_t) sl] = v[v.size() / 2]; }
    }
    r.ok = r.hits >= 6 && r.confidence > 0.3;
    analyseRhythm (r, beat, onsets, strength);
    return r;
}

// ---- v29.22 rhythmic position of a hit: the simplest grid point that explains it (beat, swung 8th, swung 16th,
// 8th triplet, 16th triplet, 32nd), each with its own tolerance (in beats). A swing near 2/3 makes the 8th triplet and
// the swung 8th the same point (then it counts as swing). Returns the class (0 = none) and the point (beats in the beat).
enum Cls { None = 0, Beat, Eighth, Sixteenth, Triplet8, Triplet16, ThirtySecond };
inline Cls classify (double f, const Result& r, double& point)
{
    struct C { double p; Cls c; double tol; };
    C cand[24]; int n = 0;
    const double s8 = r.subdivision == 8 ? r.swing : 0.5, s16 = r.subdivision == 16 ? r.swing : 0.5;
    cand[n++] = { 0.0, Beat, 0.06 }; cand[n++] = { 1.0, Beat, 0.06 };
    cand[n++] = { s8, Eighth, 0.05 };
    cand[n++] = { 0.5 * s16, Sixteenth, 0.035 }; cand[n++] = { 0.5 + 0.5 * s16, Sixteenth, 0.035 };
    if (r.subdivision == 16) cand[n++] = { 0.5, Eighth, 0.05 };
    cand[n++] = { 1.0 / 3.0, Triplet8, 0.035 }; cand[n++] = { 2.0 / 3.0, Triplet8, 0.035 };
    cand[n++] = { 1.0 / 6.0, Triplet16, 0.025 }; cand[n++] = { 5.0 / 6.0, Triplet16, 0.025 };
    for (int k = 1; k < 8; k += 2) cand[n++] = { k / 8.0, ThirtySecond, 0.02 };
    Cls best = None; double bestScore = 1e9; point = 0;
    for (int i = 0; i < n; ++i)
    {
        const double d = std::abs (f - cand[i].p);
        if (d >= cand[i].tol) continue;
        // simpler classes win unless a more complex one fits clearly better (score: distance relative to its tolerance,
        // plus a small cost per complexity step)
        const double score = d / cand[i].tol + 0.15 * (int) cand[i].c;
        if (score < bestScore) { bestScore = score; best = cand[i].c; point = cand[i].p; }
    }
    return best;
}
// where a hit (source samples) belongs on the loop's own rhythmic grid: target time and class
struct Snap { bool ok = false; double time = 0, beats = 0; Cls cls = None; };
inline Snap snap (const stretch::BeatInfo& beat, const Result& r, double t)
{
    Snap sn;
    if (beat.period <= 0) return sn;
    const double b = beatPos (beat, t) - r.center, fl = std::floor (b);
    double pt; const Cls c = classify (b - fl, r, pt);
    if (c == None) return sn;
    sn.ok = true; sn.cls = c; sn.beats = fl + pt; sn.time = beatTime (beat, fl + pt + r.center);
    return sn;
}
// counts the rhythm content and the dotted gaps (called by detect)
inline void analyseRhythm (Result& r, const stretch::BeatInfo& beat, const std::vector<double>& onsets, const std::vector<float>& strength)
{
    std::vector<double> pos;
    // accents: the stronger half of the hits carry the rhythm figure (dotted gaps are counted between them)
    float accent = 0.0f, maxStr = 0.0f;
    for (float v : strength) maxStr = std::max (maxStr, v);
    if (strength.size() == onsets.size() && ! strength.empty()) { std::vector<float> sv (strength); std::nth_element (sv.begin(), sv.begin() + (long) sv.size() / 2, sv.end()); accent = sv[sv.size() / 2]; }
    for (size_t oi = 0; oi < onsets.size(); ++oi)
    {
        const double t = onsets[oi];
        if (strength.size() == onsets.size() && strength[oi] < 0.3f * maxStr) continue;    // weak hits (ringing, ghost re-triggers) do not define the rhythm
        const Snap sn = snap (beat, r, t);
        switch (sn.cls)
        {
            case Beat: ++r.onBeat; break; case Eighth: ++r.eighths; break; case Sixteenth: ++r.sixteenths; break;
            case Triplet8: ++r.triplets8; break; case Triplet16: ++r.triplets16; break; case ThirtySecond: ++r.thirtySeconds; break;
            default: ++r.unmatched;
        }
        if (sn.ok && (strength.size() != onsets.size() || strength[oi] >= accent)) pos.push_back (sn.beats);
    }
    // 8th triplets: hits on 1/3 as well as 2/3 -> the 2/3 hits are triplets too (a "66 % swing" that also uses 1/3 is a
    // triplet figure)
    if (r.subdivision == 8 && std::abs (r.swing - 2.0 / 3.0) < 0.025 && r.triplets8 >= std::max (2, r.eighths / 2))
    { r.triplets8 += r.eighths; r.eighths = 0; r.tripletFeel = true; }
    // dotted values between neighbouring hits: dotted quarter (1.5), dotted 8th (0.75), dotted 16th (0.375)
    for (size_t i = 1; i < pos.size(); ++i)
    {
        const double g = pos[i] - pos[i - 1];
        if (g <= 0) continue;
        ++r.iois;
        for (double d : { 1.5, 0.75, 0.375 }) if (std::abs (g - d) < 0.04 * d + 0.01) { ++r.dottedIoi; break; }
    }
    r.dotted = r.swing >= 0.72 || (r.iois >= 6 && r.dottedIoi >= std::max (3, r.iois / 4));
}

// warp markers (source, target in source samples) that move every hit on the fitted grid to a new swing.
// quantize = true: hits land exactly on the (new) grid; false: only the swing changes, every hit keeps its own
// micro-timing (the feel) relative to its grid point.
struct Marker { double source, target; };
inline std::vector<Marker> reswing (const Result& g, const stretch::BeatInfo& beat, const std::vector<double>& onsets, double newSwing, bool quantize)
{
    std::vector<Marker> m;
    if (! g.ok) return m;
    newSwing = std::clamp (newSwing, 0.5, 0.8);
    const double tol = g.subdivision == 16 ? 0.06 : 0.12;
    for (double t : onsets)
    {
        const double b = beatPos (beat, t) - g.center, fl = std::floor (b), f = b - fl;
        double at; const double d = gridDist (f, g.subdivision, g.swing, &at);
        if (d > tol) continue;
        // the matching point on the new grid
        double to = at;
        if (g.subdivision == 8 && std::abs (at - g.swing) < 1e-9) to = newSwing;
        if (g.subdivision == 16)
        {
            if (std::abs (at - 0.5 * g.swing) < 1e-9) to = 0.5 * newSwing;
            else if (std::abs (at - (0.5 + 0.5 * g.swing)) < 1e-9) to = 0.5 + 0.5 * newSwing;
        }
        // every matched hit becomes a marker, the unmoved ones too: they anchor the beats so only the swung notes move
        const double target = beatTime (beat, fl + to + g.center + (quantize ? 0.0 : (f - at)));
        m.push_back ({ t, target });
    }
    // keep strictly increasing in both
    std::vector<Marker> out;
    for (const auto& k : m) if (out.empty() || (k.source > out.back().source + 1.0 && k.target > out.back().target + 1.0)) out.push_back (k);
    return out;
}
} // namespace groove
} // namespace sg
