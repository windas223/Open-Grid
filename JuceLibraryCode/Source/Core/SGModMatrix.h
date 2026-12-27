// =============================================================================
//  Open Grid - v46 MOD MATRIX (modernised after VPS Avenger 2's matrix)
//  16 slots: Source -> curve -> x Amount x Via -> Destination, each with its own lag.
//  Sources: 8 inputs, velocity, key track, gate, mod wheel, pitch bend, aftertouch, timbre (MPE Y), random per note,
//  8 macros, constant. Destinations: the 8 Dest outputs (assigned to ANY knob in the patch from the matrix itself,
//  "Dest 3 -> Filter: Cutoff") or the amount of another slot (Avenger: "depth of another assignment").
//  Outputs are knob-range modulation: Amount +1 sweeps the whole range of the knob it reaches, with the knob's own
//  curve (the engine converts, see NodeSpec::normModOut) - so 50 % means half the knob, on any knob.
// =============================================================================
#pragma once
#include "SGEngine.h"
#include <array>
#include <atomic>
#include <string>
#include <cmath>
#include <algorithm>

namespace sg
{
#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#endif
#ifndef SG_OUT
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

class ModMatrixNode : public Node
{
public:
    static constexpr int kSlots = 16, kDest = 8, kIns = 8, kPer = 6;
    enum Field { fSrc, fVia, fDest, fAmount, fCurve, fLag };
    enum Src { sNone, sIn1, sIn8 = sIn1 + 7, sVelocity, sKey, sGate, sWheel, sBend, sPressure, sTimbre, sRandom, sMacro1, sMacro8 = sMacro1 + 7, sConst, kNumSrc };
    static int prm (int slot, Field f) noexcept { return slot * kPer + (int) f; }
    static const std::vector<std::string>& sourceNames()
    {
        static const std::vector<std::string> v = { "-", "In 1", "In 2", "In 3", "In 4", "In 5", "In 6", "In 7", "In 8",
            "Velocity", "Key Track", "Gate", "Mod Wheel", "Pitch Bend", "Aftertouch", "Timbre", "Random",
            "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Macro 5", "Macro 6", "Macro 7", "Macro 8", "Constant" };
        return v;
    }
    static const std::vector<std::string>& destNames()
    {
        static const std::vector<std::string> v = [] {
            std::vector<std::string> d { "-" };
            for (int k = 1; k <= kDest; ++k) d.push_back ("Dest " + std::to_string (k));
            for (int k = 1; k <= kSlots; ++k) d.push_back ("Slot " + std::to_string (k) + " Amount");
            return d;
        }();
        return v;
    }
    static bool bipolarSource (int s) noexcept { return (s >= sIn1 && s <= sIn8) || s == sKey || s == sBend; }

    explicit ModMatrixNode (const NodeSpec& s) : Node (s) {}

    // ---- UI ----
    std::atomic<float> uiSlot[kSlots] {}, uiSrc[kSlots] {}, uiDest[kDest] {};
    std::array<std::string, kDest> destLabel {};        // "Filter: Cutoff" (set by the UI when a destination is assigned)
    std::array<uint8_t, 32> collapsedGroup {};           // UI only: collapsed source groups (by source id)

    // shaping: curve -1..1 bends the response (+ = fast rise, - = slow rise), keeps the sign
    static float shape (float x, float curve) noexcept
    {
        if (std::abs (curve) < 1.0e-4f) return x;
        const float e = std::exp2 (-curve * 2.5f);
        const float a = std::min (std::abs (x), 4.0f);
        return std::copysign (std::pow (a, e), x);
    }

    void reserveVoices (int n) override { (void) n; }
    void noteOn (int v, const VoiceInfo&) override
    {
        if (v < 0 || v >= kMaxVoices) return;
        rng = rng * 1664525u + 1013904223u;
        rnd[(size_t) v] = (float) (rng >> 8) * (1.0f / 16777216.0f);
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int v = std::clamp (c.voice, 0, kMaxVoices - 1);
        const VoiceInfo* vi = c.vi; const GlobalInfo* gi = c.gi;
        // block-constant sources
        float blk[kNumSrc] {};
        blk[sVelocity] = vi ? vi->velocity : 0.0f;
        blk[sKey] = vi ? (vi->pitchEnd - 60.0f) / 48.0f : 0.0f;
        blk[sGate] = vi && vi->gate ? 1.0f : 0.0f;
        blk[sWheel] = gi ? (float) gi->modWheel : 0.0f;
        blk[sBend] = gi ? (float) gi->pitchBend : 0.0f;
        blk[sPressure] = vi ? vi->pressure : 0.0f;
        blk[sTimbre] = vi ? vi->timbre : 0.0f;
        blk[sRandom] = rnd[(size_t) v];
        for (int k = 0; k < 8; ++k) blk[sMacro1 + k] = gi && k < kNumMacros ? (float) gi->macros[k] : 0.0f;
        blk[sConst] = 1.0f;
        // slots
        struct S { int src, via, dest; float amt, curve, coef; };
        S sl[kSlots]; int nAct = 0;
        for (int k = 0; k < kSlots; ++k)
        {
            S s { pi (prm (k, fSrc)), pi (prm (k, fVia)), pi (prm (k, fDest)), p (prm (k, fAmount)), p (prm (k, fCurve)), 1.0f };
            const float lag = p (prm (k, fLag));
            s.coef = lag <= 0.0f ? 1.0f : 1.0f - std::exp (-1.0f / std::max (1.0f, lag * 0.001f * c.sr));
            sl[k] = s;
            if (s.src != sNone && s.dest != 0) ++nAct;
        }
        auto& st = state[(size_t) v];
        float dst[kDest];
        for (int i = 0; i < c.n; ++i)
        {
            float amtMod[kSlots] {};
            std::fill (dst, dst + kDest, 0.0f);
            if (nAct > 0)
                for (int k = 0; k < kSlots; ++k)
                {
                    const S& s = sl[k];
                    if (s.src == sNone || s.dest == 0) { st.val[k] = 0.0f; continue; }
                    auto srcVal = [&] (int id) { return id >= sIn1 && id <= sIn8 ? SG_IN (id - sIn1, 0)[i] : blk[std::clamp (id, 0, kNumSrc - 1)]; };
                    float x = shape (srcVal (s.src), s.curve);
                    if (s.via != sNone) x *= bipolarSource (s.via) ? srcVal (s.via) : std::clamp (srcVal (s.via), 0.0f, 1.0f);
                    const float amount = s.amt + amtMod[k] + st.lateAmt[k];
                    const float target = x * amount;
                    st.val[k] += (target - st.val[k]) * s.coef;
                    const float y = st.val[k];
                    if (s.dest >= 1 && s.dest <= kDest) dst[s.dest - 1] += y;
                    else if (s.dest > kDest)
                    {
                        const int j = s.dest - kDest - 1;
                        if (j > k) amtMod[j] += y; else if (j >= 0 && j < kSlots) st.lateNext[j] += y;     // earlier slot: next sample
                    }
                }
            for (int k = 0; k < kSlots; ++k) { st.lateAmt[k] = st.lateNext[k]; st.lateNext[k] = 0.0f; }
            for (int d = 0; d < kDest; ++d) SG_OUT (d, 0)[i] = SG_OUT (d, 1)[i] = dst[d];
        }
        if (! c.perVoice || vi == nullptr || vi->age >= uiAge)
        {
            if (vi) uiAge = vi->age;
            for (int k = 0; k < kSlots; ++k)
            {
                uiSlot[k].store (st.val[k], std::memory_order_relaxed);
                const int s = sl[k].src;
                uiSrc[k].store (s >= sIn1 && s <= sIn8 ? SG_IN (s - sIn1, 0)[c.n - 1] : blk[std::clamp (s, 0, kNumSrc - 1)], std::memory_order_relaxed);
            }
            for (int d = 0; d < kDest; ++d) uiDest[d].store (SG_OUT (d, 0)[c.n - 1], std::memory_order_relaxed);
        }
    }

    void saveExtra (ExtraData& d) const override
    {
        for (int k = 0; k < kDest; ++k) if (! destLabel[(size_t) k].empty()) d.strings["dest" + std::to_string (k)] = destLabel[(size_t) k];
    }
    void loadExtra (const ExtraData& d) override
    {
        for (int k = 0; k < kDest; ++k) if (auto it = d.strings.find ("dest" + std::to_string (k)); it != d.strings.end()) destLabel[(size_t) k] = it->second;
    }
    // the first slot with no source (UI "add")
    int freeSlot() const noexcept { for (int k = 0; k < kSlots; ++k) if (pi (prm (k, fSrc)) == sNone) return k; return -1; }

private:
    struct VoiceState { float val[kSlots] {}, lateAmt[kSlots] {}, lateNext[kSlots] {}; };
    std::array<VoiceState, kMaxVoices> state {};
    std::array<float, kMaxVoices> rnd {};
    uint32_t rng = 31337u;
    uint64_t uiAge = 0;
};

inline NodeSpec modMatrixSpec()
{
    NodeSpec s; s.id = "mod_matrix"; s.name = "Mod Matrix"; s.cat = Category::Math;
    s.help = "16 modulation slots in one module, after VPS Avenger 2's matrix: Source -> curve -> Amount x Via -> Destination, with lag. "
             "Sources: In 1-8, velocity, key track, gate, mod wheel, pitch bend, aftertouch, timbre, random per note, macros, constant. "
             "Destinations: the Dest outputs - click a destination in the matrix and pick ANY knob of the patch (the cable is made for you) - "
             "or the Amount of another slot. Amount is in knob range: 100 % sweeps the whole knob, 50 % half of it, on any knob. "
             "Slots are grouped by source (click a group's source to swap it for all its slots). Curve bends the response, Via scales "
             "the amount by another source (e.g. LFO -> Cutoff, Via Mod Wheel).";
    const auto& srcs = ModMatrixNode::sourceNames();
    const auto& dsts = ModMatrixNode::destNames();
    for (int k = 0; k < ModMatrixNode::kSlots; ++k)
    {
        const std::string n = "S" + std::to_string (k + 1) + " ";
        s.params.push_back (choice (n + "Source", srcs, 0));
        s.params.push_back (choice (n + "Via", srcs, 0));
        s.params.push_back (choice (n + "Dest", dsts, 0));
        s.params.push_back (prm (n + "Amount", -1, 1, 0.5f));
        s.params.push_back (prm (n + "Curve", -1, 1, 0));
        s.params.push_back (prm (n + "Lag", 0, 1000, 0, "ms", 0.4f));
    }
    for (int k = 1; k <= ModMatrixNode::kIns; ++k) s.ins.push_back (pin ("In " + std::to_string (k), SigType::Mod));
    for (int k = 1; k <= ModMatrixNode::kDest; ++k) s.outs.push_back (pout ("Dest " + std::to_string (k), SigType::Mod));
    s.normModOut = true;
    s.editor = "modmatrix";
    return s;
}
} // namespace sg
