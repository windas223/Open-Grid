// v29.21 swing / groove detector: straight and swung loops (8ths, 16ths, different amounts), groove template,
// straighten / re-swing through warp markers, rendered and re-measured
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
// a drum loop: kick on beats, hats on every (swung) 8th or 16th, snare on 2 and 4 (laid back by 'snareLate' 16ths)
static std::vector<float> loop (double bpm, int sub, double swing, double snareLate, int bars = 4)
{
    const double beat = 60.0 / bpm * SR;
    std::vector<float> y ((size_t) (bars * 4 * beat) + 1, 0.0f);
    uint32_t rng = 1;
    auto hit = [&] (double at, int type)
    {
        for (int k = 0; k < (type == 0 ? 6000 : 2400); ++k)
        {
            const size_t i = (size_t) at + (size_t) k; if (i >= y.size()) break;
            rng = rng * 1664525u + 1013904223u; const float n = (float) (rng >> 8) / 8388608.0f - 1.0f;
            const double t = k / (double) SR;
            y[i] += type == 0 ? (float) (0.9 * std::exp (-t * 25) * std::sin (2 * M_PI * (55 + 80 * std::exp (-t * 40)) * t))
                  : type == 1 ? 0.25f * n * (float) std::exp (-t * 120) : 0.5f * n * (float) std::exp (-t * 30);
        }
    };
    for (int b = 0; b < bars * 4; ++b)
    {
        if (b % 2 == 0) hit (b * beat, 0);                                  // kick on 1 and 3, snare (alone) on 2 and 4
        else hit ((b + snareLate / 4.0) * beat, 2);
        // hats (none on the snare's beat itself: it would merge with the snare into one onset)
        if (sub == 8) { if (b % 2 == 0) hit (b * beat + 100, 1); hit ((b + swing) * beat, 1); }
        else for (int h = 0; h < 2; ++h) { if (h || b % 2 == 0) hit ((b + 0.5 * h) * beat + 100, 1); hit ((b + 0.5 * h + 0.5 * swing) * beat, 1); }
    }
    return y;
}
static SamplerNode* load (Patch& p, const std::vector<float>& y, int& id)
{
    auto* n = p.add ("sampler", 0, 0); id = n->id;
    auto* sm = dynamic_cast<SamplerNode*> (n->node.get());
    sm->setSample (y, y, SR, "loop");
    sm->requestAnalysis(); sm->collectGarbage(); sm->waitForAnalysis (180000);
    for (int k = 0; k < 4; ++k) sm->collectGarbage();
    return sm;
}
int main()
{
    struct Case { int sub; double swing; const char* name; };
    for (Case c : { Case { 8, 0.5, "straight 8ths" }, Case { 8, 0.62, "8ths, 62 % swing" }, Case { 8, 0.667, "8ths, triplet swing (66.7 %)" },
                    Case { 16, 0.5, "straight 16ths" }, Case { 16, 0.6, "16ths, 60 % swing" } })
    {
        Patch p; int id; auto* sm = load (p, loop (100, c.sub, c.swing, 0.2), id);
        const auto* wi = sm->uiWarp();
        if (wi == nullptr) { check (false, "analysis"); continue; }
        const auto& g = wi->groove;
        if (getenv ("SG_DBG") && c.sub == 16 && c.swing > 0.5) { std::printf ("period %.1f first %.1f steady %d nb %zu: ", wi->beat.period, wi->beat.firstBeat, (int) wi->beat.steadyTempo, wi->beat.beats.size()); for (double o : wi->onsets) std::printf ("%.3f ", groove::beatPos (wi->beat, o)); std::printf ("\n"); }
        std::printf ("%-30s: detected %s, %d ths, swing %.1f %%, confidence %.2f, %d hits, BPM %.1f; snare slot offset %.2f / %.2f (16ths, slots 5 / 9)\n",
                     c.name, g.ok ? "ok" : "none", g.subdivision, g.percent(), g.confidence, g.hits, wi->beat.bpm, g.slotOffset[4], g.slotOffset[8]);
        char m[160];
        std::snprintf (m, sizeof m, "%s: subdivision and swing within 2 %%", c.name);
        const bool doubled = c.sub == 16 && g.subdivision == 8 && std::abs (wi->beat.bpm - 200.0) < 2.0;     // 16ths at double tempo = 8ths
        check (g.ok && (c.swing == 0.5 || g.subdivision == c.sub || doubled) && std::abs (g.swing - c.swing) < 0.02, m);
        std::snprintf (m, sizeof m, "%s: the laid-back snare (+0.2 16th) shows in the groove template", c.name);
        const int s4 = std::abs (wi->beat.bpm - 200.0) < 2.0 ? 8 : 4;     // (double-tempo grid: the snare sits in slot 8)
        check (std::abs (g.slotOffset[(size_t) s4] - (s4 == 8 ? 0.4f : 0.2f)) < 0.08f, m);
    }
    {   // v29.22 rhythm content: triplets, 32nds, dotted rhythms; where the auto warp markers would go
        struct R { const char* name; std::vector<double> hits; int expect; };   // hits per beat (fractions), expect: 1 triplets, 2 32nds, 3 dotted
        for (R c : { R { "8th triplets", { 0.0, 1.0 / 3, 2.0 / 3 }, 1 }, R { "16th triplets", { 0.0, 1.0 / 6, 2.0 / 6, 0.5, 4.0 / 6, 5.0 / 6 }, 1 },
                     R { "32nd rolls", { 0.0, 0.5 }, 2 } })
        {
            const double beat = 60.0 / 100.0 * SR; std::vector<float> y ((size_t) (16 * beat) + 1);
            uint32_t rng = 3;
            for (int b = 0; b < 16; ++b) for (double f0 : (c.expect == 2 && b % 4 == 3 ? std::vector<double> { 0.0, 0.5, 0.625, 0.75, 0.875 } : c.hits))   // 32nd roll on beat 4
            {
                const double f = f0;
                const double at = (b + f) * beat; const bool acc = f == 0.0;
                for (int k = 0; k < 1500; ++k) { const size_t i = (size_t) at + (size_t) k; if (i >= y.size()) break; rng = rng * 1664525u + 1013904223u;
                    y[i] += (acc ? 0.7f : 0.35f) * ((float) (rng >> 8) / 8388608.0f - 1.0f) * (float) std::exp (-k / 150.0); }
            }
            Patch p; int id; auto* sm = load (p, y, id);
            const auto* wi = sm->uiWarp(); const auto& g = wi->groove;
            // markers: every hit snapped to its class point - how far from the true hit times?
            double worst = 0; int snapped = 0;
            for (double o : wi->onsets) { const auto sn = groove::snap (wi->beat, g, o); if (sn.ok) { ++snapped; worst = std::max (worst, std::abs (sn.time - o) / SR * 1000.0); } }
            std::printf ("%-14s: BPM %.1f, '%s'; beat %d 8th %d 16th %d 8T %d 16T %d 32nd %d none %d; %d/%zu hits on the grid, worst marker move %.1f ms\n",
                         c.name, wi->beat.bpm, g.describe().c_str(), g.onBeat, g.eighths, g.sixteenths, g.triplets8, g.triplets16, g.thirtySeconds, g.unmatched, snapped, wi->onsets.size(), worst);
            char m[120];
            std::snprintf (m, sizeof m, "%s detected", c.name);
            check (c.expect == 1 ? g.hasTriplets() : g.has32nds(), m);
            std::snprintf (m, sizeof m, "%s: every hit gets a grid place, markers move < 3 ms", c.name);
            check (snapped >= (int) wi->onsets.size() - 1 && worst < 3.0, m);
        }
        // dotted: dotted-8th + 16th pairs (75 % swing) and a dotted-quarter pattern
        {
            Patch p; int id; auto* sm = load (p, loop (100, 8, 0.75, 0.0), id);
            const auto& g = sm->uiWarp()->groove;
            std::printf ("dotted 8ths   : '%s' (swing %.1f %%) 8T %d 16T %d\n", g.describe().c_str(), g.percent(), g.triplets8, g.triplets16);
            check (g.dotted && std::abs (g.swing - 0.75) < 0.02, "dotted 8th + 16th pairs detected");
        }
        {
            const double beat = 60.0 / 100.0 * SR; std::vector<float> y ((size_t) (16 * beat) + 1); uint32_t rng = 5;
            for (int bar = 0; bar < 4; ++bar) for (double f : { 0.0, 1.5, 3.0 })      // dotted quarter, dotted quarter, quarter (3+3+2 eighths)
            {
                const double at = (bar * 4 + f) * beat;
                for (int k = 0; k < 4000; ++k) { const size_t i = (size_t) at + (size_t) k; if (i >= y.size()) break; rng = rng * 1664525u + 1013904223u;
                    y[i] += 0.6f * ((float) (rng >> 8) / 8388608.0f - 1.0f) * (float) std::exp (-k / 300.0) + 0.5f * (float) std::sin (2 * M_PI * 60 * k / SR) * (float) std::exp (-k / 1500.0); }
                const double h = (bar * 4 + f + 0.5) * beat;          // light 8th fills keep a beat for the tracker
                for (int k = 0; k < 800; ++k) { const size_t i = (size_t) h + (size_t) k; if (i >= y.size()) break; rng = rng * 1664525u + 1013904223u; y[i] += 0.12f * ((float) (rng >> 8) / 8388608.0f - 1.0f) * (float) std::exp (-k / 80.0); }
            }
            Patch p; int id; auto* sm = load (p, y, id);
            const auto* wi = sm->uiWarp(); const auto& g = wi->groove;
            std::printf ("3-3-2 dotted  : BPM %.1f '%s', dotted gaps %d of %d\n", wi->beat.bpm, g.describe().c_str(), g.dottedIoi, g.iois);
            check (g.dotted, "dotted-quarter rhythm (3-3-2) detected");
        }
    }
    {   // straighten a 66.7 % swing loop through warp markers, render, detect again
        Patch p; int id; auto* sm = load (p, loop (100, 8, 0.667, 0.0), id);
        sm->setParam (SamplerNode::pWarp, 1); sm->setParam (SamplerNode::pRoot, 60);
        const bool ok = sm->applyGroove (0.5, false);
        for (int k = 0; k < 4; ++k) sm->collectGarbage();
        const int o = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, o, 0);
        Engine e (1); e.prepare (SR, 256); e.rebuild (p);
        std::vector<float> L (256), R (256), Z (256, 0.0f), y; float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() };
        for (int b = 0; b < (int) (9.6 * SR / 256); ++b) { MidiEv ev { 0, 0x90, 60, 100 }; e.process (oo, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), L.begin(), L.end()); }
        if (getenv ("SG_DBG")) { for (size_t i = 0; i < y.size(); i += 1200) { double e = 0; for (int j = 0; j < 1200 && i + j < y.size(); ++j) e += y[i + j] * y[i + j]; std::printf ("%.3f:%.0f ", i / SR, 10 * std::log10 (e + 1e-9)); } std::printf ("\n"); }
        Patch p2; int id2; auto* s2 = load (p2, y, id2);
        const auto& g2 = s2->uiWarp()->groove;
        std::printf ("straightened (applyGroove 0.5): %zu markers; re-detected swing %.1f %% (confidence %.2f)\n", sm->uiWarpMarkers().size(), g2.percent(), g2.confidence);
        check (ok && g2.ok && std::abs (g2.swing - 0.5) < 0.025, "Straighten: the rendered loop measures straight");
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
