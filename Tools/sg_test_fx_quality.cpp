// Spectra Grid - objective quality measurements of the Reverb, Vocoder and Freq Shifter modules
// (run against the old and the new modules to compare; prints a report and checks the targets)
//   g++ -std=c++20 -O2 -pthread -I Source/Core Tools/sg_test_fx_quality.cpp <core objects> -ldl
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
#include <string>
#include <random>
#include <algorithm>
#include <numeric>
#include <chrono>
using namespace sg;
static int fails = 0;
static bool gStrict = true;
static void check (bool ok, const char* what) { std::printf ("  [%s] %s\n", ok ? "ok" : (gStrict ? "FAIL" : "--"), what); if (! ok && gStrict) ++fails; }

static const float sr = 48000.0f;

// patch: audio in (+ sidechain in) -> fx -> audio out
struct Rig
{
    Engine e; Patch p; PatchNode* fx = nullptr;
    explicit Rig (const char* type, bool sidechain = false)
    {
        e.prepare (sr, 256);
        const int ai = p.add ("audio_in", 0, 0)->id;
        const int fid = p.add (type, 100, 0)->id;
        const int ao = p.add ("audio_out", 200, 0)->id;
        const int sc = sidechain ? p.add ("sidechain_in", 0, 100)->id : -1;
        fx = p.find (fid);                     // (pointers from add() move when the patch grows)
        fx->global = true;
        p.connect (ai, 0, fid, 0);
        if (sc >= 0) p.connect (sc, 0, fid, 1);
        p.connect (fid, 0, ao, 0);
    }
    void set (const char* name, float v)
    {
        for (int i = 0; i < fx->node->numParams(); ++i) if (fx->node->spec.params[(size_t) i].name == name) { fx->node->setParam (i, v); return; }
        std::printf ("  (no parameter '%s')\n", name);
    }
    bool has (const char* name) const { for (auto& q : fx->node->spec.params) if (q.name == name) return true; return false; }
    void run (const std::vector<float>& inL, const std::vector<float>& inR, const std::vector<float>* scL, std::vector<float>& outL, std::vector<float>& outR)
    {
        e.rebuild (p);
        fx->node->snapSmoothing();
        const int N = (int) inL.size();
        outL.assign ((size_t) N, 0.0f); outR.assign ((size_t) N, 0.0f);
        std::vector<float> z (256, 0.0f);
        for (int pos = 0; pos < N; pos += 256)
        {
            const int n = std::min (256, N - pos);
            float* o[2] { outL.data() + pos, outR.data() + pos };
            const float* in[2] { inL.data() + pos, inR.data() + pos };
            const float* sc[2] { scL ? scL->data() + pos : z.data(), scL ? scL->data() + pos : z.data() };
            e.process (o, 2, in, 2, sc, 2, n, nullptr, 0);
        }
    }
};

// ---- small FFT
static void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * M_PI / (double) len;
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0);
            for (size_t k = 0; k < len / 2; ++k) { auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; }
        }
    }
}

// 4th-order Butterworth-ish bandpass (two biquads) for octave analysis
struct Biquad { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0; double tick (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
static Biquad bp (double f, double Q)
{
    const double w = 2 * M_PI * f / sr, al = std::sin (w) / (2 * Q), a0 = 1 + al;
    return { al / a0, 0, -al / a0, -2 * std::cos (w) / a0, (1 - al) / a0 };
}
static std::vector<double> bandFilter (const std::vector<float>& x, double f)
{
    auto a = bp (f, 1.414), b = bp (f, 1.414);
    std::vector<double> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = b.tick (a.tick (x[i]));
    return y;
}
// T60 from the Schroeder energy decay curve (fit -5 .. -25 dB, extrapolated)
static double t60 (const std::vector<double>& y)
{
    std::vector<double> edc (y.size());
    double acc = 0;
    for (size_t i = y.size(); i-- > 0;) { acc += y[i] * y[i]; edc[i] = acc; }
    const double e0 = edc[0];
    int i5 = -1, i25 = -1;
    for (size_t i = 0; i < edc.size(); ++i)
    {
        const double db = 10 * std::log10 (edc[i] / e0 + 1e-30);
        if (i5 < 0 && db <= -5) i5 = (int) i;
        if (i25 < 0 && db <= -25) { i25 = (int) i; break; }
    }
    if (i5 < 0 || i25 < 0) return -1;
    return (double) (i25 - i5) / sr * 3.0;
}
// normalized echo density (Abel & Huang): 1 = Gaussian-like (fully diffuse)
static double nedAt (const std::vector<float>& y, int centre, int win)
{
    const int a = std::max (0, centre - win / 2), b = std::min ((int) y.size(), centre + win / 2);
    double s2 = 0; for (int i = a; i < b; ++i) s2 += (double) y[(size_t) i] * y[(size_t) i];
    const double sd = std::sqrt (s2 / std::max (1, b - a));
    int out = 0; for (int i = a; i < b; ++i) out += std::abs (y[(size_t) i]) > sd;
    return (double) out / std::max (1, b - a) / 0.3173;
}
// ringing / metallic colour of a tail: dB deviation of the spectrum from its 1/3-octave average
static double ringing (const std::vector<float>& y, int from, int len)
{
    std::vector<std::complex<double>> a ((size_t) len);
    for (int i = 0; i < len; ++i) a[(size_t) i] = (double) y[(size_t) (from + i)] * (0.5 - 0.5 * std::cos (2 * M_PI * i / len));
    fft (a);
    std::vector<double> db ((size_t) len / 2);
    for (size_t i = 0; i < db.size(); ++i) db[i] = 10 * std::log10 (std::norm (a[i]) + 1e-30);
    double s = 0; int cnt = 0;
    for (size_t i = 1; i < db.size(); ++i)
    {
        const double f = (double) i * sr / len;
        if (f < 200 || f > 8000) continue;
        const size_t lo = (size_t) (i / 1.122), hi = std::min (db.size() - 1, (size_t) (i * 1.122));
        double m = 0; for (size_t k = lo; k <= hi; ++k) m += db[k]; m /= (double) (hi - lo + 1);
        s += (db[i] - m) * (db[i] - m); ++cnt;
    }
    return std::sqrt (s / std::max (1, cnt));
}
static double corr (const std::vector<float>& a, const std::vector<float>& b, int from, int len)
{
    double ab = 0, aa = 0, bb = 0;
    for (int i = from; i < from + len; ++i) { ab += (double) a[(size_t) i] * b[(size_t) i]; aa += (double) a[(size_t) i] * a[(size_t) i]; bb += (double) b[(size_t) i] * b[(size_t) i]; }
    return ab / std::sqrt (aa * bb + 1e-30);
}
static double goertzelDb (const std::vector<float>& y, int from, int len, double f)
{
    double re = 0, im = 0;
    for (int i = 0; i < len; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2 * M_PI * i / len);
        re += y[(size_t) (from + i)] * w * std::cos (2 * M_PI * f * i / sr);
        im -= y[(size_t) (from + i)] * w * std::sin (2 * M_PI * f * i / sr);
    }
    return 20 * std::log10 (std::sqrt (re * re + im * im) / (len * 0.25) + 1e-12);
}

int main (int argc, char** argv)
{
    gStrict = ! (argc > 1 && std::string (argv[1]) == "--baseline");
    const bool onlyVoc = argc > 1 && std::string (argv[argc - 1]).find ('=') != std::string::npos;
    std::printf ("=== FX quality %s ===\n", gStrict ? "(new modules, with targets)" : "(baseline, no targets)");

    // ------------------------------------------------------------------ Reverb
    if (! onlyVoc)
    {
        std::printf ("\n[Reverb] impulse response, Decay 2.5 s, Mix 100%%, Predelay 0\n");
        Rig r ("reverb");
        r.set ("Decay", 2.5f); r.set ("Mix", 1.0f); r.set ("Predelay", 0.0f); r.set ("Damping", 0.3f); r.set ("Low Cut", 10.0f);
        if (r.has ("Early")) r.set ("Early", 0.0f);
        const int N = (int) (sr * 6.0);
        std::vector<float> x ((size_t) N, 0.0f), yl, yr; x[100] = 1.0f;
        const auto t0 = std::chrono::steady_clock::now();
        r.run (x, x, nullptr, yl, yr);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        const double t250 = t60 (bandFilter (yl, 250)), t1k = t60 (bandFilter (yl, 1000)), t4k = t60 (bandFilter (yl, 4000));
        std::printf ("  T60: 250 Hz %.2f s | 1 kHz %.2f s | 4 kHz %.2f s   (set 2.5 s)\n", t250, t1k, t4k);
        int tDense = -1;
        for (int ms = 5; ms < 400; ms += 5) if (nedAt (yl, 100 + (int) (ms * sr / 1000), (int) (0.02 * sr)) >= 0.9) { tDense = ms; break; }
        std::printf ("  echo density reaches 0.9 (diffuse) after: %d ms\n", tDense);
        const double ring = ringing (yl, (int) (0.4 * sr), 65536);
        std::printf ("  tail colouration (spectral roughness, 5.6 dB = ideal noise): %.2f dB\n", ring);
        const double c = corr (yl, yr, (int) (0.1 * sr), (int) (1.0 * sr));
        std::printf ("  L/R correlation of the tail: %.3f\n", c);
        std::printf ("  CPU: %.2f%% of one core (stereo, 48 kHz)\n", secs / 6.0 * 100.0);
        check (std::abs (t1k - 2.5) < 0.35, "mid-band T60 within 0.35 s of the setting");
        check (tDense > 0 && tDense <= 80, "diffuse (echo density 0.9) within 80 ms (Hall; v16.5: 85 ms)");
        check (ring < 6.6, "no metallic ringing in the tail (roughness < 6.6 dB)");
        check (std::abs (c) < 0.25, "wide, decorrelated stereo tail");
        if (r.has ("Bass Mult"))
        {
            Rig r2 ("reverb");
            r2.set ("Decay", 2.0f); r2.set ("Mix", 1.0f); r2.set ("Predelay", 0.0f); r2.set ("Damping", 0.6f); r2.set ("Low Cut", 10.0f);
            r2.set ("Bass Mult", 2.0f); r2.set ("Early", 0.0f);
            r2.run (x, x, nullptr, yl, yr);
            const double b = t60 (bandFilter (yl, 100)), m = t60 (bandFilter (yl, 1000)), h = t60 (bandFilter (yl, 6000));
            std::printf ("  multiband decay (Decay 2 s, Bass x2, Damping 0.6): 100 Hz %.2f s | 1 kHz %.2f s | 6 kHz %.2f s\n", b, m, h);
            check (b > m * 1.5 && h < m * 0.8, "bass decays longer, highs shorter (multiband decay)");
            // freeze: the tail holds
            Rig r3 ("reverb");
            r3.set ("Decay", 1.0f); r3.set ("Mix", 1.0f); r3.set ("Predelay", 0.0f); r3.set ("Freeze", 1.0f); r3.set ("Early", 0.0f);
            std::vector<float> nz ((size_t) N, 0.0f); std::mt19937 rng (3); std::normal_distribution<float> nd (0.0f, 0.2f);
            for (int i = 0; i < (int) (0.5 * sr); ++i) nz[(size_t) i] = nd (rng);
            r3.set ("Freeze", 0.0f);
            r3.e.rebuild (r3.p);
            // feed noise, then freeze and stop the input
            std::vector<float> ol ((size_t) N), orr ((size_t) N), z (256, 0.0f);
            for (int pos = 0; pos < N; pos += 256)
            {
                if (pos == (int) (0.5 * sr) / 256 * 256) r3.set ("Freeze", 1.0f);
                float* o[2] { ol.data() + pos, orr.data() + pos }; const float* in[2] { nz.data() + pos, nz.data() + pos }; const float* sc[2] { z.data(), z.data() };
                r3.e.process (o, 2, in, 2, sc, 2, 256, nullptr, 0);
            }
            auto rmsAt = [&] (double t) { double s = 0; const int a = (int) (t * sr); for (int i = a; i < a + 4800; ++i) s += (double) ol[(size_t) i] * ol[(size_t) i]; return std::sqrt (s / 4800); };
            const double a1 = rmsAt (1.0), a5 = rmsAt (5.0);
            std::printf ("  freeze: level at 1 s %.4f, at 5 s %.4f (%.1f dB)\n", a1, a5, 20 * std::log10 (a5 / (a1 + 1e-12)));
            check (a1 > 1e-3 && a5 > a1 * 0.7, "freeze holds the tail");
        }
    }

    // ------------------------------------------------------------------ Vocoder
    {
        std::printf ("\n[Vocoder] saw chord carrier, synthetic speech modulator (vowels + 's')\n");
        const int N = (int) (sr * 3.0);
        std::vector<float> car ((size_t) N), mod ((size_t) N, 0.0f), yl, yr;
        // carrier: saw chord
        double p1 = 0, p2 = 0, p3 = 0;
        for (int i = 0; i < N; ++i)
        {
            p1 += 130.81 / sr; p2 += 196.0 / sr; p3 += 261.63 / sr;
            p1 -= std::floor (p1); p2 -= std::floor (p2); p3 -= std::floor (p3);
            car[(size_t) i] = (float) ((2 * p1 - 1) + (2 * p2 - 1) + (2 * p3 - 1)) * 0.2f;
        }
        // modulator: 120 Hz glottal pulses through vowel formants; 's' noise bursts
        const double F[4][3] = { { 730, 1090, 2440 }, { 270, 2290, 3010 }, { 300, 870, 2240 }, { 530, 1840, 2480 } };
        std::mt19937 rng (7); std::normal_distribution<double> nd (0.0, 1.0);
        std::vector<int> isS ((size_t) N, 0);
        Biquad fs[3]; int curV = -1; double gp = 0;
        Biquad hs = bp (6500, 1.2), hs2 = bp (6500, 1.2);
        for (int i = 0; i < N; ++i)
        {
            const int seg = i / (int) (0.3 * sr);
            const bool s = seg % 4 == 3;
            isS[(size_t) i] = s;
            if (! s && seg % 4 != curV) { curV = seg % 4; for (int k = 0; k < 3; ++k) fs[k] = bp (F[curV][k], 8.0); }
            gp += 120.0 / sr; double pulse = 0; if (gp >= 1) { gp -= 1; pulse = 1; }
            double v = 0; if (! s) for (int k = 0; k < 3; ++k) v += fs[k].tick (pulse) * (k == 0 ? 1.0 : 0.6);
            const double noise = s ? hs2.tick (hs.tick (nd (rng))) * 0.25 : 0.0;
            mod[(size_t) i] = (float) (v * 0.9 + noise);
        }
        Rig r ("vocoder", true);
        r.set ("Mix", 1.0f);
        for (int a = 1; a < argc; ++a) if (std::string (argv[a]).find ('=') != std::string::npos)
        { const std::string kv = argv[a]; r.set (kv.substr (0, kv.find ('=')).c_str(), std::stof (kv.substr (kv.find ('=') + 1))); }
        const auto t0 = std::chrono::steady_clock::now();
        r.run (car, car, &mod, yl, yr);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        // spectral envelope match per 1/3 octave, 40 ms frames, voiced parts
        auto bands = [&] (const std::vector<float>& y, int from, int len, std::vector<double>& out)
        {
            int L2 = 1; while (L2 < len) L2 <<= 1;
            std::vector<std::complex<double>> a ((size_t) L2);
            for (int i = 0; i < len; ++i) a[(size_t) i] = (double) y[(size_t) (from + i)] * (0.5 - 0.5 * std::cos (2 * M_PI * i / len));
            fft (a);
            out.clear();
            for (double fc = 160; fc < 7000; fc *= 1.26)
            {
                double e = 0;
                for (int k = (int) (fc / 1.12 * L2 / sr); k <= (int) (fc * 1.12 * L2 / sr); ++k) e += std::norm (a[(size_t) k]);
                out.push_back (10 * std::log10 (e + 1e-20));
            }
        };
        double cs = 0; int frames = 0;
        const int fl = (int) (0.04 * sr);
        for (int pos = (int) (0.1 * sr); pos + fl < N; pos += fl)
        {
            if (isS[(size_t) pos] || isS[(size_t) (pos + fl - 1)]) continue;
            // ideal vocoder output = the carrier's spectrum shaped by the voice's envelope: carrier dB + voice dB per band
            std::vector<double> bm, bo, bc; bands (mod, pos, fl, bm); bands (yl, pos, fl, bo); bands (car, pos, fl, bc);
            for (size_t k = 0; k < bm.size(); ++k) bm[k] += bc[k];
            const double mm = std::accumulate (bm.begin(), bm.end(), 0.0) / bm.size(), mo = std::accumulate (bo.begin(), bo.end(), 0.0) / bo.size();
            double ab = 0, aa = 0, bb = 0;
            for (size_t k = 0; k < bm.size(); ++k) { ab += (bm[k] - mm) * (bo[k] - mo); aa += (bm[k] - mm) * (bm[k] - mm); bb += (bo[k] - mo) * (bo[k] - mo); }
            cs += ab / std::sqrt (aa * bb + 1e-20); ++frames;
        }
        const double envCorr = cs / std::max (1, frames);
        // sibilance: 's' energy above 4 kHz in the output relative to the voiced parts
        auto hfDb = [&] (const std::vector<float>& y, bool s)
        {
            Biquad a = bp (7000, 0.8), b = bp (7000, 0.8); double e = 0; int c = 0;
            for (int i = 0; i < N; ++i) { const double v = b.tick (a.tick (y[(size_t) i])); if (isS[(size_t) i] == (int) s && i > sr * 0.1) { e += v * v; ++c; } }
            return 10 * std::log10 (e / std::max (1, c) + 1e-20);
        };
        const double sib = hfDb (yl, true) - hfDb (yl, false);
        double rmsIn = 0, rmsOut = 0; for (int i = 0; i < N; ++i) { rmsIn += (double) mod[(size_t) i] * mod[(size_t) i]; rmsOut += (double) yl[(size_t) i] * yl[(size_t) i]; }
        std::printf ("  spectral envelope match (1/3-octave levels vs carrier x voice envelope, voiced frames): %.3f\n", envCorr);
        std::printf ("  sibilance: 's' high band vs vowels in the output: %+.1f dB\n", sib);
        std::printf ("  output level %.1f dBFS rms (modulator %.1f dBFS)\n", 10 * std::log10 (rmsOut / N + 1e-20), 10 * std::log10 (rmsIn / N + 1e-20));
        std::printf ("  CPU: %.2f%% of one core\n", secs / 3.0 * 100.0);
        check (envCorr > 0.75, "the output follows the voice's spectral envelope (corr > 0.75; v16.5 vocoder: 0.50)");
        check (sib > 3.0, "'s' sounds come through (sibilance > +3 dB)");
    }

    // ------------------------------------------------------------------ Freq shifter
    if (! onlyVoc)
    {
        std::printf ("\n[Freq Shifter] +100 Hz shift, unwanted sideband rejection\n");
        double worst = -999;
        for (double f : { 40.0, 100.0, 300.0, 1000.0, 5000.0, 12000.0, 18000.0 })
        {
            Rig r ("freq_shift");
            r.set ("Shift", 100.0f); r.set ("Mix", 1.0f);
            const int N = (int) (sr * 1.0);
            std::vector<float> x ((size_t) N), yl, yr;
            for (int i = 0; i < N; ++i) x[(size_t) i] = 0.5f * (float) std::sin (2 * M_PI * f * i / sr);
            r.run (x, x, nullptr, yl, yr);
            const int len = 32768, from = N - len;
            const double want = goertzelDb (yl, from, len, f + 100), img = goertzelDb (yl, from, len, std::abs (f - 100));
            const double rej = want - img;
            worst = std::max (worst, -rej);
            std::printf ("  %6.0f Hz -> wanted %6.0f Hz %6.1f dB, image %6.0f Hz %6.1f dB  => rejection %5.1f dB\n", f, f + 100, want, std::abs (f - 100), img, rej);
        }
        std::printf ("  worst unwanted sideband: %.1f dB\n", worst);
        check (worst < -80.0, "unwanted sideband below -80 dB from 40 Hz to 18 kHz");
        {
            Rig r ("freq_shift");
            r.set ("Shift", 3000.0f); r.set ("Mix", 1.0f);
            const int N = (int) (sr * 1.0);
            std::vector<float> x ((size_t) N), yl, yr;
            for (int i = 0; i < N; ++i) x[(size_t) i] = 0.5f * (float) std::sin (2 * M_PI * 22500.0 * i / sr);
            r.run (x, x, nullptr, yl, yr);
            const int len = 32768, from = N - len;
            const double alias = goertzelDb (yl, from, len, 48000.0 - 25500.0);
            std::printf ("  aliasing: 22.5 kHz shifted up 3 kHz folds back to 22.5 kHz at %.1f dBFS (input -6 dBFS)\n", alias);
            check (alias < -50.0, "no fold-back aliasing above Nyquist (< -50 dBFS)");
        }
        if (Rig r ("freq_shift"); r.has ("Feedback"))
        {
            r.set ("Shift", 5.0f); r.set ("Mix", 1.0f); r.set ("Feedback", 0.7f);
            const int N = (int) (sr * 2.0);
            std::vector<float> x ((size_t) N, 0.0f), yl, yr; std::mt19937 rng (1); std::normal_distribution<float> nd (0.0f, 0.1f);
            for (auto& v : x) v = nd (rng);
            r.run (x, x, nullptr, yl, yr);
            bool finite = true; float pk = 0; for (float v : yl) { finite &= std::isfinite (v); pk = std::max (pk, std::abs (v)); }
            std::printf ("  feedback 0.7 (barber-pole): peak %.2f, finite %s\n", pk, finite ? "yes" : "NO");
            check (finite && pk < 4.0f, "stable feedback");
        }
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return gStrict ? fails : 0;
}
