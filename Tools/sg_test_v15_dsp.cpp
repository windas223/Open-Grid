// Spectra Grid v15 DSP checks: PD mutators, spectral warps, wavetable warps. Build like Tools/sg_bench.cpp.
#include "SGEngine.h"
#include "SGSpectralNodes.h"
#include <cstdio>
#include <chrono>
#include <complex>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf ("  FAIL: " __VA_ARGS__); std::printf ("\n"); } } while (0)
static int pidx (Node& n, const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; }

// render one note of a module (left channel), return samples after warm-up
static std::vector<float> render (const char* type, std::function<void (Node&)> setup, int note = 45, int N = 8192, double* secs = nullptr, int voices = 1)
{
    Engine e; e.prepare (48000, 256); e.setThreads (1);
    Patch p; auto* m = p.add (type, 0, 0); auto* o = p.add ("audio_out", 300, 0);
    setup (*m->node); m->node->snapSmoothing();
    p.connect (m->id, 0, o->id, 0); p.connect (m->id, 0, o->id, 1);
    e.rebuild (p);
    float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
    std::vector<float> y;
    std::vector<MidiEv> evs; for (int v = 0; v < voices; ++v) evs.push_back ({ 0, 0x90, (uint8_t) (note + v * 3), 100 });
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < (N + 4096) / 256; ++b)
    {
        e.process (out, 2, in, 2, in, 2, 256, b == 0 ? evs.data() : nullptr, b == 0 ? (int) evs.size() : 0);
        if (b >= 16) y.insert (y.end(), L, L + 256);
    }
    if (secs) *secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    return y;
}
static bool finite (const std::vector<float>& y) { for (float v : y) if (! std::isfinite (v)) return false; return true; }
static float rms (const std::vector<float>& y) { double s = 0; for (float v : y) s += v * v; return (float) std::sqrt (s / std::max<size_t> (1, y.size())); }
static float diff (const std::vector<float>& a, const std::vector<float>& b) { double s = 0; for (size_t i = 0; i < std::min (a.size(), b.size()); ++i) s += (a[i] - b[i]) * (a[i] - b[i]); return (float) std::sqrt (s / a.size()) / std::max (1e-9f, rms (a)); }
// magnitude of harmonic k of f0 over the signal
static float harm (const std::vector<float>& y, float f0, int k)
{
    const int periods = (int) (y.size() * f0 / 48000.0); const int len = (int) (periods * 48000.0 / f0);
    double re = 0, im = 0; for (int i = 0; i < len; ++i) { const double ph = 2 * 3.14159265358979 * k * f0 * i / 48000.0; re += y[(size_t) i] * std::cos (ph); im += y[(size_t) i] * std::sin (ph); }
    return (float) (2 * std::sqrt (re * re + im * im) / len);
}

int main()
{
    const float f45 = 440.0f * std::pow (2.0f, (45 - 69) / 12.0f);
    std::printf ("--- Phase Distortion mutators\n");
    const char* mnames[] = { "Off", "FM Linear", "Osc Sync", "PW-Orig", "PW-Squeeze", "PW-Warp", "Harmonic", "PhazDiz", "WaveStack" };
    for (int hq = 0; hq < 2; ++hq)
    {
        auto off = render ("phase_dist", [hq] (Node& n) { n.setParam (pidx (n, "Quality"), (float) hq); });
        for (int t = 1; t <= 8; ++t)
        {
            auto y = render ("phase_dist", [t, hq] (Node& n) { n.setParam (pidx (n, "Quality"), (float) hq); n.setParam (pidx (n, "M1 Type"), (float) t); n.setParam (pidx (n, "M1 Depth"), 0.7f); n.setParam (pidx (n, "M1 Ratio"), 2.0f); });
            const float d = diff (off, y), r = rms (y);
            if (hq) std::printf ("  %-11s rms %.3f  differs from Off by %.0f%%\n", mnames[t], r, d * 100);
            CHECK (finite (y) && r > 0.02f && r < 2.0f && d > 0.05f, "PD mutator %s (hq %d): rms %.3f diff %.3f", mnames[t], hq, r, d);
        }
    }
    // feedback stress: both slots, max feedback, FM + sync, high ratio: stays finite and bounded
    {
        auto y = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "M1 Type"), 1); n.setParam (pidx (n, "M1 Feedback"), 1.5f); n.setParam (pidx (n, "M1 Depth"), 1);
                                                      n.setParam (pidx (n, "M2 Type"), 2); n.setParam (pidx (n, "M2 Feedback"), 1.5f); n.setParam (pidx (n, "M2 Ratio"), 16); }, 80);
        float pk = 0; for (float v : y) pk = std::max (pk, std::abs (v));
        CHECK (finite (y) && pk < 4.0f, "PD feedback stress peak %.2f", pk);
        std::printf ("  feedback stress (2 slots, max feedback): peak %.2f, finite %d\n", pk, (int) finite (y));
    }
    // Harmonic mutator emphasises the chosen harmonic
    {
        auto base = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "DCW"), 0.8f); });
        auto y = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "DCW"), 0.8f); n.setParam (pidx (n, "M1 Type"), 6); n.setParam (pidx (n, "M1 Ratio"), 5); n.setParam (pidx (n, "M1 Depth"), 0.1f); });
        const float rb = harm (base, f45, 5) / harm (base, f45, 1), ry = harm (y, f45, 5) / harm (y, f45, 1);
        std::printf ("  Harmonic (ratio 5): h5/h1 %.3f -> %.3f\n", rb, ry);
        CHECK (ry > rb * 3.0f, "Harmonic mutator emphasises harmonic 5");
    }
    // Custom wave with the default drawn knee differs from plain saw; DCW 0 = pure sine (both waves)
    {
        auto saw = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "DCW"), 0.7f); });
        auto cus = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "DCW"), 0.7f); n.setParam (pidx (n, "Wave 1"), 8); n.setParam (pidx (n, "Wave 2"), 8); });
        auto sin0 = render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "DCW"), 0.0f); n.setParam (pidx (n, "Wave 1"), 8); n.setParam (pidx (n, "Wave 2"), 8); });
        const float h2 = harm (sin0, f45, 2) / harm (sin0, f45, 1);
        std::printf ("  Custom wave: differs from Saw by %.0f%%; at DCW 0 it is a sine (h2/h1 %.5f)\n", diff (saw, cus) * 100, h2);
        CHECK (diff (saw, cus) > 0.05f && h2 < 0.002f, "PD custom wave");
    }
    {
        double t = 0; render ("phase_dist", [] (Node& n) { n.setParam (pidx (n, "Quality"), 1); n.setParam (pidx (n, "M1 Type"), 8); n.setParam (pidx (n, "M2 Type"), 1); }, 45, 48000, &t, 8);
        std::printf ("  CPU: 8 voices, HQ 2x, WaveStack + FM: %.2f %% of one core\n", t / (52096.0 / 48000.0) * 100.0);
        CHECK (t / (52096.0 / 48000.0) < 0.5, "PD CPU");
    }

    std::printf ("--- Spectral Osc warps\n");
    const auto& wn = spwarp::names();
    auto offS = render ("spectral_osc", [] (Node&) {});
    for (int w = 1; w < (int) wn.size(); ++w)
    {
        auto y = render ("spectral_osc", [w] (Node& n) { n.setParam (pidx (n, "Warp 1"), (float) w); n.setParam (pidx (n, "Warp 1 Amt"), 0.85f); });
        const float d = diff (offS, y), r = rms (y);
        std::printf ("  %-17s rms %.3f  differs %.0f%%\n", wn[(size_t) w].c_str(), r, d * 100);
        CHECK (finite (y) && r > 0.01f && d > 0.03f, "spectral warp %s rms %.3f diff %.3f", wn[(size_t) w].c_str(), r, d);
    }
    {
        // Shepard at 1: the saw moves up an octave -> odd harmonics vanish
        auto y = render ("spectral_osc", [] (Node& n) { n.setParam (pidx (n, "Warp 1"), (float) spwarp::Shepard); n.setParam (pidx (n, "Warp 1 Amt"), 1.0f); });
        const float r = harm (y, f45, 3) / harm (y, f45, 2);
        std::printf ("  Shepard 100%%: h3/h2 = %.5f (octave up)\n", r);
        CHECK (r < 0.01f, "Shepard octave");
        auto dec = render ("spectral_osc", [] (Node& n) { n.setParam (pidx (n, "Warp 1"), (float) spwarp::Decimate); n.setParam (pidx (n, "Warp 1 Amt"), 1.0f / 15.0f * 3.0f); });
        // keep every 4th: harmonics 1, 5, 9 ... -> h2, h3, h4 gone
        const float k2 = harm (dec, f45, 2) / harm (dec, f45, 1), k5 = harm (dec, f45, 5) / harm (dec, f45, 1);
        std::printf ("  Decimate (every 4th): h2/h1 %.5f, h5/h1 %.3f\n", k2, k5);
        CHECK (k2 < 0.01f && k5 > 0.1f, "Decimate");
        // drawn mask: a dip in the middle of the log axis lowers harmonic ~45 vs the plain sound
        auto m = render ("spectral_osc", [] (Node& n)
        {
            n.setParam (pidx (n, "Mask Amt"), 1.0f);
            if (auto* h = dynamic_cast<CurveHost*> (&n)) { Curve c; c.pts = { { 0, 0.66f, 0 }, { 0.45f, 0.66f, 0 }, { 0.5f, 0.0f, 0 }, { 0.6f, 0.0f, 0 }, { 0.65f, 0.66f, 0 }, { 1, 0.66f, 0 } }; h->setCurve (0, c); }
        });
        const float hk = std::pow (2.0f, 0.55f * 11.0f);
        const int K = (int) std::lround (hk);
        const float before = harm (offS, f45, K) / harm (offS, f45, 1), after = harm (m, f45, K) / harm (m, f45, 1);
        std::printf ("  drawn mask: harmonic %d relative level %.4f -> %.5f\n", K, before, after);
        CHECK (after < before * 0.05f, "spectral mask");
        auto add = render ("additive", [] (Node& n) { n.setParam (pidx (n, "Warp 1"), (float) spwarp::Smear); n.setParam (pidx (n, "Warp 1 Amt"), 0.9f); });
        CHECK (finite (add) && rms (add) > 0.01f, "additive gets the warps too");
    }

    std::printf ("--- Wavetable warps\n");
    const auto& wtn = wtwarp::names();
    auto offW = render ("wavetable", [] (Node&) {});
    for (int w = 7; w < (int) wtn.size(); ++w)
    {
        auto y = render ("wavetable", [w] (Node& n) { n.setParam (6, (float) w); n.setParam (7, 0.6f); });
        const float d = diff (offW, y), r = rms (y);
        std::printf ("  %-14s rms %.3f  differs %.0f%%\n", wtn[(size_t) w].c_str(), r, d * 100);
        CHECK (finite (y) && r > 0.01f && d > 0.03f, "wavetable warp %s", wtn[(size_t) w].c_str());
    }
    {
        // Remap with an identity curve at 100 % sounds exactly like no warp
        auto y = render ("wavetable", [] (Node& n) { n.setParam (6, 11.0f); n.setParam (7, 1.0f); if (auto* h = dynamic_cast<CurveHost*> (&n)) { Curve c; c.pts = { { 0, 0, 0 }, { 1, 1, 0 } }; h->setCurve (0, c); } });
        std::printf ("  Remap identity curve vs None: difference %.5f%%\n", diff (offW, y) * 100);
        CHECK (diff (offW, y) < 0.002f, "remap identity");
        // Flip 100 %: the whole cycle inverted
        auto f = render ("wavetable", [] (Node& n) { n.setParam (6, 10.0f); n.setParam (7, 1.0f); });
        double s = 0; for (size_t i = 0; i < f.size(); ++i) s += (f[i] + offW[i]) * (f[i] + offW[i]);
        std::printf ("  Flip 100%%: residual of (flip + original) %.5f\n", std::sqrt (s / f.size()) / rms (offW));
        CHECK (std::sqrt (s / f.size()) / rms (offW) < 0.002, "flip inverts");
    }
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails;
}
