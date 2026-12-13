// v29.16 Spectral Detune / Additive Unison: engine-off identity, engine-on accuracy, detune behaviour, aliasing, cost
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <complex>
#include <vector>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
struct R { std::vector<float> l, r; double secs; };
static R run (const char* id, int note, std::vector<std::pair<const char*, float>> ps, float seconds = 1.0f, int notes = 1)
{
    const float sr = 48000; Engine e; e.prepare (sr, 256); Patch p;
    const int n = p.add (id, 0, 0)->id, o = p.add ("audio_out", 200, 0)->id; p.connect (n, 0, o, 0);
    Node* nd = p.find (n)->node.get();
    for (auto& [nm, v] : ps) { bool f = false; for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) { nd->setParam (i, v); f = true; } if (! f) std::printf ("no param %s\n", nm); }
    e.rebuild (p);
    R res; std::vector<float> l (256), r (256), z (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
    auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < (int) (seconds * sr / 256); ++b)
    {
        std::vector<MidiEv> ev; if (b == 0) for (int k = 0; k < notes; ++k) ev.push_back ({ 0, 0x90, (uint8_t) (note + k * 4), 100 });
        e.process (oo, 2, in, 2, in, 2, 256, ev.empty() ? nullptr : ev.data(), (int) ev.size());
        res.l.insert (res.l.end(), l.begin(), l.end()); res.r.insert (res.r.end(), r.begin(), r.end());
    }
    res.secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    return res;
}
static double rms (const std::vector<float>& x, size_t a = 4800) { double s = 0; for (size_t i = a; i < x.size(); ++i) s += (double) x[i] * x[i]; return std::sqrt (s / (double) (x.size() - a)); }
// magnitude spectrum (dB) of 32768 samples after 0.2 s, Hann
static std::vector<double> spec (const std::vector<float>& x)
{
    const int N = 32768; std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = x[(size_t) (9600 + i)] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
    std::vector<double> m (N / 2); for (int k = 0; k < N / 2; ++k) m[(size_t) k] = 20 * std::log10 (std::abs (b[(size_t) k]) + 1e-12); return m;
}
// spread (Hz) of the energy around harmonic h of f0: energy-weighted std deviation within +-0.4 f0
static double spreadHz (const std::vector<double>& m, double f0, int h)
{
    const double bw = 48000.0 / 32768; double s = 0, s1 = 0, s2 = 0;
    for (int k = (int) ((h - 0.4) * f0 / bw); k <= (int) ((h + 0.4) * f0 / bw); ++k) { const double e = std::pow (10, m[(size_t) k] / 10), fr = k * bw - h * f0; s += e; s1 += e * fr; s2 += e * fr * fr; }
    return std::sqrt (std::max (0.0, s2 / s - (s1 / s) * (s1 / s)));
}
int main()
{
    for (const char* id : { "spectral_osc", "additive" })
    {
        std::printf ("%s\n", id);
        auto a = run (id, 57, {});
        auto b = run (id, 57, { { "Width", 1e-6f } });   // engine on, no audible change
        double d = 0; for (size_t i = 4800; i < a.l.size(); ++i) d += (double) (a.l[i] - b.l[i]) * (a.l[i] - b.l[i]);
        const double err = 20 * std::log10 (std::sqrt (d / (double) (a.l.size() - 4800)) / (rms (a.l) + 1e-12));
        std::printf ("  engine on with no detune vs table: difference %.1f dB (rms %.3f vs %.3f)\n", err, rms (b.l), rms (a.l));
        check (err < -40.0, "the sine bank reproduces the table oscillator (gain, phases, partial set)");
        bool lr = true; for (size_t i = 0; i < a.l.size(); ++i) lr &= a.l[i] == a.r[i];
        check (lr, "engine off: both channels identical (as before)");
        // detune: harmonic 1 vs 8 spread, cents vs Beat Lock
        auto c = run (id, 57, { { "Detune Voices", 7 }, { "Spectral Detune", 0.5f }, { "Randomness", 0.0f } }, 1.0f);
        auto e2 = run (id, 57, { { "Detune Voices", 7 }, { "Spectral Detune", 0.5f }, { "Randomness", 0.0f }, { "Beat Lock", 1.0f } }, 1.0f);
        auto mc = spec (c.l), me = spec (e2.l);
        const double c1 = spreadHz (mc, 220, 1), c8 = spreadHz (mc, 220, 8), e1 = spreadHz (me, 220, 1), e8 = spreadHz (me, 220, 8);
        std::printf ("  7 voices, detune 0.5 (25 ct): spread h1 %.2f Hz, h8 %.2f Hz (cents); Beat Lock 1: h1 %.2f, h8 %.2f Hz;  level %.3f\n", c1, c8, e1, e8, rms (c.l));
        check (c8 > 5.0 * c1, "cents: harmonic 8 spreads ~8x wider than harmonic 1");
        check (e8 < 1.6 * e1 + 0.5, "Beat Lock 1: harmonic 8 spreads like harmonic 1 (equal beating)");
        check (std::abs (20 * std::log10 (rms (c.l) / rms (a.l))) < 4.0, "unison level within 4 dB of the single voice");
        // width -> decorrelated stereo
        auto w = run (id, 57, { { "Detune Voices", 4 }, { "Spectral Detune", 0.3f }, { "Width", 1.0f } });
        double sl = 0, sr2 = 0, slr = 0; for (size_t i = 4800; i < w.l.size(); ++i) { sl += w.l[i] * w.l[i]; sr2 += w.r[i] * w.r[i]; slr += w.l[i] * w.r[i]; }
        const double corr = slr / std::sqrt (sl * sr2);
        std::printf ("  Width 1: L/R correlation %.2f\n", corr);
        check (corr < 0.9, "Width spreads partials across the stereo field (a saw is dominated by its fundamental, so less for the Spectral Osc)");
        // aliasing: high note, everything above 20 kHz quiet
        auto hi = run (id, 96, { { "Detune Voices", 8 }, { "Spectral Detune", 1.0f }, { "Stretch", 1.0f }, { "Drift", 1.0f } });
        auto mh = spec (hi.l); double peak = -300, alias = -300; const double bw = 48000.0 / 32768, f0 = 440 * std::pow (2, (96 - 69) / 12.0);
        for (int k = 5; k < 16384; ++k) { peak = std::max (peak, mh[(size_t) k]); }
        // energy below the fundamental (only aliases can land there)
        for (int k = 5; k < (int) (0.8 * f0 / bw); ++k) alias = std::max (alias, mh[(size_t) k]);
        std::printf ("  C7, 8 voices, full detune/stretch/drift: strongest component below f0 %.1f dB re peak\n", alias - peak);
        check (alias - peak < -70.0, "no aliasing (partials fade out below 0.46 sr)");
        // cost
        auto base = run (id, 36, {}, 2.0f, 8);
        auto heavy = run (id, 36, { { "Detune Voices", 8 }, { "Spectral Detune", 0.4f }, { "Drift", 0.5f }, { "Width", 0.7f } }, 2.0f, 8);
        std::printf ("  8 notes from C2, 2 s audio: table %.2f s, 8-voice detune %.2f s (%.0f%% of real time, one core)\n", base.secs, heavy.secs, 100 * heavy.secs / 2.0);
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
