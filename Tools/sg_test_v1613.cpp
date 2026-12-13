// Spectra Grid v16.13: drawn source spectrum, drawn warp map, new warps on Spectral Osc + Additive. Build like Tools/sg_bench.cpp.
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

static int pidxS (Node& n, const char* nm) { return pidx (n, nm); }
int main()
{
    const float f45 = 440.0f * std::pow (2.0f, (45 - 69) / 12.0f);
    const double T = 48000.0 / f45;
    std::printf ("--- Spectral Osc: Source = Drawn\n");
    // a drawn cycle (asymmetric: a sine plus a 3rd harmonic with a phase offset plus a 5th)
    std::vector<float> cyc (512);
    for (int i = 0; i < 512; ++i) { const double x = i / 512.0; cyc[(size_t) i] = (float) (std::sin (2 * kPiD * x) + 0.5 * std::sin (2 * kPiD * 3 * x + 0.9) + 0.25 * std::cos (2 * kPiD * 5 * x)); }
    auto y = render ("spectral_osc", [&] (Node& n) { n.setParam (pidx (n, "Source"), 1); n.setParam (pidx (n, "Formant"), 0); if (auto* s = dynamic_cast<SpectralOscNode*> (&n)) s->setDrawnCycle (cyc); });
    CHECK (finite (y) && rms (y) > 0.02f, "drawn source renders (rms %.3f)", rms (y));
    const float h3 = harm (y, f45, 3) / harm (y, f45, 1), h5 = harm (y, f45, 5) / harm (y, f45, 1), h2 = harm (y, f45, 2) / harm (y, f45, 1);
    std::printf ("  harmonic ratios: h3/h1 %.3f (want 0.5), h5/h1 %.3f (want 0.25), h2/h1 %.4f (want 0)\n", h3, h5, h2);
    CHECK (std::abs (h3 - 0.5f) < 0.05f && std::abs (h5 - 0.25f) < 0.04f && h2 < 0.02f, "drawn spectrum levels");
    // the waveform shape: best circular correlation of one rendered period with the drawn cycle
    {
        const int P = (int) std::lround (T * 8); // 8 periods
        std::vector<float> per (512, 0.0f);
        for (int i = 0; i < P; ++i) { const double ph = std::fmod (i / T, 1.0); per[(size_t) std::min (511, (int) (ph * 512))] += y[(size_t) (4096 + i)]; }
        float best = -2; int bestLag = 0;
        auto zm = [] (std::vector<float> v) { double m = 0; for (float a : v) m += a; m /= v.size(); double s = 0; for (auto& a : v) { a -= (float) m; s += a * a; } for (auto& a : v) a /= (float) std::sqrt (s + 1e-12); return v; };
        auto a = zm (per), b = zm (cyc);
        for (int lag = 0; lag < 512; ++lag) { double c = 0; for (int i = 0; i < 512; ++i) c += a[(size_t) i] * b[(size_t) ((i + lag) % 512)]; if (c > best) { best = (float) c; bestLag = lag; } }
        std::printf ("  waveform match (shape incl. phases): correlation %.3f at lag %d/512\n", best, bestLag);
        CHECK (best > 0.95f, "drawn waveform shape kept (phases): %.3f", best);
    }
    // drawn harmonics
    {
        std::vector<float> lv (64, 0.0f); lv[0] = 1; lv[3] = 0.5f; lv[7] = 0.3f;
        auto z = render ("spectral_osc", [&] (Node& n) { n.setParam (pidx (n, "Source"), 1); n.setParam (pidx (n, "Formant"), 0); if (auto* s = dynamic_cast<SpectralOscNode*> (&n)) s->setDrawnHarmonics (lv); });
        const float r4 = harm (z, f45, 4) / harm (z, f45, 1), r8 = harm (z, f45, 8) / harm (z, f45, 1), r2 = harm (z, f45, 2) / harm (z, f45, 1);
        std::printf ("  drawn harmonics: h4/h1 %.3f (0.5) h8/h1 %.3f (0.3) h2/h1 %.4f (0)\n", r4, r8, r2);
        CHECK (std::abs (r4 - 0.5f) < 0.05f && std::abs (r8 - 0.3f) < 0.04f && r2 < 0.02f, "drawn harmonics");
    }
    // save / load keeps the drawn cycle
    {
        Patch p; auto* m = p.add ("spectral_osc", 0, 0);
        auto* s = dynamic_cast<SpectralOscNode*> (m->node.get());
        s->setDrawnCycle (cyc);
        ExtraData d; s->saveExtra (d);
        Patch p2; auto* m2 = p2.add ("spectral_osc", 0, 0); auto* s2 = dynamic_cast<SpectralOscNode*> (m2->node.get());
        s2->loadExtra (d);
        CHECK (s2->drawnCycle().size() == cyc.size(), "drawn cycle saved/loaded");
        CHECK (s2->numCurves() >= 2, "spectral osc has the warp map curve");
        std::vector<float> amps (sg::kMaxPartials + 2), phases (amps.size());
        amps[1] = 0.6f; amps[2048] = 0.37f; phases[2048] = 1.2f;
        s->setDrawnPartials (amps, phases);
        ExtraData full;
        s->saveExtra (full);
        s2->loadExtra (full);
        s2->setParam (s2->sourceParam, 1.0f);
        s2->editorPartials (amps, phases);
        CHECK (amps[2048] == 0.37f && phases[2048] == 1.2f,
               "partial 2048 survives round-trip with both amplitude and phase");
    }

    std::printf ("--- Custom (drawn map) warp\n");
    {
        auto base = render ("spectral_osc", [] (Node& n) { n.setParam (pidx (n, "Formant"), 0); });
        // identity map: no change
        auto id = render ("spectral_osc", [] (Node& n) { n.setParam (pidx (n, "Formant"), 0); n.setParam (pidx (n, "Warp 1"), (float) spwarp::Custom); n.setParam (pidx (n, "Warp 1 Amt"), 1.0f);
                                                        auto* c = dynamic_cast<CurveHost*> (&n); Curve cv; cv.pts = { { 0, 0, 0 }, { 1, 1, 0 } }; c->setCurve (1, cv); });
        std::printf ("  identity map differs from no warp by %.1f%%\n", diff (base, id) * 100);
        CHECK (diff (base, id) < 0.05f, "identity map = no change");
        // map that sends everything one octave up: y = x + 1/11
        auto up = render ("spectral_osc", [] (Node& n) { n.setParam (pidx (n, "Formant"), 0); n.setParam (pidx (n, "Warp 1"), (float) spwarp::Custom); n.setParam (pidx (n, "Warp 1 Amt"), 1.0f);
                                                        auto* c = dynamic_cast<CurveHost*> (&n); Curve cv; cv.pts = { { 0, 1.0f / 11.0f, 0 }, { 10.0f / 11.0f, 1, 0 }, { 1, 1, 0 } }; c->setCurve (1, cv); });
        const float r = harm (up, f45, 1) / std::max (1e-9f, harm (up, f45, 2));
        std::printf ("  'octave up' map: h1/h2 %.4f (fundamental moved up)\n", r);
        CHECK (r < 0.05f && rms (up) > 0.01f, "drawn map moves harmonics");
    }

    std::printf ("--- Additive gets the same warps\n");
    {
        auto off = render ("additive", [] (Node&) {});
        for (int w : { (int) spwarp::Custom, (int) spwarp::Fold, (int) spwarp::OctaveStack, (int) spwarp::Gate, (int) spwarp::Spread, (int) spwarp::Shepard })
        {
            auto y2 = render ("additive", [w] (Node& n) { n.setParam (pidx (n, "Warp 1"), (float) w); n.setParam (pidx (n, "Warp 1 Amt"), w == spwarp::Gate ? 0.95f : 0.85f); });
            std::printf ("  additive %-19s rms %.3f differs %.0f%%\n", spwarp::names()[(size_t) w].c_str(), rms (y2), diff (off, y2) * 100);
            CHECK (finite (y2) && rms (y2) > 0.005f && diff (off, y2) > 0.03f, "additive warp %d", w);
        }
    }
    std::printf (fails ? "\n%d FAILURES\n" : "\nALL PASS\n", fails);
    return fails ? 1 : 0;
}
