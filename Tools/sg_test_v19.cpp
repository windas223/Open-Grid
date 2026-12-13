// v19 tests: 1024 macros, Linear Phase EQ, Swing, Allpass Delay, display rings
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)
static std::vector<float> render (Engine& e, int blocks, const std::vector<float>& x)
{
    std::vector<float> y, l (256), r (256), a (256);
    float* o[2] { l.data(), r.data() };
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < 256; ++i) a[(size_t) i] = x.empty() ? 0.0f : x[(size_t) (b * 256 + i) % x.size()];
        const float* in[2] { a.data(), a.data() };
        e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        y.insert (y.end(), l.begin(), l.end());
    }
    return y;
}
static std::vector<float> tone (float f, float a, int n) { std::vector<float> x ((size_t) n); for (int i = 0; i < n; ++i) x[(size_t) i] = a * std::sin (2.0f * kPi * f * i / SR); return x; }
static float ampAt (const std::vector<float>& x, float f, int from, int to)
{
    double c = 0, s = 0;
    for (int i = from; i < to; ++i) { c += x[(size_t) i] * std::cos (2.0 * M_PI * f * i / SR); s += x[(size_t) i] * std::sin (2.0 * M_PI * f * i / SR); }
    return (float) (2.0 * std::sqrt (c * c + s * s) / (to - from));
}
static double phaseAt (const std::vector<float>& x, float f, int from, int to)
{
    double c = 0, s = 0;
    for (int i = from; i < to; ++i) { c += x[(size_t) i] * std::cos (2.0 * M_PI * f * i / SR); s += x[(size_t) i] * std::sin (2.0 * M_PI * f * i / SR); }
    return std::atan2 (c, s);
}

int main()
{
    std::printf ("[macros]\n");
    {
        Engine e; e.prepare (SR, 256); Patch p;
        const int k = p.add ("constant", 0, 0)->id, sv = p.add ("svf", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.connect (k, 0, sv, 0); p.connect (sv, 0, out, 0);
        p.macroMaps.push_back ({ 999, sv, 0, 0.0f, 1.0f });
        p.macroMaps.push_back ({ 999, sv, 1, 0.0f, 1.0f });
        e.rebuild (p);
        e.macros[999].store (1.0f);
        render (e, 2, {});
        CHECK (kNumMacros == 1024 && std::abs (p.find (sv)->node->p (0) - 136.0f) < 0.01f && std::abs (p.find (sv)->node->p (1) - 1.0f) < 1e-4f,
               "macro 1000 of %d drives two targets (cutoff %.1f, resonance %.2f)", kNumMacros, p.find (sv)->node->p (0), p.find (sv)->node->p (1));
    }

    std::printf ("[Linear Phase EQ]\n");
    {
        Engine e; e.prepare (SR, 256); Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, eq = p.add ("lp_eq", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.connect (a, 0, eq, 0); p.connect (eq, 0, out, 0);
        e.rebuild (p);
        const int N = 4096;
        CHECK (e.pathLatency () == N, "latency %d (FFT 4096)", e.pathLatency());
        std::vector<float> x (256 * 120); for (size_t i = 0; i < x.size(); ++i) x[i] = 0.3f * std::sin (0.031f * i) + 0.2f * std::sin (0.41f * i + 1.0f) + 0.1f * std::sin (1.9f * i);
        auto y = render (e, 120, x);
        double err = 0, ref = 0;
        for (int i = 3 * N; i < (int) y.size(); ++i) { const double d = y[(size_t) i] - x[(size_t) (i - N)]; err += d * d; ref += x[(size_t) i] * x[(size_t) i]; }
        CHECK (err < 1e-3 * ref, "flat: output = input delayed by N (error %.2e)", err / ref);
        auto* n = p.find (eq)->node.get();
        n->setParam (5, 1000.0f); n->setParam (6, 12.0f); n->setParam (7, 1.0f);           // +12 dB at 1 kHz
        n->setParam (2, 3.0f); n->setParam (1, 100.0f);                                     // 48 dB low cut at 100 Hz
        std::vector<float> mix = tone (1000, 0.05f, 256 * 120), t2 = tone (3000, 0.1f, 256 * 120), t3 = tone (30, 0.2f, 256 * 120);
        for (size_t i = 0; i < mix.size(); ++i) mix[i] += t2[i] + t3[i];
        y = render (e, 120, mix);
        const float g1 = ampAt (y, 1000, 15000, 30000) / 0.05f, g3 = ampAt (y, 3000, 15000, 30000) / 0.1f, gl = ampAt (y, 30, 15000, 30000) / 0.2f;
        const float want1 = linearPhaseEqGain (*n, 1000, SR), want3 = linearPhaseEqGain (*n, 3000, SR);
        CHECK (std::abs (20 * std::log10 (g1) - 12.0f) < 0.3f, "peak +12 dB at 1 kHz: %.2f dB (curve %.2f dB)", 20 * std::log10 (g1), 20 * std::log10 (want1));
        CHECK (std::abs (g3 - want3) < 0.02f, "3 kHz follows the curve: x%.3f (curve x%.3f)", g3, want3);
        CHECK (gl < 0.003f, "48 dB low cut at 100 Hz removes 30 Hz (x%.5f)", gl);
        // linear phase: 1 kHz and 3 kHz are both delayed by exactly N (phase vs the input's phase)
        // the measured phase is absolute: a delay of N shows as -2 pi f N / sr, anything else is phase distortion
        const double d1 = std::remainder (phaseAt (y, 1000, 15000, 30000) - phaseAt (mix, 1000, 15000, 30000) + 2 * M_PI * 1000.0 * N / SR, 2 * M_PI);
        const double d3 = std::remainder (phaseAt (y, 3000, 15000, 30000) - phaseAt (mix, 3000, 15000, 30000) + 2 * M_PI * 3000.0 * N / SR, 2 * M_PI);
        CHECK (std::abs (d1) < 0.02 && std::abs (d3) < 0.02, "no phase shift beyond the constant delay (1 kHz %.4f rad, 3 kHz %.4f rad)", d1, d3);
    }

    std::printf ("[Swing]\n");
    {
        Engine e; e.prepare (SR, 256); Patch p;
        const int k = p.add ("constant", 0, 0)->id, gr = p.add ("gate_repeat", 100, 0)->id, sw = p.add ("swing", 200, 0)->id, out = p.add ("audio_out", 300, 0)->id;
        p.find (k)->node->setParam (0, 1.0f);
        p.find (gr)->node->setParam (0, 1.0f); p.find (gr)->node->setParam (1, 4.0f);       // tempo 1/16
        p.find (sw)->node->setParam (1, 0.5f);
        p.find (gr)->global = p.find (sw)->global = true;
        p.connect (k, 0, gr, 0); p.connect (gr, 0, sw, 0); p.connect (sw, 0, out, 0);
        e.rebuild (p);
        auto y = render (e, 600, {});
        std::vector<int> rises; for (size_t i = 1; i < y.size(); ++i) if (y[i] - y[i - 1] > 0.5f) rises.push_back ((int) i);
        const double step = 0.25 * 60.0 / 120.0 * SR;      // 1/16 at 120 bpm = 6000 samples
        bool ok = rises.size() > 10;
        int odd = 0, even = 0;
        for (size_t j = 1; j + 1 < rises.size() && ok; ++j)
        {
            const double gap = rises[j + 1] - rises[j];
            if (std::abs (gap - 1.5 * step) < 64) ++even; else if (std::abs (gap - 0.5 * step) < 64) ++odd; else ok = false;
        }
        CHECK (ok && odd > 4 && even > 4, "50 %% swing: gaps alternate 1.5 / 0.5 steps (%d / %d)", even, odd);
    }

    std::printf ("[Allpass Delay]\n");
    {
        Engine e; e.prepare (SR, 256); Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, ap = p.add ("allpass_delay", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.find (ap)->global = true; p.find (ap)->node->setParam (1, 0.7f);
        p.connect (a, 0, ap, 0); p.connect (ap, 0, out, 0);
        e.rebuild (p);
        bool flat = true;
        for (float f : { 200.0f, 1234.0f, 5000.0f })
        {
            auto y = render (e, 80, tone (f, 0.3f, 256 * 80));
            const float g = ampAt (y, f, 8000, 20000) / 0.3f;
            flat &= std::abs (g - 1.0f) < 0.02f;
            std::printf ("    %.0f Hz: x%.4f\n", f, g);
        }
        CHECK (flat, "allpass: unity gain at every frequency");
    }

    std::printf ("[displays]\n");
    {
        Engine e; e.prepare (SR, 256); Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, sp = p.add ("spectrum_view", 100, 0)->id, xy = p.add ("xy_view", 100, 100)->id, s4 = p.add ("scope4", 100, 200)->id;
        p.connect (a, 0, sp, 0); p.connect (a, 0, xy, 0); p.connect (a, 0, s4, 0); p.connect (a, 0, s4, 3);
        e.rebuild (p);
        render (e, 20, tone (440, 0.5f, 256 * 20));
        float buf[1024];
        p.find (sp)->node->displayRing()->readLatest (buf, 1024);
        double en = 0; for (float v : buf) en += v * v;
        CHECK (en > 50, "Spectrum ring filled");
        CHECK (std::abs (p.find (xy)->node->displayValue.load() - 1.0f) < 0.01f, "Goniometer correlation of a mono signal = %.3f", p.find (xy)->node->displayValue.load());
        p.find (s4)->node->displayRingN (3)->readLatest (buf, 1024);
        en = 0; for (float v : buf) en += v * v;
        CHECK (en > 50 && p.find (s4)->node->displayRingN (4) == nullptr, "Scope 4: trace 4 filled, 4 rings");
    }
    std::printf ("%s (%d failure(s))\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
