// v36: per-module randomisation (amount, locks, smart ranges, seeds, morph, safety) and fuzzy module search
#include "SGEngine.h"
#include "SGRandomize.h"
#include "SGSearch.h"
#include "SGCompat.h"
#include <cstdio>
#include <cmath>
#include <map>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    "); else { ++fails; std::printf ("  FAIL  "); } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)

static std::vector<float> current (const NodeSpec& s) { std::vector<float> v; for (auto& p : s.params) v.push_back (p.defV); return v; }

int main()
{
    { Engine tmp (1); }
    std::printf ("[randomize]\n");
    const auto* osc = Registry::get().find ("complex_osc");
    const auto& s = osc->spec;
    const auto cur = current (s);
    rnd::Options o; o.seed = 77;
    const auto a = rnd::randomize (s, cur, o), b = rnd::randomize (s, cur, o);
    CHECK (a == b, "same seed + settings -> identical result (deterministic)");
    o.seed = 78; const auto c = rnd::randomize (s, cur, o);
    CHECK (a != c, "another seed -> another result");
    int keptOk = 1; for (size_t i = 0; i < s.params.size(); ++i) if (rnd::keepByDefault (s.params[i]) && a[i] != cur[i]) keptOk = 0;
    CHECK (keptOk, "level / tuning / mix stay unless unlocked");
    o.amount = 0.0f; CHECK (rnd::randomize (s, cur, o) == cur, "amount 0 changes nothing");
    o.amount = 0.25f; o.seed = 5;
    { const auto q = rnd::randomize (s, cur, o); double maxStep = 0; for (size_t i = 0; i < s.params.size(); ++i) if (! s.params[i].isChoice()) maxStep = std::max (maxStep, (double) std::abs (s.params[i].toNorm (q[i]) - s.params[i].toNorm (cur[i])));
      CHECK (maxStep <= 0.25 + 1e-4, "amount 25%% moves continuous controls at most 25%% of their range (max %.3f)", maxStep); }
    o.amount = 1.0f; o.locked.assign (s.params.size(), 0);
    int t = -1; for (size_t i = 0; i < s.params.size(); ++i) if (s.params[i].name == "Timbre") t = (int) i;
    o.locked[(size_t) t] = 1;
    { bool ok = true; for (uint32_t sd = 1; sd < 50; ++sd) { o.seed = sd; ok &= rnd::randomize (s, cur, o)[(size_t) t] == cur[(size_t) t]; } CHECK (ok, "a locked parameter (Timbre) never changes over 49 seeds"); }
    // smart ranges + safety on a filter with resonance and a delay with feedback
    int screams = 0, total = 0; double minCut = 1;
    for (auto* id : { "svf", "ladder", "delay", "comb" })
    {
        const auto* ty = Registry::get().find (id); if (! ty) continue;
        const auto& fs = ty->spec; const auto fc = current (fs);
        for (uint32_t sd = 1; sd <= 200; ++sd)
        {
            rnd::Options so; so.seed = sd; const auto v = rnd::randomize (fs, fc, so); ++total;
            int hot = 0;
            for (size_t i = 0; i < fs.params.size(); ++i)
            {
                if (fs.params[i].isChoice()) continue;
                const auto k = rnd::kindOf (fs.params[i]); const float nv = fs.params[i].toNorm (v[i]);
                if ((k == rnd::Kind::Resonance || k == rnd::Kind::Feedback) && nv > 0.6f) ++hot;
                if (k == rnd::Kind::Resonance && nv > 0.76f) ++screams;
                if (k == rnd::Kind::Cutoff) minCut = std::min (minCut, (double) nv);
            }
            if (hot >= 2) ++screams;
        }
    }
    CHECK (total > 0 && screams == 0 && minCut >= 0.249, "smart ranges: no screaming resonance / feedback pairs, cutoff never at the bottom (%d patches)", total);
    { rnd::Options so; so.seed = 3; const auto r = rnd::randomize (s, cur, so); const auto m0 = rnd::morph (s, cur, r, 0.0f), m1 = rnd::morph (s, cur, r, 1.0f), mh = rnd::morph (s, cur, r, 0.5f);
      bool mid = true; for (size_t i = 0; i < s.params.size(); ++i) if (! s.params[i].isChoice() && ! s.params[i].isInt) mid &= std::abs (s.params[i].toNorm (mh[i]) - 0.5f * (s.params[i].toNorm (cur[i]) + s.params[i].toNorm (r[i]))) < 1e-4f;
      CHECK (m0 == cur && m1 == r && mid, "morph: 0 = before, 1 = random, 0.5 = halfway"); }
    { const auto* ry = Registry::get().find ("svf"); bool q = false, fq = false; for (auto& p : ry->spec.params) { if (p.name == "Q" || p.name == "Resonance") q = rnd::kindOf (p) == rnd::Kind::Resonance; }
      ParamSpec f; f.name = "Freq"; fq = rnd::kindOf (f) == rnd::Kind::Cutoff; ParamSpec ql; ql.name = "Quality";
      CHECK (fq && rnd::kindOf (ql) != rnd::Kind::Resonance, "kinds: 'Freq' = cutoff, 'Quality' is not resonance"); (void) q; }

    std::printf ("[search]\n");
    auto best = [] (const std::string& q) {
        std::vector<std::pair<float, std::string>> r;
        for (auto& ty : Registry::get().all()) { search::Fields f { ty->spec.name, ty->spec.id, "", ty->spec.help }; const float sc = search::score (q, f); if (sc > 0) r.push_back ({ sc, ty->spec.id }); }
        std::stable_sort (r.begin(), r.end(), [] (auto& x, auto& y) { return x.first > y.first; });
        return r;
    };
    auto top = [&] (const std::string& q, int n) { auto r = best (q); std::vector<std::string> ids; for (int i = 0; i < n && i < (int) r.size(); ++i) ids.push_back (r[(size_t) i].second); return ids; };
    auto has = [] (const std::vector<std::string>& v, const std::string& id) { return std::find (v.begin(), v.end(), id) != v.end(); };
    struct T { const char* q; const char* want; int within; } tests[] = {
        { "reverb", "reverb", 1 }, { "revreb", "reverb", 3 }, { "arpegiator", "arpeggiator", 1 }, { "wavtable", "wavetable", 3 },
        { "lfo", "lfo", 3 }, { "space", "reverb", 6 }, { "autotune", "pitch_follower", 5 }, { "guitar", "pitch_follower", 8 },
        { "vocal", "vocoder", 6 }, { "chrod", "chord", 3 }, { "tuner", "tuner", 1 }, { "strum", "strum", 1 } };
    for (auto& tc : tests)
    {
        const auto r = top (tc.q, tc.within);
        std::printf ("        %-12s ->", tc.q); for (auto& id : r) std::printf (" %s", id.c_str()); std::printf ("\n");
        CHECK (has (r, tc.want), "'%s' finds %s in the top %d", tc.q, tc.want, tc.within);
    }
    CHECK (best ("xyzqw").empty(), "nonsense finds nothing");

    std::printf ("[port compatibility]\n");
    {
        auto F = [] (const char* id, SigType t, bool fromOut) { return compat::moduleFit (Registry::get().find (id)->spec, t, fromOut); };
        CHECK (F ("svf", SigType::Audio, true) >= 1.0f && F ("reverb", SigType::Audio, true) >= 1.0f, "audio out -> filter / reverb: native fit");
        { NodeSpec ms; ms.ins = { pin ("Rate", SigType::Mod) }; const float f = compat::moduleFit (ms, SigType::Audio, true);
          CHECK (f < 1.0f && f >= compat::kCompatible, "audio out -> a module with only a modulation input: useful (audio-rate mod), not native (%.2f)", f); }
        CHECK (F ("lfo", SigType::Mod, false) >= 1.0f && F ("adsr", SigType::Mod, false) >= 1.0f, "a modulation input is fed natively by LFO / envelope outputs");
        CHECK (F ("sine", SigType::Pitch, false) < compat::kCompatible, "an oscillator does not deliver Pitch");
        CHECK (F ("pitch_follower", SigType::Pitch, false) >= 1.0f, "Pitch Follower delivers Pitch");
        CHECK (compat::fit (SigType::Audio, SigType::Mod) >= compat::kCompatible && compat::fit (SigType::Gate, SigType::Audio) == 0.0f,
               "audio-rate modulation counts, a gate into an audio input does not");
        const auto& sv = Registry::get().find ("svf")->spec;
        const int bp = compat::bestPort (sv, SigType::Audio, true);
        CHECK (bp >= 0 && sv.ins[(size_t) bp].type == SigType::Audio, "a new audio cable lands on the filter's audio input (%s)", bp >= 0 ? sv.ins[(size_t) bp].name.c_str() : "-");
        int fitting = 0, total = 0; for (auto& t : Registry::get().all()) { if (t->spec.hidden) continue; ++total; fitting += compat::moduleFit (t->spec, SigType::Gate, true) >= compat::kCompatible; }
        CHECK (fitting > 3 && fitting < total / 2, "a Gate cable narrows the list to %d of %d modules", fitting, total);
    }
    std::printf (fails ? "%d FAILED\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
