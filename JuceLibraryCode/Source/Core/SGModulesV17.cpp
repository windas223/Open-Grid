// =============================================================================
//  Spectra Grid - v17 modules
//    MIDI CC In, Program In, MIDI Ctrl Out (CC / pitch bend / pressure / program change to the host)
//    Table Rec + Table Read: shared, numbered audio tables for reading and recording sample buffers
// =============================================================================
#include "SGEngine.h"
#include <cmath>
#include <algorithm>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

std::vector<std::string> channelChoices (bool withAny)
{
    std::vector<std::string> c;
    if (withAny) c.push_back ("Any");
    for (int i = 1; i <= 16; ++i) c.push_back (std::to_string (i));
    return c;
}

//------------------------------------------------------------------------------
// MIDI CC In: any controller as a smoothed modulation signal, a gate (>= 64) and a trigger on every new value
class MidiCcInNode : public Node
{
public:
    using Node::Node;
    enum { pCC, pChan, pSmooth, pRange };
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = S {}; }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        auto& s = st[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        const int cc = std::clamp (pi (pCC), 0, 127);
        const int chIdx = pi (pChan);                      // 0 = any, 1..16
        const int slot = chIdx <= 0 ? 16 : std::clamp (chIdx - 1, 0, 15);
        float target = 0.0f; uint32_t ep = 0;
        if (c.gi) { target = c.gi->cc[slot][cc]; ep = c.gi->ccEpoch[slot][cc]; }
        if (pi (pRange) == 1) target = target * 2.0f - 1.0f;
        if (! s.init) { s.y = target; s.epoch = ep; s.init = true; }
        if (ep != s.epoch) { s.epoch = ep; s.pulse = std::max (1, (int) (c.sr * 0.001f)); }
        const float ms = std::max (0.0f, p (pSmooth));
        const float a = ms <= 0.01f ? 1.0f : 1.0f - std::exp (-1.0f / (ms * 0.001f * c.sr));
        for (int i = 0; i < c.n; ++i)
        {
            s.y += a * (target - s.y);
            SG_OUT (0, 0)[i] = s.y;
            SG_OUT (1, 0)[i] = target >= (pi (pRange) == 1 ? 0.0f : 0.5f) ? 1.0f : 0.0f;
            SG_OUT (2, 0)[i] = s.pulse > 0 ? 1.0f : 0.0f;
            if (s.pulse > 0) --s.pulse;
        }
        for (int o = 0; o < 3; ++o) copyToRight (out, o, c.n);
        displayValue.store (s.y, std::memory_order_relaxed);
    }
private:
    struct S { float y = 0; uint32_t epoch = 0; int pulse = 0; bool init = false; };
    std::array<S, kMaxVoices> st {};
};

// Program In: the last program change number and a trigger when one arrives
class ProgramInNode : public Node
{
public:
    using Node::Node;
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = S {}; }
    void process (const Ctx& c, const float* const*, float* const* out) override
    {
        auto& s = st[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        const int chIdx = pi (0);
        const int slot = chIdx <= 0 ? 16 : std::clamp (chIdx - 1, 0, 15);
        const int prg = c.gi ? c.gi->program[slot] : 0;
        const uint32_t ep = c.gi ? c.gi->programEpoch[slot] : 0;
        if (! s.init) { s.epoch = ep; s.init = true; }
        if (ep != s.epoch) { s.epoch = ep; s.pulse = std::max (1, (int) (c.sr * 0.001f)); }
        for (int i = 0; i < c.n; ++i)
        {
            SG_OUT (0, 0)[i] = (float) prg;
            SG_OUT (1, 0)[i] = (float) prg / 127.0f;
            SG_OUT (2, 0)[i] = s.pulse > 0 ? 1.0f : 0.0f;
            if (s.pulse > 0) --s.pulse;
        }
        for (int o = 0; o < 3; ++o) copyToRight (out, o, c.n);
        displayValue.store ((float) prg, std::memory_order_relaxed);
    }
private:
    struct S { uint32_t epoch = 0; int pulse = 0; bool init = false; };
    std::array<S, kMaxVoices> st {};
};

//------------------------------------------------------------------------------
// MIDI Ctrl Out: a signal as Control Change, Pitch Bend, Channel Pressure or Program Change to the host.
// Sends only when the 7 / 14-bit value changes, at most once per Interval (the last value is always sent).
class MidiCtrlOutNode : public Node
{
public:
    using Node::Node;
    enum { pType, pCC, pChan, pInterval };
    void prepare (float s) override { Node::prepare (s); last = -1; pendingVal = -1; wait = 0; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        auto* bus = c.gi ? c.gi->hostOut : nullptr;
        const int type = std::clamp (pi (pType), 0, 3);
        const int chan = std::clamp (pi (pChan), 0, 15);
        const int cc = std::clamp (pi (pCC), 0, 127);
        const int interval = std::max (1, (int) (p (pInterval) * 0.001f * c.sr));
        const int base = c.gi ? c.gi->blockOffset : 0;
        for (int i = 0; i < c.n; ++i)
        {
            const float x = SG_IN (0, 0)[i];
            int v;
            if (type == 1) v = std::clamp ((int) std::lround ((x + 1.0f) * 8192.0f), 0, 16383);     // bend -1..1
            else if (type == 3) v = std::clamp ((int) std::lround (x), 0, 127);                      // program number
            else v = std::clamp ((int) std::lround (x * 127.0f), 0, 127);                             // 0..1
            if (v != last) pendingVal = v;
            if (wait > 0) { --wait; continue; }
            if (pendingVal >= 0 && pendingVal != last && bus)
            {
                MidiEv e; e.pos = base + i; e.flags = 4;
                switch (type)
                {
                    case 0: e.status = (uint8_t) (0xB0 | chan); e.d1 = (uint8_t) cc; e.d2 = (uint8_t) pendingVal; break;
                    case 1: e.status = (uint8_t) (0xE0 | chan); e.d1 = (uint8_t) (pendingVal & 0x7f); e.d2 = (uint8_t) (pendingVal >> 7); break;
                    case 2: e.status = (uint8_t) (0xD0 | chan); e.d1 = (uint8_t) pendingVal; e.d2 = 0; break;
                    default: e.status = (uint8_t) (0xC0 | chan); e.d1 = (uint8_t) pendingVal; e.d2 = 0; break;
                }
                bus->push (e);
                last = pendingVal; pendingVal = -1; wait = interval;
            }
        }
        displayValue.store ((float) last, std::memory_order_relaxed);
    }
private:
    int last = -1, pendingVal = -1, wait = 0;
};

//------------------------------------------------------------------------------
// Table Rec: records into shared table N. Once (one take), Loop (keeps overwriting), Overdub (looper: plays the
// loop and adds the input on top while Rec is held).
class TableRecNode : public Node
{
public:
    using Node::Node;
    enum { pTable, pLength, pMode, pFeedback };
    void prepare (float s) override { Node::prepare (s); pos = 0; prevRec = prevReset = 0; recording = false; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        TableData* t = c.gi && c.gi->tables ? c.gi->tables[std::clamp (pi (pTable) - 1, 0, kNumTables - 1)] : nullptr;
        if (t == nullptr || t->frames < 4)
        {
            for (int o = 0; o < 3; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
            return;
        }
        const int mode = std::clamp (pi (pMode), 0, 2);
        const int len = std::clamp ((int) (p (pLength) * c.sr), 4, t->frames);
        const float fb = std::clamp (p (pFeedback), 0.0f, 1.0f);
        int valid = std::min (t->valid.load (std::memory_order_relaxed), len);
        pos = std::clamp (pos, 0, len - 1);
        for (int i = 0; i < c.n; ++i)
        {
            const float rec = SG_IN (1, 0)[i], rst = SG_IN (2, 0)[i];
            const bool recOn = rec > 0.5f, rise = recOn && prevRec <= 0.5f, fall = ! recOn && prevRec > 0.5f;
            prevRec = rec;
            if (rst > 0.5f && prevReset <= 0.5f) pos = 0;
            prevReset = rst;
            const float inL = SG_IN (0, 0)[i], inR = SG_IN (0, 1)[i];
            if (mode == 2)
            {
                // looper: the first take (Rec held) sets the loop length, then it plays and Rec overdubs
                if (valid == 0)
                {
                    if (rise) { pos = 0; t->epoch.fetch_add (1, std::memory_order_relaxed); }
                    SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = 0.0f;
                    if (recOn)
                    {
                        t->ch[0][(size_t) pos] = inL; t->ch[1][(size_t) pos] = inR;
                        if (++pos >= len) { valid = len; pos = 0; }
                    }
                    else if (fall && pos > 1) { valid = pos; pos = 0; }
                }
                else
                {
                    pos = std::min (pos, valid - 1);
                    const float oldL = t->ch[0][(size_t) pos], oldR = t->ch[1][(size_t) pos];
                    SG_OUT (0, 0)[i] = oldL; SG_OUT (0, 1)[i] = oldR;
                    if (recOn) { t->ch[0][(size_t) pos] = oldL * fb + inL; t->ch[1][(size_t) pos] = oldR * fb + inR; }
                    if (++pos >= valid) pos = 0;
                }
                recording = recOn;
            }
            else
            {
                if (rise) { pos = 0; valid = 0; recording = true; t->epoch.fetch_add (1, std::memory_order_relaxed); }
                if (! recOn) recording = false;
                SG_OUT (0, 0)[i] = inL; SG_OUT (0, 1)[i] = inR;      // monitor
                if (recording)
                {
                    t->ch[0][(size_t) pos] = inL; t->ch[1][(size_t) pos] = inR;
                    ++pos;
                    valid = std::max (valid, pos);
                    if (pos >= len) { if (mode == 0) { recording = false; pos = len - 1; } else pos = 0; }
                }
            }
            const float ph = (float) pos / (float) (mode == 2 && valid > 0 ? valid : len);
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = ph;
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = recording ? 1.0f : 0.0f;
        }
        t->valid.store (valid, std::memory_order_relaxed);
        t->writePos.store (pos, std::memory_order_relaxed);
        displayValue.store ((float) valid / c.sr, std::memory_order_relaxed);
    }
private:
    int pos = 0; float prevRec = 0, prevReset = 0; bool recording = false;
};

// Table Read: reads shared table N by phase, time or sample index - or plays it (speed, restart gate)
class TableReadNode : public Node
{
public:
    using Node::Node;
    enum { pTable, pMode, pInterp, pEdge, pSpeed };
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        TableData* t = c.gi && c.gi->tables ? c.gi->tables[std::clamp (pi (pTable) - 1, 0, kNumTables - 1)] : nullptr;
        const int valid = t ? std::min (t->valid.load (std::memory_order_relaxed), t->frames) : 0;
        if (valid < 2)
        {
            for (int o = 0; o < 2; ++o) for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (o, ch), SG_OUT (o, ch) + c.n, 0.0f);
            return;
        }
        auto& s = st[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        const int mode = std::clamp (pi (pMode), 0, 3);
        const bool cubic = pi (pInterp) == 1, wrap = pi (pEdge) == 1;
        const double L = (double) valid;
        const float* d0 = t->ch[0].data(); const float* d1 = t->ch[1].data();
        auto at = [&] (const float* d, long k) -> float
        {
            if (wrap) { k %= (long) valid; if (k < 0) k += valid; }
            else k = std::clamp (k, 0L, (long) valid - 1);
            return d[k];
        };
        auto readAt = [&] (const float* d, double x) -> float
        {
            const long k = (long) std::floor (x);
            const float f = (float) (x - (double) k);
            if (! cubic) return at (d, k) + (at (d, k + 1) - at (d, k)) * f;
            const float y0 = at (d, k - 1), y1 = at (d, k), y2 = at (d, k + 1), y3 = at (d, k + 2);
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * f + c2) * f + c1) * f + y1;
        };
        for (int i = 0; i < c.n; ++i)
        {
            const float pos = SG_IN (0, 0)[i], speed = SG_IN (1, 0)[i], g = SG_IN (2, 0)[i];
            double x;
            if (mode == 0) x = (double) pos * L;                     // phase 0..1
            else if (mode == 1) x = (double) pos * (double) c.sr;    // seconds
            else if (mode == 2) x = (double) pos;                    // samples
            else
            {
                if (g > 0.5f && s.prevGate <= 0.5f) s.head = (double) pos * L;   // restart (Pos = start phase)
                s.prevGate = g;
                x = s.head;
                s.head += (double) speed;
                if (wrap) { if (s.head >= L) s.head -= L; if (s.head < 0) s.head += L; }
                else s.head = std::clamp (s.head, -1.0, L);
            }
            if (! wrap && (x < 0.0 || x > L - 1.0)) { SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = 0.0f; }
            else { SG_OUT (0, 0)[i] = readAt (d0, x); SG_OUT (0, 1)[i] = readAt (d1, x); }
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = (float) (L / (double) c.sr);
        }
        displayValue.store ((float) (L / (double) c.sr), std::memory_order_relaxed);
    }
private:
    struct S { double head = 0; float prevGate = 0; };
    std::array<S, kMaxVoices> st {};
};
} // namespace

//==============================================================================
void registerV17Modules (Registry& r)
{
    { auto s = mk ("midi_cc_in", "MIDI CC In", Category::Note,
                   "Any MIDI controller (0-127) as a signal: Value (smoothed, 0..1 or -1..1), Gate (on at 64 and above - sustain-style switches) "
                   "and a Trigger every time a new value arrives. Channel Any or 1-16. Tip: right-click any knob > MIDI Learn maps a CC straight to it.");
      s.params = { prmInt ("CC", 0, 127, 1), choice ("Channel", channelChoices (true)), prm ("Smooth", 0, 500, 5, "ms", 0.5f),
                   choice ("Range", { "0..1", "-1..1" }) };
      s.outs = { pout ("Value", SigType::Mod), pout ("Gate", SigType::Gate), pout ("Trigger", SigType::Gate) };
      s.defaultGlobal = true; s.editor = "readout";
      reg<MidiCcInNode> (r, s); }
    { auto s = mk ("midi_program_in", "Program In", Category::Note,
                   "MIDI Program Change: Program (0-127), Norm (0..1) and a Trigger when a program change arrives. Drive a Switch / Router / XFade "
                   "with it to change sounds from the host or a controller.");
      s.params = { choice ("Channel", channelChoices (true)) };
      s.outs = { pout ("Program", SigType::Mod), pout ("Norm", SigType::Mod), pout ("Trigger", SigType::Gate) };
      s.defaultGlobal = true; s.editor = "readout";
      reg<ProgramInNode> (r, s); }
    { auto s = mk ("midi_ctrl_out", "MIDI Ctrl Out", Category::Note,
                   "Sends a signal to the host as MIDI: Control Change (Value 0..1 -> 0-127), Pitch Bend (-1..1, 14 bit), Channel Pressure (0..1) "
                   "or Program Change (Value = program number). Only changes are sent, at most once per Interval. Runs post-voice (one stream).");
      s.params = { choice ("Type", { "Control Change", "Pitch Bend", "Channel Pressure", "Program Change" }), prmInt ("CC", 0, 127, 1),
                   choice ("Channel", channelChoices (false)), prm ("Interval", 1, 100, 5, "ms", 0.5f) };
      s.ins = { pin ("Value", SigType::Mod) };
      s.isSink = true; s.midiNode = true; s.defaultGlobal = true; s.forceGlobal = true; s.editor = "readout";
      reg<MidiCtrlOutNode> (r, s); }

    { auto s = mk ("table_rec", "Table Rec", Category::Util,
                   "Records audio into shared table 1-32 that any Table Read (and any number of them) can play: samplers, loopers, buffer FX, "
                   "freezes, wavetables from live input. Once = one take while Rec is high; Loop = keeps overwriting; Overdub = looper (plays the loop, "
                   "adds the input with Feedback while Rec is held; the first take sets the loop length). Length reserves memory (up to 60 s).");
      s.params = { prmInt ("Table", 1, kNumTables, 1), prm ("Length", 0.01f, 60, 4, "s", 0.5f), choice ("Mode", { "Once", "Loop", "Overdub" }),
                   prm ("Feedback", 0, 1, 0.8f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Rec", SigType::Gate), pin ("Reset", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Phase", SigType::Mod), pout ("Recording", SigType::Gate) };
      s.isSink = true; s.defaultGlobal = true; s.forceGlobal = true; s.keepDC = true; s.editor = "readout";
      reg<TableRecNode> (r, s); }
    { auto s = mk ("table_read", "Table Read", Category::Util,
                   "Reads shared table 1-32 (filled by Table Rec). Modes: Phase (Pos 0..1 over the recorded length - patch a Phasor for wavetable-"
                   "style scanning), Seconds, Samples, or Play (plays at Speed, restarts at Pos on each Restart gate - per voice it is a sampler). "
                   "Edge: Clamp or Wrap. Outputs the stereo signal and the recorded length in seconds.");
      s.params = { prmInt ("Table", 1, kNumTables, 1), choice ("Mode", { "Phase 0..1", "Seconds", "Samples", "Play" }, 3),
                   choice ("Interp", { "Linear", "Cubic" }, 1), choice ("Edge", { "Clamp", "Wrap" }), prm ("Speed", -4, 4, 1, "x") };
      s.ins = { pin ("Pos", SigType::Mod), pin ("Speed", SigType::Mod, 4), pin ("Restart", SigType::Gate, -1, InMode::Replace, DefSrc::NoteGate) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Length", SigType::Mod) };
      s.editor = "readout";
      reg<TableReadNode> (r, s); }
}
} // namespace sg
