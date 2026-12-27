// v29.27 One Shot hybrid hold: Alchemy-style partials + noise resynthesis of the sustain moment.
// analyse(): the spectrum around the sustain point -> up to kP sinusoidal partials (exact frequency, L/R amplitude) and a
// 40-band noise residual. Voice: a rotator bank + band-filtered noise that holds the moment forever while the key is held,
// pitched per key with the formants kept (amplitudes follow the source's spectral envelope), with slow per-partial motion.
#pragma once
#include <vector>
#include <complex>
#include <cmath>
#include <algorithm>
#include <cstdint>
#ifndef M_PI
 #define M_PI 3.14159265358979323846
#endif

namespace holdmodel
{
static constexpr int kP = 512, kB = 40;   // v29.27b: 512 partials (only real peaks are synthesised)
struct Model
{
    int n = 0;
    float hz[kP] {}, a[2][kP] {};          // partials (sorted by frequency)
    float envHz[kP] {}, envA[2][kP] {};     // spectral envelope points (log amplitude interpolated) = the partials
    float bandHz[kB] {}, bandLo[kB] {}, bandHi[kB] {}, nrms[2][kB] {};   // noise residual: band rms (amplitude)
    short rank[kP] {};                     // loudness rank (0 = loudest): Hold Partials keeps the top N
    float h[kP] {};                        // harmonic number (hz / f0, fractional for inharmonic peaks)
    float f0 = 0;
    bool valid = false;
};
// Loom-style partial shaping of the hold (all neutral at 0 / max)
struct Shape { float tilt = 0, oddEven = 0, stretch = 0; int maxPartials = kP; };

template <class FFTGet>
inline void analyse (Model& m, const float* l, const float* r, int len, double sr, double atS, FFTGet&& getFFT)
{
    m = Model {};
    const int N = sr > 70000 ? 16384 : 8192, hop = N / 4;
    const int start = (int) std::max (0.0, atS - 0.25 * N);
    const int frames = std::clamp ((len - start - N) / hop + 1, 0, 6);
    if (frames < 1) return;
    const auto& fft = getFFT (N);
    std::vector<float> win ((size_t) N), pw[2];
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * (float) M_PI * i / N);
    std::vector<std::complex<float>> buf ((size_t) N);
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = ch == 0 ? l : r;
        pw[ch].assign ((size_t) N / 2 + 1, 0.0f);
        for (int f = 0; f < frames; ++f)
        {
            const int off = start + f * hop;
            for (int i = 0; i < N; ++i) buf[(size_t) i] = { x[off + i] * win[(size_t) i], 0.0f };
            fft.perform (buf.data(), false);
            for (int k = 0; k <= N / 2; ++k) { const float mg = std::abs (buf[(size_t) k]) * (4.0f / N); pw[ch][(size_t) k] += mg * mg / frames; }
        }
    }
    std::vector<float> mag ((size_t) N / 2 + 1);   // mid magnitude (sine amplitude units)
    float mx = 1e-12f;
    for (int k = 0; k <= N / 2; ++k) { mag[(size_t) k] = std::sqrt (0.5f * (pw[0][(size_t) k] + pw[1][(size_t) k])); mx = std::max (mx, mag[(size_t) k]); }
    const double binHz = sr / N;
    // local noise floor: median of +-48 bins (on a coarse grid, interpolated)
    std::vector<float> floorv ((size_t) N / 2 + 1);
    {
        const int step = 16; std::vector<float> grid; std::vector<float> tmp;
        for (int c = 0; c <= N / 2; c += step)
        {
            tmp.clear(); for (int k = std::max (1, c - 48); k <= std::min (N / 2, c + 48); ++k) tmp.push_back (mag[(size_t) k]);
            std::nth_element (tmp.begin(), tmp.begin() + (long) tmp.size() / 2, tmp.end()); grid.push_back (tmp[tmp.size() / 2]);
        }
        for (int k = 0; k <= N / 2; ++k) { const float g = (float) k / step; const int i0 = std::min ((int) g, (int) grid.size() - 1), i1 = std::min (i0 + 1, (int) grid.size() - 1); floorv[(size_t) k] = grid[(size_t) i0] + (grid[(size_t) i1] - grid[(size_t) i0]) * (g - i0); }
    }
    struct Pk { float hz, m; int k; };
    std::vector<Pk> pk;
    const int kMin = std::max (2, (int) (25.0 / binHz)), kMax = std::min (N / 2 - 3, (int) (std::min (20000.0, 0.47 * sr) / binHz));
    for (int k = kMin; k <= kMax; ++k)
    {
        const float v = mag[(size_t) k];
        if (v < mx * 3.2e-4f || v < 3.0f * floorv[(size_t) k]) continue;      // -70 dB, 10 dB above the local floor
        if (! (v > mag[(size_t) k - 1] && v >= mag[(size_t) k + 1] && v > mag[(size_t) k - 2] && v >= mag[(size_t) k + 2])) continue;
        const float a0 = std::log (mag[(size_t) k - 1] + 1e-12f), a1 = std::log (v + 1e-12f), a2 = std::log (mag[(size_t) k + 1] + 1e-12f);
        const float d = std::clamp (0.5f * (a0 - a2) / (a0 - 2 * a1 + a2 - 1e-12f), -0.5f, 0.5f);
        pk.push_back ({ (float) ((k + d) * binHz), std::exp (a1 - 0.25f * (a0 - a2) * d), k });
    }
    std::sort (pk.begin(), pk.end(), [] (const Pk& x, const Pk& y) { return x.m > y.m; });
    if ((int) pk.size() > kP) pk.resize (kP);
    std::sort (pk.begin(), pk.end(), [] (const Pk& x, const Pk& y) { return x.hz < y.hz; });
    m.n = (int) pk.size();
    std::vector<char> used ((size_t) N / 2 + 1, char{0});
    for (int i = 0; i < m.n; ++i)
    {
        const auto& p = pk[(size_t) i];
        m.hz[i] = m.envHz[i] = p.hz;
        const float corr = p.m / std::max (1e-12f, mag[(size_t) p.k]);       // parabolic peak correction
        for (int ch = 0; ch < 2; ++ch) m.a[ch][i] = m.envA[ch][i] = std::sqrt (pw[ch][(size_t) p.k]) * corr;
        for (int k = std::max (0, p.k - 4); k <= std::min (N / 2, p.k + 4); ++k) used[(size_t) k] = 1;
    }
    // noise residual: what is left in log-spaced bands (power of the remaining bins, Hann ENBW 1.5 bins)
    const double lo = 60.0, hi = std::min (18000.0, 0.45 * sr), ratio = std::pow (hi / lo, 1.0 / kB);
    for (int b = 0; b < kB; ++b)
    {
        const double e0 = lo * std::pow (ratio, b), e1 = e0 * ratio;
        m.bandLo[b] = (float) e0; m.bandHi[b] = (float) e1; m.bandHz[b] = (float) std::sqrt (e0 * e1);
        for (int ch = 0; ch < 2; ++ch)
        {
            double pwr = 0; int cnt = 0, all = 0;
            for (int k = (int) std::ceil (e0 / binHz); k < (int) std::ceil (e1 / binHz) && k <= N / 2; ++k) { ++all; if (! used[(size_t) k]) { pwr += 0.5 * pw[ch][(size_t) k]; ++cnt; } }
            if (cnt > 0) pwr *= (double) all / cnt;                       // the bins under partials hold noise too
            m.nrms[ch][b] = (float) std::sqrt (pwr / 1.5);
        }
    }
    // loudness ranks and harmonic numbers (f0: the lowest strong partial that explains the strongest ones)
    {
        int order[kP]; for (int i = 0; i < m.n; ++i) order[i] = i;
        std::sort (order, order + m.n, [&] (int x, int y) { return m.a[0][x] + m.a[1][x] > m.a[0][y] + m.a[1][y]; });
        for (int i = 0; i < m.n; ++i) m.rank[order[i]] = (short) i;
        float best = 0, f0 = m.n > 0 ? m.hz[order[0]] : 100.0f;
        for (int i = 0; i < m.n && m.hz[i] < 2000.0f; ++i)
        {
            if (m.a[0][i] + m.a[1][i] < 0.05f * (m.a[0][order[0]] + m.a[1][order[0]])) continue;
            float sc = 0;
            for (int j = 0; j < std::min (m.n, 24); ++j)
            {
                const int q = order[j]; const float r = m.hz[q] / m.hz[i];
                if (r > 0.97f && std::abs (r - std::round (r)) < 0.03f * std::round (r)) sc += m.a[0][q] + m.a[1][q];
            }
            if (sc > best * 1.05f) { best = sc; f0 = m.hz[i]; }
        }
        m.f0 = f0;
        for (int i = 0; i < m.n; ++i) m.h[i] = m.hz[i] / f0;
    }
    m.valid = m.n > 0;
}

// log-amplitude spectral envelope through the partial peaks (formant keeping)
inline float envAt (const Model& m, int ch, float hz)
{
    if (m.n <= 0) return 0.0f;
    if (hz <= m.envHz[0]) return m.envA[ch][0] * std::min (1.0f, hz / std::max (1.0f, m.envHz[0]));
    if (hz >= m.envHz[m.n - 1]) return m.envA[ch][m.n - 1] * std::max (0.0f, 1.0f - (hz - m.envHz[m.n - 1]) / std::max (1.0f, m.envHz[m.n - 1]));
    const int i = (int) (std::upper_bound (m.envHz, m.envHz + m.n, hz) - m.envHz) - 1;
    // the envelope rides over the peaks: interpolate the upper hull locally (max of the two neighbours' log line)
    const float t = (hz - m.envHz[i]) / std::max (1e-3f, m.envHz[i + 1] - m.envHz[i]);
    const float la = std::log (m.envA[ch][i] + 1e-9f), lb = std::log (m.envA[ch][i + 1] + 1e-9f);
    return std::exp (la + (lb - la) * t);
}

struct Voice
{
    float zr[kP], zi[kP];                  // rotator state (shared L/R phase)
    float wr[kP], wi[kP];
    float amp[2][kP], ampT[2][kP];         // current / target amplitude
    float mot[kP], motT[kP], fmot[kP], fmotT[kP];   // motion: amplitude (dB) / frequency (cents) drift
    double nb[2][kB][2] {};                // noise band filters
    float nbA[kB][3] {}, nbB[kB][2] {}, nGain[2][kB] {};
    float lastRho = -1.0f, lastFs = 0.0f, mix = 0.0f;
    int motClock = 0;
    uint32_t rng = 0x2468aceu;
    float rnd() { rng = rng * 1664525u + 1013904223u; return (float) (rng >> 8) / 8388608.0f - 1.0f; }
    void start (const Model& m, uint32_t seed)
    {
        rng = seed * 2654435761u + 12345u;
        for (int i = 0; i < kP; ++i)
        {
            const float ph = (float) M_PI * rnd();
            zr[i] = std::cos (ph); zi[i] = std::sin (ph);
            amp[0][i] = amp[1][i] = ampT[0][i] = ampT[1][i] = 0.0f;
            mot[i] = motT[i] = fmot[i] = fmotT[i] = 0.0f; wr[i] = 1; wi[i] = 0;
        }
        for (auto& c : nb) for (auto& b : c) b[0] = b[1] = 0.0;
        lastRho = -1.0f; mix = 0.0f; motClock = 0; (void) m;
    }
    // per control tick: targets for pitch ratio rho, formant amount fa, formant shift (ratio), motion 0..1
    void control (const Model& m, double sr, float rho, float fa, float fShift, float motion, int n, const Shape& sh = {})
    {
        motClock -= n;
        if (motClock <= 0)
        {   // new drift targets every ~120 ms: amplitude +-4.5 dB, frequency +-6 cents (scaled by motion)
            motClock = (int) (0.12 * sr);
            for (int i = 0; i < m.n; ++i) { motT[i] = motion * 4.5f * rnd(); fmotT[i] = motion * 6.0f * rnd(); }
        }
        const float sm = 1.0f - std::exp (-(float) n / (float) (0.15 * sr));
        const double ny = 0.48 * sr;
        for (int i = 0; i < m.n; ++i)
        {
            mot[i] += (motT[i] - mot[i]) * sm; fmot[i] += (fmotT[i] - fmot[i]) * sm;
            // stretch: partials move along f0 x h^(1 + 0.1 stretch) (piano-like > 0, compressed < 0)
            const double hz = sh.stretch != 0.0f && m.h[i] > 0.5f ? (double) m.f0 * std::pow ((double) m.h[i], 1.0 + 0.1 * sh.stretch) : (double) m.hz[i];
            const double f = hz * rho * std::exp2 (fmot[i] / 1200.0);
            const double w = 2.0 * M_PI * f / sr;
            wr[i] = (float) std::cos (w); wi[i] = (float) std::sin (w);
            float g = std::exp2 (mot[i] / 6.02f) * (f < ny ? std::min (1.0f, (float) ((ny - f) / (0.04 * sr))) : 0.0f);
            if (m.rank[i] >= sh.maxPartials) g = 0.0f;
            if (sh.tilt != 0.0f) g *= std::exp2 (sh.tilt / 6.02f * std::log2 (std::max (0.25f, m.h[i])));   // dB / octave around the fundamental
            if (sh.oddEven != 0.0f)
            {
                const int hn = (int) std::lround (m.h[i]);
                if (hn >= 2 && std::abs (m.h[i] - hn) < 0.1f) g *= (hn & 1) ? (sh.oddEven > 0 ? 1.0f - sh.oddEven : 1.0f) : (sh.oddEven < 0 ? 1.0f + sh.oddEven : 1.0f);
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                const float own = m.a[ch][i], env = envAt (m, ch, (float) (f / fShift));
                const float a = fa <= 0.0f ? own : std::exp ((1.0f - fa) * std::log (own + 1e-9f) + fa * std::log (env + 1e-9f));
                ampT[ch][i] = a * g;
            }
        }
        if (std::abs (rho - lastRho) > 1e-4f * rho || std::abs (fShift - lastFs) > 1e-4f)
        {
            lastRho = rho; lastFs = fShift;
            // noise: band centres follow the pitch by (1 - fa) (formant keeping holds them in place); RBJ band pass,
            // gain for the target band rms from uniform white noise (variance 1/3), equivalent noise bandwidth pi/2 x BW
            const float shift = std::pow (rho, 1.0f - fa) * std::pow (fShift, fa);
            for (int b = 0; b < kB; ++b)
            {
                const double fc = std::min ((double) m.bandHz[b] * shift, 0.45 * sr), bw = (m.bandHi[b] - m.bandLo[b]) * shift;
                const double Q = std::max (0.5, fc / std::max (1.0, bw));
                const double w0 = 2.0 * M_PI * fc / sr, al = std::sin (w0) / (2.0 * Q), a0 = 1.0 + al;
                nbA[b][0] = (float) (al / a0); nbA[b][1] = 0.0f; nbA[b][2] = (float) (-al / a0);
                nbB[b][0] = (float) (-2.0 * std::cos (w0) / a0); nbB[b][1] = (float) ((1.0 - al) / a0);
                const double outVar = (1.0 / 3.0) / (0.5 * sr) * (M_PI / 2.0) * (fc / Q);
                for (int ch = 0; ch < 2; ++ch) nGain[ch][b] = fc < 0.45 * sr ? (float) (m.nrms[ch][b] / std::sqrt (outVar)) : 0.0f;
            }
        }
    }
    // adds the hold sound x gain into l / r
    void render (const Model& m, float* l, float* r, int n, float gain)
    {
        for (int i = 0; i < m.n; ++i)
        {
            float a0 = amp[0][i], a1 = amp[1][i];
            const float d0 = (ampT[0][i] - a0) / n, d1 = (ampT[1][i] - a1) / n;
            float x = zr[i], y = zi[i]; const float c = wr[i], s = wi[i];
            if (std::max (std::max (a0, a1), std::max (ampT[0][i], ampT[1][i])) < 1e-7f)
            {   // silent partial: keep the phase running only
                for (int t = 0; t < n; ++t) { const float nx = x * c - y * s; y = x * s + y * c; x = nx; }
            }
            else for (int t = 0; t < n; ++t)
            {
                const float nx = x * c - y * s; y = x * s + y * c; x = nx;
                a0 += d0; a1 += d1;
                l[t] += gain * a0 * y; r[t] += gain * a1 * y;
            }
            const float k = 1.5f - 0.5f * (x * x + y * y);   // renormalise
            zr[i] = x * k; zi[i] = y * k; amp[0][i] = ampT[0][i]; amp[1][i] = ampT[1][i];
        }
        for (int t = 0; t < n; ++t)
        {
            const float w0 = rnd(), w1 = rnd();
            float ol = 0, orr = 0;
            for (int b = 0; b < kB; ++b)
            {
                if (nGain[0][b] + nGain[1][b] < 1e-9f) continue;
                for (int ch = 0; ch < 2; ++ch)
                {
                    auto& z = nb[ch][b]; const double xin = ch == 0 ? w0 : w1;
                    const double y = nbA[b][0] * xin + z[0];
                    z[0] = nbA[b][1] * xin - nbB[b][0] * y + z[1];
                    z[1] = nbA[b][2] * xin - nbB[b][1] * y;
                    (ch == 0 ? ol : orr) += (float) y * nGain[ch][b];
                }
            }
            l[t] += gain * ol; r[t] += gain * orr;
        }
    }
};
}
