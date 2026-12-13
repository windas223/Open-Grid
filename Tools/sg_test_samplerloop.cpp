// v29.20 sampler loop fixes: a full-sample forward loop keeps the sample's exact length every pass (no lost
// crossfade time -> stays in sync with a metronome), the first and the last part are not faded away; the preview
// sync reports every loop start at the right sample
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
int main()
{
    const float SR = 48000;
    // 2 s sample at 48 kHz: a short click every 0.5 s (beats), the last beat louder, a steady tone under it all
    std::vector<float> l ((size_t) (2 * SR)), r;
    for (size_t i = 0; i < l.size(); ++i) l[i] = 0.05f * (float) std::sin (2 * M_PI * 220 * i / SR);
    for (int b = 0; b < 4; ++b) for (int k = 0; k < 96; ++k) l[(size_t) (b * 24000 + k)] += (b == 3 ? 0.9f : 0.6f) * (float) std::exp (-k / 20.0) * (k % 2 ? 1 : -1);
    r = l;
    for (int warpMode : { 0, 1 })
    {
        Engine e (1); e.prepare (SR, 256); Patch p;
        auto* n = p.add ("sampler", 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
        auto* sm = dynamic_cast<SamplerNode*> (n->node.get());
        sm->setSample (l, r, SR, "clicks");
        sm->setParam (SamplerNode::pLoop, 1); sm->setParam (SamplerNode::pLoopStart, 0); sm->setParam (SamplerNode::pLoopEnd, 1);
        sm->setParam (SamplerNode::pXfade, 0.05f); sm->setParam (SamplerNode::pRoot, 60); sm->setParam (SamplerNode::pAttack, 0.0f);
        if (warpMode) { sm->setParam (SamplerNode::pWarp, 1); sm->setParam (SamplerNode::pBpm, 120); }
        sm->requestAnalysis(); sm->collectGarbage(); sm->waitForAnalysis (120000);      // (the beat grid drives the click)
        for (int k = 0; k < 4; ++k) sm->collectGarbage();
        GranularNode::previewSolo.store (sm);
        e.rebuild (p);
        std::vector<float> L (256), R (256), Z (256, 0.0f), y; float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() };
        uint32_t seen = SamplerNode::previewSync.load(); std::vector<int64_t> syncs;
        uint32_t bseen = SamplerNode::previewBeatCount.load(); std::vector<int64_t> beats;
        for (int b = 0; b < (int) (7.0 * SR / 256); ++b)
        {
            MidiEv ev { 0, 0x90, 60, 100 };
            e.process (oo, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), L.begin(), L.end());
            const uint32_t ps = SamplerNode::previewSync.load(); if (ps != seen) { seen = ps; syncs.push_back (SamplerNode::previewSyncAt.load()); }
            for (const uint32_t bc = SamplerNode::previewBeatCount.load(); bseen != bc; ++bseen) beats.push_back (SamplerNode::previewBeatAt[bseen % SamplerNode::kBeatRing].load());
        }
        GranularNode::previewSolo.store (nullptr);
        // click times: peaks above 0.3 separated by > 0.2 s
        std::vector<double> clicks;
        for (size_t i = 0; i < y.size(); ++i) if (std::abs (y[i]) > 0.3f && (clicks.empty() || i / (double) SR - clicks.back() > 0.2)) clicks.push_back (i / (double) SR);
        double maxErr = 0; for (size_t k = 0; k < clicks.size(); ++k) maxErr = std::max (maxErr, std::abs (clicks[k] - (clicks[0] + 0.5 * k)));
        // level of the first and the last 30 ms of each pass (the tone), relative to the middle
        auto rmsAt = [&] (double t0, double t1) { double s = 0; int n2 = 0; for (size_t i = (size_t) (t0 * SR); i < (size_t) (t1 * SR); ++i) { s += y[i] * y[i]; ++n2; } return std::sqrt (s / std::max (1, n2)); };
        const double mid = rmsAt (2.6, 2.9), tail = rmsAt (3.97, 3.998), head = rmsAt (4.1, 4.4);
        std::printf ("%s: %zu clicks, max drift from a 0.5 s grid %.2f ms over 7 s; pass end level %.1f dB, after the first beat %.1f dB re middle; loop syncs %zu",
                     warpMode ? "Warp" : "Repitch", clicks.size(), 1000 * maxErr, 20 * std::log10 (tail / mid), 20 * std::log10 (head / mid), syncs.size());
        for (auto t : syncs) std::printf (" %.3f", t / (double) SR); std::printf (" s\n");
        check (clicks.size() >= 13 && maxErr < 0.003, "loop passes keep the exact sample length (beats stay on the grid)");
        check (std::abs (20 * std::log10 (tail / mid)) < 3.0, "the last part of every pass is not faded away");
        bool syncOk = syncs.size() >= 4; for (size_t k = 1; k < syncs.size(); ++k) syncOk &= std::abs ((syncs[k] - syncs[k - 1]) / (double) SR - 2.0) < 0.003;
        check (syncOk, "the preview reports every loop start, 2.000 s apart (metronome restarts there)");
        // v29.25: the reported beats sit on the audible clicks (within 3 ms), through every loop pass
        double worst = 0; int matched = 0;
        for (auto b : beats) { double best = 1e9; for (double c : clicks) best = std::min (best, std::abs (b / (double) SR - c)); if (best < 0.02) { ++matched; worst = std::max (worst, best); } }
        std::printf ("  reported beats %zu, on a click %d, worst offset %.2f ms\n", beats.size(), matched, worst * 1000);
        check (beats.size() >= 13 && matched >= (int) beats.size() - 1 && worst < 0.003, "the metronome beats follow the audio through the loop");
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
