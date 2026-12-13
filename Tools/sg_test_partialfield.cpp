// v29.18: per-partial modulation field (Morph Engine + Spectra X), attack alignment (Morph Engine + Spectra X),
// Spectra X partial-level morph with gliding partials and advanced unison detune
#include "SGEngine.h"
#include "SGMorphEngine.h"
#include "SGResynthX.h"
#include <cstdio>
#include <cmath>
#include <complex>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
template <class T> struct Rig
{
    Engine e; Patch p; int id; T* node;
    explicit Rig (const char* type) { e.prepare (SR, 256); id = p.add (type, 0, 0)->id; const int o = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, o, 0); node = dynamic_cast<T*> (p.find (id)->node.get()); }
    void set (const char* nm, float v) { Node* nd = node; for (int i = 0; i < nd->numParams(); ++i) if (nd->spec.params[(size_t) i].name == nm) { nd->setParam (i, v); return; } std::printf ("no %s\n", nm); }
    std::vector<float> play (int note, float secs)
    {
        e.rebuild (p); std::vector<float> y, l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        for (int b = 0; b < (int) (secs * SR / 256); ++b) { MidiEv ev { 0, 0x90, (uint8_t) note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
        return y;
    }
};
static std::vector<double> spec (const std::vector<float>& x, size_t at, int N = 8192)
{
    std::vector<std::complex<double>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = x[at + (size_t) i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
    for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[(size_t) i], b[(size_t) j]); }
    for (int len = 2; len <= N; len <<= 1) { auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[(size_t) (i + j)], v = b[(size_t) (i + j + len / 2)] * wn; b[(size_t) (i + j)] = u + v; b[(size_t) (i + j + len / 2)] = u - v; wn *= w; } } }
    std::vector<double> m (N / 2); for (int k = 0; k < N / 2; ++k) m[(size_t) k] = std::abs (b[(size_t) k]); return m;
}
static double lvl (const std::vector<double>& m, double hz, int N = 8192) { const double bw = SR / N; double mx = 0; for (int k = (int) (hz / bw) - 3; k <= (int) (hz / bw) + 3; ++k) mx = std::max (mx, m[(size_t) k]); return 20 * std::log10 (mx + 1e-12); }
static double peakHz (const std::vector<double>& m, double lo, double hi, int N = 8192) { const double bw = SR / N; int best = (int) (lo / bw); for (int k = (int) (lo / bw); k <= (int) (hi / bw); ++k) if (m[(size_t) k] > m[(size_t) best]) best = k; return best * bw; }
// a pitched tone with decaying hits at the given times
static std::vector<float> hits (std::vector<float> at, float len, float hz)
{
    std::vector<float> y ((size_t) (len * SR));
    for (float t0 : at) for (size_t i = (size_t) (t0 * SR); i < y.size(); ++i) { const double t = (double) i / SR - t0; double s = 0; for (int k = 1; k <= 6; ++k) s += std::sin (2 * M_PI * hz * k * t) / k; y[i] += (float) (0.5 * std::exp (-t * 12) * s); }
    return y;
}
// times of the hits: local maxima of the 10 ms energy that are within 12 dB of the loudest
static std::vector<double> attacks (const std::vector<float>& y)
{
    const int W = 480; std::vector<double> e; for (size_t i = 0; i + W < y.size(); i += W) { double s = 0; for (int j = 0; j < W; ++j) s += y[i + (size_t) j] * y[i + (size_t) j]; e.push_back (10 * std::log10 (s + 1e-12)); }
    const double mx = *std::max_element (e.begin(), e.end()); std::vector<double> out;
    for (size_t i = 3; i + 3 < e.size(); ++i) { bool pk = e[i] > mx - 12; for (int d = -3; d <= 3; ++d) if (d && e[i + d] > e[i]) pk = false; if (pk) out.push_back ((i + 0.5) * W / SR); }
    return out;
}
int main()
{
    std::printf ("Morph Engine\n");
    {
        Rig<MorphEngineNode> r ("morph_engine"); r.set ("Timbre X", -0.8f); r.set ("Timbre Y", -0.8f); r.set ("Sharpness", 1);    // the saw
        auto base = r.play (57, 0.8f); auto m0 = spec (base, 19200);
        Rig<MorphEngineNode> rf ("morph_engine"); rf.set ("Timbre X", -0.8f); rf.set ("Timbre Y", -0.8f); rf.set ("Sharpness", 1);   // fresh rig: no voice left over
        rf.set ("Field Amount", 1); rf.set ("Field Sustain", 0); rf.set ("Field Decay", 1.0f); rf.set ("Decay Tilt", 0.5f);
        auto y = rf.play (57, 0.8f); auto m1 = spec (y, 19200);                // 0.4 .. 0.57 s
        const double d1 = lvl (m1, 220) - lvl (m0, 220), d2 = lvl (m1, 440) - lvl (m0, 440), d4 = lvl (m1, 880) - lvl (m0, 880);
        std::printf ("  decay field (1 s, tilt 0.5: T_k = 1/k s), at ~0.48 s: h1 %.1f dB, h2 %.1f dB, h4 %.1f dB (expected about -4, -8, -17)\n", d1, d2, d4);
        check (d1 < -2 && d1 > -7 && d2 < d1 - 2 && d4 < d2 - 5, "every partial decays at its own rate (highs faster)");
        Rig<MorphEngineNode> r2 ("morph_engine"); r2.set ("Timbre X", -0.8f); r2.set ("Timbre Y", -0.8f); r2.set ("Sharpness", 1);
        r2.set ("Field Amount", 1); r2.set ("Field Sustain", 0); r2.set ("Field Decay", 0.02f); r2.set ("Field Odd/Even", 1.0f);
        auto z = r2.play (57, 0.6f); auto mz = spec (z, 14400);
        std::printf ("  Odd/Even +1, fast decay: h1 %.1f, h2 %.1f, h3 %.1f, h4 %.1f dB re unmodulated\n", lvl (mz, 220) - lvl (m0, 220), lvl (mz, 440) - lvl (m0, 440), lvl (mz, 660) - lvl (m0, 660), lvl (mz, 880) - lvl (m0, 880));
        check (lvl (mz, 220) - lvl (m0, 220) > -1 && lvl (mz, 440) - lvl (m0, 440) < -40, "Odd/Even +1: the field acts on even partials only");
        Rig<MorphEngineNode> r3 ("morph_engine"); r3.set ("Timbre X", -0.8f); r3.set ("Timbre Y", -0.8f); r3.set ("Sharpness", 1);
        r3.set ("Field Amount", 1); r3.set ("Field Pitch LFO", 50); r3.set ("Field Rate", 2); r3.set ("Field Focus", 8); r3.set ("Field Width", 0.5f);
        auto q = r3.play (57, 1.0f);
        // partial 8 wobbles (+-50 ct at 2 Hz), partial 1 stays put: compare the spread of their peak frequency over time
        double s1 = 1e9, S1 = 0, s8 = 1e9, S8 = 0;
        for (int w = 0; w < 8; ++w) { auto mm = spec (q, 4800 + (size_t) w * 4800, 4096); const double p1 = peakHz (mm, 180, 260, 4096), p8 = peakHz (mm, 1600, 1950, 4096); s1 = std::min (s1, p1); S1 = std::max (S1, p1); s8 = std::min (s8, p8); S8 = std::max (S8, p8); }
        std::printf ("  pitch LFO focused on partial 8: partial 1 moves %.0f Hz, partial 8 moves %.0f Hz\n", S1 - s1, S8 - s8);
        check (S8 - s8 > 40 && S1 - s1 < 15, "Focus / Width: the field acts on its region of the spectrum only");
    }
    {   // attack alignment: A hits at 0.3 / 0.9 s, B at 0.6 / 1.2 s; halfway, aligned -> hits at ~0.45 / 1.05 s
        auto A = morph::audioSource (hits ({ 0.3f, 0.9f }, 1.6f, 220), SR, "A", nullptr), B = morph::audioSource (hits ({ 0.6f, 1.2f }, 1.6f, 220), SR, "B", nullptr);
        std::printf ("  attacks found: A"); for (float o : A->onsets) std::printf (" %.2f", o); std::printf (", B"); for (float o : B->onsets) std::printf (" %.2f", o); std::printf (" s\n");
        Rig<MorphEngineNode> r ("morph_engine");
        while (r.node->sourceNames().size() > 1) r.node->removeSource (0);
        r.node->addSource (A); r.node->addSource (B); r.node->removeSource (0);
        r.node->moveSource (0, -1, 0); r.node->moveSource (1, 1, 0); r.node->beginBlock (GlobalInfo());
        r.set ("Playback", 0); r.set ("Sharpness", 0); r.set ("Time Mode", 2);
        Rig<MorphEngineNode> ra ("morph_engine");          // A alone: where its hits peak (analysis + decay latency)
        while (ra.node->sourceNames().size() > 1) ra.node->removeSource (0);
        ra.node->addSource (A); ra.node->removeSource (0); ra.node->beginBlock (GlobalInfo()); ra.set ("Playback", 0);
        const double lat = attacks (ra.play (57, 1.5f))[0] - A->onsets[0];
        Rig<MorphEngineNode> rb ("morph_engine");          // the same morph without alignment: hits from both sources
        while (rb.node->sourceNames().size() > 1) rb.node->removeSource (0);
        rb.node->addSource (A); rb.node->addSource (B); rb.node->removeSource (0); rb.node->moveSource (0, -1, 0); rb.node->moveSource (1, 1, 0); rb.node->beginBlock (GlobalInfo());
        rb.set ("Playback", 0); rb.set ("Sharpness", 0);
        const auto un = attacks (rb.play (57, 1.5f));
        auto y = r.play (57, 1.5f); auto at = attacks (y);

        const double r0 = 0.5 * (A->onsets[0] + B->onsets[0]) + lat, r1 = 0.5 * (A->onsets.back() + B->onsets.back()) + lat;
        std::printf ("  hits: unaligned morph %zu (", un.size()); for (double t : un) std::printf (" %.2f", t);
        std::printf (" s), aligned %zu (", at.size()); for (double t : at) std::printf (" %.2f", t); std::printf (" s), expected %.2f / %.2f s\n", r0, r1);
        check (un.size() >= 4 && at.size() == 2 && std::abs (at[0] - r0) < 0.04 && std::abs (at[1] - r1) < 0.04, "Align Attacks: single hits halfway between the sources' hits (unaligned: double hits)");
    }
    std::printf ("Spectra X\n");
    {
        // A: harmonic 196 Hz tone; B: partial 2 at 2.3x
        auto tone = [] (float r2) { std::vector<float> y ((size_t) (1.5f * SR)); for (size_t i = 0; i < y.size(); ++i) { const double t = (double) i / SR; y[i] = (float) (0.3 * std::sin (2 * M_PI * 196 * t) + 0.25 * std::sin (2 * M_PI * 196 * r2 * t) + 0.1 * std::sin (2 * M_PI * 196 * 3 * t)); } return y; };
        Rig<ResynthXNode> r ("resynth_x");
        r.node->loadAudio (tone (2.0f), SR, "A"); r.node->waitReady (120000);
        r.node->loadAudioB (tone (2.3f), SR, "B"); r.node->waitReady (120000);
        r.set ("Playback", 1); r.set ("Neural", 0); r.set ("Morph A/B", 0.5f); r.set ("Morph Mode", 1);
        auto y = r.play (55, 1.0f); auto m = spec (y, 24000, 16384);
        const double pk = peakHz (m, 350, 520, 16384), expect = 196 * std::sqrt (2.0 * 2.3);
        std::printf ("  Partials morph 0.5: partial 2 at %.1f Hz (geometric mean %.1f); level at 2.0x %.1f dB, at 2.3x %.1f dB re the peak\n",
                     pk, expect, lvl (m, 392, 16384) - lvl (m, pk, 16384), lvl (m, 450.8, 16384) - lvl (m, pk, 16384));
        check (std::abs (pk - expect) < 5 && lvl (m, 392, 16384) - lvl (m, pk, 16384) < -20, "Spectra X partial morph glides partials");
        // field on Spectra X: decay tilt
        Rig<ResynthXNode> f ("resynth_x");
        f.node->loadAudio (tone (2.0f), SR, "A"); f.node->waitReady (120000);
        f.set ("Playback", 1); f.set ("Neural", 0);
        auto b0 = f.play (55, 0.8f); auto mb = spec (b0, 19200);
        Rig<ResynthXNode> f2 ("resynth_x"); f2.node->loadAudio (tone (2.0f), SR, "A"); f2.node->waitReady (120000); f2.set ("Playback", 1); f2.set ("Neural", 0);
        f2.set ("Field Amount", 1); f2.set ("Field Sustain", 0); f2.set ("Field Decay", 1.0f); f2.set ("Decay Tilt", 0.5f);
        auto b1 = f2.play (55, 0.8f); auto mf = spec (b1, 19200);
        const double e1 = lvl (mf, 196) - lvl (mb, 196), e3 = lvl (mf, 588) - lvl (mb, 588);
        std::printf ("  field decay on Spectra X at ~0.48 s: h1 %.1f dB, h3 %.1f dB\n", e1, e3);
        check (e1 < -2 && e3 < e1 - 4, "the partial field works in Spectra X");
        // advanced unison: Beat Lock 1 -> partial 3 spreads like partial 1
        Rig<ResynthXNode> u ("resynth_x");
        u.node->loadAudio (tone (2.0f), SR, "A"); u.node->waitReady (120000);
        u.set ("Playback", 1); u.set ("Neural", 0); u.set ("Unison", 5); u.set ("Detune", 1.0f);
        auto spreadAt = [&] (const std::vector<double>& mm, double hz) { const double bw = SR / 16384.0; double s = 0, s1 = 0, s2 = 0; for (int k = (int) ((hz - 60) / bw); k <= (int) ((hz + 60) / bw); ++k) { const double e = mm[(size_t) k] * mm[(size_t) k], fr = k * bw - hz; s += e; s1 += e * fr; s2 += e * fr * fr; } return std::sqrt (std::max (0.0, s2 / s - (s1 / s) * (s1 / s))); };
        auto c0 = u.play (55, 1.0f); auto mc = spec (c0, 24000, 16384);
        Rig<ResynthXNode> u2 ("resynth_x"); u2.node->loadAudio (tone (2.0f), SR, "A"); u2.node->waitReady (120000);
        u2.set ("Playback", 1); u2.set ("Neural", 0); u2.set ("Unison", 5); u2.set ("Detune", 1.0f);
        u2.set ("Beat Lock", 1); auto c1 = u2.play (55, 1.0f); auto ml = spec (c1, 24000, 16384);
        std::printf ("  unison spread h1 / h3: cents %.2f / %.2f Hz, Beat Lock 1 %.2f / %.2f Hz\n", spreadAt (mc, 196), spreadAt (mc, 588), spreadAt (ml, 196), spreadAt (ml, 588));
        check (spreadAt (mc, 588) > 2 * spreadAt (mc, 196) && spreadAt (ml, 588) < 1.5 * spreadAt (ml, 196) + 0.3, "Beat Lock in Spectra X unison");
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
