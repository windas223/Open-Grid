// v23 tests: Pitch Shifter (accuracy, harmonic purity, formants, stereo, latency, granular),
// Formant Shifter, Band Split (minimum / linear phase reconstruction, slopes), Band Merge, fuzz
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

struct Rig
{
    std::unique_ptr<Node> n; GlobalInfo gi; float sr;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Rig (const char* id, float rate = SR) : sr (rate)
    {
        n = Registry::get().create (id); n->prepare (sr); n->setVoiceReserve (1); gi.sampleRate = sr;
        ib.assign (n->spec.ins.size() * 2, std::vector<float> (64)); ob.assign (n->spec.outs.size() * 2, std::vector<float> (64));
        for (auto& b : ib) ip.push_back (b.data());
        for (auto& b : ob) op.push_back (b.data());
    }
    void set (int i, float v) { n->setParam (i, v); n->snapSmoothing(); }
    // returns every output port / channel: out[port * 2 + ch]
    std::vector<std::vector<float>> run (int N, const std::function<float (int, int, int)>& fill)
    {
        std::vector<std::vector<float>> y (ob.size(), std::vector<float> ((size_t) N));
        for (int o = 0; o < N; o += 64)
        {
            const int len = std::min (64, N - o);
            for (size_t p = 0; p < n->spec.ins.size(); ++p)
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < len; ++i) ib[p * 2 + (size_t) ch][(size_t) i] = fill ((int) p, ch, o + i);
            Ctx c; c.n = len; c.sr = sr; c.gi = &gi; c.perVoice = false;
            n->process (c, ip.data(), op.data());
            for (size_t k = 0; k < ob.size(); ++k) for (int i = 0; i < len; ++i) y[k][(size_t) (o + i)] = ob[k][(size_t) i];
        }
        return y;
    }
};
// Hann-windowed amplitude of a sinusoid at f (any frequency) over [from, from + len)
static double ampH (const std::vector<float>& x, double f, int from, int len)
{
    double c = 0, s = 0, ws = 0;
    for (int i = 0; i < len; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2 * M_PI * i / len), ph = 2 * M_PI * f * (from + i) / SR;
        c += w * x[(size_t) (from + i)] * std::cos (ph); s += w * x[(size_t) (from + i)] * std::sin (ph); ws += w;
    }
    return 2.0 * std::sqrt (c * c + s * s) / ws;
}
static double peakFreq (const std::vector<float>& x, double lo, double hi, int from, int len)
{
    double best = 0, bf = lo;
    for (double f = lo; f <= hi; f += 0.5) { const double a = ampH (x, f, from, len); if (a > best) { best = a; bf = f; } }
    for (double f = bf - 0.5; f <= bf + 0.5; f += 0.02) { const double a = ampH (x, f, from, len); if (a > best) { best = a; bf = f; } }
    return bf;
}
static double powerOf (const std::vector<float>& x, int from, int len) { double p = 0; for (int i = 0; i < len; ++i) p += (double) x[(size_t) (from + i)] * x[(size_t) (from + i)]; return p / len; }
// share of the power that sits on the wanted sinusoids (dB SNR: wanted / everything else)
static double purityDb (const std::vector<float>& y, const std::vector<double>& fs, int from, int len)
{
    // fit every wanted sinusoid (Hann-weighted amplitude and phase), subtract, compare the weighted powers
    std::vector<double> r ((size_t) len);
    for (int i = 0; i < len; ++i) r[(size_t) i] = y[(size_t) (from + i)];
    double ws = 0; for (int i = 0; i < len; ++i) ws += 0.5 - 0.5 * std::cos (2 * M_PI * i / len);
    for (double f : fs)
    {
        double c = 0, s = 0;
        for (int i = 0; i < len; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * M_PI * i / len), ph = 2 * M_PI * f * (from + i) / SR;
                                        c += w * y[(size_t) (from + i)] * std::cos (ph); s += w * y[(size_t) (from + i)] * std::sin (ph); }
        const double ac = 2 * c / ws, as = 2 * s / ws;
        for (int i = 0; i < len; ++i) { const double ph = 2 * M_PI * f * (from + i) / SR; r[(size_t) i] -= ac * std::cos (ph) + as * std::sin (ph); }
    }
    double py = 0, pr = 0;
    for (int i = 0; i < len; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * M_PI * i / len); py += w * y[(size_t) (from + i)] * y[(size_t) (from + i)]; pr += w * r[(size_t) i] * r[(size_t) i]; }
    return 10 * std::log10 (py / std::max (1e-30, pr));
}
// vowel-like source: harmonics of f0 shaped by three formants
static double vowelEnv (double f) { auto r = [] (double f, double F, double bw, double a) { return a / (1 + ((f - F) / bw) * ((f - F) / bw)); };
                                    return 0.02 + r (f, 700, 110, 1.0) + r (f, 1220, 130, 0.5) + r (f, 2600, 180, 0.25); }
static float vowel (double f0, int i)
{
    double y = 0;
    for (int k = 1; k * f0 < 5000; ++k) y += vowelEnv (k * f0) * std::sin (2 * M_PI * k * f0 * i / SR + 0.7 * k * k);
    return (float) (0.25 * y);
}
// mean |dB error| of output harmonics (k * f0out) against an envelope, after removing the best constant offset
static double envErrDb (const std::vector<float>& y, double f0out, const std::function<double (double)>& env, int from, int len)
{
    std::vector<double> d;
    for (int k = 1; k * f0out < 3500; ++k)
    {
        const double f = k * f0out; if (f < 200) continue;
        const double a = ampH (y, f, from, len);
        d.push_back (20 * std::log10 (a + 1e-9) - 20 * std::log10 (env (f)));
    }
    std::vector<double> s = d; std::sort (s.begin(), s.end());
    const double off = s[s.size() / 2];
    double e = 0; for (double v : d) e += std::abs (v - off);
    return e / (double) d.size();
}
static bool finiteAll (const std::vector<float>& x, float lim) { for (float v : x) if (! std::isfinite (v) || std::abs (v) > lim) return false; return true; }

int main()
{
    const int L = 48000;                          // analysis length (1 s)
    std::printf ("[Pitch Shifter: accuracy]\n");
    {
        for (float st : { 7.0f, -5.0f, 12.0f, -12.0f, 0.37f })
        {
            Rig r ("pitch_shifter"); r.set (0, st); r.set (3, 0.0f);
            const double f0 = 500, want = f0 * std::exp2 (st / 12.0);
            auto y = r.run (3 * L, [&] (int p, int, int i) { return p == 0 ? 0.5f * (float) std::sin (2 * M_PI * f0 * i / SR) : 60.0f; })[0];
            const double pf = peakFreq (y, want * 0.9, want * 1.1, L, L);
            const double pure = purityDb (y, { want }, L, L);
            CHECK (std::abs (pf - want) < 0.1 && pure > 50 && std::abs (ampH (y, want, L, L) - 0.5) < 0.02,
                   "%+6.2f st: 500 Hz -> %.2f Hz (want %.2f), level %.3f, purity %.1f dB", st, pf, want, ampH (y, want, L, L), pure);
        }
        Rig r ("pitch_shifter"); r.set (1, 50.0f); r.set (0, 2.0f); r.set (3, 0.0f);
        auto y = r.run (3 * L, [&] (int p, int, int i) { return p == 0 ? 0.5f * (float) std::sin (2 * M_PI * 400.0 * i / SR) : 60.0f; })[0];
        CHECK (std::abs (peakFreq (y, 420, 480, L, L) - 400 * std::exp2 (2.5 / 12)) < 0.1, "Fine +50 ct on +2 st = 2.5 st");
        Rig t ("pitch_shifter"); t.set (7, 1.0f); t.set (3, 0.0f);
        y = t.run (3 * L, [&] (int p, int, int i) { return p == 0 ? 0.5f * (float) std::sin (2 * M_PI * 300.0 * i / SR) : 67.0f; })[0];
        CHECK (std::abs (peakFreq (y, 400, 500, L, L) - 300 * std::exp2 (7.0 / 12)) < 0.1, "Track: note G4 (67) shifts by +7 st (harmonizer)");
    }

    std::printf ("[Pitch Shifter: harmonic material]\n");
    {
        const double f0 = 220;
        auto src = [&] (int i) { double y = 0; for (int k = 1; k <= 12; ++k) y += std::sin (2 * M_PI * k * f0 * i / SR + k) / k; return (float) (0.3 * y); };
        for (float st : { 5.0f, -7.0f, 12.0f })
            for (int win : { 1, 2 })
            {
                Rig r ("pitch_shifter"); r.set (0, st); r.set (3, 0.0f); r.set (6, (float) win);
                auto y = r.run (3 * L, [&] (int p, int, int i) { return p == 0 ? src (i) : 60.0f; })[0];
                std::vector<double> fs; const double ra = std::exp2 (st / 12.0);
                for (int k = 1; k <= 12; ++k) if (k * f0 * ra < 23000) fs.push_back (k * f0 * ra);
                const double pure = purityDb (y, fs, L, L);
                CHECK (pure > 30, "12-harmonic saw-like tone %+4.0f st, window %d: %.1f dB of the power on the shifted harmonics", st, 1024 << win, pure);
            }
    }

    std::printf ("[Pitch Shifter: formants]\n");
    {
        const double f0 = 150, ra = std::exp2 (7.0 / 12);
        Rig on ("pitch_shifter"), off ("pitch_shifter");
        on.set (0, 7.0f); off.set (0, 7.0f); off.set (3, 0.0f);
        auto fill = [&] (int p, int, int i) { return p == 0 ? vowel (f0, i) : 60.0f; };
        auto yOn = on.run (3 * L, fill)[0], yOff = off.run (3 * L, fill)[0];
        const double eOn = envErrDb (yOn, f0 * ra, vowelEnv, L, L);
        const double eOff = envErrDb (yOff, f0 * ra, vowelEnv, L, L), eOffMoved = envErrDb (yOff, f0 * ra, [&] (double f) { return vowelEnv (f / ra); }, L, L);
        CHECK (eOn < 2.5 && eOn < 0.5 * eOff, "Keep Formants On: +7 st vowel keeps its formants (%.2f dB from the original envelope; Off: %.2f dB)", eOn, eOff);
        CHECK (eOffMoved < 2.5, "Keep Formants Off: formants move with the pitch (%.2f dB from the shifted envelope)", eOffMoved);
        const double pure = purityDb (yOn, [&] { std::vector<double> v; for (int k = 1; k * f0 * ra < 5000 * ra && k * f0 * ra < 23000; ++k) v.push_back (k * f0 * ra); return v; }(), L, L);
        CHECK (pure > 25, "formant keeping leaves the harmonics clean (%.1f dB)", pure);
        Rig fs ("pitch_shifter"); fs.set (0, 0.0f); fs.set (2, 4.0f); fs.set (3, 1.0f);
        auto y = fs.run (3 * L, fill)[0];
        const double fr = std::exp2 (4.0 / 12);
        CHECK (envErrDb (y, f0, [&] (double f) { return vowelEnv (f / fr); }, L, L) < 2.5, "Pitch 0 + Formant +4: envelope moved up (%.2f dB from the target)",
               envErrDb (y, f0, [&] (double f) { return vowelEnv (f / fr); }, L, L));
    }

    std::printf ("[Pitch Shifter: latency, stereo, transients, granular]\n");
    {
        for (int win = 0; win < 3; ++win)
        {
            Rig r ("pitch_shifter"); r.set (6, (float) win);
            const int N = (int) r.n->latencySamples();
            auto x = [] (int i) { return 0.3f * std::sin (0.03f * i) + 0.2f * std::sin (0.7f * i + 1) + 0.1f * std::sin (2.1f * i); };
            auto y = r.run (40000, [&] (int p, int, int i) { return p == 0 ? x (i) : 60.0f; })[0];
            double e = 0, ref = 0; for (int i = 2 * N; i < 40000; ++i) { e += (y[(size_t) i] - x (i - N)) * (y[(size_t) i] - x (i - N)); ref += x (i) * x (i); }
            CHECK (N == 1024 << win && 10 * std::log10 (e / ref + 1e-30) < -100, "Pitch 0: exact pass, latency %d = window (error %.0f dB)", N, 10 * std::log10 (e / ref + 1e-30));
        }
        Rig r ("pitch_shifter"); r.set (0, 7.0f);
        auto y = r.run (2 * L, [] (int p, int, int i) { return p == 0 ? vowel (180, i) : 60.0f; });
        CHECK (y[0] == y[1], "mono in -> identical left / right out");
        Rig r2 ("pitch_shifter"); r2.set (0, 12.0f); r2.set (3, 0.0f);
        y = r2.run (3 * L, [] (int p, int ch, int i) { return p == 0 ? 0.4f * (float) std::sin (2 * M_PI * (ch ? 500.0 : 300.0) * i / SR) : 60.0f; });
        const double lW = ampH (y[0], 600, L, L), lX = ampH (y[0], 1000, L, L), rW = ampH (y[1], 1000, L, L), rX = ampH (y[1], 600, L, L);
        CHECK (20 * std::log10 (lW / lX) > 50 && 20 * std::log10 (rW / rX) > 50, "different L / R content stays apart (%.0f / %.0f dB)", 20 * std::log10 (lW / lX), 20 * std::log10 (rW / rX));
        // transients: clicks on a tone; with Transients the click energy stays concentrated
        auto conc = [] (float sens)
        {
            Rig q ("pitch_shifter"); q.set (0, -5.0f); q.set (4, sens); q.set (3, 0.0f); q.set (6, 2.0f);
            auto y = q.run (4 * L, [] (int p, int, int i) { return p == 0 ? 0.1f * (float) std::sin (2 * M_PI * 220 * i / SR) + ((i % 12000) < 40 ? 0.8f * std::exp (-(i % 12000) / 8.0f) : 0.0f) : 60.0f; })[0];
            Rig q2 ("pitch_shifter"); q2.set (0, -5.0f); q2.set (4, sens); q2.set (3, 0.0f); q2.set (6, 2.0f);
            auto t = q2.run (4 * L, [] (int p, int, int i) { return p == 0 ? 0.1f * (float) std::sin (2 * M_PI * 220 * i / SR) : 60.0f; })[0];
            for (size_t i = 0; i < y.size(); ++i) y[i] -= t[i];                          // the clicks' own response
            const int N = 4096; double in = 0, all = 0;
            for (int c = 8; c < 15; ++c)
            {
                const int t0 = c * 12000 + N;
                for (int d = -2400; d < 2400; ++d) { const double v = (double) y[(size_t) (t0 + d)] * y[(size_t) (t0 + d)]; all += v; if (d > -240 && d < 480) in += v; }
            }
            return in / all;
        };
        const double c0 = conc (0.0f), c1 = conc (1.0f);
        CHECK (c1 > 0.5 && c1 >= c0 - 0.02, "clicks stay clicks: %.0f %% of their energy within 15 ms (Transients 1), %.0f %% (Transients 0)", c1 * 100, c0 * 100);
        Rig g ("pitch_shifter"); g.set (5, 1.0f); g.set (0, 12.0f);
        y = g.run (3 * L, [] (int p, int, int i) { return p == 0 ? 0.5f * (float) std::sin (2 * M_PI * 440.0 * i / SR) : 60.0f; });
        const double gW = ampH (y[0], 880, L, L), gX = ampH (y[0], 440, L, L);
        CHECK (g.n->latencySamples() == 0.0f && gW > 0.3 && 20 * std::log10 (gW / gX) > 20, "Granular: zero latency, 440 -> 880 Hz (%.0f dB over the original)", 20 * std::log10 (gW / gX));
    }

    std::printf ("[Formant Shifter]\n");
    {
        Rig z ("formant_shifter");
        const int N = (int) z.n->latencySamples();
        auto y = z.run (3 * L, [] (int p, int, int i) { return p == 0 ? vowel (150, i) : 0.0f; })[0];
        double e = 0, ref = 0; for (int i = 2 * N; i < 3 * L; ++i) { const double d = y[(size_t) i] - vowel (150, i - N); e += d * d; ref += (double) vowel (150, i) * vowel (150, i); }
        CHECK (10 * std::log10 (e / ref + 1e-30) < -100, "Formant 0 = exact pass (latency %d, error %.0f dB)", N, 10 * std::log10 (e / ref + 1e-30));
        for (float st : { 5.0f, -4.0f })
        {
            Rig r ("formant_shifter"); r.set (0, st);
            y = r.run (3 * L, [] (int p, int, int i) { return p == 0 ? vowel (150, i) : 0.0f; })[0];
            const double fr = std::exp2 (st / 12.0);
            std::vector<double> fs; for (int k = 1; k * 150 < 5000 * std::max (1.0, fr) && k * 150 < 23000; ++k) fs.push_back (k * 150.0);
            const double moved = envErrDb (y, 150, [&] (double f) { return vowelEnv (f / fr); }, L, L), stay = envErrDb (y, 150, vowelEnv, L, L);
            CHECK (moved < 2.5 && moved < 0.5 * stay && purityDb (y, fs, L, L) > 35,
                   "Formant %+.0f st: envelope moved (%.2f dB from target, %.2f from the original), pitch unchanged (%.0f dB on the harmonics)", st, moved, stay, purityDb (y, fs, L, L));
        }
    }

    std::printf ("[Band Split: minimum phase]\n");
    {
        const char* sl[3] = { "12 dB", "24 dB", "48 dB" };
        for (int slope = 0; slope < 3; ++slope)
        {
            double worst = 0, xover = 0, rej = 0;
            for (double f : { 40.0, 150.0, 400.0, 1500.0, 3000.0, 5000.0, 7000.0, 10000.0, 16000.0 })
            {
                Rig r ("band_split"); r.set (0, 5.0f); r.set (5, (float) slope);
                auto y = r.run (2 * L, [&] (int, int, int i) { return 0.5f * (float) std::sin (2 * M_PI * f * i / SR); });
                std::vector<float> sum ((size_t) 2 * L, 0.0f);
                for (int b = 0; b < 5; ++b) for (size_t i = 0; i < sum.size(); ++i) sum[i] += y[(size_t) b * 2][i];
                worst = std::max (worst, std::abs (20 * std::log10 (ampH (sum, f, L, L) / 0.5)));
                if (f == 150.0) xover = 20 * std::log10 (ampH (y[0], f, L, L) / 0.5);
                if (f == 1500.0) rej = 20 * std::log10 (ampH (y[0], f, L, L) / 0.5 + 1e-12);
            }
            const double wantRej = slope == 0 ? -38 : slope == 1 ? -75 : -130;      // band 1 at 10x its crossover
            CHECK (worst < 0.01 && std::abs (xover + 6.02) < 0.05 && rej < wantRej + 3,
                   "%s: 5 bands sum flat (worst %.4f dB), band 1 at its crossover %.2f dB, at 10x %.0f dB", sl[slope], worst, xover, rej);
        }
        Rig r ("band_split"); r.set (0, 3.0f);
        auto y = r.run (4096, [] (int, int, int i) { return (float) std::sin (0.1f * i); });
        double z = 0; for (int b = 3; b < 5; ++b) for (float v : y[(size_t) b * 2]) z = std::max (z, (double) std::abs (v));
        CHECK (z == 0.0 && r.n->latencySamples() == 0.0f, "3 bands: outputs 4 and 5 silent, zero latency");
    }

    std::printf ("[Band Split: linear phase]\n");
    {
        for (int slope = 0; slope < 3; ++slope)
        {
            Rig r ("band_split"); r.set (0, 5.0f); r.set (5, (float) slope); r.set (6, 1.0f);
            const int N = (int) r.n->latencySamples();
            auto x = [] (int i) { return 0.3f * std::sin (0.013f * i) + 0.2f * std::sin (0.21f * i + 1) + 0.1f * std::sin (1.7f * i); };
            auto y = r.run (60000, [&] (int, int, int i) { return x (i); });
            double e = 0, ref = 0;
            for (int i = 3 * N; i < 60000; ++i) { double s = 0; for (int b = 0; b < 5; ++b) s += y[(size_t) b * 2][(size_t) i]; e += (s - x (i - N)) * (s - x (i - N)); ref += x (i) * x (i); }
            auto t = r.run (2 * L + N, [&] (int, int, int i) { return 0.5f * (float) std::sin (2 * M_PI * 150.0 * i / SR); });
            CHECK (10 * std::log10 (e / ref + 1e-30) < -100 && std::abs (20 * std::log10 (ampH (t[0], 150, L, L) / 0.5) + 6.02) < 0.1,
                   "slope %d: bands sum to the input delayed %d (error %.0f dB), band 1 -6 dB at its crossover", slope, N, 10 * std::log10 (e / ref + 1e-30));
        }
        Engine e; e.prepare (SR, 256); Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, s = p.add ("band_split", 100, 0)->id, m = p.add ("band_merge", 200, 0)->id, o = p.add ("audio_out", 300, 0)->id;
        p.find (s)->node->setParam (6, 1.0f);
        p.connect (a, 0, s, 0); for (int b = 0; b < 3; ++b) p.connect (s, b, m, b); p.connect (m, 0, o, 0);
        e.rebuild (p);
        CHECK (e.pathLatency() == 4096, "engine: Band Split (linear phase) -> Band Merge path latency %d", e.pathLatency());
    }

    std::printf ("[Band Merge]\n");
    {
        Rig r ("band_merge");
        auto fill = [] (int p, int, int) { return (float) (p + 1); };       // band b carries the value b + 1
        auto sumNow = [&] { return r.run (512, fill)[0][511]; };
        CHECK (std::abs (sumNow() - 15.0f) < 1e-4f, "all bands at 0 dB: 1+2+3+4+5 = %.3f", sumNow());
        r.set (6, 1.0f);                                                     // mute 2
        CHECK (std::abs (sumNow() - 13.0f) < 1e-4f, "Mute 2: %.3f", sumNow());
        r.set (12, 1.0f); r.set (14, 1.0f);                                  // solo 3 and 5
        CHECK (std::abs (sumNow() - 8.0f) < 1e-4f, "Solo 3 + 5: %.3f", sumNow());
        r.set (2, -6.0206f);
        CHECK (std::abs (sumNow() - 6.5f) < 1e-3f, "Gain 3 at -6 dB: %.3f", sumNow());
        r.set (4, -60.0f);
        CHECK (std::abs (sumNow() - 1.5f) < 1e-3f, "Gain at -60 dB = off: %.3f", sumNow());
    }

    std::printf ("[fuzz]\n");
    {
        std::mt19937 rng (77);
        const char* ids[4] = { "pitch_shifter", "formant_shifter", "band_split", "band_merge" };
        const float rates[4] = { 44100, 48000, 96000, 192000 };
        bool ok = true; std::string bad;
        for (int it = 0; it < 64 && ok; ++it)
        {
            Rig r (ids[it % 4], rates[(it / 4) % 4]);
            std::uniform_real_distribution<float> u (0, 1);
            for (int blk = 0; blk < 40 && ok; ++blk)
            {
                for (int k = 0; k < 3; ++k) { const int pi = (int) (u (rng) * r.n->numParams()) % r.n->numParams(); const auto& ps = r.n->spec.params[(size_t) pi];
                                              r.n->setParam (pi, ps.minV + (ps.maxV - ps.minV) * u (rng)); }
                r.n->updateSmoothing (0.3f);
                auto y = r.run (1024, [&] (int p, int ch, int i) { return p == 1 && it % 4 == 0 ? 60.0f : (ch ? -1.0f : 1.0f) * vowel (110, i + blk * 1024) * 1.5f; });
                for (auto& v : y) if (! finiteAll (v, 50.0f)) { ok = false; bad = ids[it % 4]; }
            }
        }
        CHECK (ok, "64 modules x 40 blocks of random settings at 44.1-192 kHz stay finite %s", bad.c_str());
    }

    std::printf ("[cpu]\n");
    {
        auto bench = [] (const char* id, std::function<void (Rig&)> setup, const char* label)
        {
            Rig r (id); setup (r);
            static std::vector<float> src; if (src.empty()) { src.resize (48000); for (int i = 0; i < 48000; ++i) src[(size_t) i] = vowel (130, i); }
            const auto t0 = std::chrono::steady_clock::now();
            r.run (48000 * 4, [] (int p, int, int i) { return p == 0 ? src[(size_t) (i % 48000)] : p == 1 ? 60.0f : 0.0f; });
            const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() / 4.0;
            std::printf ("        %-46s %.2f %% of one core\n", label, s * 100);
        };
        bench ("pitch_shifter", [] (Rig& r) { r.set (0, 7.0f); }, "Pitch Shifter stereo, 2048, Keep Formants");
        bench ("pitch_shifter", [] (Rig& r) { r.set (0, 7.0f); r.set (6, 2.0f); }, "Pitch Shifter stereo, 4096, Keep Formants");
        bench ("formant_shifter", [] (Rig& r) { r.set (0, 4.0f); }, "Formant Shifter stereo, 2048");
        bench ("band_split", [] (Rig& r) { r.set (0, 5.0f); r.set (5, 2.0f); }, "Band Split 5 bands 48 dB minimum phase");
        bench ("band_split", [] (Rig& r) { r.set (0, 5.0f); r.set (6, 1.0f); }, "Band Split 5 bands linear phase 4096");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
