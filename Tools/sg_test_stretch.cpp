// =============================================================================
//  Spectra Grid - SGStretch test: reconstruction, stretch / pitch purity,
//  transients, gapless loops, BPM accuracy and CPU.
//  g++ -std=c++20 -O2 -mavx2 -mfma -I Source/Core Tools/sg_test_stretch.cpp Source/Core/SGStretch.cpp -o sg_test_stretch
// =============================================================================
#include <cstdlib>
#include "SGStretch.h"
#include "SGCore.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
#include <chrono>
#include <algorithm>

using namespace sg::stretch;
static int fails = 0;
static void check (bool ok, const char* what) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what); if (! ok) ++fails; }
static const double PI = 3.14159265358979323846;

struct Sig { std::vector<float> l, r; float sr = 48000; int len() const { return (int) l.size(); } };

// ---- test material
static Sig drumLoop (double bpm, double beats, float sr, double startSilence = 0.0, unsigned seed = 1, bool stereo = true)
{
    Sig s; s.sr = sr;
    const double T = 60.0 / bpm * sr;
    const int len = (int) std::lround (beats * T + startSilence * sr);
    s.l.assign ((size_t) len, 0.0f); s.r.assign ((size_t) len, 0.0f);
    std::mt19937 rng (seed); std::normal_distribution<float> nd (0.0f, 1.0f);
    const int off = (int) std::lround (startSilence * sr);
    for (int q = 0; q < (int) std::ceil (beats * 4); ++q)          // sixteenths
    {
        const double t0 = off + q * T / 4.0;
        const int i0 = (int) std::lround (t0);
        if (i0 >= len) break;
        const int beat = q / 4, sub = q % 4;
        if (sub == 0 && (beat % 2 == 0))      // kick on 1 and 3
            for (int i = 0; i < (int) (0.25 * sr) && i0 + i < len; ++i)
            {
                const double t = i / (double) sr;
                const double ph = 2 * PI * (50 * t + 90 * (1 - std::exp (-t * 30)) / 30);
                const float v = (float) (0.8 * std::sin (ph) * std::exp (-t * 9));
                s.l[(size_t) (i0 + i)] += v; s.r[(size_t) (i0 + i)] += v;
            }
        if (sub == 0 && (beat % 2 == 1))      // snare on 2 and 4
            for (int i = 0; i < (int) (0.18 * sr) && i0 + i < len; ++i)
            {
                const double t = i / (double) sr;
                const float n = nd (rng) * 0.35f * (float) std::exp (-t * 22) + (float) (0.3 * std::sin (2 * PI * 190 * t) * std::exp (-t * 30));
                s.l[(size_t) (i0 + i)] += n; s.r[(size_t) (i0 + i)] += n * 0.9f;
            }
        if (sub == 2 || sub == 0)              // hats on eighths
            for (int i = 0; i < (int) (0.05 * sr) && i0 + i < len; ++i)
            {
                const double t = i / (double) sr;
                const float n = nd (rng) * 0.12f * (float) std::exp (-t * 90);
                s.l[(size_t) (i0 + i)] += stereo ? n * 0.6f : n; s.r[(size_t) (i0 + i)] += n;
            }
    }
    return s;
}

static Sig music (float sr, double sec)
{
    Sig s; s.sr = sr;
    const int len = (int) (sec * sr);
    s.l.assign ((size_t) len, 0.0f); s.r.assign ((size_t) len, 0.0f);
    std::mt19937 rng (7); std::normal_distribution<float> nd (0.0f, 1.0f);
    const double notes[] = { 220, 277.18, 329.63, 440, 164.81 };
    for (int i = 0; i < len; ++i)
    {
        const double t = i / (double) sr;
        double y = 0;
        for (int k = 0; k < 5; ++k)
            for (int h = 1; h <= 12; ++h)
            {
                const double f = notes[k] * h * (1 + 0.0004 * std::sin (2 * PI * 5.5 * t));
                if (f < sr * 0.45) y += 0.05 / h * std::sin (2 * PI * f * t + k + h);
            }
        const double env = 0.6 + 0.4 * std::sin (2 * PI * 0.7 * t);
        s.l[(size_t) i] = (float) (y * env); s.r[(size_t) i] = (float) (y * env * 0.8 + 0.02 * nd (rng));
    }
    auto d = drumLoop (120, sec * 2, sr, 0.0, 3);
    for (int i = 0; i < len && i < d.len(); ++i) { s.l[(size_t) i] += d.l[(size_t) i] * 0.7f; s.r[(size_t) i] += d.r[(size_t) i] * 0.7f; }
    return s;
}

static std::vector<float> render (const Analysis& a, const Sig& src, Player::Settings st, int outLen, std::vector<float>* outR = nullptr, double start = 0)
{
    static Player p;
    p.reset (a, st, start, 1);
    std::vector<float> L ((size_t) outLen), R ((size_t) outLen);
    for (int i = 0; i < outLen; i += 256)
        p.render (a, st, L.data() + i, R.data() + i, std::min (256, outLen - i), src.l.data(), src.r.data(), src.len());
    if (outR) *outR = R;
    return L;
}

static Player::Settings base (const Sig& s)
{
    Player::Settings st; st.outRate = s.sr; st.startS = 0; st.endS = s.len() - 1; st.loopS = 0; st.loopE = s.len() - 1; return st;
}

// best-fit sinusoid residual (dB) and frequency over a segment (Goertzel-style least squares with frequency search)
static void sineFit (const std::vector<float>& y, int a, int n, float sr, double fGuess, double& fOut, double& resDb)
{
    auto fitAt = [&] (double f, double& res)
    {
        double sc = 0, ss = 0, cc = 0, sn = 0, cs = 0, e = 0;
        for (int i = 0; i < n; ++i)
        {
            const double c = std::cos (2 * PI * f * i / sr), s = std::sin (2 * PI * f * i / sr), v = y[(size_t) (a + i)];
            cc += c * c; ss += s * s; cs += c * s; sc += v * c; sn += v * s; e += v * v;
        }
        const double det = cc * ss - cs * cs;
        const double A = (sc * ss - sn * cs) / det, B = (sn * cc - sc * cs) / det;
        res = e - (A * sc + B * sn);
        return e;
    };
    double best = 1e300, bf = fGuess, e = 0;
    for (double f = fGuess * 0.98; f <= fGuess * 1.02; f += fGuess * 0.0005) { double r; e = fitAt (f, r); if (r < best) { best = r; bf = f; } }
    for (double step = fGuess * 0.0005; step > 1e-6; step *= 0.5)
        for (double f : { bf - step, bf + step }) { double r; fitAt (f, r); if (r < best) { best = r; bf = f; } }
    fOut = bf; resDb = 10 * std::log10 (std::max (1e-30, best) / std::max (1e-30, e));
}

int main()
{
    std::printf ("=== SGStretch test ===\n");
    // ------------------------------------------------------------------ 1. analysis / reconstruction
    std::printf ("\n[1] frameless filterbank: perfect reconstruction\n");
    {
        auto s = music (48000, 6.0);
        const auto t0 = std::chrono::steady_clock::now();
        auto a = Analysis::analyze (s.l.data(), s.r.data(), s.len(), s.sr);
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("  %d bands, FFT %lld, %.1f MB, analysis %.0f ms for 6 s stereo\n", (int) a->bands.size(), (long long) a->fftSize, a->bytes() / 1048576.0, ms);
        // partials (cubic-phase resynthesis) + residual bands summed at their decimation points
        std::vector<float> sL ((size_t) s.len(), 0.0f), sR ((size_t) s.len(), 0.0f);
        synthTracks (*a, sL.data(), sR.data(), s.len());
        double e = 0, err = 0;
        for (int n = 20000; n < 260000; n += 7)
        {
            double y = sL[(size_t) n];
            for (size_t k = 0; k < a->bands.size(); ++k)
            {
                const auto& bd = a->bands[k];
                const double nn = n + a->pad;
                if (std::fmod (nn, bd.D) != 0) { y = std::nan (""); break; }
                const auto z = a->z[0][(size_t) (bd.offset + (int64_t) (nn / bd.D))];
                const double ph = 2 * PI * std::fmod ((double) bd.carrierBin * nn, (double) a->fftSize) / a->fftSize;
                y += z.real() * std::cos (ph) - z.imag() * std::sin (ph);
            }
            if (std::isnan (y)) continue;
            e += (double) s.l[(size_t) n] * s.l[(size_t) n]; err += (y - s.l[(size_t) n]) * (y - s.l[(size_t) n]);
        }
        const double rec = 10 * std::log10 (err / e);
        std::printf ("  %d partial tracks (%.1f %% of the energy), %d oscillator slots; partials + residual vs source: %.1f dB\n",
                     a->numTracks, 100.0 * a->sineEnergy, a->numSlots, rec);
        check (rec < -110, "sines + residual filterbank is a perfect-reconstruction decomposition (< -110 dB)");
        // the synthesis path itself at 1:1 (no direct playback)
        auto st = base (s); st.allowDirect = false; st.transients = 0;
        std::vector<float> R;
        auto L = render (*a, s, st, 240000, &R);
        double e2 = 0, d2 = 0;
        for (int i = 2000; i < 238000; ++i) { e2 += (double) s.l[(size_t) i] * s.l[(size_t) i]; d2 += (L[(size_t) i] - s.l[(size_t) i]) * (double) (L[(size_t) i] - s.l[(size_t) i]); }
        const double syn = 10 * std::log10 (d2 / e2);
        std::printf ("  oscillator-bank synthesis at 1:1 vs source: %.1f dB\n", syn);
        check (syn < -45, "resynthesis at 1:1 is accurate (< -45 dB, interpolation limited)");
        // direct path: bit-exact
        st.allowDirect = true;
        L = render (*a, s, st, 240000, &R);
        float mx = 0; for (int i = 0; i < 240000; ++i) mx = std::max (mx, std::abs (L[(size_t) i] - s.l[(size_t) i]));
        std::printf ("  1:1 playback max difference: %g\n", mx);
        check (mx == 0.0f, "1:1 playback is bit-exact (transparent)");
    }
    // ------------------------------------------------------------------ 2. stretch + pitch purity
    {
        auto src = drumLoop (120, 4, 48000, 0, 3, false);
        src.r = src.l;
        for (auto& x : src.r) x = -x;
        auto analysis = Analysis::analyze (src.l.data(), src.r.data(), src.len(), src.sr);
        check (analysis->onsets.size() >= 4, "side-only drums retain onset detection");
        auto st = base (src); st.allowDirect = false; st.speed = 0.75;
        std::vector<float> right;
        const auto left = render (*analysis, src, st, 48000, &right);
        double energy = 0, sum = 0;
        for (size_t i = 0; i < left.size(); ++i)
        {
            energy += left[i] * left[i] + right[i] * right[i];
            sum += (left[i] + right[i]) * (left[i] + right[i]);
        }
        std::printf ("side-only stretch: %zu onsets, summed power ratio %.8f\n", analysis->onsets.size(), sum / (energy + 1e-20));
        check (energy > 0.1 && sum < 0.001 * energy, "side-only drums survive stretching");
    }
    std::printf ("\n[2] stretch and pitch: pure tones stay pure\n");
    {
        Sig s; s.sr = 48000; const int len = 96000;
        s.l.resize ((size_t) len); for (int i = 0; i < len; ++i) s.l[(size_t) i] = (float) (0.5 * std::sin (2 * PI * 1000.0 * i / 48000.0)); s.r = s.l;
        auto a = Analysis::analyze (s.l.data(), s.r.data(), len, s.sr);
        for (double sp : { 0.5, 0.25, 1.7 })
        {
            auto st = base (s); st.speed = sp; st.transients = 0;
            auto y = render (*a, s, st, 40000);
            double f, r; sineFit (y, 12000, 16000, 48000, 1000, f, r);
            std::printf ("  1 kHz at speed %.2f: %.3f Hz, residual %.1f dB\n", sp, f, r);
            char msg[128]; std::snprintf (msg, sizeof msg, "speed %.2f keeps the pitch (%.3f Hz) and stays clean (%.0f dB)", sp, f, r);
            check (std::abs (f - 1000) < 0.05 && r < -60, msg);
        }
        for (double semis : { 7.0, -12.0, 3.3 })
        {
            auto st = base (s); st.pitch = std::pow (2.0, semis / 12.0); st.transients = 0;
            auto y = render (*a, s, st, 40000);
            const double want = 1000 * st.pitch;
            double f, r; sineFit (y, 12000, 16000, 48000, want, f, r);
            std::printf ("  pitch %+.1f st: %.3f Hz (want %.3f), residual %.1f dB\n", semis, f, want, r);
            char msg[128]; std::snprintf (msg, sizeof msg, "pitch %+.1f st exact and clean", semis);
            check (std::abs (f - want) < 0.05 && r < -60, msg);
        }
        // harmonic tone: inharmonic energy after stretching
        Sig h; h.sr = 48000; h.l.resize ((size_t) len);
        for (int i = 0; i < len; ++i) { double y = 0; for (int k = 1; k <= 30; ++k) y += 0.3 / k * std::sin (2 * PI * 196.0 * k * i / 48000.0 + k * 0.7); h.l[(size_t) i] = (float) y; }
        h.r = h.l;
        auto ah = Analysis::analyze (h.l.data(), h.r.data(), len, h.sr);
        auto st = base (h); st.speed = 0.5; st.transients = 0;
        auto y = render (*ah, h, st, 120000);
        // project onto the harmonics (least squares per harmonic, one window)
        const int a0 = 30000, n = 32768;
        double e = 0, kept = 0;
        for (int i = 0; i < n; ++i) e += (double) y[(size_t) (a0 + i)] * y[(size_t) (a0 + i)];
        std::vector<double> res (y.begin() + a0, y.begin() + a0 + n);
        for (int k = 1; k <= 30; ++k)
        {
            const double f = 196.0 * k;
            double cc = 0, ss = 0, cs = 0, sc = 0, sn = 0;
            for (int i = 0; i < n; ++i) { const double c = std::cos (2 * PI * f * i / 48000), s_ = std::sin (2 * PI * f * i / 48000); cc += c * c; ss += s_ * s_; cs += c * s_; sc += res[(size_t) i] * c; sn += res[(size_t) i] * s_; }
            const double det = cc * ss - cs * cs, A = (sc * ss - sn * cs) / det, B = (sn * cc - sc * cs) / det;
            for (int i = 0; i < n; ++i) res[(size_t) i] -= A * std::cos (2 * PI * f * i / 48000) + B * std::sin (2 * PI * f * i / 48000);
        }
        for (double v : res) kept += v * v;
        const double inh = 10 * std::log10 (kept / e);
        std::printf ("  30-harmonic tone at half speed: energy off the harmonics %.1f dB\n", inh);
        check (inh < -50, "harmonic tone: phase-locked synthesis keeps the partials (< -50 dB off-harmonic)");
    }
    // ------------------------------------------------------------------ 3. BPM detection
    std::printf ("\n[3] BPM detector (sample-accurate)\n");
    {
        // loops: the file length is a whole number of samples, so the true tempo is (beats * 60 * sr / length):
        // tolerance 0.001 BPM there (the length rounding), sample-level tolerance for the first beat
        struct Case { double bpm, beats, silence; float sr; const char* what; double tolBpm, tolSamples; bool snap; };
        const Case cases[] = {
            { 128.0, 16, 0.0, 48000, "128 BPM loop, 4 bars", 1e-3, 0.5, true },
            { 174.0, 32, 0.0, 48000, "174 BPM loop, 8 bars", 1e-3, 0.5, true },
            { 93.7, 13.3, 0.137, 48000, "93.7 BPM, not a loop, starts after 137 ms", 0.02, 6.0, false },
            { 140.5, 24, 0.0, 44100, "140.5 BPM loop at 44.1 kHz", 1e-3, 0.5, true },
            { 121.37, 22.6, 0.061, 44100, "121.37 BPM, offset 61 ms, 44.1 kHz", 0.02, 6.0, false },
            { 85.0, 8, 0.0, 48000, "85 BPM loop, 2 bars (hip hop)", 1e-3, 0.5, true },
            { 124.0, 16, 0.0, 48000, "124 BPM loop, 4 bars", 1e-3, 0.5, true },
            { 108.3, 11.7, 0.211, 48000, "108.3 BPM, offset 211 ms", 0.02, 6.0, false },
            { 160.0, 32, 0.0, 44100, "160 BPM loop at 44.1 kHz", 1e-3, 0.5, true } };
        for (auto& c : cases)
        {
            auto s = drumLoop (c.bpm, c.beats, c.sr, c.silence, 11);
            const auto bi = detectBeats (s.l.data(), s.r.data(), s.len(), s.sr);
            const double wantFirst = c.silence * c.sr;
            std::printf ("  %-44s -> %.4f BPM (err %.5f), first beat %.2f (want %.2f), conf %.2f%s\n", c.what, bi.bpm, bi.bpm - c.bpm, bi.firstBeat, wantFirst, bi.confidence, bi.loopSnapped ? ", loop-snapped" : "");
            char msg[160]; std::snprintf (msg, sizeof msg, "%s: tempo and first beat", c.what);
            check (std::abs (bi.bpm - c.bpm) <= c.tolBpm && std::abs (bi.firstBeat - wantFirst) <= c.tolSamples && bi.loopSnapped == c.snap, msg);
        }
    }
    {
        // other material: four-on-the-floor house and drum-free chord stabs
        auto house = [] (double bpm, int beats, float sr)
        {
            Sig s; s.sr = sr; const double T = 60.0 / bpm * sr; const int len = (int) std::lround (beats * T);
            s.l.assign ((size_t) len, 0.0f); s.r.assign ((size_t) len, 0.0f);
            std::mt19937 rng (21); std::normal_distribution<float> nd (0.0f, 1.0f);
            for (int b = 0; b < beats; ++b)
            {
                const int k0 = (int) std::lround (b * T), h0 = (int) std::lround ((b + 0.5) * T);
                for (int i = 0; i < (int) (0.3 * sr) && k0 + i < len; ++i) { const double tt = i / (double) sr; const float v = (float) (0.9 * std::sin (2 * PI * (45 * tt + 4 * (1 - std::exp (-tt * 40)))) * std::exp (-tt * 7)); s.l[(size_t) (k0 + i)] += v; s.r[(size_t) (k0 + i)] += v; }
                if (b % 2 == 1) for (int i = 0; i < (int) (0.15 * sr) && k0 + i < len; ++i) { const float v = nd (rng) * 0.25f * (float) std::exp (-i / (0.03 * sr)); s.l[(size_t) (k0 + i)] += v; s.r[(size_t) (k0 + i)] += v * 0.8f; }
                for (int i = 0; i < (int) (0.12 * sr) && h0 + i < len; ++i) { const float v = nd (rng) * 0.15f * (float) std::exp (-i / (0.04 * sr)); s.l[(size_t) (h0 + i)] += v * 0.7f; s.r[(size_t) (h0 + i)] += v; }
            }
            return s;
        };
        auto chords = [] (double bpm, int beats, float sr)
        {
            Sig s; s.sr = sr; const double T = 60.0 / bpm * sr; const int len = (int) std::lround (beats * T);
            s.l.assign ((size_t) len, 0.0f); s.r.assign ((size_t) len, 0.0f);
            const double roots[] = { 220.0, 174.61, 261.63, 196.0 };
            for (int b = 0; b < beats; ++b)
            {
                const int k0 = (int) std::lround (b * T);
                const double root = roots[(b / 4) % 4];
                const double acc = b % 4 == 0 ? 1.0 : 0.6;
                for (int i = 0; i < (int) (0.9 * T) && k0 + i < len; ++i)
                {
                    const double tt = i / (double) sr, env = acc * std::exp (-tt * 6) * (1 - std::exp (-tt * 2000));
                    double v = 0; for (double r : { 1.0, 1.26, 1.5 }) for (int h = 1; h <= 6; ++h) v += 0.06 / h * std::sin (2 * PI * root * r * h * tt);
                    s.l[(size_t) (k0 + i)] += (float) (v * env); s.r[(size_t) (k0 + i)] += (float) (v * env * 0.9);
                }
            }
            return s;
        };
        struct M { Sig s; double bpm; const char* what; };
        M ms[] = { { house (126.0, 16, 48000), 126.0, "house loop, 126 BPM, four on the floor" }, { chords (92.0, 16, 48000), 92.0, "chord stabs, 92 BPM, no drums" } };
        for (auto& m : ms)
        {
            const auto bi = detectBeats (m.s.l.data(), m.s.r.data(), m.s.len(), m.s.sr);
            std::printf ("  %-44s -> %.4f BPM, first beat %.2f%s\n", m.what, bi.bpm, bi.firstBeat, bi.loopSnapped ? ", loop-snapped" : "");
            char msg[160]; std::snprintf (msg, sizeof msg, "%s: tempo and first beat", m.what);
            check (std::abs (bi.bpm - m.bpm) < 1e-3 && std::abs (bi.firstBeat) <= 0.5, msg);
        }
    }
    // ------------------------------------------------------------------ 4. transients
    std::printf ("\n[4] transients: attacks stay sharp, no pre-echo\n");
    {
        auto s = drumLoop (120, 8, 48000, 0.0, 5);
        auto a = Analysis::analyze (s.l.data(), s.r.data(), s.len(), s.sr);
        std::printf ("  %d onsets found (32 sixteenth-note events with hats on eighths -> 16 + accents)\n", (int) a->onsets.size());
        for (double sp : { 0.5, 0.33 })
        {
            double pre[2], slope[2], beatErr[2];
            for (int mode = 0; mode < 2; ++mode)
            {
                auto st = base (s); st.speed = sp; st.transients = mode == 0 ? 0.0f : 1.0f;
                const int outLen = (int) (s.len() / sp) - 4800;
                auto y = render (*a, s, st, outLen);
                // around every beat in the output: energy 25..5 ms before vs 0..20 ms after, and the attack slope
                double eb = 0, ea = 0, sl = 0, err = 0; int cnt = 0;
                for (int beat = 1; beat < 7; ++beat)
                {
                    const double tIn = beat * 24000.0;
                    const int c = (int) std::lround (tIn / sp);
                    // locate the attack in the output: steepest rise of |y| envelope within +-15 ms
                    double best = -1; int at = c;
                    for (int i = c - 720; i < c + 720; ++i)
                    {
                        double e1 = 0, e0 = 0;
                        for (int j = 0; j < 48; ++j) { e1 += std::abs (y[(size_t) (i + j)]); e0 += std::abs (y[(size_t) (i - 48 + j)]); }
                        const double r = (e1 + 1e-6) / (e0 + 1e-6);
                        if (r > best) { best = r; at = i; }
                    }
                    for (int i = at - 1200; i < at - 240; ++i) eb += (double) y[(size_t) i] * y[(size_t) i];
                    for (int i = at; i < at + 960; ++i) ea += (double) y[(size_t) i] * y[(size_t) i];
                    sl += 20 * std::log10 (best); err += std::abs (at - c); ++cnt;
                }
                pre[mode] = 10 * std::log10 (eb / ea); slope[mode] = sl / cnt; beatErr[mode] = err / cnt;
            }
            std::printf ("  speed %.2f: pre-echo %.1f dB -> %.1f dB with transients, attack rise %.1f dB -> %.1f dB per ms, beat position error %.1f -> %.1f samples\n",
                         sp, pre[0], pre[1], slope[0], slope[1], beatErr[0], beatErr[1]);
            check (pre[1] < pre[0] - 6 && slope[1] > slope[0] + 3, "transient handling: less pre-echo, sharper attacks");
            check (beatErr[1] < 48, "beats land on time (< 1 ms) with the elastic time map");
        }
    }
    // ------------------------------------------------------------------ 5. gapless loops + speed sweep
    {
        auto s = drumLoop (120, 4, 48000, 0.0, 5);
        auto a = Analysis::analyze (s.l.data(), s.r.data(), s.len(), s.sr);
        if (a)
        {
            a->onsets.clear();
            for (int at = 1800; at < s.len(); at += 1200) a->onsets.push_back (at);
            a->onsetStrength.assign (a->onsets.size(), 1.0f);
            auto st = base (s);
            st.speed = 0.5; st.transients = 1.0f;
            Player player;
            std::array<float, 4096> left {}, right {};
            player.reset (*a, st, 0, 1);
            player.render (*a, st, left.data(), right.data(), int (left.size()), s.l.data(), s.r.data(), s.len());
            check (std::abs (player.position() - 2048.0) < 1e-6,
                   "dense attacks do not bend the source clock when elastic playback is ineligible");

            const double source[] { 0.0, 1000.0, double (s.len() - 1) };
            const double target[] { 0.0, 800.0, double (s.len() - 1) };
            st.warpMarkerCount = 3; st.warpSource = source; st.warpTarget = target;
            player.reset (*a, st, 0, 1);
            player.render (*a, st, left.data(), right.data(), 1600, s.l.data(), s.r.data(), s.len());
            check (std::abs (player.position() - 1000.0) < 1.0,
                   "an explicit warp marker owns the clock even with transient processing enabled");
        }
        else check (false, "analysis for dense-onset and warp-anchor regressions");
    }
    std::printf ("\n[5] gapless: loop wraps and continuous speed changes\n");
    {
        Sig s; s.sr = 48000; const int len = 48000;
        s.l.resize ((size_t) len); for (int i = 0; i < len; ++i) s.l[(size_t) i] = (float) (0.4 * std::sin (2 * PI * 330.0 * i / 48000.0) + 0.2 * std::sin (2 * PI * 1210.0 * i / 48000.0)); s.r = s.l;
        auto a = Analysis::analyze (s.l.data(), s.r.data(), len, s.sr);
        auto st = base (s); st.speed = 0.7; st.pitch = 1.0; st.transients = 0; st.loopMode = 1; st.loopS = 10000.3; st.loopE = 30777.7; st.xfade = 0;
        auto y = render (*a, s, st, 150000);
        // a click shows up as a spike in the 3rd difference relative to the local level
        double worst = 0;
        for (int i = 2000; i < 148000; ++i)
        {
            const double d3 = y[(size_t) i] - 3 * y[(size_t) i - 1] + 3 * y[(size_t) i - 2] - y[(size_t) i - 3];
            worst = std::max (worst, std::abs (d3));
        }
        // the same 3rd difference of the plain tone (its own maximum)
        double ref = 0; for (int i = 3; i < len; ++i) ref = std::max (ref, (double) std::abs (s.l[(size_t) i] - 3 * s.l[(size_t) i - 1] + 3 * s.l[(size_t) i - 2] - s.l[(size_t) i - 3]));
        std::printf ("  stretched loop with odd loop points: worst 3rd difference %.4f (tone itself %.4f)\n", worst, ref);
        check (worst < ref * 1.6, "loop wraps are seamless (no click)");
        // speed sweep 0.3 -> 2.0 while playing
        Player p; auto st2 = base (s); st2.transients = 0; st2.loopMode = 1; st2.loopS = 2000; st2.loopE = 46000;
        p.reset (*a, st2, 0, 1);
        std::vector<float> L (200000), R (200000);
        for (int i = 0; i < 200000; i += 64) { st2.speed = 0.3 + 1.7 * i / 200000.0; p.render (*a, st2, L.data() + i, R.data() + i, 64, s.l.data(), s.r.data(), len); }
        double w2 = 0; for (int i = 2000; i < 200000; ++i) w2 = std::max (w2, (double) std::abs (L[(size_t) i] - 3 * L[(size_t) i - 1] + 3 * L[(size_t) i - 2] - L[(size_t) i - 3]));
        std::printf ("  speed swept 0.3x -> 2x with loop wraps: worst 3rd difference %.4f\n", w2);
        check (w2 < ref * 1.6, "speed changes per block are gapless");
    }
    // ------------------------------------------------------------------ 6. CPU
    std::printf ("\n[6] CPU per voice\n");
    {
        auto s = music (48000, 10.0);
        auto a = Analysis::analyze (s.l.data(), s.r.data(), s.len(), s.sr);
        auto st = base (s); st.speed = 0.8; st.pitch = std::pow (2.0, 3 / 12.0); st.keepFormants = true;
        Player p; p.reset (*a, st, 0, 1);
        std::vector<float> L (256), R (256);
        const int total = 48000 * 8;
        const auto t0 = std::chrono::steady_clock::now();
        long bands = 0; int blocks = 0;
        for (int i = 0; i < total; i += 256) { p.render (*a, st, L.data(), R.data(), 256, s.l.data(), s.r.data(), s.len()); bands += p.bandsRendered(); ++blocks; }
        const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("  stereo music, speed 0.8, +3 st, formants kept: %.2f %% of one core per voice (%.0f of %d bands audible on average)\n",
                     100.0 * sec / 8.0, (double) bands / blocks, (int) a->bands.size());
        // v20: a speed limit depends on the machine - a warning unless OPEN_GRID_STRICT_PERF=1 (CI on a known machine)
        if (std::getenv ("OPEN_GRID_STRICT_PERF") != nullptr) check (sec / 8.0 < 0.08, "under 8 % of a core per voice");
        else std::printf ("  %s under 8 %% of a core per voice (timing check is a warning; set OPEN_GRID_STRICT_PERF=1 to enforce)\n", sec / 8.0 < 0.08 ? "ok  " : "WARN");
    }
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails;
}
