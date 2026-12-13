// v29.26 Sampler One Shot (Spectral): a decaying one-shot becomes a playable instrument - sustains while held,
// pitched per key (formants kept), attack intact, tail after release
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
#include <chrono>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
static double rmsAt (const std::vector<float>& y, double t0, double t1) { double s = 0; int n = 0; for (size_t i = (size_t) (t0 * SR); i < (size_t) (t1 * SR) && i < y.size(); ++i) { s += y[i] * y[i]; ++n; } return std::sqrt (s / std::max (1, n)); }
static double f0At (const std::vector<float>& y, double t0)
{
    const int N = 16384; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = y[(size_t) (t0 * SR) + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
    int pk = 10; for (int k = 10; k < (int) (1000.0 * N / SR); ++k) if (std::abs (b[(size_t) k]) > std::abs (b[(size_t) pk])) pk = k;
    return pk * SR / N;
}
int main()
{
    // a plucked tone: 220 Hz, 8 harmonics, decaying (time constant 0.35 s), with a noisy 5 ms attack
    std::vector<float> x ((size_t) (1.6 * SR));
    uint32_t rng = 7;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = i / (double) SR; double v = 0;
        for (int k = 1; k <= 8; ++k) v += std::sin (2 * M_PI * 220 * k * t) / k * std::exp (-t * k / 0.35);
        rng = rng * 1664525u + 1013904223u; if (t < 0.005) v += 0.6 * ((rng >> 8) / 8388608.0 - 1.0);
        x[i] = (float) (0.5 * v);
    }
    auto play = [&] (int mode, int note, double holdS, double totalS)
    {
        Engine e (1); e.prepare (SR, 256); Patch p;
        auto* n = p.add ("sampler", 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
        auto* sm = dynamic_cast<SamplerNode*> (n->node.get());
        sm->setSample (x, x, SR, "pluck"); sm->requestAnalysis(); sm->collectGarbage(); sm->waitForAnalysis (120000); for (int k = 0; k < 4; ++k) sm->collectGarbage();
        sm->setParam (SamplerNode::pWarp, (float) mode); sm->setParam (SamplerNode::pRoot, 57); sm->setParam (SamplerNode::pRelease, 3000);
        e.rebuild (p);
        std::vector<float> L (256), R (256), Z (256, 0.0f), y; float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() };
        const int offB = (int) (holdS * SR / 256);
        for (int b = 0; b < (int) (totalS * SR / 256); ++b)
        {
            MidiEv on { 0, 0x90, (uint8_t) note, 100 }, off { 0, 0x80, (uint8_t) note, 0 };
            const MidiEv* ev = b == 0 ? &on : b == offB ? &off : nullptr;
            e.process (oo, 2, in, 2, in, 2, 256, ev, ev ? 1 : 0); y.insert (y.end(), L.begin(), L.end());
        }
        return y;
    };
    auto st = play (1, 57, 4.0, 4.5), os = play (3, 57, 4.0, 5.5), hi = play (3, 64, 3.0, 3.2);
    const double a0 = rmsAt (os, 0.01, 0.05);
    std::printf ("held 4 s at the root: level at 2.5 .. 3.5 s  Stretch %.4f, One Shot %.4f (attack %.4f)\n", rmsAt (st, 2.5, 3.5), rmsAt (os, 2.5, 3.5), a0);
    check (rmsAt (os, 2.5, 3.5) > 0.1 * a0 && rmsAt (os, 2.5, 3.5) > 20 * rmsAt (st, 2.5, 3.5), "One Shot sustains while the key is held (the plain sample has died away)");
    {   // the hold is steady: 100 ms levels from 1.0 to 3.8 s stay within 3 dB
        double mn = 1e9, mx = 0; for (double t = 1.0; t < 3.8; t += 0.1) { const double r = rmsAt (os, t, t + 0.1); mn = std::min (mn, r); mx = std::max (mx, r); }
        std::printf ("hold steadiness 1.0 .. 3.8 s: level range %.2f dB\n", 20 * std::log10 (mx / mn));
        check (20 * std::log10 (mx / mn) < 3.0, "the sustained part is steady (no pumping / flutter)");
    }
    {   // the handover player -> resynthesis is smooth: 20 ms levels around the hold entry never jump more than 3 dB
        double worst = 0, prev = rmsAt (os, 0.10, 0.12);
        for (double t = 0.12; t < 1.2; t += 0.02) { const double r = rmsAt (os, t, t + 0.02); worst = std::max (worst, std::abs (20 * std::log10 ((r + 1e-9) / (prev + 1e-9)))); prev = r; }
        std::printf ("largest 20 ms level step 0.1 .. 1.2 s: %.2f dB\n", worst);
        check (worst < 3.0, "no level jump at the hold handover");
    }
    // attack: the first 40 ms follow the original
    double num = 0, d1 = 0, d2 = 0; int lag = 0, bestLag = 0; double best = -1;
    for (lag = 0; lag < 400; ++lag) { num = d1 = d2 = 0; for (int i = 0; i < (int) (0.04 * SR); ++i) { num += x[(size_t) i] * os[(size_t) (i + lag)]; d1 += x[(size_t) i] * x[(size_t) i]; d2 += os[(size_t) (i + lag)] * os[(size_t) (i + lag)]; } const double c = num / std::sqrt (d1 * d2 + 1e-20); if (c > best) { best = c; bestLag = lag; } }
    std::printf ("attack (first 40 ms) correlation with the original %.3f (lag %d samples)\n", best, bestLag);
    check (best > 0.8, "the attack is kept (played 1:1)");
    std::printf ("release at 4 s: level 4.1 .. 4.4 s %.4f, 5.0 .. 5.4 s %.4f\n", rmsAt (os, 4.1, 4.4), rmsAt (os, 5.0, 5.4));
    check (rmsAt (os, 5.0, 5.4) < 0.5 * rmsAt (os, 4.1, 4.4), "after release the tail runs on and decays");
    const double fr = f0At (hi, 1.5), fr0 = f0At (os, 1.5);
    std::printf ("pitch while held: root %.1f Hz, +7 semitones %.1f Hz (ratio %.3f, expected 1.498)\n", fr0, fr, fr / fr0);
    check (std::abs (fr / fr0 - 1.4983) < 0.02, "each key plays the sample at its pitch");
    {   // CPU: 8 voices held in the hybrid hold
        auto t0 = std::chrono::steady_clock::now(); auto y = play (3, 60, 2.0, 2.0); (void) y;
        const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("one voice, 2 s of audio: %.3f s of CPU (%.1f %% of one core, analysis included)\n", sec, 100 * sec / 2.0);
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
