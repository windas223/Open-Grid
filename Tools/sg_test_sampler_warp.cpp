// =============================================================================
//  Spectra Grid - Sampler WARP through the engine: background analysis, BPM,
//  host-tempo sync with beats on the host grid, pitch without time change,
//  1:1 transparency, loop playback, voice handling.
// =============================================================================
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
#include <chrono>

using namespace sg;
static int fails = 0;
static void check (bool ok, const char* what) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what); if (! ok) ++fails; }
static const double PI = 3.14159265358979323846;

static void drumLoop (double bpm, double beats, float sr, std::vector<float>& l, std::vector<float>& r)
{
    const double T = 60.0 / bpm * sr;
    const int len = (int) std::lround (beats * T);
    l.assign ((size_t) len, 0.0f); r.assign ((size_t) len, 0.0f);
    std::mt19937 rng (5); std::normal_distribution<float> nd (0.0f, 1.0f);
    for (int q = 0; q < (int) (beats * 2); ++q)
    {
        const int i0 = (int) std::lround (q * T / 2.0);
        const bool beat = q % 2 == 0;
        for (int i = 0; i < (int) (0.2 * sr) && i0 + i < len; ++i)
        {
            const double t = i / (double) sr;
            float v = 0;
            if (beat && (q / 2) % 2 == 0) v += (float) (0.8 * std::sin (2 * PI * (50 * t + 3 * (1 - std::exp (-t * 30)))) * std::exp (-t * 9));
            if (beat && (q / 2) % 2 == 1) v += nd (rng) * 0.3f * (float) std::exp (-t * 25);
            v += nd (rng) * 0.08f * (float) std::exp (-t * 90);
            l[(size_t) (i0 + i)] += v; r[(size_t) (i0 + i)] += v * 0.95f;
        }
    }
}

int main()
{
    std::printf ("=== Sampler WARP (engine) ===\n");
    const float sr = 48000.0f;
    std::vector<float> L, R;
    drumLoop (100.0, 8, sr, L, R);
    const int srcLen = (int) L.size();

    Engine e; e.prepare (sr, 256);
    Patch p;
    auto* sm = p.add ("sampler", 0, 0); auto* out = p.add ("audio_out", 200, 0);
    p.connect (sm->id, 0, out->id, 0);
    auto* node = dynamic_cast<SamplerNode*> (sm->node.get());
    node->setSample (L, R, sr, "loop100");
    node->setParam (SamplerNode::pRoot, 60.0f);
    node->setParam (SamplerNode::pRelease, 5.0f);
    node->setParam (SamplerNode::pAttack, 0.1f);
    node->setParam (SamplerNode::pWarp, 1.0f);
    node->setParam (SamplerNode::pVel, 0.0f);                 // level independent of velocity (compare with the file)
    e.rebuild (p);

    const auto t0 = std::chrono::steady_clock::now();
    const bool ready = node->waitForAnalysis (20000);
    const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
    const auto* info = node->uiWarp();
    std::printf ("  analysis ready after %.0f ms (background thread): %.3f BPM, %d beats, %d partial tracks\n", ms, info ? info->beat.bpm : 0.0, info ? info->beat.beatsInSample : 0, info ? info->tracks : 0);
    check (ready && info != nullptr && std::abs (info->beat.bpm - 100.0) < 1e-3, "the sampler detects 100 BPM on its own (sample-accurate)");

    auto render = [&] (int blocks, int note, double hostBpm, std::vector<float>& yl)
    {
        e.bpm.store (hostBpm);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv on { 0, 0x90, (uint8_t) note, 100 };
        yl.clear();
        for (int b = 0; b < blocks; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); yl.insert (yl.end(), l.begin(), l.end()); }
        MidiEv off { 0, 0x80, (uint8_t) note, 0 };
        for (int b = 0; b < 20; ++b) e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &off : nullptr, b == 0 ? 1 : 0);
        for (int k = 0; k < 4; ++k) node->collectGarbage();
    };
    auto onsetNear = [&] (const std::vector<float>& y, double c, int win)
    {
        // the attack: steepest rise of the level (1 ms windows), searched around c
        double best = -1; int at = -1;
        for (int i = std::max (48, (int) c - win); i < std::min ((int) y.size() - 48, (int) c + win); ++i)
        {
            double e1 = 0, e0 = 0;
            for (int j = 0; j < 48; ++j) { e1 += std::abs (y[(size_t) (i + j)]); e0 += std::abs (y[(size_t) (i - 48 + j)]); }
            const double r = (e1 + 1e-5) / (e0 + 1e-5);
            if (r > best) { best = r; at = i; }
        }
        // refine: first sample above 5 % of the next 2 ms peak
        if (at < 0) return -1.0;
        float pk = 0; for (int i = at; i < std::min ((int) y.size(), at + 96); ++i) pk = std::max (pk, std::abs (y[(size_t) i]));
        for (int i = at - 48; i < at + 48; ++i) if (i >= 0 && std::abs (y[(size_t) i]) > 0.05f * pk) return (double) i;
        return (double) at;
    };
    std::vector<float> y;
    // 1. Warp at 1:1 (root note, speed 1) plays exactly what the classic sampler plays (the file, read by the sinc)
    render (srcLen / 256 - 2, 60, 120.0, y);
    {
        node->setParam (SamplerNode::pWarp, 0.0f); node->snapSmoothing();
        std::vector<float> y0; render (srcLen / 256 - 2, 60, 120.0, y0);
        float mw = 0; for (size_t i = 0; i < y0.size(); ++i) mw = std::max (mw, std::abs (y0[i] - y[i]));
        std::printf ("  root note, speed 1: Warp vs the classic sampler, max difference %.2g\n", mw);
        check (mw < 1e-5f, "Warp at 1:1 is transparent (identical to plain playback)");
        node->setParam (SamplerNode::pWarp, 1.0f); node->snapSmoothing();
    }
    // 2. Sync to a 128 BPM host: every beat of the loop lands on the host grid
    node->setParam (SamplerNode::pSync, 1.0f); node->snapSmoothing();
    const double hostBpm = 128.0;
    const int outLen = (int) (srcLen * 100.0 / hostBpm);
    render (outLen / 256 - 4, 60, hostBpm, y);
    double worst = 0;
    for (int b = 1; b < 7; ++b)
    {
        const double want = b * 60.0 / hostBpm * sr;
        const double got = onsetNear (y, want, 600);
        std::printf ("     beat %d: want %.1f got %.1f\n", b, want, got);
        worst = std::max (worst, std::abs (got - want));
    }
    std::printf ("  synced to %.0f BPM: worst beat offset %.1f samples, length %.3f s (loop %.3f s at 100 BPM)\n", hostBpm, worst, outLen / sr, srcLen / sr);
    check (worst <= 24, "synced loop: beats on the host grid (within 0.5 ms)");
    // 3. key tracking changes the pitch, not the time: an octave up keeps the beat positions
    node->setParam (SamplerNode::pSync, 0.0f); node->snapSmoothing();
    render (srcLen / 256 - 2, 72, 120.0, y);
    double w2 = 0;
    for (int b = 1; b < 7; ++b) { const double want = b * 60.0 / 100.0 * sr; const double got = onsetNear (y, want, 600); std::printf ("     beat %d: want %.1f got %.1f\n", b, want, got); w2 = std::max (w2, std::abs (got - want)); }
    std::printf ("  one octave up: worst beat offset %.1f samples\n", w2);
    check (w2 <= 24, "pitch changes without changing the timing");
    // 4. speed 0.5 doubles the length, beats at twice the distance
    node->setParam (SamplerNode::pSpeed, 0.5f); node->snapSmoothing();
    render (2 * srcLen / 256 - 4, 60, 120.0, y);
    double w3 = 0;
    for (int b = 1; b < 7; ++b) { const double want = 2.0 * b * 60.0 / 100.0 * sr; const double got = onsetNear (y, want, 900); std::printf ("     beat %d: want %.1f got %.1f\n", b, want, got); w3 = std::max (w3, std::abs (got - want)); }
    std::printf ("  half speed: worst beat offset %.1f samples\n", w3);
    check (w3 <= 48, "half speed: beats at twice the distance (within 1 ms)");
    // 5. loop forward while held, on a sustained sound: no gaps, no clicks at the wrap
    {
        std::vector<float> P1 ((size_t) srcLen), P2 ((size_t) srcLen);
        for (int i = 0; i < srcLen; ++i) { const double tt = i / (double) sr; double v = 0; for (int k = 1; k <= 6; ++k) v += 0.12 / k * std::sin (2 * PI * 196.0 * k * tt + k); P1[(size_t) i] = (float) v; P2[(size_t) i] = (float) (v * 0.9); }
        node->setSample (P1, P2, sr, "pad"); node->waitForAnalysis (20000);
        node->setParam (SamplerNode::pSpeed, 0.8f);
        node->setParam (SamplerNode::pLoop, 1.0f); node->setParam (SamplerNode::pLoopStart, 0.2f); node->setParam (SamplerNode::pLoopEnd, 0.83f); node->setParam (SamplerNode::pXfade, 0.0f);
        node->snapSmoothing();
        render (3 * srcLen / 256, 60, 120.0, y);
        double minRms = 1e9, worstD3 = 0, refD3 = 0;
        for (size_t w = 4800; w + 4800 < y.size(); w += 4800) { double s2 = 0; for (size_t i = w; i < w + 4800; ++i) s2 += (double) y[i] * y[i]; minRms = std::min (minRms, std::sqrt (s2 / 4800)); }
        for (size_t i = 4800; i < y.size(); ++i) worstD3 = std::max (worstD3, (double) std::abs (y[i] - 3 * y[i - 1] + 3 * y[i - 2] - y[i - 3]));
        for (size_t i = 3; i < P1.size(); ++i) refD3 = std::max (refD3, (double) std::abs (P1[i] - 3 * P1[i - 1] + 3 * P1[i - 2] - P1[i - 3]));
        std::printf ("  pad looped at 0.8x for %.1f s (loop points 20 %% / 83 %%): quietest 100 ms rms %.4f, worst 3rd difference %.5f (pad itself %.5f)\n", y.size() / sr, minRms, worstD3, refD3);
        check (minRms > 0.05 && worstD3 < refD3 * 1.6, "the loop keeps playing, the wraps are seamless");
        node->setParam (SamplerNode::pLoop, 0.0f); node->setParam (SamplerNode::pLoopStart, 0.0f); node->setParam (SamplerNode::pLoopEnd, 1.0f);
    }
    // Both Warp modes use the common rate and one-shot end fade.
    {
        std::vector<float> signal (size_t (sr) / 2);
        for (size_t i = 0; i < signal.size(); ++i)
            signal[i] = float (0.25 * std::sin (2.0 * PI * 173.0 * i / sr));
        node->setSample (signal, signal, sr, "fast sync probe");
        node->waitForAnalysis (20000);
        node->setParam (SamplerNode::pSync, 1.0f);
        node->setParam (SamplerNode::pBpm, 40.0f);
        node->setParam (SamplerNode::pSpeed, 16.0f);
        for (const int mode : { 1, 2 })
        {
            node->setParam (SamplerNode::pWarp, float (mode));
            node->snapSmoothing();
            render (24, 60, 300.0, y);
            bool finite = true;
            float peak = 0, lastSound = 0;
            for (float sample : y)
            {
                finite &= std::isfinite (sample);
                peak = std::max (peak, std::abs (sample));
                if (std::abs (sample) > 1e-5f) lastSound = std::abs (sample);
            }
            check (finite && peak > 0.001f && lastSound < 0.02f,
                   "extreme BPM sync in Spectral and Granular ends near zero without a hard cut");
        }
        node->setParam (SamplerNode::pWarp, 1.0f);
        node->setParam (SamplerNode::pSync, 0.0f);
        node->setParam (SamplerNode::pBpm, 0.0f);
    }
    // 6. a new sample re-analyses
    std::vector<float> L2, R2; drumLoop (140.0, 8, sr, L2, R2);
    node->setSample (L2, R2, sr, "loop140");
    node->waitForAnalysis (20000);
    std::printf ("  new sample: %.3f BPM\n", node->detectedBpm());
    check (std::abs (node->detectedBpm() - 140.0) < 1e-3, "loading another sample re-detects the tempo");
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails;
}
