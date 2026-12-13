// Spectral stretch / beat detection evaluation (synthetic, deterministic)
//   tempo:   80 drum/music loops at random tempi (70..180 BPM), random start offset, swing, noise
//            acc1 = within 2 %, acc2 = acc1 or a 2x / 0.5x / 3x / 1/3x relative
//   stretch: harmonic + noise + drums material stretched 1.5x..32x
//            LTAS = long-term spectral envelope deviation (dB, 1/3 octaves 100 Hz..12 kHz)
//            flutter = level modulation of the steady part (dB, std of 20 ms RMS)
//            pitch = partial frequency error (cents) of a steady tone
#include "SGStretch.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
#include <complex>
#include <algorithm>
#include <chrono>

using namespace sg::stretch;
static const float SR = 48000.0f;

static void addKick (std::vector<float>& x, int at, float g)
{
    for (int i = 0; i < (int) (0.25 * SR) && at + i < (int) x.size(); ++i)
    {
        const double t = i / SR; const double f = 50 + 120 * std::exp (-t * 30);
        static thread_local double ph; if (i == 0) ph = 0; ph += 2 * M_PI * f / SR;
        x[(size_t) (at + i)] += g * (float) (std::sin (ph) * std::exp (-t * 12));
    }
}
static void addNoiseHit (std::vector<float>& x, int at, float g, float decay, std::mt19937& rng, float hp)
{
    std::normal_distribution<float> nd; float prev = 0;
    for (int i = 0; i < (int) (0.3 * SR) && at + i < (int) x.size(); ++i)
    {
        const float n = nd (rng); const float h = n - hp * prev; prev = n;
        x[(size_t) (at + i)] += g * h * std::exp (-(float) i / SR * decay);
    }
}

struct Loop { std::vector<float> x; double bpm; std::vector<double> hits; };
static Loop makeLoop (std::mt19937& rng, int style)
{
    std::uniform_real_distribution<double> U (0, 1);
    Loop L; L.bpm = 70 + 110 * U (rng);
    const double T = 60.0 / L.bpm * SR;
    const double off = (0.05 + 0.4 * U (rng)) * T;               // not cut on the beat (no loop snap)
    const double swing = style == 2 ? 0.12 : 0.0;
    const int beats = 16 + (int) (U (rng) * 8);
    L.x.assign ((size_t) (off + beats * T + 0.3 * SR), 0.0f);
    std::normal_distribution<float> nd;
    for (int b = 0; b < beats; ++b)
    {
        const int t = (int) (off + b * T);
        L.hits.push_back (t);
        if (style == 3)
        {   // sustained chords changing every beat, no drums (hard case)
            const double f0 = 110 * std::pow (2.0, (int) (U (rng) * 12) / 12.0);
            for (int i = 0; i < (int) T && t + i < (int) L.x.size(); ++i)
            {
                const double tt = i / SR; float s = 0;
                for (int h = 1; h <= 6; ++h) for (double r : { 1.0, 1.26, 1.5 }) s += (float) (std::sin (2 * M_PI * f0 * r * h * tt) / h);
                L.x[(size_t) (t + i)] += 0.05f * s * (float) (1 - std::exp (-tt * 200)) * (float) std::exp (-tt * 2);
            }
            continue;
        }
        if (b % 4 == 0 || b % 4 == 2 || (style == 1 && b % 8 == 7)) addKick (L.x, t, 0.8f);
        if (b % 4 == 1 || b % 4 == 3) addNoiseHit (L.x, t, 0.35f, 18, rng, 0.6f);
        // hats on eighths
        addNoiseHit (L.x, t, 0.1f, 60, rng, 0.98f);
        addNoiseHit (L.x, (int) (t + T * (0.5 + swing)), 0.07f, 60, rng, 0.98f);
        if (style == 1 && U (rng) < 0.3) addNoiseHit (L.x, (int) (t + T * 0.75), 0.06f, 60, rng, 0.98f);
    }
    for (auto& v : L.x) v += 0.003f * nd (rng);
    return L;
}

static void tempoEval()
{
    std::mt19937 rng (1234);
    int n = 0, a1 = 0, a2 = 0; int perStyle[4] = {}, okStyle[4] = {};
    double t0 = 0;
    for (int i = 0; i < 80; ++i)
    {
        const int style = i % 4;
        auto L = makeLoop (rng, style);
        auto c0 = std::chrono::steady_clock::now();
        const auto bi = detectBeats (L.x.data(), L.x.data(), (int) L.x.size(), SR);
        t0 += std::chrono::duration<double> (std::chrono::steady_clock::now() - c0).count();
        ++n; ++perStyle[style];
        const double r = bi.bpm / L.bpm;
        const bool ok1 = std::abs (r - 1) < 0.02;
        bool ok2 = ok1; for (double m : { 2.0, 0.5, 3.0, 1.0 / 3 }) ok2 = ok2 || std::abs (r / m - 1) < 0.02;
        a1 += ok1; a2 += ok2; okStyle[style] += ok1;
        if (getenv ("SG_VERBOSE") && ! ok1) std::printf ("  miss style %d true %.2f got %.2f\n", style, L.bpm, bi.bpm);
    }
    std::printf ("TEMPO acc1 %.1f %%  acc2 %.1f %%  [straight %d/%d busy %d/%d swing %d/%d chords %d/%d]  %.0f ms/loop\n",
                 100.0 * a1 / n, 100.0 * a2 / n, okStyle[0], perStyle[0], okStyle[1], perStyle[1], okStyle[2], perStyle[2], okStyle[3], perStyle[3], 1000 * t0 / n);
}

// ---- stretch quality
static std::vector<double> thirdOct (const float* x, int n)
{
    // averaged power in 1/3-octave bands via 4096 FFT frames (naive DFT through std::complex is too slow -> simple radix-2)
    const int N = 4096; std::vector<double> acc (24, 0.0); int frames = 0;
    std::vector<std::complex<double>> b (N);
    for (int st = 0; st + N <= n; st += N / 2)
    {
        for (int i = 0; i < N; ++i) b[i] = x[st + i] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
        for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[i], b[j]); }
        for (int len = 2; len <= N; len <<= 1) { const auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[i + j], v = b[i + j + len / 2] * wn; b[i + j] = u + v; b[i + j + len / 2] = u - v; wn *= w; } } }
        for (int k = 1; k < N / 2; ++k)
        {
            const double f = k * SR / N; if (f < 100 || f > 12000) continue;
            const int band = (int) std::floor (3 * std::log2 (f / 100.0)); if (band < 0 || band >= 24) continue;
            acc[(size_t) band] += std::norm (b[k]);
        }
        ++frames;
    }
    for (auto& v : acc) v = 10 * std::log10 (v / std::max (1, frames) + 1e-20);
    return acc;
}

static std::vector<double> gMkS, gMkT;      // optional warp markers (source / target samples)
static std::vector<float> render (const Analysis& a, const std::vector<float>& src, double ratio, int outLen)
{
    Player p; Player::Settings st;
    if (gMkS.size() > 2) { st.warpMarkerCount = (int) gMkS.size(); st.warpSource = gMkS.data(); st.warpTarget = gMkT.data(); }
    st.speed = 1.0 / ratio; st.pitch = 1.0; st.outRate = SR; st.startS = 0; st.endS = a.length; st.allowDirect = false; if (getenv ("SG_PARTS")) st.parts = atoi (getenv ("SG_PARTS")); if (getenv ("SG_TR")) st.transients = (float) atof (getenv ("SG_TR"));
    p.reset (a, st, 0.0, 1);
    std::vector<float> L ((size_t) outLen), R ((size_t) outLen);
    for (int i = 0; i < outLen; i += 256)
    {
        const int m = std::min (256, outLen - i);
        if (! p.render (a, st, L.data() + i, R.data() + i, m, src.data(), src.data(), (int) src.size())) { std::fill (L.begin() + i + m, L.end(), 0.0f); break; }
    }
    return L;
}

static void stretchEval()
{
    std::mt19937 rng (77);
    std::normal_distribution<float> nd;
    // material A: harmonic pad with vibrato-free partials + breathy noise (steady), 3 s
    const int n = (int) (3 * SR);
    std::vector<float> pad ((size_t) n);
    {
        float lp = 0;
        for (int i = 0; i < n; ++i)
        {
            const double t = i / SR; float s = 0;
            for (int h = 1; h <= 20; ++h) s += (float) (std::sin (2 * M_PI * 220 * h * t + h * h) / (h * 1.2));
            const float w = nd (rng); lp += 0.2f * (w - lp);
            pad[(size_t) i] = 0.12f * s + 0.05f * lp + 0.01f * w;
        }
    }
    // material B: drum loop 120 BPM
    std::mt19937 r2 (5); Loop dl = makeLoop (r2, 0);
    dl.x.resize ((size_t) std::min ((int) dl.x.size(), n));
    struct M { const char* name; std::vector<float>* x; }; std::vector<M> mats = { { "pad", &pad }, { "drums", &dl.x } }; if (getenv ("SG_DRUMS")) mats.erase (mats.begin());
    for (auto& m : mats)
    {
        auto a = Analysis::analyze (m.x->data(), m.x->data(), (int) m.x->size(), SR, nullptr, 30.0, true);
        const auto ref = thirdOct (m.x->data(), (int) m.x->size());
        std::printf ("STRETCH %-5s", m.name);
        double sumL = 0, sumF = 0; int cnt = 0;
        for (double ratio : getenv ("SG_R") ? std::vector<double> { atof (getenv ("SG_R")) } : std::vector<double> { 1.5, 4.0, 8.0, 16.0, 32.0 })
        {
            const int outLen = std::min ((int) (m.x->size() * ratio), (int) ((getenv ("SG_LONG") ? 48 : 12) * SR));
            auto y = render (*a, *m.x, ratio, outLen);
            const int skip = (int) (0.3 * SR * std::min (ratio, 4.0));
            const auto sp = thirdOct (y.data() + skip, outLen - 2 * skip);
            const int r0 = (int) (skip / ratio), r1 = std::min ((int) m.x->size(), (int) ((outLen - skip) / ratio));
            const auto ref = thirdOct (m.x->data() + r0, std::max (4096, r1 - r0));
            double meanD = 0; for (int b = 0; b < 24; ++b) meanD += sp[(size_t) b] - ref[(size_t) b]; meanD /= 24;
            double dev = 0; for (int b = 0; b < 24; ++b) { const double d = sp[(size_t) b] - ref[(size_t) b] - meanD; dev += d * d; }
            dev = std::sqrt (dev / 24);
            // flutter: std of 20 ms RMS in dB (pad only meaningful)
            std::vector<double> lv; const int w = (int) (0.02 * SR);
            for (int i = skip; i + w < outLen - skip; i += w) { double e = 0; for (int j = 0; j < w; ++j) e += (double) y[(size_t) (i + j)] * y[(size_t) (i + j)]; lv.push_back (10 * std::log10 (e / w + 1e-12)); }
            double mu = 0; for (double v : lv) mu += v; mu /= std::max<size_t> (1, lv.size());
            double sd = 0; for (double v : lv) sd += (v - mu) * (v - mu); sd = std::sqrt (sd / std::max<size_t> (1, lv.size()));
            if (getenv ("SG_BANDS")) { std::printf ("\n   x%g:", ratio); for (int b = 0; b < 24; b += 2) std::printf (" %+.0f", sp[(size_t) b] - ref[(size_t) b]); std::printf ("\n"); }
            std::printf ("  x%-4g LTAS %.2f dB gain %+.1f flut %.2f", ratio, dev, meanD, sd);
            sumL += dev; sumF += sd; ++cnt;
        }
        std::printf ("  | mean LTAS %.2f flut %.2f\n", sumL / cnt, sumF / cnt);
    }
}

// percussion smear: low-band (< 300 Hz) energy 40 ms before each stretched hit vs 40 ms after (pre-echo), and the
// attack sharpness: energy in the first 15 ms after the hit relative to 15..60 ms
static void smearEval()
{
    std::mt19937 r2 (5); Loop dl = makeLoop (r2, 0);
    for (int pass = 0; pass < 2; ++pass)
    {
        percussiveSharpening() = pass == 1;
        auto a = Analysis::analyze (dl.x.data(), dl.x.data(), (int) dl.x.size(), SR, nullptr, 30.0, true);
        if (getenv ("SG_IDMK"))
        {   // identity markers on every attack (what the Sampler used to place automatically on load)
            gMkS = { 0.0 }; for (double o : a->onsets) if (o > gMkS.back() + 2) gMkS.push_back (o);
            gMkS.push_back ((double) dl.x.size()); gMkT = gMkS;
        }
        std::printf ("SMEAR sharpen %-3s", pass ? "on" : "off");
        for (double ratio : { 2.0, 4.0, 8.0 })
        {
            const int outLen = std::min ((int) (dl.x.size() * ratio), (int) (40 * SR));
            auto y = render (*a, dl.x, ratio, outLen);
            const auto ref = thirdOct (dl.x.data(), (int) dl.x.size());
            const auto sp = thirdOct (y.data(), outLen);
            double meanD = 0; for (int b = 0; b < 24; ++b) meanD += sp[(size_t) b] - ref[(size_t) b]; meanD /= 24;
            double dev = 0; for (int b = 0; b < 24; ++b) { const double d = sp[(size_t) b] - ref[(size_t) b] - meanD; dev += d * d; } dev = std::sqrt (dev / 24);
            // low band
            std::vector<float> lo ((size_t) outLen); { double s1 = 0, s2 = 0; const double al = 1 - std::exp (-2 * M_PI * 300 / SR); for (int i = 0; i < outLen; ++i) { s1 += al * (y[(size_t) i] - s1); s2 += al * (s1 - s2); lo[(size_t) i] = (float) s2; } }
            auto E = [&] (int a0, int a1) { double e = 0; for (int i = std::max (0, a0); i < std::min (outLen, a1); ++i) e += (double) lo[(size_t) i] * lo[(size_t) i]; return e + 1e-12; };
            double pre = 0, sharp = 0; int n = 0;
            const int w40 = (int) (0.04 * SR), w15 = (int) (0.015 * SR), w60 = (int) (0.06 * SR);
            for (double h : dl.hits)
            {
                const int t = (int) std::lround (h * ratio);
                if (t - w40 < 0 || t + w60 * 2 >= outLen) continue;
                pre += 10 * std::log10 (E (t - w40, t - (int) (0.003 * SR)) / E (t, t + w40));
                sharp += 10 * std::log10 (E (t, t + w15) / E (t + w15, t + w60));
                ++n;
            }
            std::printf ("  x%g pre-echo %+.1f dB attack %+.1f dB LTAS %.2f", ratio, pre / std::max (1, n), sharp / std::max (1, n), dev);
        }
        std::printf ("\n");
    }
}

// whistles in stretched noise: per 4096-frame, the strongest bin above the median of its +-24 bins (dB), averaged
static double whistle (const std::vector<float>& y, int from, int to)
{
    const int N = 4096; double acc = 0; int fr = 0; std::vector<std::complex<double>> b (N);
    for (int st = from; st + N <= to; st += N)
    {
        for (int i = 0; i < N; ++i) b[i] = y[(size_t) (st + i)] * (0.5 - 0.5 * std::cos (2 * M_PI * i / N));
        for (int i = 1, j = 0; i < N; ++i) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap (b[i], b[j]); }
        for (int len = 2; len <= N; len <<= 1) { const auto w = std::polar (1.0, -2 * M_PI / len); for (int i = 0; i < N; i += len) { std::complex<double> wn = 1; for (int j = 0; j < len / 2; ++j) { auto u = b[i + j], v = b[i + j + len / 2] * wn; b[i + j] = u + v; b[i + j + len / 2] = u - v; wn *= w; } } }
        std::vector<double> db (N / 2); for (int k = 0; k < N / 2; ++k) db[k] = 10 * std::log10 (std::norm (b[k]) + 1e-20);
        double worst = 0;
        for (int k = 30; k < 1700; k += 3)       // 350 Hz .. 20 kHz
        { std::vector<double> nb (db.begin() + k - 24, db.begin() + k + 25); std::nth_element (nb.begin(), nb.begin() + 24, nb.end()); worst = std::max (worst, db[k] - nb[24]); }
        acc += worst; ++fr;
    }
    return acc / std::max (1, fr);
}
static void noiseEval()
{
    std::mt19937 rng (3); std::normal_distribution<float> nd;
    const int n = (int) (3 * SR); std::vector<float> x ((size_t) n); float lp = 0, lp2 = 0;
    for (int i = 0; i < n; ++i) { const float w = nd (rng); lp += 0.3f * (w - lp); lp2 += 0.05f * (lp - lp2); x[(size_t) i] = 0.2f * (lp - lp2) * (1.0f + 0.3f * (float) std::sin (2 * M_PI * 0.7 * i / SR)); }
    auto a = Analysis::analyze (x.data(), x.data(), n, SR, nullptr, 30.0, true);
    std::printf ("NOISE source whistle %.1f dB |", whistle (x, 0, n));
    for (double ratio : { 2.0, 4.0, 8.0, 16.0 })
    {
        const int outLen = (int) std::min (n * ratio, 16.0 * SR);
        auto y = render (*a, x, ratio, outLen);
        const auto ref = thirdOct (x.data(), n), sp = thirdOct (y.data() + (int) (0.5 * SR), outLen - (int) SR);
        double meanD = 0; for (int b = 0; b < 24; ++b) meanD += sp[(size_t) b] - ref[(size_t) b]; meanD /= 24;
        double dev = 0; for (int b = 0; b < 24; ++b) { const double d = sp[(size_t) b] - ref[(size_t) b] - meanD; dev += d * d; } dev = std::sqrt (dev / 24);
        std::printf ("  x%g whistle %.1f dB LTAS %.2f gain %+.1f", ratio, whistle (y, (int) (0.5 * SR), outLen - (int) (0.5 * SR)), dev, meanD);
    }
    std::printf ("\n");
}

// v29.13 unified warp benchmark
static void renderLR (const Analysis& a, const std::vector<float>& L, const std::vector<float>& R, double ratio, int outLen,
                      const std::vector<double>* mS, const std::vector<double>* mT, std::vector<float>& oL, std::vector<float>& oR)
{
    Player p; Player::Settings st;
    st.speed = 1.0 / ratio; st.outRate = SR; st.startS = 0; st.endS = a.length; st.allowDirect = false;
    if (mS) { st.warpMarkerCount = (int) mS->size(); st.warpSource = mS->data(); st.warpTarget = mT->data(); }
    p.reset (a, st, 0.0, 1);
    oL.assign ((size_t) outLen, 0.0f); oR.assign ((size_t) outLen, 0.0f);
    for (int i = 0; i < outLen; i += 256)
    {
        const int m = std::min (256, outLen - i);
        if (! p.render (a, st, oL.data() + i, oR.data() + i, m, L.data(), R.data(), (int) L.size())) break;
    }
}
static double mapPL (const std::vector<double>& S, const std::vector<double>& T, double x)
{
    if (S.empty()) return x;
    for (size_t i = 0; i + 1 < S.size(); ++i) if (x <= S[i + 1]) return T[i] + (x - S[i]) * (T[i + 1] - T[i]) / std::max (1e-9, S[i + 1] - S[i]);
    return T.back() + (x - S.back());
}
static double corrLR (const std::vector<float>& L, const std::vector<float>& R, int from, int to)
{
    const int w = (int) (0.05 * SR); double acc = 0; int n = 0;
    for (int st = from; st + w <= to; st += w)
    {
        double lr = 0, ll = 0, rr = 0; for (int i = st; i < st + w; ++i) { lr += (double) L[(size_t) i] * R[(size_t) i]; ll += (double) L[(size_t) i] * L[(size_t) i]; rr += (double) R[(size_t) i] * R[(size_t) i]; }
        if (ll > 1e-9 && rr > 1e-9) { acc += lr / std::sqrt (ll * rr); ++n; }
    }
    return acc / std::max (1, n);
}
static void warpEval()
{
    std::mt19937 r2 (5); Loop dl = makeLoop (r2, 0);
    const int n = (int) dl.x.size();
    std::vector<float> L = dl.x, R ((size_t) n);
    for (int i = 0; i < n; ++i) R[(size_t) i] = 0.6f * dl.x[(size_t) i] + 0.4f * dl.x[(size_t) std::max (0, i - 20)];
    auto a = Analysis::analyze (L.data(), R.data(), n, SR, nullptr, 30.0, true);
    const double srcCorr = corrLR (L, R, 0, n);
    // noise texture for the whistle measure
    std::mt19937 rng (3); std::normal_distribution<float> nd;
    const int nn = (int) (3 * SR); std::vector<float> nx ((size_t) nn); float lp = 0, lp2 = 0;
    for (int i = 0; i < nn; ++i) { const float w = nd (rng); lp += 0.3f * (w - lp); lp2 += 0.05f * (lp - lp2); nx[(size_t) i] = 0.2f * (lp - lp2); }
    auto an = Analysis::analyze (nx.data(), nx.data(), nn, SR, nullptr, 30.0, true);
    // marker sets (source samples -> target samples, same timeline length)
    std::vector<double> idS { 0.0 }, dS { 0.0 }, dT { 0.0 };
    { int k = 0; for (double h : dl.hits) { if (h <= idS.back() + 2 || h >= n - 2) continue; idS.push_back (h); dS.push_back (h); dT.push_back (h + ((k++ % 2) ? 0.015 * SR : 0.0)); } }
    idS.push_back (n); dS.push_back (n); dT.push_back (n);
    const auto idT = idS;
    std::vector<double> nIdS { 0.0 }; for (double t = 0.25 * SR; t < nn - 2; t += 0.25 * SR) nIdS.push_back (t); nIdS.push_back (nn);
    std::vector<double> nDT = nIdS; for (size_t i = 1; i + 1 < nDT.size(); ++i) nDT[i] += (i % 2) ? 0.015 * SR : 0.0;
    std::printf ("WARP source L/R correlation %.3f\n", srcCorr);
    for (double ratio : { 2.0, 4.0, 8.0 })
    {
        const int outLen = (int) (n * ratio);
        std::vector<float> l0, r0, l1, r1, l2, r2v;
        renderLR (*a, L, R, ratio, outLen, nullptr, nullptr, l0, r0);
        renderLR (*a, L, R, ratio, outLen, &idS, &idT, l1, r1);
        renderLR (*a, L, R, ratio, outLen, &dS, &dT, l2, r2v);
        double maxd = 0; for (int i = 0; i < outLen; ++i) maxd = std::max (maxd, (double) std::abs (l0[(size_t) i] - l1[(size_t) i]) + std::abs (r0[(size_t) i] - r1[(size_t) i]));
        auto metrics = [&] (const std::vector<float>& y, const std::vector<float>& yr, const std::vector<double>* S, const std::vector<double>* T, const std::vector<double>* nS, const std::vector<double>* nT, const char* name)
        {
            std::vector<float> lo ((size_t) outLen); { double s1 = 0, s2 = 0; const double al = 1 - std::exp (-2 * M_PI * 300 / SR); for (int i = 0; i < outLen; ++i) { s1 += al * (y[(size_t) i] - s1); s2 += al * (s1 - s2); lo[(size_t) i] = (float) s2; } }
            auto E = [&] (int a0, int a1) { double e = 0; for (int i = std::max (0, a0); i < std::min (outLen, a1); ++i) e += (double) lo[(size_t) i] * lo[(size_t) i]; return e + 1e-12; };
            double pre = 0, sharp = 0; int cnt = 0;
            const int w40 = (int) (0.04 * SR), w15 = (int) (0.015 * SR), w60 = (int) (0.06 * SR);
            for (double h : dl.hits)
            {
                const int t = (int) std::lround ((S ? mapPL (*S, *T, h) : h) * ratio);
                if (t - w40 < 0 || t + 2 * w60 >= outLen) continue;
                pre += 10 * std::log10 (E (t - w40, t - (int) (0.003 * SR)) / E (t, t + w40));
                sharp += 10 * std::log10 (E (t, t + w15) / E (t + w15, t + w60)); ++cnt;
            }
            // spectral noise on the noise texture with the matching kind of markers
            const int nOut = (int) std::min (nn * ratio, 12.0 * SR);
            std::vector<float> zl, zr; renderLR (*an, nx, nx, ratio, nOut, nS, nT, zl, zr);
            std::printf ("    %-9s attack %+.1f dB  pre-echo %+.1f dB  whistle %.1f dB  L/R corr %.3f\n", name, sharp / std::max (1, cnt), pre / std::max (1, cnt),
                         whistle (zl, (int) (0.5 * SR), nOut - (int) (0.5 * SR)), corrLR (y, yr, 0, outLen));
        };
        std::printf ("  x%g  identity == none: max |diff| %.3g\n", ratio, maxd);
        metrics (l0, r0, nullptr, nullptr, nullptr, nullptr, "none");
        metrics (l1, r1, &idS, &idT, &nIdS, &nIdS, "identity");
        metrics (l2, r2v, &dS, &dT, &nIdS, &nDT, "displaced");
    }
}

// clicks: 2 ms blocks of the 2nd difference (high-pass) whose energy is > 12 dB over the median of the +-60 ms around
static int countClicks (const std::vector<float>& y, int from, int to, std::vector<double>* where = nullptr)
{
    const int B = (int) (0.002 * SR); std::vector<double> e;
    for (int st = std::max (2, from); st + B <= to; st += B) { double s = 0; for (int i = st; i < st + B; ++i) { const double d = y[(size_t) i] - 2.0 * y[(size_t) i - 1] + y[(size_t) i - 2]; s += d * d; } e.push_back (10 * std::log10 (s + 1e-20)); }
    int clicks = 0; const int W = 30;
    for (int i = W; i + W < (int) e.size(); ++i)
    {
        std::vector<double> nb; for (int j = i - W; j <= i + W; ++j) if (std::abs (j - i) > 2) nb.push_back (e[(size_t) j]);
        std::nth_element (nb.begin(), nb.begin() + (long) nb.size() / 2, nb.end());
        if (e[(size_t) i] > nb[nb.size() / 2] + (getenv ("SG_CT") ? atof (getenv ("SG_CT")) : 12.0) && e[(size_t) i] >= e[(size_t) i - 1] && e[(size_t) i] > e[(size_t) i + 1]) { ++clicks; if (where) where->push_back ((from + i * B) / SR); }
    }
    return clicks;
}
static void vocalEval()
{
    // a sung phrase loop: 4 syllables (f0 glide + vibrato, 5 formants), soft onsets, breath between, 2 s, loopable
    const int n = (int) (2.0 * SR); std::vector<float> x ((size_t) n);
    std::mt19937 rng (9); std::normal_distribution<float> nd; double ph = 0; float br = 0;
    const double f0s[4] = { 220, 247, 196, 262 }; const double F[5] = { 700, 1100, 2600, 3300, 4200 }, Bw[5] = { 90, 110, 160, 200, 250 };
    for (int i = 0; i < n; ++i)
    {
        const double t = i / SR; const int syl = std::min (3, (int) (t / 0.5)); const double ts = t - syl * 0.5;
        const double f0 = f0s[syl] * (1 + 0.012 * std::sin (2 * M_PI * 5.5 * t));
        ph += f0 / SR; ph -= std::floor (ph);
        double v = 0; for (int h = 1; h * f0 < 8000; ++h) { double g = 0; for (int k = 0; k < 5; ++k) g += 1.0 / (1 + std::pow ((h * f0 - F[k]) / Bw[k], 2)) / (k + 1); v += g * std::sin (2 * M_PI * h * ph) / std::sqrt ((double) h); }
        const double env = std::min (1.0, ts / 0.04) * std::min (1.0, (0.5 - ts) / 0.06);
        const float w = nd (rng); br += 0.3f * (w - br);
        x[(size_t) i] = (float) (0.12 * v * std::max (0.0, env)) + 0.01f * br * (float) (env < 0.3 ? 1.0 : 0.3);
    }
    // stereo: the right channel a slightly different mix (reverb-like delayed copy + its own breath)
    std::vector<float> xr ((size_t) n); { float b2 = 0; for (int i = 0; i < n; ++i) { const float w = nd (rng); b2 += 0.3f * (w - b2); xr[(size_t) i] = 0.75f * x[(size_t) i] + 0.25f * x[(size_t) ((i + n - 331) % n)] + 0.006f * b2; } }
    const bool stereo = getenv ("SG_MONO") == nullptr;
    const float srcRate = getenv ("SG_441") ? 44100.0f : SR;
    auto a = Analysis::analyze (x.data(), stereo ? xr.data() : x.data(), n, srcRate, nullptr, 30.0, true);
    std::printf ("VOCAL %s %.0f Hz source clicks %d |", stereo ? "stereo" : "mono", srcRate, countClicks (x, 0, n));
    for (double ratio : { 0.25, 0.5, 2.0, 4.0, 8.0, 16.0, 32.0 })
    {
        Player p; Player::Settings st;
        const double srr = srcRate / SR;
        st.speed = srr / ratio; st.unitySpeed = srr; st.pitch = srr; st.unityPitch = srr; st.outRate = SR; st.startS = 0; st.endS = n; st.loopS = 0; st.loopE = n; st.loopMode = 1; st.allowDirect = false; st.xfade = 0.05 * n;
        p.reset (*a, st, 0.0, 1);
        const int outLen = (int) (10 * SR); std::vector<float> L ((size_t) outLen), R ((size_t) outLen);
        for (int i = 0; i < outLen; i += 256) p.render (*a, st, L.data() + i, R.data() + i, std::min (256, outLen - i), x.data(), stereo ? xr.data() : x.data(), n);
        std::vector<double> wh; const int c = countClicks (L, (int) (0.1 * SR), outLen, &wh) + countClicks (R, (int) (0.1 * SR), outLen);
        std::printf ("  x%g: %d", ratio, c);
        if (getenv ("SG_WHERE") && c) { std::printf (" ["); for (size_t k = 0; k < std::min<size_t> (wh.size(), 6); ++k) std::printf ("%.3f ", wh[k]); std::printf ("]"); }
    }
    std::printf ("  (clicks in 10 s)\n");
}

int main (int argc, char** argv)
{
    if (argc > 1 && std::string (argv[1]) == "vocal") { vocalEval(); return 0; }
    if (argc > 1 && std::string (argv[1]) == "warp") { warpEval(); return 0; }
    if (argc > 1 && std::string (argv[1]) == "noise") { noiseEval(); return 0; }
    if (argc > 1 && std::string (argv[1]) == "smear") { smearEval(); return 0; }
    const bool onlyTempo = argc > 1 && std::string (argv[1]) == "tempo";
    const bool onlyStretch = argc > 1 && std::string (argv[1]) == "stretch";
    if (! onlyStretch) tempoEval();
    if (! onlyTempo) stretchEval();
}
