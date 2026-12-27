// =============================================================================
//  Open Grid - v33 note tools + pitch tracking (compiled inside SGEngine.cpp, like v27: no project re-save needed)
//    Arpeggiator, Chord, Strum, Humanize  - note modules: they read the host keys (chain position 1) or the notes of
//                                           the module before them (positions 2..4) and play the grid's voices or feed
//                                           the next note module. Each also outputs Pitch / Gate / Velocity signals.
//    Pitch Follower                        - audio -> pitch (YIN), gate, clarity, level, and the correction to the nearest
//                                           scale note (auto-tune / harmoniser control)
//    Tuner                                 - the same detector as a tuner: note, cents (display) + signals, audio through
//  Chaining: a module at position p reads generated notes tagged p - 1 (flags bits 4..5) and, when it sends to the
//  next module, tags its notes p. Position 1 reads the host keys and takes them away from the voices.
// =============================================================================
#pragma once
#include "SGEngine.h"
#include "SGSingleCycle.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <complex>

namespace sg
{
#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#endif
#ifndef SG_OUT
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

namespace v33impl
{
inline NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

// scales as semitone masks (bit i = pitch class i above the root)
inline const std::vector<std::string>& scaleNames()
{
    static const std::vector<std::string> n { "Chromatic", "Major", "Minor", "Harm. Minor", "Mel. Minor", "Dorian", "Phrygian", "Lydian",
                                              "Mixolydian", "Locrian", "Pent. Major", "Pent. Minor", "Blues", "Whole Tone" };
    return n;
}
inline uint16_t scaleMask (int s) noexcept
{
    static const uint16_t m[] = { 0xfff, 0xab5, 0x5ad, 0x9ad, 0xaad, 0x6ad, 0x5ab, 0xad5, 0x6b5, 0x56b, 0x295, 0x4a9, 0x4e9, 0x555 };
    return m[std::clamp (s, 0, 13)];
}
inline const std::vector<std::string>& rootNames()
{ static const std::vector<std::string> n { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; return n; }
inline bool inScale (int note, int scale, int root) noexcept { return (scaleMask (scale) >> (((note - root) % 12 + 12) % 12)) & 1; }
// nearest scale note to a (fractional) pitch
inline float snapToScale (float pitch, int scale, int root) noexcept
{
    const int c = (int) std::lround (pitch);
    float best = (float) c, bd = 1.0e9f;
    for (int d = -6; d <= 6; ++d) if (inScale (c + d, scale, root)) { const float dd = std::abs ((float) (c + d) - pitch); if (dd < bd) { bd = dd; best = (float) (c + d); } }
    return best;
}

//==============================================================================
class NoteFxBase : public Node
{
public:
    enum { pChain = 0, pSend = 1 };
    explicit NoteFxBase (const NodeSpec& s) : Node (s) { sched.reserve (1024); }
    void prepare (float s) override { Node::prepare (s); sched.clear(); std::fill (std::begin (outCount), std::end (outCount), 0); gate = 0; resetState(); }
    bool interceptsHostNotes() const override { return pi (pChain) == 0; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        (void) in;
        now = c.gi ? c.gi->sampleCounter : now + c.n;
        In ev[256]; const int ne = gather (c, ev, 256);
        handle (c, ev, ne);
        flush (c);
        for (int i = 0; i < c.n; ++i) { SG_OUT (0, 0)[i] = lastPitch; SG_OUT (1, 0)[i] = gate > 0 ? 1.0f : 0.0f; SG_OUT (2, 0)[i] = lastVel; }
        for (int p = 0; p < 3; ++p) copyToRight (out, p, c.n);
    }

protected:
    struct In { int pos; bool on; int note; float vel; };
    struct Sched { int64_t t; bool on; int note; float vel; };
    std::vector<Sched> sched;
    int64_t now = 0;
    int outCount[128] {};
    int gate = 0;
    float lastPitch = 60.0f, lastVel = 0.0f;

    virtual void resetState() {}
    virtual void handle (const Ctx& c, const In* ev, int n) = 0;

    static void addSpec (NodeSpec& s)                  // common params / outputs (first two params, three outputs)
    {
        s.params.insert (s.params.begin(), choice ("Send To", { "Grid voices", "Next note module" }, 0));
        s.params.insert (s.params.begin(), choice ("Chain", { "1 (host keys)", "2 (after 1)", "3 (after 2)", "4 (after 3)" }, 0));
        s.outs = { pout ("Pitch", SigType::Pitch), pout ("Gate", SigType::Gate), pout ("Velocity", SigType::Mod) };
        s.forceGlobal = true; s.isSink = true; s.midiNode = true;
    }

    int gather (const Ctx& c, In* ev, int maxN) const
    {
        int n = 0;
        if (c.gi == nullptr) return 0;
        const int chain = pi (pChain);
        auto add = [&] (const MidiEv& e)
        {
            const int type = e.status & 0xf0;
            const bool on = type == 0x90 && e.d2 > 0, off = type == 0x80 || (type == 0x90 && e.d2 == 0);
            if ((! on && ! off) || n >= maxN) return;
            ev[n++] = { std::clamp (e.pos - c.gi->blockOffset, 0, std::max (0, c.n - 1)), on, (int) e.d1, e.d2 / 127.0f };
        };
        if (chain == 0) { for (int i = 0; i < c.gi->numHostEv; ++i) add (c.gi->hostEv[i]); }
        else for (int i = 0; i < c.gi->numGenEv; ++i)
        {
            const auto& e = c.gi->genEv[i];
            if ((e.flags & 1) && ! (e.flags & 2) && ((e.flags >> 4) & 3) == chain) add (e);   // tagged by the module before us
        }
        std::stable_sort (ev, ev + n, [] (const In& a, const In& b) { return a.pos < b.pos; });
        return n;
    }

    // emits now (local sample offset) - reference counted per pitch so overlapping sources never cut each other
    void emit (const Ctx& c, int local, bool on, int note, float vel)
    {
        if (note < 0 || note > 127 || c.gi == nullptr || c.gi->midiOut == nullptr) return;
        const bool toVoices = pi (pSend) == 0;
        const uint8_t flags = toVoices ? (uint8_t) 3 : (uint8_t) (1 | ((std::min (pi (pChain) + 1, 3) & 3) << 4));
        const int pos = c.gi->blockOffset + std::clamp (local, 0, std::max (0, c.n - 1));
        if (on)
        {
            if (outCount[note] > 0) c.gi->midiOut->push ({ pos, 0x80, (uint8_t) note, 0, flags });   // retrigger
            ++outCount[note]; ++gate;
            c.gi->midiOut->push ({ pos, 0x90, (uint8_t) note, (uint8_t) std::clamp ((int) std::lround (vel * 127.0f), 1, 127), flags });
            lastPitch = (float) note; lastVel = vel;
        }
        else
        {
            if (outCount[note] <= 0) return;
            if (--outCount[note] == 0) c.gi->midiOut->push ({ pos, 0x80, (uint8_t) note, 0, flags });
            gate = std::max (0, gate - 1);
        }
    }
    void schedule (int64_t t, bool on, int note, float vel) { if (sched.size() < 1000) sched.push_back ({ t, on, note, vel }); }
    void flush (const Ctx& c)
    {
        const int64_t end = now + c.n;
        // emit in time order (offs before ons at the same time)
        std::stable_sort (sched.begin(), sched.end(), [] (const Sched& a, const Sched& b) { return a.t != b.t ? a.t < b.t : (! a.on && b.on); });
        size_t k = 0;
        for (; k < sched.size() && sched[k].t < end; ++k) emit (c, (int) std::max<int64_t> (0, sched[k].t - now), sched[k].on, sched[k].note, sched[k].vel);
        sched.erase (sched.begin(), sched.begin() + (long) k);
    }
    void allOff (const Ctx& c)
    {
        sched.erase (std::remove_if (sched.begin(), sched.end(), [] (const Sched& s) { return s.on; }), sched.end());
        for (int nn = 0; nn < 128; ++nn) while (outCount[nn] > 0) emit (c, 0, false, nn, 0.0f);
    }
};

//==============================================================================
// CHORD: every key plays a chord. Named chords, or diatonic triads / sevenths of a scale; inversion, voicing, balance.
class ChordNode : public NoteFxBase
{
public:
    using NoteFxBase::NoteFxBase;
    enum { pType = 2, pInversion, pVoicing, pScale, pRoot, pBalance, pOctave };
    static const std::vector<std::string>& typeNames()
    {
        static const std::vector<std::string> n { "Major", "Minor", "Dim", "Aug", "Sus2", "Sus4", "6", "Min6", "7", "Maj7", "Min7", "Min7b5", "Dim7",
                                                  "Add9", "9", "Maj9", "Min9", "11", "Power", "Octaves", "Stacked 5ths", "Quartal",
                                                  "Diatonic triad", "Diatonic 7th", "Diatonic 9th" };
        return n;
    }
    static std::vector<int> intervals (int t)
    {
        switch (t)
        {
            case 0: return { 0, 4, 7 };   case 1: return { 0, 3, 7 };   case 2: return { 0, 3, 6 };    case 3: return { 0, 4, 8 };
            case 4: return { 0, 2, 7 };   case 5: return { 0, 5, 7 };   case 6: return { 0, 4, 7, 9 }; case 7: return { 0, 3, 7, 9 };
            case 8: return { 0, 4, 7, 10 }; case 9: return { 0, 4, 7, 11 }; case 10: return { 0, 3, 7, 10 }; case 11: return { 0, 3, 6, 10 };
            case 12: return { 0, 3, 6, 9 }; case 13: return { 0, 4, 7, 14 }; case 14: return { 0, 4, 7, 10, 14 }; case 15: return { 0, 4, 7, 11, 14 };
            case 16: return { 0, 3, 7, 10, 14 }; case 17: return { 0, 4, 7, 10, 14, 17 }; case 18: return { 0, 7, 12 }; case 19: return { 0, 12 };
            case 20: return { 0, 7, 14 }; case 21: return { 0, 5, 10, 15 };
            default: return {};
        }
    }
    // the chord a key plays (sorted, clamped to 0..127)
    std::vector<int> chordFor (int key) const
    {
        const int t = pi (pType);
        std::vector<int> v;
        if (t >= 22)
        {
            const int scale = std::max (1, pi (pScale)), root = pi (pRoot), count = t == 22 ? 3 : t == 23 ? 4 : 5;
            int base = key; for (int d = 0; d < 12 && ! inScale (base, scale, root); ++d) --base;     // snap down into the scale
            v.push_back (base);
            int nnote = base;
            for (int k = 1; k < count; ++k) { int steps = 0; while (steps < 2) { ++nnote; if (inScale (nnote, scale, root)) ++steps; } v.push_back (nnote); }
        }
        else for (int i : intervals (t)) v.push_back (key + i);
        const int inv = pi (pInversion);
        for (int i = 0; i < inv && ! v.empty(); ++i) { std::sort (v.begin(), v.end()); v.front() += 12; }
        std::sort (v.begin(), v.end());
        switch (pi (pVoicing))
        {
            case 1: if (v.size() >= 3) v[v.size() - 2] -= 12; break;                       // drop 2
            case 2: for (size_t i = 1; i < v.size(); i += 2) v[i] += 12; break;             // spread
            case 3: if (v.size() >= 2) v.push_back (v.front() - 12); break;                 // add bass
            default: break;
        }
        for (auto& x : v) x = std::clamp (x + 12 * pi (pOctave), 0, 127);
        std::sort (v.begin(), v.end()); v.erase (std::unique (v.begin(), v.end()), v.end());
        return v;
    }
    static NodeSpec spec()
    {
        auto s = mk ("chord", "Chord", Category::Note,
                     "Every key plays a chord: 22 named chords or diatonic triads / 7ths / 9ths of a scale (Scale, Root), with inversion, "
                     "voicing (close, drop 2, spread, bass) and Balance (louder top or bottom). Chain + Send To: put it before an Arpeggiator or Strum.");
        s.params = { choice ("Type", typeNames(), 0), prmInt ("Inversion", 0, 3, 0), choice ("Voicing", { "Close", "Drop 2", "Spread", "Add Bass" }),
                     choice ("Scale", scaleNames(), 1), choice ("Root", rootNames(), 0), prm ("Balance", -1, 1, 0), prmInt ("Octave", -2, 2, 0) };
        addSpec (s);
        return s;
    }
protected:
    std::array<std::array<int8_t, 8>, 128> made {};      // notes each key started (-1 = none)
    void resetState() override { for (auto& m : made) m.fill (-1); }
    void handle (const Ctx& c, const In* ev, int n) override
    {
        for (int i = 0; i < n; ++i)
        {
            const auto& e = ev[i];
            auto& m = made[(size_t) e.note];
            for (auto x : m) if (x >= 0) emit (c, e.pos, false, x, 0.0f);       // off (or a retriggered key)
            m.fill (-1);
            if (! e.on) continue;
            const auto v = chordFor (e.note);
            const float bal = p (pBalance);
            for (size_t k = 0; k < v.size() && k < 8; ++k)
            {
                const float pos01 = v.size() > 1 ? (float) k / (float) (v.size() - 1) : 0.5f;
                const float vel = std::clamp (e.vel * (1.0f + bal * (pos01 - 0.5f)), 0.01f, 1.0f);
                emit (c, e.pos, true, v[k], vel);
                m[k] = (int8_t) v[k];
            }
        }
    }
};

//==============================================================================
// STRUM: notes that start together are spread out in time like a strummed guitar
class StrumNode : public NoteFxBase
{
public:
    using NoteFxBase::NoteFxBase;
    enum { pTime = 2, pDirection, pWindow, pVelRamp, pAccel };
    static NodeSpec spec()
    {
        auto s = mk ("strum", "Strum", Category::Note,
                     "Spreads notes that start together over time like a strum: Time between strings, Direction (up, down, alternating, random), "
                     "Window (how close together notes count as one chord), Velocity ramp and Acceleration (strums that speed up or slow down).");
        s.params = { prm ("Time", 0, 200, 30, "ms", 0.5f), choice ("Direction", { "Up", "Down", "Alternate", "Random" }), prm ("Window", 1, 100, 25, "ms", 0.5f),
                     prm ("Velocity Ramp", -1, 1, 0), prm ("Acceleration", -1, 1, 0) };
        addSpec (s);
        return s;
    }
protected:
    int64_t groupStart = -1000000; int groupIdx = 0; bool down = false;
    int64_t pendingOn[128] {};                            // time of a still-scheduled note-on, 0 = none
    Rng rng { 777 };
    void resetState() override { groupStart = -1000000; groupIdx = 0; std::fill (std::begin (pendingOn), std::end (pendingOn), 0); }
    void handle (const Ctx& c, const In* ev, int n) override
    {
        In ons[128]; int no = 0;
        for (int i = 0; i < n; ++i)
        {
            const auto& e = ev[i];
            if (e.on) { if (no < 128) ons[no++] = e; continue; }
            if (pendingOn[e.note] != 0)
            {
                // released before its strum slot: the note plays briefly instead of vanishing (strummed chords from short notes)
                schedule (pendingOn[e.note] + (int64_t) (0.03f * c.sr), false, e.note, 0.0f);
                pendingOn[e.note] = 0;
            }
            else schedule (now + e.pos, false, e.note, 0.0f);
        }
        if (no == 0) return;
        const int dir = pi (pDirection);
        const int64_t t0 = now + ons[0].pos;
        if (t0 - groupStart > (int64_t) (p (pWindow) * 0.001f * c.sr)) { groupStart = t0; groupIdx = 0; down = dir == 1 || (dir == 2 && ! down); }
        if (dir == 3) for (int i = no - 1; i > 0; --i) std::swap (ons[i], ons[(int) (rng.next01() * (float) (i + 1)) % (i + 1)]);
        else std::sort (ons, ons + no, [this] (const In& a, const In& b) { return down ? a.note > b.note : a.note < b.note; });
        const double step = p (pTime) * 0.001 * c.sr, acc = p (pAccel);
        const float ramp = p (pVelRamp);
        for (int i = 0; i < no; ++i, ++groupIdx)
        {
            // slot k at k * step * (1 + acc * (k / 8))^-ish: acceleration shortens (or stretches) the later gaps
            double off = 0.0; for (int k = 0; k < groupIdx; ++k) off += step * std::max (0.2, 1.0 - acc * 0.12 * k);
            const int64_t t = std::max (now + ons[i].pos, groupStart + (int64_t) off);
            const float vel = std::clamp (ons[i].vel * (1.0f + ramp * (std::min (groupIdx, 7) / 7.0f - 0.5f)), 0.01f, 1.0f);
            schedule (t, true, ons[i].note, vel);
            pendingOn[ons[i].note] = t > now + c.n ? t : 0;
        }
    }
public:
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        NoteFxBase::process (c, in, out);
        for (auto& pnd : pendingOn) if (pnd != 0 && pnd < now + c.n) pnd = 0;      // their note-ons went out this block
    }
};

//==============================================================================
// HUMANIZE: per-note timing, velocity and length variation, and a play probability
class HumanizeNode : public NoteFxBase
{
public:
    using NoteFxBase::NoteFxBase;
    enum { pTiming = 2, pVelocity, pLength, pChance, pSeed };
    static NodeSpec spec()
    {
        auto s = mk ("humanize", "Humanize", Category::Note,
                     "Per-note human feel: Timing (random late start, up to 60 ms), Velocity (random +-), Length (longer / shorter notes), "
                     "Chance (probability that a note plays). Seed 0 = different every time, other values repeat the same feel.");
        s.params = { prm ("Timing", 0, 60, 8, "ms", 0.5f), prm ("Velocity", 0, 1, 0.15f), prm ("Length", 0, 1, 0.1f), prm ("Chance", 0, 1, 1), prmInt ("Seed", 0, 999, 0) };
        addSpec (s);
        return s;
    }
protected:
    Rng rng { 4242 };
    int lastSeed = -1;
    int64_t onDelay[128] {}; bool dropped[128] {};
    void resetState() override { std::fill (std::begin (onDelay), std::end (onDelay), 0); std::fill (std::begin (dropped), std::end (dropped), false); lastSeed = -1; }
    void handle (const Ctx& c, const In* ev, int n) override
    {
        if (pi (pSeed) != lastSeed) { lastSeed = pi (pSeed); rng = Rng ((uint32_t) (lastSeed == 0 ? 4242 + (uint32_t) now : 1000 + lastSeed * 7919)); }
        for (int i = 0; i < n; ++i)
        {
            const auto& e = ev[i];
            const int64_t t = now + e.pos;
            if (e.on)
            {
                dropped[e.note] = rng.next01() > p (pChance);
                if (dropped[e.note]) continue;
                onDelay[e.note] = (int64_t) (rng.next01() * p (pTiming) * 0.001f * c.sr);
                const float vel = std::clamp (e.vel * (1.0f + (rng.next01() * 2.0f - 1.0f) * p (pVelocity)), 0.01f, 1.0f);
                schedule (t + onDelay[e.note], true, e.note, vel);
            }
            else
            {
                if (dropped[e.note]) { dropped[e.note] = false; continue; }
                const int64_t lenVar = (int64_t) ((rng.next01() * 2.0f - 1.0f) * p (pLength) * 0.08f * c.sr);
                schedule (std::max (t + onDelay[e.note] + lenVar, t + onDelay[e.note] / 2 + 1), false, e.note, 0.0f);
            }
        }
    }
};

//==============================================================================
// ARPEGGIATOR
class ArpNode : public NoteFxBase
{
public:
    using NoteFxBase::NoteFxBase;
    enum { pMode = 2, pRate, pOctaves, pGate, pSwing, pLatch, pVelMode, pRepeats, pRests, pSync, pBpm };
    static const std::vector<std::string>& rateNames() { static const std::vector<std::string> n { "1/1", "1/2", "1/4", "1/8", "1/8 T", "1/16", "1/16 T", "1/32" }; return n; }
    static double rateBeats (int r) { static const double b[] = { 4.0, 2.0, 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 }; return b[std::clamp (r, 0, 7)]; }
    static NodeSpec spec()
    {
        auto s = mk ("arpeggiator", "Arpeggiator", Category::Note,
                     "Plays the held keys one after another: Up, Down, Up/Down, Down/Up, Converge, Diverge, Random, As Played or Chord, over 1-4 octaves. "
                     "Rate (synced to the host when it plays, else Free BPM), Gate, Swing, Latch, Velocity (as played / fixed / accents), Repeats and Rests.");
        s.params = { choice ("Mode", { "Up", "Down", "Up/Down", "Down/Up", "Converge", "Diverge", "Random", "As Played", "Chord" }),
                     choice ("Rate", rateNames(), 5), prmInt ("Octaves", 1, 4, 1), prm ("Gate", 0.05f, 1.0f, 0.6f), prm ("Swing", 0, 0.75f, 0),
                     choice ("Latch", { "Off", "On" }), choice ("Velocity", { "As Played", "Fixed", "Accent 1/4", "Accent 1/3" }),
                     prmInt ("Repeats", 1, 4, 1), prm ("Rests", 0, 1, 0), choice ("Sync", { "Host (when playing)", "Free" }), prm ("Free BPM", 30, 300, 120, "bpm") };
        addSpec (s);
        return s;
    }
protected:
    struct Key { int note; float vel; };
    std::vector<Key> held, latched, seqKeys;
    std::vector<int> seq;                    // indices into seqKeys (octave-expanded order as notes)
    std::vector<int> seqNotes; std::vector<float> seqVel;
    bool dirty = true, anyDown = false;
    int step = 0, rep = 0; long long lastStepIdx = LLONG_MIN;
    double freeBeat = 0.0;
    Rng rng { 31337 };
    void resetState() override { held.clear(); latched.clear(); seqNotes.clear(); seqVel.clear(); dirty = true; step = rep = 0; lastStepIdx = LLONG_MIN; freeBeat = 0; anyDown = false; }
    void rebuild()
    {
        dirty = false;
        const auto& src = (pi (pLatch) == 1) ? latched : held;
        seqNotes.clear(); seqVel.clear();
        if (src.empty()) return;
        std::vector<Key> k = src;
        const int mode = pi (pMode);
        if (mode != 7) std::sort (k.begin(), k.end(), [] (const Key& a, const Key& b) { return a.note < b.note; });
        std::vector<Key> ex;
        for (int o = 0; o < pi (pOctaves); ++o) for (auto& x : k) if (x.note + 12 * o <= 127) ex.push_back ({ x.note + 12 * o, x.vel });
        auto push = [&] (const Key& x) { seqNotes.push_back (x.note); seqVel.push_back (x.vel); };
        const int m = (int) ex.size();
        switch (mode)
        {
            case 1: for (int i = m - 1; i >= 0; --i) push (ex[(size_t) i]); break;
            case 2: { for (int i = 0; i < m; ++i) push (ex[(size_t) i]);
                      for (int i = m - 2; i > 0; --i) push (ex[(size_t) i]);
                      break; }
            case 3: { for (int i = m - 1; i >= 0; --i) push (ex[(size_t) i]);
                      for (int i = 1; i < m - 1; ++i) push (ex[(size_t) i]);
                      break; }
            case 4: for (int a = 0, b = m - 1; a <= b; ++a, --b) { push (ex[(size_t) a]); if (a != b) push (ex[(size_t) b]); } break;
            case 5: { std::vector<Key> t; for (int a = 0, b = m - 1; a <= b; ++a, --b) { t.push_back (ex[(size_t) a]); if (a != b) t.push_back (ex[(size_t) b]); }
                      for (int i = (int) t.size() - 1; i >= 0; --i) push (t[(size_t) i]); break; }
            default: for (int i = 0; i < m; ++i) push (ex[(size_t) i]); break;            // up, random, as played, chord
        }
    }
    void handle (const Ctx& c, const In* ev, int n) override
    {
        for (int i = 0; i < n; ++i)
        {
            const auto& e = ev[i];
            held.erase (std::remove_if (held.begin(), held.end(), [&] (const Key& k) { return k.note == e.note; }), held.end());
            if (e.on)
            {
                if (held.empty() && ! anyDown) { latched.clear(); if (pi (pSync) == 1 || ! (c.gi && c.gi->playing)) { freeBeat = 0.0; lastStepIdx = LLONG_MIN; step = rep = 0; } }
                held.push_back ({ e.note, e.vel });
                latched.erase (std::remove_if (latched.begin(), latched.end(), [&] (const Key& k) { return k.note == e.note; }), latched.end());
                latched.push_back ({ e.note, e.vel });
            }
            anyDown = ! held.empty();
            dirty = true;
        }
        if (dirty) rebuild();
        const bool running = ! seqNotes.empty();
        // time base: host beats when the host plays (Sync = Host), else a free clock started at the first key
        const bool host = pi (pSync) == 0 && c.gi && c.gi->playing;
        const double bpm = host ? std::max (1.0, c.gi->bpm) : (double) p (pBpm);
        const double bps = bpm / 60.0 / c.sr;
        const double beat0 = host ? c.gi->ppq : freeBeat;
        const double beat1 = beat0 + bps * c.n;
        if (! host) freeBeat = beat1;
        if (! running) return;
        const double sb = rateBeats (pi (pRate)), sw = p (pSwing);
        const long long k0 = (long long) std::floor (beat0 / sb) - 1, k1 = (long long) std::floor (beat1 / sb) + 1;
        for (long long k = k0; k <= k1; ++k)
        {
            const double ts = (double) k * sb + ((k & 1) ? sw * sb * 0.5 : 0.0);
            if (ts < beat0 - 1.0e-9 || ts >= beat1) continue;
            if (k <= lastStepIdx) continue;
            lastStepIdx = k;
            const int64_t t = now + (int64_t) std::floor ((ts - beat0) / bps);
            const int64_t len = std::max<int64_t> (1, (int64_t) (p (pGate) * sb / bps));
            if (rng.next01() < p (pRests)) { advance(); continue; }
            const int vm = pi (pVelMode);
            auto velFor = [&] (float v) { return vm == 0 ? v : vm == 1 ? 0.8f : (vm == 2 ? (step % 4 == 0 ? 1.0f : 0.6f) : (step % 3 == 0 ? 1.0f : 0.6f)); };
            if (pi (pMode) == 8) { for (size_t q = 0; q < seqNotes.size(); ++q) { schedule (t, true, seqNotes[q], velFor (seqVel[q])); schedule (t + len, false, seqNotes[q], 0.0f); } }
            else
            {
                const int idx = pi (pMode) == 6 ? (int) (rng.next01() * (float) seqNotes.size()) % (int) seqNotes.size() : step % (int) seqNotes.size();
                schedule (t, true, seqNotes[(size_t) idx], velFor (seqVel[(size_t) idx]));
                schedule (t + len, false, seqNotes[(size_t) idx], 0.0f);
            }
            advance();
        }
        if (held.empty() && pi (pLatch) == 0) { step = rep = 0; }
    }
    void advance() { if (++rep >= pi (pRepeats)) { rep = 0; ++step; } }
public:
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const bool wasRunning = ! seqNotes.empty();
        NoteFxBase::process (c, in, out);
        if (wasRunning && seqNotes.empty()) { /* keys released: scheduled note-offs finish the last notes */ }
    }
};

//==============================================================================
// PITCH FOLLOWER / TUNER: streaming YIN on the audio input
class PitchTrackNode : public Node, public PitchReadout
{
public:
    enum { pRange = 0, pThreshold, pGateDb, pGlide, pQuantize, pRoot, pRetune, pHold, pTranspose };
    explicit PitchTrackNode (const NodeSpec& s) : Node (s), tuner (s.id == "tuner") {}
    void prepare (float s) override
    {
        Node::prepare (s);
        ring.assign (kRing, 0.0f); lin.assign (4096, 0.0f);
        A.assign (8192, std::complex<float> (0.0f, 0.0f)); B.assign (8192, std::complex<float> (0.0f, 0.0f)); pre.assign (4097, 0.0); dd.assign (2050, 1.0);
        wp = 0; hop = 0; pitch = target = 60.0f; voiced = false; level = 0.0f; clar = 0.0f; hist[0] = hist[1] = hist[2] = 60.0f;
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int W = tuner ? 4096 : (pi (pRange) == 0 ? 2048 : pi (pRange) == 1 ? 1024 : 512);
        const float fMin = tuner ? 25.0f : (pi (pRange) == 0 ? 45.0f : pi (pRange) == 1 ? 90.0f : 180.0f);
        const float thr = tuner ? 0.85f : p (pThreshold), gateLin = tuner ? 1.0e-4f : dbToGain (p (pGateDb));
        const float glide = tuner ? 0.0f : p (pGlide), retune = tuner ? 0.0f : p (pRetune);
        const int q = tuner ? 0 : pi (pQuantize), root = tuner ? 0 : pi (pRoot);
        const float gk = glide > 0.0f ? 1.0f - std::exp (-1.0f / (glide * 0.001f * c.sr)) : 1.0f;
        const float rk = retune > 0.0f ? 1.0f - std::exp (-1.0f / (retune * 0.001f * c.sr)) : 1.0f;
        const bool hold = tuner || pi (pHold) == 1;
        const float tr = tuner ? 0.0f : (float) pi (pTranspose);
        for (int i = 0; i < c.n; ++i)
        {
            float x = 0.5f * (SG_IN (0, 0)[i] + SG_IN (0, 1)[i]);
            if (! std::isfinite (x)) x = 0.0f;
            ring[(size_t) wp] = x; wp = (wp + 1) & (kRing - 1);
            if (++hop >= 256)
            {
                hop = 0;
                for (int k = 0; k < W; ++k) lin[(size_t) k] = ring[(size_t) ((wp - W + k + kRing) & (kRing - 1))];
                const auto r = cycle::yinCore (lin.data(), W, c.sr, fMin, 2000.0f, 0.15f, A.data(), B.data(), pre.data(), dd.data());
                level = r.rms; clar = r.clarity;
                voiced = r.f0 > 0.0f && r.clarity >= thr && r.rms >= gateLin;
                if (voiced)
                {
                    const float st = 69.0f + 12.0f * std::log2 (r.f0 / 440.0f);
                    hist[2] = hist[1]; hist[1] = hist[0]; hist[0] = st;
                    float med = std::max (std::min (hist[0], hist[1]), std::min (std::max (hist[0], hist[1]), hist[2]));   // median of 3: octave slips
                    target = med;
                    hz.store (r.f0, std::memory_order_relaxed);
                }
                cl.store (r.clarity, std::memory_order_relaxed); lv.store (r.rms, std::memory_order_relaxed);
                vo.store (voiced, std::memory_order_relaxed);
            }
            if (voiced || hold) pitch += (target - pitch) * gk;
            const float snapped = q > 0 ? snapToScale (pitch, q - 1, root) : pitch;
            corrected += (snapped - corrected) * rk;
            if (std::abs (corrected - snapped) > 12.0f) corrected = snapped;
            if (tuner)
            {
                SG_OUT (0, 0)[i] = SG_IN (0, 0)[i]; SG_OUT (0, 1)[i] = SG_IN (0, 1)[i];
                SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = pitch;
                const float cents = (pitch - std::round (pitch));
                SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = std::clamp (cents * 2.0f, -1.0f, 1.0f);       // -1..1 = -50..+50 ct
            }
            else
            {
                SG_OUT (0, 0)[i] = (q > 0 ? corrected : pitch) + tr;                 // Pitch (quantized when Quantize is on)
                SG_OUT (1, 0)[i] = voiced ? 1.0f : 0.0f;                             // Gate
                SG_OUT (2, 0)[i] = clar;                                             // Clarity
                SG_OUT (3, 0)[i] = std::min (1.0f, level * 4.0f);                    // Level
                SG_OUT (4, 0)[i] = (q > 0 ? corrected : pitch) - pitch;              // Correction (st): feed a pitch shifter
                SG_OUT (5, 0)[i] = 440.0f * std::exp2 ((pitch - 69.0f) / 12.0f);     // Hz (as Pitch Track had)
            }
        }
        if (! tuner) for (int p2 = 0; p2 < 6; ++p2) copyToRight (out, p2, c.n);
    }
    // UI (tuner display)
    float uiHz() const noexcept override { return hz.load (std::memory_order_relaxed); }
    float uiClarity() const noexcept override { return cl.load (std::memory_order_relaxed); }
    bool uiVoiced() const noexcept override { return vo.load (std::memory_order_relaxed); }

    static NodeSpec followerSpec()
    {
        auto s = mk ("pitch_follower", "Pitch Follower", Category::Note,
                     "Audio -> pitch: tracks the input's pitch (YIN) and outputs Pitch (semitones, 60 = C4), Gate (voiced), Clarity, Level and "
                     "Correction = how far the nearest scale note is (Quantize, Root, Retune speed): drive oscillators from a voice or guitar, "
                     "build a harmoniser, or feed Correction to a pitch shifter for auto-tune. Range sets the lowest pitch (and the latency).");
        s.ins = { pin ("In", SigType::Audio) };
        s.outs = { pout ("Pitch", SigType::Pitch), pout ("Gate", SigType::Gate), pout ("Clarity", SigType::Mod), pout ("Level", SigType::Mod), pout ("Correction", SigType::Mod), pout ("Hz", SigType::Mod) };
        std::vector<std::string> qn { "Off" }; for (auto& n : scaleNames()) qn.push_back (n);
        s.params = { choice ("Range", { "Low (45 Hz+)", "Mid (90 Hz+)", "High (180 Hz+)" }, 0), prm ("Threshold", 0.5f, 0.99f, 0.85f),
                     prm ("Gate", -80, 0, -50, "dB"), prm ("Glide", 0, 200, 10, "ms", 0.5f), choice ("Quantize", qn, 0), choice ("Root", rootNames(), 0),
                     prm ("Retune", 0, 200, 20, "ms", 0.5f), choice ("Hold", { "Off", "On" }, 1), prmInt ("Transpose", -24, 24, 0, "st") };
        s.forceGlobal = true; s.keepDC = true;
        return s;
    }
    static NodeSpec tunerSpec()
    {
        auto s = mk ("tuner", "Tuner", Category::Util,
                     "Chromatic tuner: shows the note and how many cents sharp or flat (25 Hz - 2 kHz). Audio passes through; Pitch and Cents "
                     "(-1..+1 = -50..+50 ct) are also outputs.");
        s.ins = { pin ("In", SigType::Audio) };
        s.outs = { pout ("Out", SigType::Audio), pout ("Pitch", SigType::Pitch), pout ("Cents", SigType::Mod) };
        s.forceGlobal = true; s.keepDC = true;
        return s;
    }
private:
    static constexpr int kRing = 8192;
    bool tuner = false;
    std::vector<float> ring, lin;
    std::vector<std::complex<float>> A, B;
    std::vector<double> pre, dd;
    int wp = 0, hop = 0;
    float pitch = 60, target = 60, corrected = 60, level = 0, clar = 0, hist[3] { 60, 60, 60 };
    bool voiced = false;
    std::atomic<float> hz { 0.0f }, cl { 0.0f }, lv { 0.0f };
    std::atomic<bool> vo { false };
};
} // namespace v33impl

void registerV33Modules (Registry& r)
{
    using namespace v33impl;
    reg<ArpNode> (r, ArpNode::spec());
    reg<ChordNode> (r, ChordNode::spec());
    reg<StrumNode> (r, StrumNode::spec());
    reg<HumanizeNode> (r, HumanizeNode::spec());
    reg<PitchTrackNode> (r, PitchTrackNode::followerSpec());
    reg<PitchTrackNode> (r, PitchTrackNode::tunerSpec());
}
} // namespace sg
