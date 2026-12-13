// v29.19 Pluck "match this sample" after DAFx26 (differentiable Karplus-Strong sound matching): extended KS engine checks,
// RT60-stage accuracy, parameter recovery incl. pick position / strike, a non-KS string, and the v29.15 matcher for comparison
#include "SGPluckMatch.h"
#include <cstdio>
#include <chrono>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
static std::vector<float> pluck (int note, std::vector<std::pair<const char*, float>> ps, float secs = 2.2f)
{
    Engine e; e.prepare (SR, 256); Patch p; const int id = p.add ("karplus", 0, 0)->id, out = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, out, 0);
    Node* nd = p.find (id)->node.get();
    for (auto& [nm, v] : ps) { bool f = false; for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) { nd->setParam (i, v); f = true; } if (! f) std::printf ("no %s\n", nm); }
    e.rebuild (p);
    std::vector<float> l (256), r (256), z (256, 0.0f), y; float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
    for (int b = 0; b < (int) (secs * SR / 256); ++b) { MidiEv ev { 0, 0x90, (uint8_t) note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
    return y;
}
int main()
{
    std::printf ("extended Karplus-Strong engine\n");
    {   // defaults unchanged; exact tuning; pick-position notch
        auto a = pluck (45, {}), b = pluck (45, { { "Pick Position", 0.0f }, { "Strike", 1.0f }, { "Exact Tuning", 0.0f } });
        bool same = a.size() == b.size(); for (size_t i = 0; same && i < a.size(); ++i) same = a[i] == b[i];
        check (same, "new controls at their defaults: identical output");
        auto cents = [] (const std::vector<float>& y) { const double f = pluckmatch::estimateF0 (y.data(), (int) y.size(), SR, pluckmatch::detectOnset (y.data(), (int) y.size())); return 1200 * std::log2 (f / 110.0); };
        auto off = pluck (45, { { "Damping", 0.9f } }), on = pluck (45, { { "Damping", 0.9f }, { "Exact Tuning", 1 } });
        std::printf ("  A2 with damping 0.9: tuning error %.1f ct (Exact Tuning off), %.1f ct (on)\n", cents (off), cents (on));
        check (std::abs (cents (on)) < 3.0 && std::abs (cents (on)) < std::abs (cents (off)), "Exact Tuning removes the loop filter's detuning");
        // pick at 1/4: harmonics 4, 8 notched
        auto pk = pluck (45, { { "Pick Position", 0.25f }, { "Damping", 0.1f }, { "Exact Tuning", 1 }, { "Brightness", 0.0f } });
        float rt[10]; (void) rt;
        const int N = 16384; std::vector<std::complex<double>> bb (N); for (int i = 0; i < N; ++i) bb[(size_t) i] = pk[(size_t) (4800 + i)] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
        pluckmatch::fft (bb); auto lv = [&] (int h) { const int c = (int) std::lround (110.0 * h * N / SR); double m = 0; for (int q = c - 3; q <= c + 3; ++q) m = std::max (m, std::abs (bb[(size_t) q])); return 20 * std::log10 (m + 1e-12); };
        std::printf ("  pick 1/4: h3 %.1f, h4 %.1f, h5 %.1f dB\n", lv (3), lv (4), lv (5));
        check (lv (4) < lv (3) - 15 && lv (4) < lv (5) - 15, "Pick Position notches every 1/p-th harmonic");
    }
    std::printf ("matching\n");
    {
        auto y = pluck (52, { { "Fine", 20.0f }, { "Damping", 0.25f }, { "Burst", 2.0f }, { "Decay", 6.0f }, { "Brightness", 0.5f }, { "Pick Position", 0.18f }, { "Strike", 0.5f }, { "Exact Tuning", 1 } });
        auto t0 = std::chrono::steady_clock::now();
        auto r = pluckmatch::match (y.data(), (int) y.size(), SR);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("  known (E3 +20 ct, damping 0.25, decay 6 s, burst 2 ms, brightness 0.5, pick 0.18, strike 0.5):\n"
                     "  found %d %+.1f ct, damping %.2f, decay %.2f s, burst %.1f ms, brightness %.2f, pick %.2f, strike %.2f\n"
                     "  RT60 stage: %d harmonics, error %.3f; MSS %.1f -> %.1f; %d renders, %.1f s\n",
                     r.note, r.cents, r.damping, r.decayS, r.burstMs, r.brightness, r.pick, r.strike, r.harmonicsMeasured, r.rtErr, r.lossStart, r.loss, r.renders, secs);
        std::printf ("  RT60 target / fit (s):"); for (int k = 0; k < 6; ++k) std::printf (" %.2f/%.2f", r.rt60Target[k], r.rt60Fit[k]); std::printf ("\n");
        check (r.ok && r.note == 52 && std::abs (r.cents - 20) < 3, "pitch");
        check (std::abs (r.damping - 0.25f) < 0.06f && std::abs (std::log2 (r.decayS / 6.0f)) < 0.3f, "decay and damping recovered (RT60 parameterisation)");
        check (std::abs (r.pick - 0.18f) < 0.04f, "pick position recovered");
        // a string that is not Karplus-Strong (inharmonic, frequency-dependent decay)
        std::vector<float> s ((size_t) (2.2 * SR));
        for (int h = 1; h <= 30; ++h)
        {
            const double f = 196.0 * h * std::sqrt (1 + 0.0004 * h * h), tau = 2.5 / (1 + 0.15 * h * h / 4.0), a = 0.3 / h * std::abs (std::sin (M_PI * h * 0.2));
            if (f > 18000) break;
            for (size_t i = 0; i < s.size(); ++i) s[i] += (float) (a * std::exp (-(double) i / SR / tau) * std::sin (2 * M_PI * f * i / SR));
        }
        auto r2 = pluckmatch::match (s.data(), (int) s.size(), SR);
        std::printf ("  non-KS string (G3, pick 0.2): %d %+.1f ct, damping %.2f, decay %.2f s, pick %.2f, strike %.2f; RT60 error %.3f; MSS %.1f -> %.1f\n",
                     r2.note, r2.cents, r2.damping, r2.decayS, r2.pick, r2.strike, r2.rtErr, r2.lossStart, r2.loss);
        std::printf ("  RT60 target / fit (s):"); for (int k = 0; k < 6; ++k) std::printf (" %.2f/%.2f", r2.rt60Target[k], r2.rt60Fit[k]); std::printf ("\n");
        check (r2.ok && r2.note == 55, "pitch of the string");
        check (std::abs (r2.pick - 0.2f) < 0.05f, "its pick position (harmonic 5 missing) is found");
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
