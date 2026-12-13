// v16.9: FFT modules - does each one do what it says?
#include "SGEngine.h"
#include "SGCore.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <functional>
#include <complex>
using namespace sg;
static const float sr = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) { std::printf ("  ok   "); } else { std::printf ("  FAIL "); ++fails; } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)

using Sig = std::vector<float>;
// host input (L = a, R = b) -> module (in 0 = left, in 1 = right input if 'twoIns') -> out port 'outPort'
static Sig run (const std::string& id, const Sig& a, const Sig& b, std::function<void (Node&)> set, int outPort = 0, bool twoIns = false,
                std::function<void (Node&, size_t)> hook = nullptr)
{
    Engine e; e.prepare (sr, 256); Patch p;
    const int ai = p.add ("audio_in", 0, 0)->id, n = p.add (id, 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
    auto* nd = p.find (n)->node.get();
    if (set) set (*nd);
    if (twoIns)
    {
        // left host channel into A, right into B: split with two 'audio_in' uses (mono L and R)
        p.connect (ai, 0, n, 0);
        const int ai2 = p.add ("audio_in", 0, 50)->id;
        p.connect (ai2, 0, n, 1);
    }
    else p.connect (ai, 0, n, 0);
    p.connect (n, outPort, out, 0);
    e.rebuild (p);
    Sig y; std::vector<float> l (256), r (256);
    float* o[2] { l.data(), r.data() };
    const size_t len = a.size();
    std::vector<float> L (256), R (256);
    for (size_t pos = 0; pos + 256 <= len; pos += 256)
    {
        for (int i = 0; i < 256; ++i) { L[(size_t) i] = a[pos + (size_t) i]; R[(size_t) i] = b.empty() ? a[pos + (size_t) i] : b[pos + (size_t) i]; }
        const float* in[2] { L.data(), twoIns ? L.data() : R.data() };
        if (hook) hook (*nd, pos);
        e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        y.insert (y.end(), l.begin(), l.end());
    }
    return y;
}
static void setP (Node& n, const std::string& name, float v)
{
    for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == name) { n.setParam (i, v); return; }
    std::printf ("  (no param %s)\n", name.c_str()); ++fails;
}
static Sig sine (float hz, float amp, int n) { Sig s ((size_t) n); for (int i = 0; i < n; ++i) s[(size_t) i] = amp * std::sin (kTwoPi * hz * (float) i / sr); return s; }
static Sig noise (float amp, int n, uint32_t seed = 1) { Sig s ((size_t) n); for (auto& x : s) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; x = amp * ((float) (seed >> 8) / 8388608.0f - 1.0f); } return s; }
static Sig add (Sig a, const Sig& b) { for (size_t i = 0; i < a.size(); ++i) a[i] += b[i]; return a; }
static double rms (const Sig& s, size_t from, size_t to) { double e = 0; for (size_t i = from; i < to && i < s.size(); ++i) e += (double) s[i] * s[i]; return std::sqrt (e / (double) std::max<size_t> (1, to - from)); }
static double db (double x) { return 20.0 * std::log10 (std::max (x, 1e-12)); }
static bool finite (const Sig& s) { for (float x : s) if (! std::isfinite (x)) return false; return true; }
// dominant frequency of a segment (FFT 8192, parabolic interpolation)
static float peakHz (const Sig& s, size_t from)
{
    const int N = 8192; FFT f (N); std::vector<std::complex<float>> b ((size_t) N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = { s[from + (size_t) i] * (0.5f - 0.5f * std::cos (kTwoPi * (float) i / N)), 0.0f };
    f.perform (b.data(), false);
    int best = 1; float bm = 0;
    for (int k = 2; k < N / 2 - 1; ++k) if (std::abs (b[(size_t) k]) > bm) { bm = std::abs (b[(size_t) k]); best = k; }
    const float a = std::abs (b[(size_t) best - 1]), c = std::abs (b[(size_t) best + 1]), m = bm;
    const float d = 0.5f * (a - c) / (a - 2 * m + c);
    return ((float) best + d) * sr / N;
}
static double bandDb (const Sig& s, size_t from, float lo, float hi)
{
    const int N = 8192; FFT f (N); std::vector<std::complex<float>> b ((size_t) N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = { s[from + (size_t) i] * (0.5f - 0.5f * std::cos (kTwoPi * (float) i / N)), 0.0f };
    f.perform (b.data(), false);
    double e = 0;
    for (int k = (int) (lo / sr * N); k <= (int) (hi / sr * N); ++k) e += std::norm (b[(size_t) k]);
    return 10 * std::log10 (e + 1e-20);
}

int main()
{
    const int L = 256 * 560;
    std::printf ("Spectral Denoise\n");
    {
        auto nz = noise (0.05f, L), tone = sine (1000, 0.3f, L);
        auto outN = run ("spec_denoise", nz, {}, nullptr);
        auto outT = run ("spec_denoise", tone, {}, nullptr);
        auto outM = run ("spec_denoise", add (tone, nz), {}, nullptr);
        auto removed = run ("spec_denoise", add (tone, nz), {}, nullptr, 1);
        const double red = db (rms (nz, L / 2, L)) - db (rms (outN, L / 2, L));
        const double keep = db (rms (outT, L / 2, L)) - db (rms (tone, L / 2, L));
        // noise floor of the mix away from the tone, before and after
        const double before = bandDb (add (tone, nz), L / 2, 3000, 12000), after = bandDb (outM, L / 2, 3000, 12000);
        std::printf ("    noise alone: -%.1f dB, tone alone: %+.2f dB, tone+noise: noise band 3-12 kHz %.1f dB lower, tone kept %+.2f dB\n",
                     red, keep, before - after, bandDb (outM, L / 2, 950, 1050) - bandDb (add (tone, nz), L / 2, 950, 1050));
        CHECK (finite (outN) && finite (outM) && finite (removed), "finite");
        CHECK (red > 10.0, "adaptive mode removes steady noise (> 10 dB at the default threshold)");
        auto outN2 = run ("spec_denoise", nz, {}, [] (Node& n) { setP (n, "Threshold", 12); });
        const double red2 = db (rms (nz, L / 2, L)) - db (rms (outN2, L / 2, L));
        std::printf ("    threshold 12 dB: noise alone -%.1f dB\n", red2);
        CHECK (red2 > 18.0, "a higher threshold removes more (> 18 dB)");
        CHECK (std::abs (keep) < 1.5, "a clean tone passes (+-1.5 dB)");
        CHECK (before - after > 10.0, "noise under a tone reduced > 10 dB");
        // learned profile: learn over noise for 1 s, then tone + noise
        auto in2 = nz; for (int i = L / 3; i < L; ++i) in2[(size_t) i] += tone[(size_t) i];
        auto learned = run ("spec_denoise", in2, {}, [] (Node& n) { setP (n, "Adaptive", 0.0f); }, 0, false,
                            [L] (Node& n, size_t pos) { setP (n, "Learn", pos < (size_t) L / 3 ? 1.0f : 0.0f); });
        const double ln = bandDb (in2, L * 2 / 3, 3000, 12000) - bandDb (learned, L * 2 / 3, 3000, 12000);
        const double lt = bandDb (learned, L * 2 / 3, 950, 1050) - bandDb (in2, L * 2 / 3, 950, 1050);
        std::printf ("    learned profile (1 s of noise, Adaptive 0): noise band reduced %.1f dB, tone %+.1f dB\n", ln, lt);
        CHECK (ln > 10.0 && lt > -2.0, "learned profile reduces noise, keeps the tone");
    }
    std::printf ("Spectral Pitch\n");
    {
        auto t = sine (440, 0.4f, L);
        auto up = run ("spec_pitch", t, {}, [] (Node& n) { setP (n, "Pitch", 12); });
        auto dn = run ("spec_pitch", t, {}, [] (Node& n) { setP (n, "Pitch", -7); });
        auto sh = run ("spec_pitch", t, {}, [] (Node& n) { setP (n, "Freq Shift", 150); });
        const float fu = peakHz (up, L / 2), fd = peakHz (dn, L / 2), fs = peakHz (sh, L / 2);
        std::printf ("    440 Hz: +12 st -> %.1f Hz, -7 st -> %.1f Hz, +150 Hz shift -> %.1f Hz; level %+.1f dB\n", fu, fd, fs, db (rms (up, L / 2, L)) - db (rms (t, L / 2, L)));
        CHECK (std::abs (fu - 880) < 4, "octave up");
        CHECK (std::abs (fd - 440 * std::pow (2.0f, -7 / 12.0f)) < 4, "fifth down");
        CHECK (std::abs (fs - 590) < 4, "linear frequency shift");
        CHECK (std::abs (db (rms (up, L / 2, L)) - db (rms (t, L / 2, L))) < 3, "level kept");
        // formants: a buzzy source with a resonance; preserve keeps the resonance where it was
        Sig buzz ((size_t) L); float ph = 0, y1 = 0, y2 = 0;
        const float fc = 1500, q = 8, w0 = kTwoPi * fc / sr, al = std::sin (w0) / (2 * q);
        for (int i = 0; i < L; ++i) { ph += 150.0f / sr; ph -= std::floor (ph); const float x = 2 * ph - 1; const float y = (al * x - (-2 * std::cos (w0)) * y1 - (1 - al) * y2) / (1 + al); y2 = y1; y1 = y; buzz[(size_t) i] = 0.3f * y; }
        auto keepF = run ("spec_pitch", buzz, {}, [] (Node& n) { setP (n, "Pitch", 7); setP (n, "Formants", 1); });
        auto moveF = run ("spec_pitch", buzz, {}, [] (Node& n) { setP (n, "Pitch", 7); setP (n, "Formants", 0); });
        const double kRatio = bandDb (keepF, L / 2, 1300, 1700) - bandDb (keepF, L / 2, 2050, 2450);
        const double mRatio = bandDb (moveF, L / 2, 1300, 1700) - bandDb (moveF, L / 2, 2050, 2450);
        std::printf ("    formant at 1.5 kHz, +7 st: energy 1.5k vs 2.25k  preserve %+.1f dB, shift %+.1f dB\n", kRatio, mRatio);
        CHECK (kRatio > mRatio + 6, "Preserve keeps the formant in place");
    }
    std::printf ("Spectral Delay\n");
    {
        Sig imp ((size_t) L, 0.0f); for (int i = 0; i < 256; ++i) imp[(size_t) 4800 + (size_t) i] = 0.5f * std::sin (kTwoPi * 2000 * i / sr) * (0.5f - 0.5f * std::cos (kTwoPi * i / 256.0f));
        auto y = run ("spec_delay", imp, {}, [] (Node& n) { setP (n, "Time", 250); setP (n, "Tilt", 0); setP (n, "Spread", 0); setP (n, "Feedback", 0.5f); setP (n, "Mix", 1); });
        // find echo peaks (envelope in 10 ms windows)
        std::vector<double> env; for (size_t i = 0; i + 480 < y.size(); i += 480) env.push_back (rms (y, i, i + 480));
        int first = -1; double m1 = 0; for (size_t k = 0; k < env.size(); ++k) if (env[k] > m1) { m1 = env[k]; first = (int) k; }
        const double t1 = first * 10.0 - 100.0 - 2048 / 48.0;     // ms after the burst, minus FFT latency
        double m2 = 0; for (int k = first + 20; k < first + 30 && k < (int) env.size(); ++k) m2 = std::max (m2, env[(size_t) k]);
        std::printf ("    burst at 100 ms -> first echo after %.0f ms, second echo %.1f dB below\n", t1, db (m1) - db (m2));
        CHECK (finite (y), "finite");
        CHECK (std::abs (t1 - 250) < 25, "echo at the set time");
        CHECK (db (m1) - db (m2) > 3 && db (m1) - db (m2) < 9, "feedback repeats ~6 dB lower");
    }
    std::printf ("Spectral Morph\n");
    {
        auto a = sine (440, 0.3f, L), b = sine (1300, 0.3f, L);
        auto build = [&] (int mode, float morph, const Sig& A, const Sig& B)
        {
            Patch q; const int ai = q.add ("audio_in", 0, 0)->id;
            const int n = q.add ("spec_morph", 100, 0)->id, out = q.add ("audio_out", 200, 0)->id;
            const int sc = q.add ("sidechain_in", 0, 60)->id;
            setP (*q.find (n)->node, "Mode", (float) mode); setP (*q.find (n)->node, "Morph", morph);
            q.connect (ai, 0, n, 0); q.connect (sc, 0, n, 1); q.connect (n, 0, out, 0);
            Engine en; en.prepare (sr, 256); en.rebuild (q);
            Sig y; std::vector<float> l (256), r (256); float* o[2] { l.data(), r.data() };
            for (size_t pos = 0; pos + 256 <= A.size(); pos += 256)
            {
                const float* in[2] { A.data() + pos, A.data() + pos }; const float* sci[2] { B.data() + pos, B.data() + pos };
                en.process (o, 2, in, 2, sci, 2, 256, nullptr, 0);
                y.insert (y.end(), l.begin(), l.end());
            }
            return y;
        };
        auto y0 = build (0, 0.0f, a, b), y1 = build (0, 1.0f, a, b);
        const float f0 = peakHz (y0, L / 2), f1 = peakHz (y1, L / 2);
        std::printf ("    morph 0 -> %.0f Hz, morph 1 -> %.0f Hz\n", f0, f1);
        CHECK (std::abs (f0 - 440) < 5 && std::abs (f1 - 1300) < 5, "morph goes from A to B");
        auto nz = noise (0.1f, L, 7);
        auto ducked = build (4, 1.0f, nz, b);
        const double dip = (bandDb (nz, L / 2, 1150, 1450) - bandDb (ducked, L / 2, 1150, 1450)) - (bandDb (nz, L / 2, 4000, 8000) - bandDb (ducked, L / 2, 4000, 8000));
        std::printf ("    duck: noise dips %.1f dB more around B's 1.3 kHz than elsewhere\n", dip);
        CHECK (dip > 6, "frequency-selective sidechain ducking");
        auto voc = build (2, 1.0f, a, nz);
        CHECK (finite (voc) && rms (voc, L / 2, L) > 0.005, "vocode makes sound");
    }
    std::printf ("Spectral Dynamics\n");
    {
        auto nz = noise (0.05f, L, 3), res = sine (3000, 0.4f, L);
        auto x = add (nz, res);
        auto y = run ("spec_dynamics", x, {}, [] (Node& n) { setP (n, "Mode", 0); setP (n, "Depth", 24); setP (n, "Threshold", 0); });
        const double before = bandDb (x, L / 2, 2900, 3100) - bandDb (x, L / 2, 5000, 9000);
        const double after = bandDb (y, L / 2, 2900, 3100) - bandDb (y, L / 2, 5000, 9000);
        std::printf ("    resonance at 3 kHz above the noise: %.1f dB -> %.1f dB\n", before, after);
        CHECK (before - after > 6, "suppress tames the resonance (> 6 dB)");
        auto plain = run ("spec_dynamics", nz, {}, [] (Node& n) { setP (n, "Mode", 0); });
        CHECK (std::abs (db (rms (plain, L / 2, L)) - db (rms (nz, L / 2, L))) < 2.0, "smooth noise is left mostly alone");
    }
    std::printf ("Spectral Split\n");
    {
        Sig x = sine (523, 0.3f, L);
        for (int c = 0; c < L; c += 12000) for (int i = 0; i < 40; ++i) x[(size_t) c + (size_t) i] += (i % 2 ? -0.6f : 0.6f) * (1 - i / 40.0f);
        auto t = run ("spec_split", x, {}, nullptr, 0), tr = run ("spec_split", x, {}, nullptr, 1), nzo = run ("spec_split", x, {}, nullptr, 2);
        Sig sum = add (add (t, tr), nzo);
        { double a1 = 0, a2 = 0, a3 = 0; for (size_t i = 0; i < t.size(); ++i) { a1 = std::max (a1, (double) std::abs (t[i])); a2 = std::max (a2, (double) std::abs (tr[i])); a3 = std::max (a3, (double) std::abs (nzo[i])); }
          std::printf ("    peaks: tonal %.2f transient %.2f noise %.2f (finite %d %d %d)\n", a1, a2, a3, finite (t), finite (tr), finite (nzo)); }
        // reconstruction: compare with the input delayed by the latency (2048)
        double e = 0, s = 0; for (size_t i = L / 2; i < (size_t) L; ++i) { const double d = sum[i] - x[i - 2048]; e += d * d; s += (double) x[i - 2048] * x[i - 2048]; }
        std::printf ("    tonal + transient + noise vs input: %.1f dB error; tone energy in Tonal %.1f dB vs Transient %.1f dB\n",
                     10 * std::log10 (e / s), bandDb (t, L / 2, 480, 560), bandDb (tr, L / 2, 480, 560));
        CHECK (10 * std::log10 (e / s) < -30, "the outputs sum back to the input");
        CHECK (bandDb (t, L / 2, 480, 560) - bandDb (tr, L / 2, 480, 560) > 15, "the tone goes to Tonal");
        // clicks: energy at high frequencies (where the tone is absent) goes to Transient
        CHECK (bandDb (tr, L / 2, 6000, 16000) - bandDb (t, L / 2, 6000, 16000) > 6, "clicks go to Transient");
    }
    std::printf ("Spectral Smear\n");
    {
        Sig x = sine (700, 0.3f, L); for (int i = L / 2; i < L; ++i) x[(size_t) i] = 0.0f;
        auto fr = run ("spec_smear", x, {}, [] (Node& n) { setP (n, "Blur", 0); }, 0, false,
                       [L] (Node& n, size_t pos) { setP (n, "Freeze", pos >= (size_t) L / 3 ? 1.0f : 0.0f); });
        auto nofr = run ("spec_smear", x, {}, [] (Node& n) { setP (n, "Freeze", 0); setP (n, "Blur", 0); });
        std::printf ("    after the input stops: frozen %.1f dB, not frozen %.1f dB\n", db (rms (fr, L * 3 / 4, L)), db (rms (nofr, L * 3 / 4, L)));
        CHECK (db (rms (fr, L * 3 / 4, L)) > -30 && db (rms (nofr, L * 3 / 4, L)) < -80, "freeze holds the sound");
        auto sp = run ("spec_smear", noise (0.1f, L), {}, [] (Node& n) { setP (n, "Sparse", 0.95f); setP (n, "Blur", 0); });
        CHECK (finite (sp) && rms (sp, L / 2, L) > 0.002, "sparse keeps a few loud bins");
    }
    std::printf ("Spectral Features\n");
    {
        auto feat = [&] (const Sig& x, int port)
        {
            auto nd = Registry::get().create ("spec_features");
            nd->prepare (sr); nd->setVoiceReserve (1);
            std::vector<float> o[6][2]; for (auto& a : o) for (auto& b : a) b.assign (256, 0.0f);
            float* outs[12]; for (int k = 0; k < 6; ++k) { outs[k * 2] = o[k][0].data(); outs[k * 2 + 1] = o[k][1].data(); }
            GlobalInfo gi; Ctx c; c.n = 64; c.sr = sr; c.voice = 0; c.gi = &gi; c.perVoice = false;
            for (size_t pos = 0; pos + 64 <= x.size(); pos += 64)
            {
                const float* ins[2] { x.data() + pos, x.data() + pos };
                nd->process (c, ins, outs);
            }
            return o[port][0][63];
        };
        const float pk = feat (sine (440, 0.3f, L), 4), fT = feat (sine (440, 0.3f, L), 1), fN = feat (noise (0.2f, L), 1);
        const float lo = feat (sine (440, 0.01f, L), 2), hi = feat (sine (440, 0.5f, L), 2);
        const float cLo = feat (sine (300, 0.3f, L), 0), cHi = feat (sine (3000, 0.3f, L), 0);
        std::printf ("    peak of 440 Hz = note %.2f; flatness tone %.2f / noise %.2f; loudness %.2f / %.2f; centroid 300 Hz %.1f / 3 kHz %.1f\n", pk, fT, fN, lo, hi, cLo, cHi);
        CHECK (std::abs (pk - 69) < 1.0f, "peak pitch");
        CHECK (fN > fT + 0.3f, "flatness tells noise from tone");
        CHECK (hi > lo + 0.3f, "loudness follows the level");
        CHECK (cHi > cLo + 30, "centroid follows brightness");
    }
    // every FFT module: all sizes, finite, sane level
    std::printf ("All FFT modules, all FFT sizes\n");
    for (auto id : { "spec_denoise", "spec_pitch", "spec_delay", "spec_morph", "spec_dynamics", "spec_split", "spec_smear" })
        for (int sz = 0; sz < 3; ++sz)
        {
            auto y = run (id, add (sine (330, 0.3f, L / 2), noise (0.05f, L / 2)), {}, [sz] (Node& n) { setP (n, "FFT Size", (float) sz); });
            double pk = 0; for (float v : y) pk = std::max (pk, (double) std::abs (v));
            if (! finite (y) || pk > 4.0) { ++fails; std::printf ("  FAIL %s size %d: finite %d peak %.2f\n", id, sz, finite (y) ? 1 : 0, pk); }
        }
    std::printf ("  checked 7 audio modules x 3 sizes\n");
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails;
}
