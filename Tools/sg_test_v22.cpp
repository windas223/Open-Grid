// v22 tests: Shape Filter (shape / filter tables, oversampling lanes, latency, alignment, aliasing),
// Reverser, AM / RM (+ frequency shift), Stutter, Mangler, fuzz
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <functional>
#include <chrono>
#include <random>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

// runs one module directly (no engine: exact gate timing, no DC blocker)
struct Rig
{
    std::unique_ptr<Node> n; GlobalInfo gi; float sr;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Rig (const char* id, float rate = SR) : sr (rate)
    {
        n = Registry::get().create (id);
        n->prepare (sr); n->setVoiceReserve (1);
        gi.sampleRate = sr;
        ib.assign (n->spec.ins.size() * 2, std::vector<float> (64)); ob.assign (std::max<size_t> (1, n->spec.outs.size()) * 2, std::vector<float> (64));
        for (auto& b : ib) ip.push_back (b.data());
        for (auto& b : ob) op.push_back (b.data());
    }
    void set (int i, float v) { n->setParam (i, v); n->snapSmoothing(); }
    // fill (port, ch, sample index) -> input value; returns left and right outputs
    void run (int N, const std::function<float (int, int, int)>& fill, std::vector<float>& L, std::vector<float>& R)
    {
        L.assign ((size_t) N, 0.0f); R.assign ((size_t) N, 0.0f);
        for (int o = 0; o < N; o += 64)
        {
            const int len = std::min (64, N - o);
            for (size_t p = 0; p < n->spec.ins.size(); ++p)
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < len; ++i) ib[p * 2 + (size_t) ch][(size_t) i] = fill ((int) p, ch, o + i);
            Ctx c; c.n = len; c.sr = sr; c.voice = 0; c.gi = &gi; c.perVoice = false;
            n->process (c, ip.data(), op.data());
            gi.ppq += len * gi.bpm / 60.0 / sr;
            for (int i = 0; i < len; ++i) { L[(size_t) (o + i)] = ob[0][(size_t) i]; R[(size_t) (o + i)] = ob[1][(size_t) i]; }
        }
    }
    std::vector<float> runMono (int N, const std::function<float (int, int, int)>& fill) { std::vector<float> L, R; run (N, fill, L, R); return L; }
};
// amplitude of an integer frequency over exactly 1 s (integer cycles: no leakage)
static float amp1s (const std::vector<float>& x, double f, int from)
{
    double c = 0, s = 0;
    for (int i = 0; i < 48000; ++i) { const double w = 2.0 * M_PI * f * i / SR; c += x[(size_t) (from + i)] * std::cos (w); s += x[(size_t) (from + i)] * std::sin (w); }
    return (float) (2.0 * std::sqrt (c * c + s * s) / 48000.0);
}
static float sig (int i) { return 0.5f * std::sin (0.05f * i) + 0.3f * std::sin (0.31f * i + 1.0f) + 0.1f * std::sin (1.3f * i + 0.3f); }
static bool finiteAll (const std::vector<float>& x, float lim) { for (float v : x) if (! std::isfinite (v) || std::abs (v) > lim) return false; return true; }

int main()
{
    std::printf ("[Shape Filter: latency]\n");
    {
        Rig r ("shape_filter");
        const float want[5] = { 89.0f, 0.0f, 79.0f, 86.0f, 89.0f };
        bool ok = true;
        for (int m = 0; m < 5; ++m) { r.set (9, (float) m); ok &= std::abs (r.n->latencySamples() - want[m]) < 1e-4f; }
        CHECK (ok, "reported latency Auto 89 / Off 0 / 2x 79 / 4x 86 / 8x 89");
        Engine e; e.prepare (SR, 256); Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, sf = p.add ("shape_filter", 100, 0)->id, am = p.add ("am_rm", 200, 0)->id, out = p.add ("audio_out", 300, 0)->id;
        p.connect (a, 0, sf, 0); p.connect (sf, 0, am, 0); p.connect (am, 0, out, 0);
        e.rebuild (p);
        CHECK (e.pathLatency() == 168, "engine path latency Shape Filter (Auto) + AM / RM (Auto) = %d (want 168)", e.pathLatency());
        CHECK (p.find (sf)->node->spec.ins.size() > 2, "knobs got modulation inputs (%d inputs)", (int) p.find (sf)->node->spec.ins.size());
    }

    std::printf ("[Shape Filter: every lane delays exactly its latency, dry / wet aligned]\n");
    {
        const char* names[5] = { "Auto", "Off", "2x", "4x", "8x" };
        for (int m = 0; m < 5; ++m)
        {
            Rig r ("shape_filter");
            r.set (0, 0.0f); r.set (1, 0.0f); r.set (9, (float) m); r.set (10, 0.5f);        // 0 dB soft, Mix 50 %
            const float lat = r.n->latencySamples();
            const int N = 24000;
            auto x = [] (int i) { return 0.01f * (std::sin (0.026f * i) + 0.5f * std::sin (0.071f * i + 0.4f)); };   // ~200 / 540 Hz, linear region
            auto y = r.runMono (N, [&] (int p, int, int i) { return p == 0 ? x (i) : 60.0f; });
            const int lane = shapeFilterLane (*r.n, 0);
            // compare with the input delayed by the latency (fractional: linear interpolation)
            double err = 0, ref = 0;
            for (int i = 4000; i < N; ++i)
            {
                const double d = i - lat; const int k = (int) std::floor (d); const double f = d - k;
                const double want = x (k) * (1 - f) + x (k + 1) * f;
                err += (y[(size_t) i] - want) * (y[(size_t) i] - want); ref += want * want;
            }
            CHECK (err / ref < 1e-7, "%-4s (lane %d): output = input delayed %.2f samples, error %.1f dB", names[m], lane, lat, 10 * std::log10 (err / ref + 1e-30));
        }
    }

    std::printf ("[Shape Filter: oversampling removes aliasing]\n");
    {
        auto aliasDb = [] (int mode, float& fund, int& lane)
        {
            Rig r ("shape_filter");
            r.set (0, 30.0f); r.set (1, 2.0f); r.set (2, 0.0f); r.set (9, (float) mode);      // hard clip, +30 dB
            auto y = r.runMono (60000, [] (int p, int, int i) { return p == 0 ? 0.5f * std::sin (2.0f * kPi * 5000.0f * i / SR) : 60.0f; });
            lane = shapeFilterLane (*r.n, 0);
            fund = amp1s (y, 5000, 9000);
            double pa = 0;
            for (int k = 5; k < 60; k += 2)
            {
                double f = std::fmod (5000.0 * k, 48000.0); if (f > 24000) f = 48000 - f;
                if (std::fmod (f, 5000.0) == 0.0 || f < 100) continue;
                const float a = amp1s (y, f, 9000); pa += a * a;
            }
            return 10.0 * std::log10 (pa / (fund * fund) + 1e-30);
        };
        float f0, fA, f8; int l0, lA, l8;
        const double off = aliasDb (1, f0, l0), au = aliasDb (0, fA, lA), x8 = aliasDb (4, f8, l8);
        std::printf ("        alias power vs fundamental: Off %.1f dB, Auto %.1f dB (lane %d), 8x %.1f dB\n", off, au, lA, x8);
        CHECK (lA == 3, "Auto picks 8x for a hard clip at +30 dB (lane %d)", lA);
        CHECK (off - au > 20.0, "Auto removes %.1f dB of aliasing (want > 20; a near-brickwall clip still folds a little at 8x)", off - au);
        CHECK (std::abs (20 * std::log10 (fA / f0)) < 0.5f, "same fundamental level with and without oversampling (%.2f dB)", 20 * std::log10 (fA / f0));
        Rig q ("shape_filter"); q.set (0, -12.0f); q.set (1, 0.0f);
        q.runMono (4096, [] (int p, int, int i) { return p == 0 ? 0.3f * std::sin (0.1f * i) : 60.0f; });
        CHECK (shapeFilterLane (*q.n, 0) == 0, "Auto stays at 1x for a gentle soft shape (lane %d)", shapeFilterLane (*q.n, 0));
        Rig h ("shape_filter", 192000); h.set (0, 30.0f); h.set (1, 4.0f);
        h.runMono (8192, [] (int p, int, int i) { return p == 0 ? 0.3f * std::sin (0.01f * i) : 60.0f; });
        CHECK (shapeFilterLane (*h.n, 0) == 1, "at 192 kHz Auto needs only 2x for a hard fold (lane %d)", shapeFilterLane (*h.n, 0));
    }

    std::printf ("[Shape Filter: Auto switches lanes while playing without clicks]\n");
    {
        Rig r ("shape_filter");
        r.set (0, 0.0f); r.set (1, 0.0f); r.set (9, 0.0f);
        const int N = 96000;
        std::vector<float> y, L, R; y.reserve (N);
        // a slow sine through a soft shape; drive jumps from 0 to +30 dB mid-way (lane 0 -> 2), the level is compensated
        auto x = [] (int i) { return 0.2f * std::sin (2.0f * kPi * 110.0f * i / SR); };
        r.run (48000, [&] (int p, int, int i) { return p == 0 ? x (i) : 60.0f; }, L, R); y = L;
        const int laneA = shapeFilterLane (*r.n, 0);
        r.set (0, 30.0f);
        r.run (48000, [&] (int p, int, int i) { return p == 0 ? x (i + 48000) : 60.0f; }, L, R); y.insert (y.end(), L.begin(), L.end());
        const int laneB = shapeFilterLane (*r.n, 0);
        float maxStep = 0; for (int i = 49000; i < N; ++i) maxStep = std::max (maxStep, std::abs (y[(size_t) i] - y[(size_t) i - 1]));
        CHECK (laneA == 0 && laneB >= 2, "lane %d -> %d after the drive jump", laneA, laneB);
        CHECK (finiteAll (y, 2.0f) && maxStep < 0.05f, "no click across the switch (largest step %.4f)", maxStep);
    }

    std::printf ("[Shape Filter: filter table]\n");
    {
        auto gainAt = [] (int type, float fc, float res, float f)
        {
            Rig r ("shape_filter");
            r.set (0, 0.0f); r.set (1, 0.0f); r.set (9, 1.0f); r.set (4, (float) type); r.set (6, fc); r.set (7, res);
            auto y = r.runMono (60000, [&] (int p, int, int i) { return p == 0 ? 0.002f * std::sin (2.0f * kPi * f * i / SR) : 60.0f; });
            return amp1s (y, f, 9000) / 0.002f;
        };
        const float lp200 = gainAt (2, 1000, 0, 200), lp4k = gainAt (2, 1000, 0, 4000), hp100 = gainAt (4, 1000, 0, 100), hp5k = gainAt (4, 1000, 0, 5000);
        const float pk = gainAt (7, 1000, 0.5f, 1000), nt = gainAt (6, 1000, 0.3f, 1000), bp = gainAt (5, 1000, 0.5f, 1000), ap = gainAt (9, 1000, 0.5f, 3000);
        CHECK (lp200 > 0.97f && lp4k < 0.006f, "LP 24 at 1 kHz: 200 Hz x%.3f, 4 kHz %.1f dB", lp200, 20 * std::log10 (lp4k));
        CHECK (hp5k > 0.97f && hp100 < 0.001f, "HP 24 at 1 kHz: 5 kHz x%.3f, 100 Hz %.1f dB", hp5k, 20 * std::log10 (hp100));
        CHECK (std::abs (20 * std::log10 (pk) - 12.0f) < 0.3f, "Peak: %.2f dB at the cutoff (want +12)", 20 * std::log10 (pk));
        CHECK (nt < 0.01f && std::abs (bp - 1.0f) < 0.02f && std::abs (ap - 1.0f) < 0.01f, "Notch %.4f, Band x%.3f, Allpass x%.3f at their frequencies", nt, bp, ap);
        Rig k ("shape_filter"); k.set (0, 0.0f); k.set (9, 1.0f); k.set (4, 1.0f); k.set (6, 500.0f); k.set (7, 0.0f); k.set (8, 1.0f);
        auto y = k.runMono (60000, [&] (int p, int, int i) { return p == 0 ? 0.002f * std::sin (2.0f * kPi * 2000.0f * i / SR) : 84.0f; });
        CHECK (std::abs (amp1s (y, 2000, 9000) / 0.002f - 0.707f) < 0.03f, "Key Track: note 84 moves a 500 Hz LP 12 to 2 kHz (x%.3f at 2 kHz, want 0.707)", amp1s (y, 2000, 9000) / 0.002f);
    }

    std::printf ("[Shape Filter: 16 shapes x 10 filters x 3 routes stay finite]\n");
    {
        bool ok = true; int bad = -1;
        for (int sh = 0; sh < 16 && ok; ++sh)
            for (int ft = 0; ft < 10 && ok; ++ft)
                for (int rt = 0; rt < 3 && ok; ++rt)
                {
                    Rig r ("shape_filter");
                    r.set (0, 48.0f); r.set (1, (float) sh + 0.5f); r.set (2, (sh * 7 % 10) / 10.0f); r.set (3, 0.3f);
                    r.set (4, (float) ft); r.set (5, (float) rt); r.set (6, 6000.0f); r.set (7, 1.0f);
                    auto y = r.runMono (2048, [] (int p, int, int i) { return p == 0 ? sig (i) : 60.0f; });
                    if (! finiteAll (y, 20.0f)) { ok = false; bad = sh * 100 + ft * 10 + rt; }
                }
        CHECK (ok, "480 combinations at +48 dB, full resonance (first bad %d)", bad);
    }

    std::printf ("[Reverser]\n");
    {
        Rig r ("reverser");
        r.set (2, 100.0f); r.set (3, 1.0f);                                      // 100 ms chunks (4800), 1 ms fade
        auto y = r.runMono (30000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        double e = 0; for (int g = 1; g < 5; ++g) for (int k = 100; k < 4700; ++k) e = std::max (e, (double) std::abs (y[(size_t) (g * 4800 + k)] - sig (g * 4800 - 1 - k)));
        CHECK (e < 1e-5, "Chunk: every chunk is the previous one backwards (max error %.1e)", e);
        Rig r2 ("reverser"); r2.set (2, 100.0f); r2.set (3, 1.0f); r2.set (4, 2.0f);
        y = r2.runMono (30000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int g = 2; g < 5; ++g) for (int k = 100; k < 4700; ++k) e = std::max (e, (double) std::abs (y[(size_t) (g * 4800 + k)] - sig (g * 4800 - 1 - 2 * k)));
        CHECK (e < 1e-5, "Chunk at Speed 2: reads backwards twice as fast (max error %.1e)", e);
        Rig r3 ("reverser"); r3.set (0, 1.0f); r3.set (3, 5.0f);                 // Gate Rewind, 5 ms fade (240)
        const int G = 20000, U = 26000;
        y = r3.runMono (34000, [&] (int p, int, int i) { return p == 0 ? sig (i) : (i >= G && i < U ? 1.0f : 0.0f); });
        double er = 0, ed = 0;
        for (int k = 240; k < U - G; ++k) er = std::max (er, (double) std::abs (y[(size_t) (G + k)] - sig (G - 1 - k)));
        for (int i = 0; i < G; ++i) ed = std::max (ed, (double) std::abs (y[(size_t) i] - sig (i)));
        for (int i = U + 300; i < 34000; ++i) ed = std::max (ed, (double) std::abs (y[(size_t) i] - sig (i)));
        CHECK (er < 1e-5 && ed < 1e-6, "Gate Rewind: runs backwards from the gate (error %.1e), dry before / after (%.1e)", er, ed);
        Rig r4 ("reverser"); r4.set (0, 2.0f); r4.set (2, 300.0f);
        y = r4.runMono (40000, [&] (int p, int, int i) { return p == 0 ? sig (i) : (i >= G && i < 32000 ? 1.0f : 0.0f); });
        double eb = 0; for (int i = 33000; i < 40000; ++i) eb = std::max (eb, (double) std::abs (y[(size_t) i] - sig (i)));
        CHECK (finiteAll (y, 2.0f) && eb < 1e-6, "Backspin: finite, back to dry after the release (%.1e)", eb);
        Rig r5 ("reverser"); r5.set (5, 0.9f); r5.set (2, 30.0f);
        y = r5.runMono (96000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        CHECK (finiteAll (y, 20.0f), "Feedback 0.9 stays bounded");
        Rig r6 ("reverser"); r6.set (1, 5.0f); r6.gi.playing = true; r6.gi.bpm = 120;      // 1/4 at 120 = 24000
        y = r6.runMono (80000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int k = 1000; k < 23000; ++k) e = std::max (e, (double) std::abs (y[(size_t) (48000 + k)] - sig (48000 - 1 - k)));
        CHECK (e < 1e-5, "Sync 1/4 with the host playing: chunks on the beat (error %.1e)", e);
    }

    std::printf ("[AM / RM]\n");
    {
        auto run = [] (int mode, int wave, float freq, float morph, int os, float inF, std::vector<float>& y, float pitch = 60, int track = 0, float ratio = 1)
        {
            Rig r ("am_rm");
            r.set (0, (float) mode); r.set (1, (float) wave); r.set (2, freq); r.set (5, morph); r.set (8, (float) os); r.set (3, (float) track); r.set (4, ratio);
            y = r.runMono (60000, [&] (int p, int, int i) { return p == 0 ? 0.5f * std::sin (2.0f * kPi * inF * i / SR) : p == 2 ? pitch : 0.0f; });
            return r.n->latencySamples();
        };
        std::vector<float> y;
        run (0, 0, 1000, 1, 1, 300, y);
        CHECK (std::abs (amp1s (y, 700, 9000) - 0.25f) < 0.005f && std::abs (amp1s (y, 1300, 9000) - 0.25f) < 0.005f && amp1s (y, 300, 9000) < 0.001f,
               "RM: 300 Hz x 1 kHz -> 700 %.3f + 1300 %.3f, input gone (%.4f)", amp1s (y, 700, 9000), amp1s (y, 1300, 9000), amp1s (y, 300, 9000));
        run (0, 0, 1000, 0, 1, 300, y);
        CHECK (std::abs (amp1s (y, 300, 9000) - 0.25f) < 0.005f && std::abs (amp1s (y, 700, 9000) - 0.125f) < 0.005f,
               "AM: input stays (%.3f), sidebands half as loud (%.3f)", amp1s (y, 300, 9000), amp1s (y, 700, 9000));
        run (1, 0, 200, 1, 1, 1000, y);
        const float up = amp1s (y, 1200, 9000), upImg = amp1s (y, 800, 9000);
        run (2, 0, 200, 1, 1, 1000, y);
        const float dn = amp1s (y, 800, 9000), dnImg = amp1s (y, 1200, 9000);
        CHECK (up > 0.45f && 20 * std::log10 (up / upImg) > 35, "Shift Up 200 Hz: 1 kHz -> 1.2 kHz (x%.3f, other sideband %.1f dB down)", up / 0.5f, 20 * std::log10 (up / upImg));
        CHECK (dn > 0.45f && 20 * std::log10 (dn / dnImg) > 35, "Shift Down 200 Hz: 1 kHz -> 800 Hz (x%.3f, other sideband %.1f dB down)", dn / 0.5f, 20 * std::log10 (dn / dnImg));
        run (0, 0, 1000, 1, 1, 100, y, 69, 1, 2.0f);
        CHECK (amp1s (y, 780, 9000) > 0.24f && amp1s (y, 980, 9000) > 0.24f, "Key Ratio: note 69 x 2 = 880 Hz carrier (780 / 980 Hz sidebands)");
        float la = run (0, 0, 1000, 1, 0, 300, y), lo = run (0, 0, 1000, 1, 1, 300, y);
        CHECK (la == 79.0f && lo == 0.0f, "latency Auto %.0f, Off %.0f", la, lo);
        // bright carrier: oversampling cuts the aliased products (detuned carrier: aliases miss the wanted products)
        auto alias2 = [&] (int os)
        {
            run (0, 2, 3070, 1, os, 7000, y);
            // wanted products: 7000 + k * 3070 for |7000 + k * 3070| < 24000; everything else that is loud is an alias
            double pw = 0, pa = 0;
            std::vector<double> wanted;
            for (int k = -12; k <= 12; ++k) { const double f = std::abs (7000.0 + k * 3070.0); if (f > 0 && f < 24000) wanted.push_back (f); }
            for (int f = 10; f < 24000; f += 10)
            {
                const float a = amp1s (y, f, 9000);
                bool w = false; for (double q : wanted) w |= std::abs (q - f) < 1.0;
                (w ? pw : pa) += a * a;
            }
            return 10 * std::log10 (pa / pw + 1e-30);
        };
        const double aOff = alias2 (1), a2 = alias2 (0);
        CHECK (aOff - a2 > 6.0, "saw carrier: Auto 2x cuts aliasing by %.1f dB (Off %.1f dB, Auto %.1f dB)", aOff - a2, aOff, a2);
        Rig r ("am_rm"); r.set (1, 4.0f); r.set (5, 1.0f); r.set (8, 1.0f);
        y = r.runMono (60000, [] (int p, int, int i) { return p == 0 ? 0.5f * std::sin (2.0f * kPi * 500.0f * i / SR) : p == 1 ? std::sin (2.0f * kPi * 2000.0f * i / SR) : 60.0f; });
        CHECK (std::abs (amp1s (y, 1500, 9000) - 0.25f) < 0.005f, "external Carrier input rings (1500 Hz %.3f)", amp1s (y, 1500, 9000));
        std::vector<float> L, R; Rig s ("am_rm"); s.set (7, 90.0f); s.set (8, 1.0f);
        s.run (4800, [] (int p, int, int) { return p == 0 ? 1.0f : 60.0f; }, L, R);
        double corr = 0; for (int i = 0; i < 4800; ++i) corr += L[(size_t) i] * R[(size_t) i];
        CHECK (std::abs (corr) / 4800 < 0.02, "Stereo 90 deg: left / right carriers in quadrature (corr %.3f)", corr / 4800);
    }

    std::printf ("[Stutter]\n");
    {
        Rig r ("stutter"); r.set (0, 2.0f);                                      // Always, 1/16 slices (6000), 1/4 steps (24000)
        auto y = r.runMono (72000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        double e = 0;
        for (int st = 0; st < 3; ++st) for (int rp = 1; rp < 4; ++rp) for (int t = 200; t < 5800; ++t)
            e = std::max (e, (double) std::abs (y[(size_t) (st * 24000 + rp * 6000 + t)] - sig (st * 24000 + t)));
        double el = 0; for (int t = 0; t < 5800; ++t) el = std::max (el, (double) std::abs (y[(size_t) (24000 + t)] - sig (24000 + t)));
        CHECK (e < 1e-5 && el < 1e-6, "Always: each step repeats its first 1/16 four times (error %.1e, live slice %.1e)", e, el);
        Rig r0 ("stutter"); r0.set (3, 0.0f);
        y = r0.runMono (60000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int i = 0; i < 60000; ++i) e = std::max (e, (double) std::abs (y[(size_t) i] - sig (i)));
        CHECK (e == 0.0, "Random with Chance 0 = untouched");
        Rig rp ("stutter"); rp.set (0, 2.0f); rp.set (5, 12.0f);
        y = rp.runMono (24000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int t = 200; t < 2900; ++t) e = std::max (e, (double) std::abs (y[(size_t) (6000 + t)] - sig (2 * t)));
        CHECK (e < 1e-5, "Pitch +12: the first repeat plays an octave up (error %.1e)", e);
        Rig rr ("stutter"); rr.set (0, 2.0f); rr.set (7, 1.0f);
        y = rr.runMono (24000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int t = 200; t < 5800; ++t) e = std::max (e, (double) std::abs (y[(size_t) (6000 + t)] - sig (5999 - t)));
        CHECK (e < 1e-5, "Reverse 1: repeats play backwards (error %.1e)", e);
        Rig rg ("stutter"); rg.set (0, 0.0f);
        y = rg.runMono (30000, [] (int p, int, int i) { return p == 0 ? sig (i) : (i >= 3000 && i < 21000 ? 1.0f : 0.0f); });
        e = 0; for (int t = 200; t < 5800; ++t) e = std::max (e, (double) std::abs (y[(size_t) (3000 + 6000 + t)] - sig (3000 + t)));
        double ed = 0; for (int i = 21500; i < 30000; ++i) ed = std::max (ed, (double) std::abs (y[(size_t) i] - sig (i)));
        CHECK (e < 1e-5 && ed < 1e-6, "Gate: captures at the gate (error %.1e), dry after it (%.1e)", e, ed);
        Rig rs ("stutter"); rs.set (0, 2.0f); rs.set (6, 0.5f); rs.set (4, 0.7f); rs.set (8, 0.5f);
        y = rs.runMono (48000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        CHECK (finiteAll (y, 1.5f), "Shrink 0.5 + Decay + Gate: finite and never louder than the input");
        auto seeded = [] (int seed) { Rig q ("stutter"); q.set (11, (float) seed); q.set (3, 0.5f); q.gi.playing = true;
                                      return q.runMono (240000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; }); };
        CHECK (seeded (42) == seeded (42) && seeded (42) != seeded (43), "Seed 42 repeats exactly at the same song position, Seed 43 differs");
    }

    std::printf ("[Mangler]\n");
    {
        auto mk = [] (int seed, float chaos) { auto q = std::make_unique<Rig> ("mangler"); q->set (2, (float) seed); q->set (0, chaos); q->gi.playing = true; return q; };
        auto fill = [] (int p, int, int i) { return p == 0 ? sig (i) : 1.0f; };
        auto a = mk (7, 1.0f)->runMono (240000, fill), b = mk (7, 1.0f)->runMono (240000, fill), c = mk (8, 1.0f)->runMono (240000, fill);
        CHECK (a == b && a != c, "Seed 7 makes the same pattern twice, Seed 8 a different one");
        auto z = mk (7, 0.0f)->runMono (48000, fill);
        double e = 0; for (int i = 0; i < 48000; ++i) e = std::max (e, (double) std::abs (z[(size_t) i] - sig (i)));
        CHECK (e == 0.0, "Chaos 0 = untouched");
        const char* fxn[8] = { "Stutter", "Reverse", "Crush", "Tape Stop", "Pitch", "Dropout", "Filter", "Ring" };
        bool all = true; std::string bad;
        for (int f = 0; f < 8; ++f)
        {
            auto q = mk (3, 1.0f); q->set (11, 1.0f);
            for (int w = 0; w < 8; ++w) q->set (3 + w, w == f ? 1.0f : 0.0f);
            std::vector<float> L, R;
            q->run (12000 + 6000, fill, L, R);
            const int fx = manglerFx (*q->n, 0);
            auto y = q->runMono (120000, fill);
            if (fx != f + 1 || ! finiteAll (y, 2.0f)) { all = false; bad += std::string (fxn[f]) + " "; }
        }
        CHECK (all, "each effect alone plays and stays finite at Intensity 1 %s", bad.c_str());
        auto q = mk (5, 1.0f); for (int w = 0; w < 8; ++w) q->set (3 + w, w == 1 ? 1.0f : 0.0f);
        auto y = q->runMono (36000, fill);
        e = 0; for (int t = 300; t < 11500; ++t) e = std::max (e, (double) std::abs (y[(size_t) (12000 + t)] - sig (11999 - t)));
        CHECK (e < 1e-5, "Reverse plays the previous step backwards (error %.1e)", e);
        auto g = mk (5, 1.0f);
        auto y2 = g->runMono (48000, [] (int p, int, int i) { return p == 0 ? sig (i) : 0.0f; });
        e = 0; for (int i = 0; i < 48000; ++i) e = std::max (e, (double) std::abs (y2[(size_t) i] - sig (i)));
        CHECK (e == 0.0, "Enable low = untouched");
    }

    std::printf ("[fuzz: random knobs every block, 4 sample rates]\n");
    {
        std::mt19937 rng (1234);
        const char* ids[5] = { "shape_filter", "reverser", "am_rm", "stutter", "mangler" };
        const float rates[4] = { 44100, 48000, 96000, 192000 };
        bool ok = true; std::string bad;
        for (int it = 0; it < 120 && ok; ++it)
        {
            const char* id = ids[it % 5];
            Rig r (id, rates[(it / 5) % 4]);
            const int np = r.n->numParams();
            std::uniform_real_distribution<float> u (0, 1);
            r.gi.playing = (it & 1) != 0;
            for (int blk = 0; blk < 60 && ok; ++blk)
            {
                for (int k = 0; k < 3; ++k) { const int pi = (int) (u (rng) * np) % np; const auto& ps = r.n->spec.params[(size_t) pi];
                                              r.n->setParam (pi, ps.minV + (ps.maxV - ps.minV) * u (rng)); }
                r.n->updateSmoothing (0.3f);
                auto y = r.runMono (256, [&] (int p, int ch, int i) { return p == 0 ? (ch ? -1.0f : 1.0f) * sig (i + blk * 256) * 1.5f : p == 1 ? (float) ((i / 3000) & 1) : 60.0f; });
                if (! finiteAll (y, 50.0f)) { ok = false; bad = id; }
            }
        }
        CHECK (ok, "120 modules x 60 blocks of random settings stay finite %s", bad.c_str());
    }

    std::printf ("[cpu]\n");
    {
        for (int m : { 1, 2, 4 })
        {
            Rig r ("shape_filter"); r.set (9, (float) m); r.set (4, 2.0f); r.set (5, 2.0f); r.set (1, 7.5f);
            const auto t0 = std::chrono::steady_clock::now();
            r.runMono (48000 * 4, [] (int p, int, int i) { return p == 0 ? sig (i) : 60.0f; });
            const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 4.0;
            std::printf ("        Shape Filter stereo %s, LP 24 pre + post, morphing shape: %.2f %% of one core\n", m == 1 ? "1x" : m == 2 ? "2x" : "8x", s * 100);
        }
    }

    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
