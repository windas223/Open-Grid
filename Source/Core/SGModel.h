// v29.29 OG Model: the shared resynthesis standard of Open Grid.
// One analysis of a sample into three layers that every module can read:
//   * sines      - tracked partials (harmonic AND inharmonic): per frame frequency + L/R amplitude, birth / death
//   * noise      - the residual as a 64-band (30 Hz .. 20 kHz) noise density envelope per frame and channel
//   * transients - onsets; the original audio around them is replayed (pitched) on top of the rebuild
// plus per frame: fundamental (for harmonic numbers) and a spectral envelope (formant keeping).
// get() analyses once per audio content and caches the result (shared, immutable).
// Player renders a model at any position / speed / pitch with formants kept, a partial budget, Loom-style shaping
// (tilt, odd / even, stretch), slow motion and freezing - the shared playback engine.
#pragma once
#include "SGCore.h"
#include "SGBandLimited.h"
#include <vector>
#include <complex>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <map>
#include <cstring>
#include <list>
#ifndef M_PI
 #define M_PI 3.14159265358979323846
#endif

namespace ogmodel
{
static constexpr int kBands = 64, kMaxSlots = 1024, kMaxPeaks = 700;

struct Track
{
    int start = 0, slot = 0;              // first frame; oscillator slot (no two live tracks share one)
    std::vector<float> hz, a[2];          // per frame from start
    // Unit phasor R relative to L. Empty on mono tracks.
    std::vector<std::complex<float>> spatial;
    std::complex<float> rotation (int index, float frac) const noexcept
    {
        if (spatial.empty()) return { 1, 0 };
        if (index < 0) return spatial.front();
        if (index + 1 >= len()) return spatial.back();
        const auto z = spatial[index] + frac * (spatial[index + 1] - spatial[index]);
        const float p = std::norm (z);
        return p > 1e-8f ? z / std::sqrt (p) : spatial[index];
    }
    std::vector<float> ph;                // v29.30 sine phase at the frame centre (radians, wrapped)
    std::vector<float> bw;                // v29.32 noisiness 0 (pure sine) .. 1 (noise band around the partial)
    int len() const { return (int) hz.size(); }
};

struct Model
{
    double sr = 48000;
    int N = 4096, hop = 256, frames = 0, length = 0, slots = 0;
    std::vector<Track> tracks;
    std::vector<std::vector<int>> live;   // per frame: tracks sounding in it, loudest first
    std::vector<float> env;               // [frame * kBands + b]  log spectral envelope of the partials (mid)
    std::vector<std::complex<float>> coherence; // normalized cross-spectrum R * conj(L)
    std::vector<float> noise[2];          // [frame * kBands + b]  noise variance per Hz
    std::vector<float> f0;                // per frame (Hz, 0 = none)
    std::vector<int> onsets;              // transient positions (samples)
    std::vector<float> audio[2];          // the original (transient layer)
    struct Zone { int start = 0, end = 0; float midi = 0; };
    std::vector<Zone> zones;              // v29.31 multi-zone: the notes of a played phrase (onset .. next onset, steady pitch)
    int sustain = 0;                      // v29.30 hold point: where the level has fallen to half its peak (samples)
    bool decays = false;                  // a one-shot (dies away) rather than a sustained / looping sound
    bool noiseless = false;               // v29.33 the noise layer is off for this sound (tonal: its residual is only modelling error)
    float noiseShare = 0;                 // v29.33 noise energy / total energy after the gate
    float bandHz[kBands + 1] {};          // band edges
    double frameTime (int f) const { return (double) f * hop + 0.5 * N; }   // centre of frame f (samples)
    double frameAt (double sample) const { return std::clamp ((sample - 0.5 * N) / hop, 0.0, (double) std::max (0, frames - 1)); }
};

inline int bandOf (const Model& m, float hz)
{
    if (hz <= m.bandHz[0]) return 0;
    const int b = (int) (std::log (hz / m.bandHz[0]) / std::log (m.bandHz[kBands] / m.bandHz[0]) * kBands);
    return std::clamp (b, 0, kBands - 1);
}
// log-interpolated band value (band centres)
inline float bandInterp (const Model& m, const float* v, float hz, bool logDomain)
{
    const float pos = std::log (std::max (1.0f, hz) / m.bandHz[0]) / std::log (m.bandHz[kBands] / m.bandHz[0]) * kBands - 0.5f;
    const int b0 = std::clamp ((int) std::floor (pos), 0, kBands - 1), b1 = std::min (b0 + 1, kBands - 1);
    const float t = std::clamp (pos - (float) b0, 0.0f, 1.0f);
    return logDomain ? v[b0] + (v[b1] - v[b0]) * t : std::exp ((1 - t) * std::log (v[b0] + 1e-20f) + t * std::log (v[b1] + 1e-20f));
}

//------------------------------------------------------------------------------ analysis
std::shared_ptr<const Model> analyse (const float* l, const float* r, int len, double sr);   // below the player: it picks the window
// one analysis with a fixed window: winMul 1 = 85 ms, 2 = 171 ms (same hop and short frames)
inline std::shared_ptr<const Model> analyseWindow (const float* l, const float* r, int len, double sr, int winMul)
{
    auto mp = std::make_shared<Model>();
    Model& m = *mp;
    m.sr = sr; m.length = len;
    const int baseN = sr > 70000 ? 8192 : 4096;
    m.N = baseN * winMul; m.hop = baseN / 16;
    const int N = m.N, hop = m.hop, H = N / 2;
    m.frames = std::max (1, (len + N / 2) / hop);
    for (int b = 0; b <= kBands; ++b) m.bandHz[b] = 30.0f * std::pow (std::min (23900.0f, 0.499f * (float) sr) / 30.0f, (float) b / kBands);
    (void) sg::hq::Kernel::get(); // prepare interpolation coefficients off the audio thread
    m.audio[0].assign (l, l + len); m.audio[1].assign (r, r + len);
    auto at = [&] (const float* x, int i) { return i >= 0 && i < len ? x[i] : 0.0f; };
    const auto& fft = sg::FFT::get (N);
    const int Ns = baseN / 4; const auto& ffts = sg::FFT::get (Ns);   // short frames for the noise layer and onsets
    std::vector<float> win ((size_t) N), wins ((size_t) Ns);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * (float) M_PI * i / N);
    for (int i = 0; i < Ns; ++i) wins[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * (float) M_PI * i / Ns);
    std::vector<std::complex<float>> bm ((size_t) N), bl ((size_t) N), br ((size_t) N), bs ((size_t) Ns);
    std::vector<float> mag ((size_t) H + 1), pl ((size_t) H + 1), pr ((size_t) H + 1), flo ((size_t) H + 1), tmp;
    const double binHz = sr / N, binHzS = sr / Ns;
    // v29.34 distribution derivative method (order 2: level slope + frequency slope inside the window), as in Spectra X:
    // the window's derivative and the time-weighted window (both channels' sum) give each peak's frequency, level and
    // phase exactly at the frame centre. Measured on the bench: order 2 beats orders 3 and 5 with this 85 ms window.
    std::vector<float> winD ((size_t) N), winT ((size_t) N);
    for (int i = 0; i < N; ++i)
    {
        winD[(size_t) i] = (float) (M_PI / N * std::sin (2.0 * M_PI * i / N));
        winT[(size_t) i] = (float) ((i - 0.5 * N) / N) * win[(size_t) i];
    }
    std::vector<std::complex<float>> bd ((size_t) N), bt ((size_t) N);
    m.env.assign ((size_t) m.frames * kBands, -30.0f);
    for (auto& n : m.noise) n.assign ((size_t) m.frames * kBands, 0.0f);
    m.f0.assign ((size_t) m.frames, 0.0f);
    m.live.assign ((size_t) m.frames, {});
    const bool stereo = l != r && ! std::equal (l, l + len, r);
    if (stereo) m.coherence.resize ((size_t) m.frames * kBands);
    std::vector<std::complex<float>> leftResidual (stereo ? Ns / 2 : 0);
    struct Pk { float hz, al, ar, mid, ph; std::complex<float> spatial; };
    std::vector<Pk> pk, prevPk;
    std::vector<int> prevTrack, curTrack;
    std::vector<int> slotFreeAt; // frame index after which the slot is free
    std::vector<float> flux ((size_t) m.frames, 0.0f), prevSm ((size_t) Ns / 2 + 1, 0.0f);
    float gmax = 1e-9f;
    // pass over the frames
    for (int f = 0; f < m.frames; ++f)
    {
        const int off = f * hop;   // window start; centre at off + N / 2
        for (int i = 0; i < N; ++i)
        {
            const float w = win[(size_t) i], xl = at (l, off + i), xr = at (r, off + i);
            bl[(size_t) i] = { xl * w, 0.0f }; br[(size_t) i] = { xr * w, 0.0f };
        }
        for (int i = 0; i < N; ++i)
        {
            const float x = at (l, off + i) + at (r, off + i);
            bd[(size_t) i] = { x * winD[(size_t) i], 0.0f }; bt[(size_t) i] = { x * winT[(size_t) i], 0.0f };
        }
        fft.perform (bl.data(), false); fft.perform (br.data(), false);
        fft.perform (bd.data(), false); fft.perform (bt.data(), false);
        for (int k = 0; k <= H; ++k)
        {
            const float a = std::abs (bl[(size_t) k]) * (4.0f / N), b = std::abs (br[(size_t) k]) * (4.0f / N);
            pl[(size_t) k] = a * a; pr[(size_t) k] = b * b; mag[(size_t) k] = std::sqrt (0.5f * (a * a + b * b));
            gmax = std::max (gmax, mag[(size_t) k]);
        }
        // local floor: median of +-32 bins on a coarse grid
        {
            const int step = 16; std::vector<float> grid;
            for (int c = 0; c <= H; c += step)
            {
                tmp.clear(); for (int k = std::max (1, c - 32); k <= std::min (H, c + 32); ++k) tmp.push_back (mag[(size_t) k]);
                std::nth_element (tmp.begin(), tmp.begin() + (long) tmp.size() / 2, tmp.end()); grid.push_back (tmp[tmp.size() / 2]);
            }
            for (int k = 0; k <= H; ++k) { const float g = (float) k / step; const int i0 = std::min ((int) g, (int) grid.size() - 1), i1 = std::min (i0 + 1, (int) grid.size() - 1); flo[(size_t) k] = grid[(size_t) i0] + (grid[(size_t) i1] - grid[(size_t) i0]) * (g - (float) i0); }
        }
        // peaks
        pk.clear();
        const int kMin = std::max (2, (int) (20.0 / binHz)), kMax = std::min (H - 3, (int) (std::min (23000.0, 0.48 * sr) / binHz));
        for (int k = kMin; k <= kMax; ++k)
        {
            const float v = mag[(size_t) k];
            if (v < 1e-6f || v < 2.5f * flo[(size_t) k]) continue;
            if (! (v > mag[(size_t) k - 1] && v >= mag[(size_t) k + 1] && v > mag[(size_t) k - 2] && v >= mag[(size_t) k + 2])) continue;
            const float a0 = std::log (mag[(size_t) k - 1] + 1e-12f), a1 = std::log (v), a2 = std::log (mag[(size_t) k + 1] + 1e-12f);
            const float d = std::clamp (0.5f * (a0 - a2) / (a0 - 2 * a1 + a2 - 1e-12f), -0.5f, 0.5f);
            float corr = std::exp (-0.25f * (a0 - a2) * d);
            double hzPk = (k + d) * binHz;
            // phase at the window centre: angle (X_k) + pi k is the cosine phase there; our oscillators output sin -> + pi / 2
            const std::complex<float> xm = bl[(size_t) k] + br[(size_t) k];
            const auto xl = bl[(size_t) k], xr = br[(size_t) k];
            const auto cross = xr * std::conj (xl);
            const float length = std::abs (cross);
            const auto spatial = stereo && length > 1e-20f ? cross / length : std::complex<float> (1, 0);
            float phc = std::arg (stereo ? (std::norm (xl) > 1e-20f ? xl : xr) : xm) + (float) M_PI * (float) (k & 1) + 0.5f * (float) M_PI;
            if (k >= 3 && k + 3 < H)
            {   // v29.34 DDM: least squares over 5 bins  r1 X_w + 2 r2 X_tw = -X_w' + j (w - w_k) X_w  (frequencies relative to bin k)
                using C = std::complex<double>;
                double m00 = 0, m11 = 0; C m01 = 0, v0 = 0, v1 = 0;
                for (int j = k - 2; j <= k + 2; ++j)
                {
                    const C X = C (bl[(size_t) j]) + C (br[(size_t) j]), T = 2.0 * C (bt[(size_t) j]);
                    const C rhs = C (0.0, 2.0 * M_PI * (j - k) / N) * X - C (bd[(size_t) j]);
                    m00 += std::norm (X); m11 += std::norm (T); m01 += std::conj (X) * T; v0 += std::conj (X) * rhs; v1 += std::conj (T) * rhs;
                }
                const double det = m00 * m11 - std::norm (m01);
                if (det > 1e-9 * m00 * m11 && std::norm (xm) > 0.1f * (std::norm (bl[(size_t) k]) + std::norm (br[(size_t) k])))   // (out-of-phase stereo: the sum says nothing)
                {
                    const C r1 = (v0 * m11 - m01 * v1) / det, r2 = (v1 * m00 - std::conj (m01) * v0) / det;
                    const double dk = r1.imag() * N / (2.0 * M_PI);
                    if (std::isfinite (dk) && std::isfinite (r2.real()) && std::isfinite (r2.imag()) && std::abs (dk - d) < 1.5)
                    {
                        hzPk = (k + dk) * binHz;
                        // the window transform of that very sinusoid at bin k: what the peak bin has to be divided by
                        constexpr int P = 64; C g = 0; double lim = 0;
                        for (int i = 0; i < P; ++i)
                        {
                            const double tn = (i + 0.5) / P - 0.5; const C e = (r1 * tn + r2 * tn * tn) * (double) N;
                            lim = std::max (lim, std::abs (e.real()));
                            g += (0.5 + 0.5 * std::cos (2.0 * M_PI * tn)) * std::exp (C (std::clamp (e.real(), -6.0, 6.0), e.imag()));
                        }
                        g /= 0.5 * P; const double ag = std::abs (g);
                        if (ag > 0.15 && ag < 4.0 && lim < 5.0) { corr = (float) std::clamp (1.0 / ag, 0.5, 4.0); phc -= (float) std::arg (g); }
                    }
                }
            }
            pk.push_back ({ (float) hzPk, std::sqrt (pl[(size_t) k]) * corr, std::sqrt (pr[(size_t) k]) * corr, v * corr, phc, spatial });
        }
        if ((int) pk.size() > kMaxPeaks)
        {
            std::nth_element (pk.begin(), pk.begin() + kMaxPeaks, pk.end(), [] (const Pk& x, const Pk& y) { return x.mid > y.mid; });
            pk.resize (kMaxPeaks);
        }
        std::sort (pk.begin(), pk.end(), [] (const Pk& x, const Pk& y) { return x.hz < y.hz; });
        // tracking: continue the nearest previous peak within 3 % (or 1.5 bins), loudest claims first
        curTrack.assign (pk.size(), -1);
        {
            std::vector<int> order (pk.size()); for (size_t i = 0; i < pk.size(); ++i) order[i] = (int) i;
            std::sort (order.begin(), order.end(), [&] (int x, int y) { return pk[(size_t) x].mid > pk[(size_t) y].mid; });
            std::vector<char> taken (prevPk.size(), char{0});
            for (int i : order)
            {
                const float hz = pk[(size_t) i].hz, tol = std::max (0.03f * hz, (float) (1.5 * binHz));
                const auto it = std::lower_bound (prevPk.begin(), prevPk.end(), hz - tol, [] (const Pk& p, float v) { return p.hz < v; });
                int best = -1; float bestDistance = tol;
                for (auto j = it; j != prevPk.end() && j->hz <= hz + tol; ++j)
                {
                    const size_t q = (size_t) (j - prevPk.begin());
                    if (! taken[q] && std::abs (j->hz - hz) < bestDistance) { bestDistance = std::abs (j->hz - hz); best = (int) q; }
                }
                if (best >= 0) { taken[(size_t) best] = 1; curTrack[(size_t) i] = prevTrack[(size_t) best]; }
            }
        }
        for (size_t i = 0; i < pk.size(); ++i)
        {
            int t = curTrack[i];
            if (t < 0)
            {
                t = (int) m.tracks.size(); m.tracks.emplace_back(); m.tracks.back().start = f; curTrack[i] = t;
            }
            auto& tr = m.tracks[(size_t) t];
            tr.hz.push_back (pk[i].hz); tr.a[0].push_back (pk[i].al); tr.a[1].push_back (pk[i].ar); tr.ph.push_back (pk[i].ph); if (stereo) tr.spatial.push_back (pk[i].spatial); tr.bw.push_back (0.0f);
        }
        prevPk = pk; prevTrack = curTrack;
        // envelope: max peak level per band (log), filled across empty bands afterwards
        float* E = &m.env[(size_t) f * kBands];
        for (int b = 0; b < kBands; ++b) E[b] = -1e9f;
        for (const auto& p : pk) { const int b = bandOf (m, p.hz); E[b] = std::max (E[b], std::log (p.mid + 1e-9f)); }
        {
            int last = -1;
            for (int b = 0; b < kBands; ++b) if (E[b] > -1e8f)
            {
                if (last < 0) for (int q = 0; q < b; ++q) E[q] = E[b];
                else for (int q = last + 1; q < b; ++q) E[q] = E[last] + (E[b] - E[last]) * (float) (q - last) / (float) (b - last);
                last = b;
            }
            if (last < 0) for (int b = 0; b < kBands; ++b) E[b] = std::log (1e-9f);
            else for (int q = last + 1; q < kBands; ++q) E[q] = E[last] - 0.7f * (float) (q - last);   // roll-off above the last partial
        }
        // noise layer: short frame centred on the same time, bins near a partial excluded
        {
            const int soff = off + N / 2 - Ns / 2;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float* x = ch == 0 ? l : r;
                for (int i = 0; i < Ns; ++i) bs[(size_t) i] = { at (x, soff + i) * wins[(size_t) i], 0.0f };
                ffts.perform (bs.data(), false);
                double pw[kBands] {}; int cnt[kBands] {}, all[kBands] {};
                // residual power: the short-frame spectrum minus every partial's own Hann lobe (power subtraction over
                // +-6 bins), so partial sidelobes are no longer mistaken for noise (pure tones / dense harmonics)
                std::vector<float> sm ((size_t) Ns / 2 + 1), res ((size_t) Ns / 2 + 1);
                // residual power: the short-frame spectrum minus every partial's own Hann lobe (power subtraction over
                // +-6 bins, 15 % over-subtraction). Measured: complex (phase-exact) subtraction leaves the noise layer
                // emptier but scored worse on the bench (4.83 vs 4.69 dB mean LSD) - the slight fill matches real sounds better
                for (int k = 1; k < Ns / 2; ++k) { const float mg = std::abs (bs[(size_t) k]) * (4.0f / Ns); sm[(size_t) k] = mg; res[(size_t) k] = mg * mg; }
                // v29.30 multi-resolution amplitudes: the long window (85 ms) smears fast level changes (filter sweeps,
                // decays, attacks); each partial's level is re-measured against the short frame (21 ms) around its
                // own lobe - the energy there divided by what all partials' lobes predict - even where neighbours overlap
                {
                    std::vector<double> pred ((size_t) Ns / 2 + 1, 0.0);
                    auto lobe = [] (double d) { return std::abs (d) < 1e-6 ? 1.0 : std::abs (std::abs (d) - 1.0) < 1e-6 ? 0.5 : std::sin (M_PI * d) / (M_PI * d) / (1.0 - d * d); };
                    for (const auto& p : pk)
                    {
                        const double c = p.hz / binHzS, A = ch == 0 ? p.al : p.ar;
                        for (int k = std::max (1, (int) c - 3); k <= std::min (Ns / 2 - 1, (int) c + 4); ++k) { const double D = lobe (k - c); pred[(size_t) k] += A * A * D * D; }
                    }
                    for (size_t i = 0; i < pk.size(); ++i)
                    {
                        auto& p = pk[i];
                        const double c = p.hz / binHzS;
                        double es = 0, ep = 0;
                        for (int k = std::max (1, (int) std::lround (c) - 1); k <= std::min (Ns / 2 - 1, (int) std::lround (c) + 1); ++k) { es += res[(size_t) k]; ep += pred[(size_t) k]; }
                        if (ep <= 1e-20) continue;
                        const float g = (float) std::sqrt (std::clamp (es / ep, 0.05, 1.6));
                        float& A = ch == 0 ? p.al : p.ar;
                        A *= g;
                        if (curTrack[i] >= 0) m.tracks[(size_t) curTrack[i]].a[ch].back() = A;
                    }
                }
                for (const auto& p : pk)
                {
                    const float c = (float) (p.hz / binHzS), A = ch == 0 ? p.al : p.ar;
                    for (int k = std::max (1, (int) c - 6); k <= std::min (Ns / 2 - 1, (int) c + 7); ++k)
                    {
                        const double d = (double) k - c;
                        const double D = std::abs (d) < 1e-6 ? 1.0 : std::abs (std::abs (d) - 1.0) < 1e-6 ? 0.5 : std::sin (M_PI * d) / (M_PI * d) / (1.0 - d * d);
                        res[(size_t) k] -= 1.15f * (float) (A * A * D * D);
                    }
                }
                // v29.32 per-partial noisiness (bandwidth enhancement): the residual right around a partial (+-2 bins)
                // is its own breath / bow / air - it moves INTO the partial (noise-modulated sine) and out of the noise layer
                // measured on the bench: attributing the local residual to the partials made it WORSE (mean LSD 4.95 / 4.74
                // with a 50 % threshold, against 4.64) - piano hammer and a hi-hat over a pad leaked into the partials. Kept
                // switchable, off by default; the engine still plays a partial's noisiness when a model carries one
                constexpr bool kPartialNoise = false;
                for (size_t i = 0; kPartialNoise && i < pk.size(); ++i)
                {
                    const int c = (int) std::lround (pk[i].hz / binHzS);
                    if (c < 3 || c > Ns / 2 - 4) continue;
                    double residualEnergy = 0; for (int k = c - 2; k <= c + 2; ++k) residualEnergy += std::max (0.0f, res[(size_t) k]);
                    float& A = ch == 0 ? pk[i].al : pk[i].ar;
                    const double ep = (double) A * A * 1.5;
                    const double share = residualEnergy / (residualEnergy + ep + 1e-20);
                    if (share < 0.5) continue;
                    for (int k = c - 2; k <= c + 2; ++k) res[(size_t) k] = 0.0f;
                    A = (float) std::sqrt ((double) A * A + residualEnergy / 1.5);
                    if (curTrack[i] >= 0)
                    {
                        auto& tr = m.tracks[(size_t) curTrack[i]];
                        tr.a[ch].back() = A;
                        if (ch == 0) tr.bw.back() = (float) std::min (0.95, share);
                    }
                }
                float leftPower[kBands] {}, rightPower[kBands] {};
                for (int k = 1; k < Ns / 2; ++k)
                {
                    const float hz = (float) (k * binHzS);
                    if (hz < m.bandHz[0] || hz >= m.bandHz[kBands]) continue;
                    const int b = bandOf (m, hz); ++all[b];
                    if (stereo)
                    {
                        const auto z = bs[k] * (std::sqrt (std::max (0.f, res[k])) / (std::abs (bs[k]) + 1e-20f));
                        if (ch == 0) leftResidual[k] = z;
                        else
                        {
                            m.coherence[(size_t) f * kBands + b] += z * std::conj (leftResidual[k]);
                            leftPower[b] += std::norm (leftResidual[k]);
                            rightPower[b] += std::norm (z);
                        }
                    }
                    pw[b] += 0.5 * std::max (0.0f, res[(size_t) k]) / 1.5; ++cnt[b];
                }
                if (stereo && ch == 1)
                    for (int b = 0; b < kBands; ++b)
                    {
                        auto& z = m.coherence[(size_t) f * kBands + b];
                        z /= std::max (1e-20f, std::max (std::abs (z), std::sqrt (leftPower[b] * rightPower[b])));
                    }
                float* NZ = &m.noise[ch][(size_t) f * kBands];
                for (int b = 0; b < kBands; ++b)
                    NZ[b] = cnt[b] > 0 ? (float) (pw[b] / cnt[b] / binHzS) : 0.0f;   // variance per Hz
                // bands narrower than a few short bins (the low end): the long frame's residual instead
                {
                    const auto& P = ch == 0 ? pl : pr;
                    double lp[kBands] {}; int lc[kBands] {};
                    size_t q = 0;
                    for (int k = 1; k <= H; ++k)
                    {
                        const float hz = (float) (k * binHz);
                        if (hz >= 600.0f) break;
                        if (hz < m.bandHz[0]) continue;
                        const int b = bandOf (m, hz);
                        if (all[b] >= 3) continue;
                        while (q < pk.size() && pk[q].hz < hz - 3.0f * (float) binHz) ++q;
                        if (q < pk.size() && std::abs (pk[q].hz - hz) <= 3.0f * (float) binHz) continue;
                        lp[b] += 0.5 * P[(size_t) k] / 1.5; ++lc[b];
                    }
                    for (int b = 0; b < kBands; ++b) if (all[b] < 3) NZ[b] = lc[b] > 0 ? (float) (lp[b] / lc[b] / binHz) : (b > 0 ? NZ[b - 1] : 0.0f);
                }
                if (ch == 0)
                {   // onset flux (half-wave rectified log magnitude rise)
                    double fl = 0;
                    for (int k = 2; k < Ns / 2; ++k) { const float a = std::log1p (100.0f * sm[(size_t) k]), b = std::log1p (100.0f * prevSm[(size_t) k]); if (a > b) fl += a - b; }
                    flux[(size_t) f] = (float) fl; prevSm = sm;
                }
            }
        }
    }
    // v29.30: a peak that lives shorter than ~0.6 analysis windows is not a sinusoid (noise peaks persist across
    // the heavily overlapping frames)
    const int kMinLen = std::max (3, (int) (0.45 * N / hop));
    // drop the noise variance that partial lobes leaked into the short frames: the partial peaks are subtracted above;
    // tracks shorter than 3 frames are noise -> their energy goes to the noise layer
    {
        for (auto& tr : m.tracks)
            if (tr.len() < kMinLen)
                for (int k = 0; k < tr.len(); ++k)
                {
                    const int f = tr.start + k, b = bandOf (m, tr.hz[(size_t) k]);
                    const float bw = m.bandHz[b + 1] - m.bandHz[b];
                    for (int ch = 0; ch < 2; ++ch) m.noise[ch][(size_t) f * kBands + (size_t) b] += 0.5f * tr.a[ch][(size_t) k] * tr.a[ch][(size_t) k] / std::max (1.0f, bw);
                }
        std::vector<Track> keep; keep.reserve (m.tracks.size());
        for (auto& tr : m.tracks) if (tr.len() >= kMinLen) keep.push_back (std::move (tr));
        m.tracks = std::move (keep);
    }
    // slots (interval colouring: no two overlapping tracks share an oscillator) and per frame live lists
    {
        std::vector<int> order (m.tracks.size()); for (size_t i = 0; i < order.size(); ++i) order[i] = (int) i;
        std::sort (order.begin(), order.end(), [&] (int x, int y) { return m.tracks[(size_t) x].start < m.tracks[(size_t) y].start; });
        std::vector<int> freeAt;   // slot -> first frame it is free again (track end + 2: the fade-out frame)
        std::vector<char> dropped (m.tracks.size(), char{0});
        for (int ti : order)
        {
            auto& tr = m.tracks[(size_t) ti];
            int s = -1;
            for (size_t q = 0; q < freeAt.size(); ++q) if (freeAt[q] <= tr.start) { s = (int) q; break; }
            if (s < 0) { if ((int) freeAt.size() >= kMaxSlots) { dropped[(size_t) ti] = 1; continue; } s = (int) freeAt.size(); freeAt.push_back (0); }
            tr.slot = s; freeAt[(size_t) s] = tr.start + tr.len() + 2;
        }
        m.slots = (int) freeAt.size();
        for (size_t ti = 0; ti < m.tracks.size(); ++ti)
        {
            if (dropped[ti]) continue;
            const auto& tr = m.tracks[ti];
            for (int k = 0; k < tr.len(); ++k) if (tr.start + k < m.frames) m.live[(size_t) (tr.start + k)].push_back ((int) ti);
        }
        for (int f = 0; f < m.frames; ++f)
        {
            auto& L = m.live[(size_t) f];
            std::sort (L.begin(), L.end(), [&] (int x, int y) {
                const auto& a = m.tracks[(size_t) x]; const auto& b = m.tracks[(size_t) y];
                return a.a[0][(size_t) (f - a.start)] + a.a[1][(size_t) (f - a.start)] > b.a[0][(size_t) (f - b.start)] + b.a[1][(size_t) (f - b.start)]; });
        }
    }
    // v29.33 intelligent noise gate: the noise layer only plays where the sound really has noise. A band's residual is
    // kept only when it is (a) well above what the partials leak / leave as modelling error there (residual / partial
    // energy, soft gate from -18 to -10 dB) and (b) persistent (present in most of +-2 frames - a lone burst is a
    // tracking glitch, a real attack is carried by the transient layer). Whole sounds whose gated noise stays under
    // -30 dB of the total switch the layer off (no noise CPU, no hiss on tonal sounds when pitched or held).
    {
        std::vector<float> ep ((size_t) m.frames * kBands, 0.0f);
        for (int f = 0; f < m.frames; ++f)
            for (int ti : m.live[(size_t) f])
            {
                const auto& t = m.tracks[(size_t) ti]; const int k = f - t.start;
                const float a2 = 0.25f * (t.a[0][(size_t) k] * t.a[0][(size_t) k] + t.a[1][(size_t) k] * t.a[1][(size_t) k]);
                ep[(size_t) f * kBands + (size_t) bandOf (m, t.hz[(size_t) k])] += a2;
            }
        std::vector<float> gate ((size_t) m.frames * kBands, 0.0f);
        for (int f = 0; f < m.frames; ++f)
            for (int b = 0; b < kBands; ++b)
            {
                const float bw = m.bandHz[b + 1] - m.bandHz[b];
                const float en = 0.5f * (m.noise[0][(size_t) f * kBands + (size_t) b] + m.noise[1][(size_t) f * kBands + (size_t) b]) * bw;
                // partial energy around the band (neighbours too: lobes and tracking error spread)
                float e = ep[(size_t) f * kBands + (size_t) b];
                if (b > 0) e += 0.5f * ep[(size_t) f * kBands + (size_t) b - 1];
                if (b + 1 < kBands) e += 0.5f * ep[(size_t) f * kBands + (size_t) b + 1];
                if (en <= 0.0f) continue;
                const float rdb = 10.0f * std::log10 (en / (e + 1e-20f));
                gate[(size_t) f * kBands + (size_t) b] = std::clamp ((rdb + 24.0f) / 8.0f, 0.0f, 1.0f);
            }
        double eTot = 0, nTot = 0;
        for (int f = 0; f < m.frames; ++f)
            for (int b = 0; b < kBands; ++b)
            {
                int on = 0;
                for (int q = std::max (0, f - 2); q <= std::min (m.frames - 1, f + 2); ++q) on += gate[(size_t) q * kBands + (size_t) b] > 0.5f;
                const int span = std::min (m.frames - 1, f + 2) - std::max (0, f - 2) + 1;
                float g = gate[(size_t) f * kBands + (size_t) b];
                if (on * 3 < span) g = 0.0f;                                    // not persistent (under 2 of 5 frames)
                g = g * g * (3.0f - 2.0f * g);                                  // smoothstep
                const float bw = m.bandHz[b + 1] - m.bandHz[b];
                for (int ch = 0; ch < 2; ++ch) m.noise[ch][(size_t) f * kBands + (size_t) b] *= g;
                nTot += 0.5 * (m.noise[0][(size_t) f * kBands + (size_t) b] + m.noise[1][(size_t) f * kBands + (size_t) b]) * bw;
                eTot += ep[(size_t) f * kBands + (size_t) b];
            }
        m.noiseShare = (float) (nTot / (nTot + eTot + 1e-20));
        if (m.noiseShare < 1e-3f)
        {
            m.noiseless = true;
            for (auto& v : m.noise) std::fill (v.begin(), v.end(), 0.0f);
        }
    }
    // fundamental per frame: the lowest strong partial that explains the strongest ones as harmonics
    for (int f = 0; f < m.frames; ++f)
    {
        const auto& L = m.live[(size_t) f];
        if (L.empty()) continue;
        auto amp = [&] (int ti) { const auto& t = m.tracks[(size_t) ti]; return t.a[0][(size_t) (f - t.start)] + t.a[1][(size_t) (f - t.start)]; };
        auto hz = [&] (int ti) { const auto& t = m.tracks[(size_t) ti]; return t.hz[(size_t) (f - t.start)]; };
        const float top = amp (L[0]); float best = 0, f0 = 0;
        for (size_t i = 0; i < L.size() && i < 24; ++i)
        {
            const float c = hz (L[i]); if (c > 2000.0f || amp (L[i]) < 0.05f * top) continue;
            float sc = 0;
            for (size_t j = 0; j < L.size() && j < 24; ++j) { const float q = hz (L[j]) / c; const float n = std::round (q); if (n >= 1 && std::abs (q - n) < 0.03f * n) sc += amp (L[j]) / n * (n <= 1.5f ? 1.0f : 1.0f); }
            if (sc > best * 1.03f || (sc > 0.9f * best && c < f0)) { if (sc > best) best = sc; f0 = c; }
        }
        m.f0[(size_t) f] = f0;
    }
    // onsets: peaks of the flux above a moving median
    {
        const int Wn = 12;
        for (int f = 2; f + 1 < m.frames; ++f)
        {
            tmp.clear(); for (int q = std::max (0, f - Wn); q <= std::min (m.frames - 1, f + Wn); ++q) tmp.push_back (flux[(size_t) q]);
            std::nth_element (tmp.begin(), tmp.begin() + (long) tmp.size() / 2, tmp.end());
            const float th = tmp[tmp.size() / 2] * 1.6f + 2.0f;
            if (flux[(size_t) f] > th && flux[(size_t) f] >= flux[(size_t) f - 1] && flux[(size_t) f] > flux[(size_t) f + 1])
            {
                // refine to the sample: the steepest rise of a 1 ms envelope inside the frame
                const int c = f * hop + N / 2, a = std::max (0, c - Ns / 2), b = std::min (len - 1, c + Ns / 2);
                int bestI = c; float bestD = -1, prevE = 0;
                for (int i = a; i + 48 <= b; i += 48) { float e = 0; for (int q = 0; q < 48; ++q) e += std::abs (l[i + q]) + std::abs (r[i + q]); if (e - prevE > bestD) { bestD = e - prevE; bestI = i; } prevE = e; }
                if (m.onsets.empty() || bestI - m.onsets.back() > (int) (0.03 * sr)) m.onsets.push_back (bestI);
            }
        }
        // the start of the sound is always an onset
        int first = 0; while (first < len && std::abs (l[first]) + std::abs (r[first]) < 1e-4f) ++first;
        if (first < len && (m.onsets.empty() || m.onsets.front() - first > (int) (0.03 * sr))) m.onsets.insert (m.onsets.begin(), first);
    }
    // v29.31 zones: between consecutive onsets, voiced for most of the segment with a steady median pitch
    {
        std::vector<int> cuts = m.onsets; cuts.push_back (len);
        for (size_t i = 0; i + 1 < cuts.size(); ++i)
        {
            const int a = cuts[i], b = cuts[i + 1];
            if (b - a < (int) (0.08 * sr)) continue;
            std::vector<float> fs; int tot = 0;
            for (int f = (int) m.frameAt (a + 0.1 * (b - a)); f <= (int) m.frameAt (b - 0.1 * (b - a)); ++f) { ++tot; if (m.f0[(size_t) f] > 0) fs.push_back (m.f0[(size_t) f]); }
            if (tot == 0 || fs.size() * 2 < (size_t) tot) continue;
            std::nth_element (fs.begin(), fs.begin() + (long) fs.size() / 2, fs.end());
            m.zones.push_back ({ a, b, 69.0f + 12.0f * std::log2 (fs[fs.size() / 2] / 440.0f) });
        }
        if (m.zones.size() < 2) m.zones.clear();   // one note is not a phrase
    }
    // v29.30 sustain point / one-shot detection from a 10 ms envelope
    {
        const int W = std::max (16, (int) (0.01 * sr)); std::vector<float> env;
        for (int i0 = 0; i0 + W <= len; i0 += W) { double e = 0; for (int k = 0; k < W; ++k) e += l[i0 + k] * l[i0 + k] + r[i0 + k] * r[i0 + k]; env.push_back ((float) std::sqrt (e / (2 * W))); }
        if (env.size() > 4)
        {
            size_t peakIndex = 0; for (size_t k = 0; k < env.size() / 2 + 1 && k < env.size(); ++k) if (env[k] > env[peakIndex]) peakIndex = k;
            size_t k = std::min (peakIndex + (size_t) std::ceil (0.06 * sr / W), env.size() - 1); const size_t maxK = (size_t) (0.6 * env.size());
            while (k < maxK && env[k] > 0.5f * env[peakIndex]) ++k;
            m.sustain = (int) (k * W);
            double tail = 0; size_t tn = 0; for (size_t q = (size_t) (0.85 * env.size()); q < env.size(); ++q) { tail += env[q]; ++tn; }
            m.decays = tn > 0 && tail / tn < 0.25 * env[peakIndex];
        }
    }
    (void) gmax;
    return mp;
}

//------------------------------------------------------------------------------ cache (one analysis per audio content)
inline uint64_t contentHash (const float* l, const float* r, int len, double sr)
{
    uint64_t h = 1469598103934665603ull ^ (uint64_t) len ^ ((uint64_t) sr << 32);
    auto mix = [&] (float v) { uint32_t u; std::memcpy (&u, &v, 4); h = (h ^ u) * 1099511628211ull; };
    for (int i = 0; i < len; ++i) { mix (l[i]); if (r != l) mix (r[i]); }
    return h;
}
inline std::shared_ptr<const Model> get (const float* l, const float* r, int len, double sr)
{
    static std::mutex mx;
    static std::list<std::pair<uint64_t, std::shared_ptr<const Model>>> lru;
    const uint64_t key = contentHash (l, r, len, sr);
    {
        std::lock_guard<std::mutex> g (mx);
        for (auto it = lru.begin(); it != lru.end(); ++it)
            if (it->first == key) { lru.splice (lru.begin(), lru, it); return lru.front().second; }
    }
    auto m = analyse (l, r, len, sr);
    std::lock_guard<std::mutex> g (mx);
    lru.emplace_front (key, m);
    while (lru.size() > 16) lru.pop_back();
    return m;
}

//------------------------------------------------------------------------------ playback engine
struct Shape { float tilt = 0, oddEven = 0, stretch = 0, motion = 0; int maxPartials = kMaxSlots; };
// v29.30 spectral painting: a gain map over the sample (time x the 64 model bands), in dB, painted in the editor.
// Applied to every partial (by its source frequency) and to the noise bands - RX-style attenuate / boost / erase,
// but on the model, so the edit stays playable at any pitch.
struct PaintMap
{
    static constexpr int kCols = 512;
    std::vector<float> dB;                // [col * kBands + band], empty = no painting
    bool empty() const { return dB.empty(); }
    void clear() { dB.clear(); }
    void ensure() { if (dB.empty()) dB.assign ((size_t) kCols * kBands, 0.0f); }
    // brush: add `amount` dB (or set to -120 when erase) inside an ellipse in (0..1 time, 0..1 band) space, soft edge
    void stroke (float t, float band, float radiusT, float radiusB, float amount, bool erase)
    {
        ensure();
        for (int c = 0; c < kCols; ++c)
            for (int b = 0; b < kBands; ++b)
            {
                const float dt = ((c + 0.5f) / kCols - t) / std::max (1e-4f, radiusT), db = ((b + 0.5f) / kBands - band) / std::max (1e-4f, radiusB);
                const float r2 = dt * dt + db * db;
                if (r2 >= 1.0f) continue;
                const float w = 1.0f - r2;   // soft edge
                float& v = dB[(size_t) c * kBands + (size_t) b];
                v = erase ? v + (-120.0f - v) * w : std::clamp (v + amount * w, -120.0f, 24.0f);
            }
    }
    float at (double posNorm, int band) const
    {
        if (dB.empty()) return 0.0f;
        const int c = std::clamp ((int) (posNorm * kCols), 0, kCols - 1);
        return dB[(size_t) c * kBands + (size_t) std::clamp (band, 0, kBands - 1)];
    }
};
struct Settings
{
    float rho = 1.0f;          // pitch ratio
    float formant = 1.0f;      // 0 = timbre moves with the pitch, 1 = formants stay
    float formantShift = 1.0f; // ratio
    float tonal = 1.0f, noise = 1.0f, transients = 1.0f;
    Shape shape;
    const PaintMap* paint = nullptr;   // v29.30
    const float* tonalLn = nullptr;    // v29.31 per model band natural-log gains (neural / morph timbre), kBands each
    const float* noiseLn = nullptr;
    float blur = 0.0f;                 // v29.32 0..1: partial levels smear over time
    float noisiness = 1.0f;            // v29.32 scales each partial's own noise part (0 = pure sines)
    // v29.32 per-partial hook (spectral LUT, partial field): harmonic number, output Hz, level -> gain, frequency factor
    void (*hook) (const void* ctx, float h, float hz, float level, float& gain, float& hzMul) = nullptr;
    const void* hookCtx = nullptr;
    // v29.34 partial morph: A's partials glide to their partners in a second model (pitch and level), partials without a
    // partner fade, B's own partials and noise come in. morphPos = position in B (its samples); refA / refB = the sounds'
    // root frequencies (used where a frame has no fundamental)
    const Model* morphB = nullptr;
    double morphPos = 0.0;
    float morph = 0.0f, refA = 261.63f, refB = 261.63f;
};

// Shared source-clock attack replay for OG Model and tracked/harmonic Resynth X.
struct AttackReplay
{
    double trPos = -1; int trAge = 0, trDelay = 0, nextOnset = 0;
    bool trSynced = false;             // v29.34 the partials already took over the replayed attack's phases

    void mixAttack (const std::vector<int>& onsets, const float* left, const float* right,
                    int length, double sr, double pos, double advance, double rho, double outSr,
                    float amount, float gain, float* outL, float* outR, int n)
    {
        if (rho <= 0 || sr <= 0 || outSr <= 0) return;
        const double posEnd = pos + advance * n;
        if (amount > 0.0f)
        {
            // v29.34 the replay is placed to the sample, so that the attack sounds exactly when the playback reaches it (it
            // used to start with the block, up to 64 samples off: a comb filter / click at every attack)
            while (advance > 0.0 && nextOnset < (int) onsets.size())
            {
                const double rate = rho * sr / outSr, lead = 0.002 * outSr, tO = (onsets[(size_t) nextOnset] - pos) / advance;   // output samples to the attack
                if (tO - lead >= n) break;
                if (trPos >= 0.0 && std::abs (rate - advance) < 1e-3 * rate)
                { trAge = std::min (trAge, (int) (0.001 * outSr)); trSynced = false; ++nextOnset; continue; }                     // same clock: the original just keeps running
                if (tO < -0.01 * outSr) { ++nextOnset; continue; }                                                                // long past (it fell into another replay): a late replay would stutter
                if (trPos >= 0.0) break;
                trDelay = (int) std::max (0.0, std::ceil (tO - lead));
                trPos = onsets[(size_t) nextOnset] - (tO - trDelay) * rate; trAge = 0; trSynced = false; ++nextOnset;
                if (trPos < 0.0) { trDelay += (int) std::ceil (-trPos / rate); trPos = 0.0; }
            }
            if (trPos >= 0)
            {
                const int up = std::max (1, (int) (0.001 * outSr)), hold = (int) (0.025 * outSr), down = std::max (1, (int) (0.012 * outSr));
                for (int t = 0; t < n; ++t)
                {
                    if (trDelay > 0) { --trDelay; continue; }
                    const float w = amount * (trAge < up ? (float) trAge / up : trAge < up + hold ? 1.0f : std::max (0.0f, 1.0f - (float) (trAge - up - hold) / down));
                    sg::hq::Coeffs taps;
                    taps.set (trPos);
                    const float dry = 1.0f - std::min (1.0f, w);
                    outL[t] = outL[t] * dry + taps.applyFinite (left, length) * w * gain;
                    outR[t] = outR[t] * dry + taps.applyFinite (right, length) * w * gain;
                    trPos += rho * sr / outSr; ++trAge;
                    if (trAge > up + hold + down) { trPos = -1; break; }
                }
            }
        }
        else if (nextOnset < (int) onsets.size() && onsets[(size_t) nextOnset] <= posEnd) ++nextOnset;
    }
};

struct Player : AttackReplay
{
    double pos = 0;            // source position (samples)
    // oscillator slots
    // Keep both quadrature gains across render calls, including release ramps.
    std::complex<float> rot[kMaxSlots], bRot[kMaxSlots];
    float zr[kMaxSlots], zi[kMaxSlots], amp[2][kMaxSlots];
    int owner[kMaxSlots];
    float mot[kMaxSlots], motT[kMaxSlots], fmot[kMaxSlots], fmotT[kMaxSlots];
    float nz[kMaxSlots];               // v29.32 per-partial noise modulator state
    int motClock = 0;
    // v29.34 partial morph: per A slot the partner track in B and the smoothed gain / frequency ratio; a second oscillator
    // bank for the partials only B has
    static constexpr int kPair = 160;
    int mPair[kMaxSlots]; float mGain[kMaxSlots], mRatio[kMaxSlots];
    int bOwner[kMaxSlots]; float bzr[kMaxSlots], bzi[kMaxSlots], bAmp[2][kMaxSlots]; char bPaired[kMaxSlots];
    int mKeyA = -1, mKeyB = -1, mTail = 0; const Model* mModel = nullptr;

    static float fundAt (const Model& m, int f, float ref)
    {   // the frame's fundamental; an octave error against the sound's root is folded back
        float v = m.f0[(size_t) std::clamp (f, 0, m.frames - 1)];
        if (v <= 0.0f) return ref;
        const float o = std::log2 (v / ref), n = std::round (o);
        return n != 0.0f && std::abs (o - n) < 0.08f ? v * std::exp2 (-n) : v;
    }
    // pairs the loudest partials of both frames: one-dimensional partial optimal transport on the pitch axis relative to the
    // fundamentals (order-preserving, so partials never cross; mass further than 5 semitones apart is born / dies instead)
    void pairPartials (const Model& A, int fa, float fundA, const Model& B, int fb, float fundB)
    {
        static thread_local float xa[kPair], xb[kPair], wa[kPair], wb[kPair], S[kPair + 1][kPair + 1]; static thread_local int ia[kPair], ib[kPair];
        std::fill (mPair, mPair + kMaxSlots, -1); std::fill (bPaired, bPaired + kMaxSlots, (char) 0);
        auto gather = [] (const Model& m, int f, float fund, float* x, float* w, int* id)
        {
            const auto& L = m.live[(size_t) f]; const int n = std::min ((int) L.size(), kPair);
            std::copy (L.begin(), L.begin() + n, id);
            auto hz = [&] (int ti) { const auto& t = m.tracks[(size_t) ti]; return t.hz[(size_t) (f - t.start)]; };
            std::sort (id, id + n, [&] (int p, int q) { return hz (p) < hz (q); });
            for (int i = 0; i < n; ++i) { const auto& t = m.tracks[(size_t) id[i]]; const size_t k = (size_t) (f - t.start); x[i] = 12.0f * std::log2 (std::max (1.0f, t.hz[k]) / fund); w[i] = std::sqrt (t.a[0][k] + t.a[1][k] + 1e-9f); }
            return n;
        };
        const int na = gather (A, fa, fundA, xa, wa, ia), nb = gather (B, fb, fundB, xb, wb, ib);
        auto reward = [&] (int i, int j) { const float d = (xa[i] - xb[j]) / 5.0f; return wa[i] * wb[j] * (1.0f - d * d); };
        for (int i = 0; i <= na; ++i) S[i][0] = 0; for (int j = 0; j <= nb; ++j) S[0][j] = 0;
        for (int i = 1; i <= na; ++i)
            for (int j = 1; j <= nb; ++j)
                S[i][j] = std::max ({ S[i - 1][j], S[i][j - 1], S[i - 1][j - 1] + std::max (0.0f, reward (i - 1, j - 1)) });
        for (int i = na, j = nb; i > 0 && j > 0;)
        {
            const float rw = reward (i - 1, j - 1);
            if (rw > 0.0f && S[i][j] == S[i - 1][j - 1] + rw)
            { mPair[A.tracks[(size_t) ia[i - 1]].slot] = ib[j - 1]; bPaired[B.tracks[(size_t) ib[j - 1]].slot] = 1; --i; --j; }
            else if (S[i][j] == S[i - 1][j]) --i; else --j;
        }
    }
    // noise overlap-add (512, hop 256, sine window)
    static constexpr int M = 512;
    float nbuf[2][M] {}; int nRead = M / 2;
    std::complex<float> nsc[M];
    // transient replay

    uint32_t rng = 1;
    float rnd() { rng = rng * 1664525u + 1013904223u; return (float) (rng >> 8) / 8388608.0f - 1.0f; }

    void start (const Model& m, double sourcePos, uint32_t seed)
    {
        rng = seed * 2654435761u + 777u;
        pos = sourcePos;
        for (int s = 0; s < kMaxSlots; ++s) { nz[s] = 0; owner[s] = -1; amp[0][s] = amp[1][s] = 0; zr[s] = 1; zi[s] = 0; mot[s] = motT[s] = fmot[s] = fmotT[s] = 0; }
        for (int s = 0; s < kMaxSlots; ++s) { mPair[s] = bOwner[s] = -1; mGain[s] = -1.0f; mRatio[s] = 1.0f; bzr[s] = 1; bzi[s] = 0; bAmp[0][s] = bAmp[1][s] = 0; bPaired[s] = 0; }
        mKeyA = mKeyB = -1; mTail = 0; mModel = nullptr;
        for (auto& b : nbuf) std::fill (b, b + M, 0.0f);
        nRead = M / 2; motClock = 0; trPos = -1; trAge = 0;
        nextOnset = (int) (std::lower_bound (m.onsets.begin(), m.onsets.end(), (int) sourcePos - (int) (0.003 * m.sr)) - m.onsets.begin());
        // starting on an attack: replay it, on the playback's own clock (v29.34: it ran 2 ms late)
        trDelay = 0; trSynced = false;
        if (nextOnset < (int) m.onsets.size() && m.onsets[(size_t) nextOnset] - sourcePos < 0.002 * m.sr) { trPos = std::max (0.0, sourcePos); ++nextOnset; }
    }

    // render n (<= 64) samples; advance = source samples per output sample (speed); outSr = output rate
    void render (const Model& m, const Settings& st, float* outL, float* outR, int n, double advance, double outSr)
    {
        std::fill (outL, outL + n, 0.0f); std::fill (outR, outR + n, 0.0f);
        if (m.frames <= 0) return;
        const double fp = m.frameAt (pos);
        const int f0i = (int) fp, f1i = std::min (f0i + 1, m.frames - 1);
        const float ft = (float) (fp - f0i);
        const float* E0 = &m.env[(size_t) f0i * kBands]; const float* E1 = &m.env[(size_t) f1i * kBands];
        float E[kBands]; for (int b = 0; b < kBands; ++b) E[b] = E0[b] + (E1[b] - E0[b]) * ft;
        const float fund = m.f0[(size_t) f0i] > 0 ? m.f0[(size_t) f0i] : m.f0[(size_t) f1i];
        // motion targets
        motClock -= n;
        const bool moving = st.shape.motion > 0.0f;
        if (moving && motClock <= 0) { motClock = (int) (0.12 * outSr); for (int s = 0; s < m.slots; ++s) { motT[s] = st.shape.motion * 4.5f * rnd(); fmotT[s] = st.shape.motion * 6.0f * rnd(); } }
        const float sm = 1.0f - std::exp (-(float) n / (float) (0.15 * outSr));
        const double ny = 0.48 * outSr;
        // v29.30 phase lock: played as recorded (original pitch and speed, no shaping) the oscillators follow the measured
        // phases - pulse-like sounds (saw, voice, bowed) keep their waveform shape instead of random-phase smearing
        const bool lock = std::abs (st.rho - 1.0f) < 1e-3f && std::abs (advance - m.sr / outSr) < 1e-6 && ! moving
                          && st.shape.stretch == 0.0f && st.formantShift == 1.0f && mTail <= 0 && (st.morphB == nullptr || st.morph <= 0.0f);
        // v29.34 partial morph: where B plays, its envelope, the fundamentals, and the pairing (renewed once per analysis frame)
        const Model* mb = st.morphB != nullptr && st.morphB->frames > 0 && st.morph > 0.0f ? st.morphB : nullptr;
        const float mo = mb != nullptr ? std::min (1.0f, st.morph) : 0.0f, mSm = 1.0f - std::exp (-(float) n / (float) (0.008 * outSr));
        int bf0 = 0, bf1 = 0; float bft = 0.0f, fundA = st.refA, fundB = st.refB; float EB[kBands];
        if (mb != nullptr)
        {
            const double bp = mb->frameAt (st.morphPos); bf0 = (int) bp; bf1 = std::min (bf0 + 1, mb->frames - 1); bft = (float) (bp - bf0);
            for (int b = 0; b < kBands; ++b) { const float e0 = mb->env[(size_t) bf0 * kBands + (size_t) b]; EB[b] = e0 + (mb->env[(size_t) bf1 * kBands + (size_t) b] - e0) * bft; }
            fundA = fundAt (m, f0i, st.refA); fundB = fundAt (*mb, bf0, st.refB);
            if (mb != mModel) { mModel = mb; mKeyA = -1; for (int s = 0; s < kMaxSlots; ++s) { bOwner[s] = -1; bAmp[0][s] = bAmp[1][s] = 0.0f; } }
            if (f0i != mKeyA || bf0 != mKeyB) { mKeyA = f0i; mKeyB = bf0; pairPartials (m, f0i, fundA, *mb, bf0, fundB); }
            mTail = (int) (0.05 * outSr);
        }
        else if (mTail > 0) mTail -= n;     // the morph was turned off: the partials glide back
        const bool morphing = mb != nullptr || mTail > 0;
        auto trackB = [&] (int ti, float& hz, float* a)
        {
            const auto& t = mb->tracks[(size_t) ti]; const int k = std::clamp (bf0 - t.start, 0, t.len() - 1), k1 = k + 1;
            const bool ends = k1 >= t.len();
            hz = ends ? t.hz[(size_t) k] : t.hz[(size_t) k] + (t.hz[(size_t) k1] - t.hz[(size_t) k]) * bft;
            for (int c = 0; c < 2; ++c) a[c] = ends ? t.a[c][(size_t) k] * (1.0f - bft) : t.a[c][(size_t) k] + (t.a[c][(size_t) k1] - t.a[c][(size_t) k]) * bft;
        };
        const bool paintOn = st.paint != nullptr && ! st.paint->empty();
        const float blurC = st.blur > 0.0f ? std::pow (std::min (st.blur, 1.0f), 0.35f) * 0.985f : 0.0f;
        const float nK = (float) (1.0 - std::exp (-2.0 * M_PI * 60.0 / outSr)), nNorm = std::sqrt (3.0f * (2.0f - nK) / nK);
        const double posN = pos / std::max (1, m.length);
        double eAll = 0.0, eKept = 0.0;   // v29.33 partial energy of the frame / what survives Nyquist and the partial budget
        static thread_local char touched[kMaxSlots];
        std::fill (touched, touched + m.slots, char{0});
        // v29.34 phase hand-over: just before a replayed attack fades out, every partial takes the phase the original has at
        // the replay position, so the rebuild continues the attack's waveform instead of fading against a random phase
        const bool syncNow = ! lock && trPos >= 0.0 && ! trSynced && st.transients > 0.5f && trAge + n >= (int) (0.026 * outSr);
        if (syncNow) trSynced = true;
        auto voice = [&] (int ti, float gainScale)
        {
            const auto& tr = m.tracks[(size_t) ti];
            const int k0 = f0i - tr.start;
            float hz, a[2], bwv = 0.0f;
            if (k0 < 0) { hz = tr.hz[0]; a[0] = tr.a[0][0] * gainScale; a[1] = tr.a[1][0] * gainScale; bwv = tr.bw.empty() ? 0.0f : tr.bw[0]; }      // fading in
            else
            {
                const int k1 = k0 + 1;
                const bool ends = k1 >= tr.len();
                hz = ends ? tr.hz[(size_t) k0] : tr.hz[(size_t) k0] + (tr.hz[(size_t) k1] - tr.hz[(size_t) k0]) * ft;
                for (int c = 0; c < 2; ++c) a[c] = ends ? tr.a[c][(size_t) k0] * (1.0f - ft) : tr.a[c][(size_t) k0] + (tr.a[c][(size_t) k1] - tr.a[c][(size_t) k0]) * ft;
                if (! tr.bw.empty()) bwv = ends ? tr.bw[(size_t) k0] : tr.bw[(size_t) k0] + (tr.bw[(size_t) k1] - tr.bw[(size_t) k0]) * ft;
            }
            const int s = tr.slot;
            if (owner[s] != ti) { owner[s] = ti; rot[s] = tr.rotation (k0, ft); mGain[s] = -1.0f; const float ph = (float) M_PI * rnd(); zr[s] = std::cos (ph); zi[s] = std::sin (ph); amp[0][s] = amp[1][s] = 0; }
            touched[s] = 1;
            const float h = fund > 0 ? hz / fund : 0.0f;
            double fr = hz;
            if (st.shape.stretch != 0.0f && h > 0.5f) fr = (double) fund * std::pow ((double) h, 1.0 + 0.1 * st.shape.stretch);
            if (moving) { mot[s] += (motT[s] - mot[s]) * sm; fmot[s] += (fmotT[s] - fmot[s]) * sm; }
            const double f = fr * st.rho * (moving ? std::exp2 (fmot[s] / 1200.0) : 1.0);
            float g = st.tonal * (moving ? std::exp2 (mot[s] / 6.02f) : 1.0f);
            {
                const float nyq = f < ny ? std::min (1.0f, (float) ((ny - f) / (0.04 * outSr))) : 0.0f;
                g *= nyq;
            }
            if (st.formant > 0.0f && (st.rho != 1.0f || st.formantShift != 1.0f))
            {   // formant keeping: the level follows the envelope at the new frequency
                const float eNew = bandInterp (m, E, (float) (f / st.formantShift), true), eOld = bandInterp (m, E, hz, true);
                g *= std::exp (st.formant * std::clamp (eNew - eOld, -12.0f, 6.0f));
            }
            if (st.shape.tilt != 0.0f && h > 0.0f) g *= std::exp2 (st.shape.tilt / 6.02f * std::log2 (std::max (0.25f, h)));
            if (paintOn) g *= std::pow (10.0f, st.paint->at (posN, bandOf (m, hz)) / 20.0f);
            if (st.tonalLn != nullptr) g *= std::exp (std::clamp (st.tonalLn[bandOf (m, hz)], -12.0f, 4.0f));
            if (st.shape.oddEven != 0.0f && h > 0.0f)
            {
                const int hn = (int) std::lround (h);
                if (hn >= 2 && std::abs (h - hn) < 0.1f) g *= (hn & 1) ? (st.shape.oddEven > 0 ? 1.0f - st.shape.oddEven : 1.0f) : (st.shape.oddEven < 0 ? 1.0f + st.shape.oddEven : 1.0f);
            }
            double fh = f;
            {   // noise guard bookkeeping: how much of this partial's energy survives the pitch (Nyquist, formant
                // envelope, shaping) - the user's own Tonal level does not count
                const double e = 0.5 * ((double) a[0] * a[0] + (double) a[1] * a[1]);
                const double gk = st.tonal > 1e-6f ? g / st.tonal : g;
                eAll += e; eKept += e * std::min (1.0, gk * gk);
            }
            auto spatial = tr.rotation (k0, ft);
            if (morphing)
            {
                float gT = mb != nullptr ? 1.0f - mo : 1.0f, rT = 1.0f;
                if (mb != nullptr && mPair[s] >= 0)
                {
                    float hb, ab[2]; trackB (mPair[s], hb, ab);
                    const auto& targetTrack = mb->tracks[(size_t) mPair[s]];
                    const auto targetRot = targetTrack.rotation (bf0 - targetTrack.start, bft);
                    if (targetRot != spatial)
                        spatial *= std::polar (1.0f, mo * std::arg (targetRot * std::conj (spatial)));
                    const float sum = ab[0] + ab[1];
                    if (sum > 1e-9f)
                    {
                        const float delta = mo * ((a[0] + a[1]) * ab[0] / sum - a[0]);
                        a[0] += delta; a[1] -= delta;
                    }
                    rT = std::pow (hb / fundB * fundA / std::max (1.0f, hz), mo);
                    float lg = std::log ((ab[0] + ab[1] + 1e-9f) / (a[0] + a[1] + 1e-9f));
                    if (st.formant > 0.0f)
                    {   // at the far end the level follows B's envelope, not A's
                        const float cA = std::clamp (bandInterp (m, E, (float) (f / st.formantShift), true) - bandInterp (m, E, hz, true), -12.0f, 6.0f);
                        const float cB = std::clamp (bandInterp (*mb, EB, (float) (hb / fundB * fundA * st.rho / st.formantShift), true) - bandInterp (*mb, EB, hb, true), -12.0f, 6.0f);
                        lg += st.formant * (cB - cA);
                    }
                    gT = std::exp (mo * std::clamp (lg, -12.0f, 8.0f));
                }
                if (mGain[s] < 0.0f) { mGain[s] = gT; mRatio[s] = rT; }
                else { mGain[s] += (gT - mGain[s]) * mSm; mRatio[s] += (rT - mRatio[s]) * mSm; }
                g *= mGain[s]; fh = f * mRatio[s];
                if (fh >= ny) g = 0.0f;
            }
            if (st.hook != nullptr) { float hg = 1.0f, hm = 1.0f; st.hook (st.hookCtx, h > 0.0f ? h : 1.0f, (float) fh, 0.5f * (a[0] + a[1]) * g, hg, hm); g *= hg; fh *= hm; }
            const float w = (float) (2.0 * M_PI * std::min (fh, ny) / outSr), c = std::cos (w), sn = std::sin (w);
            if (lock && k0 >= 0 && st.hook == nullptr)
            {   // phase at pos: the measured phase at frame f0i's centre plus the integrated (linear) frequency since then
                const double dt = pos - m.frameTime (f0i);
                const int k1 = std::min (k0 + 1, tr.len() - 1);
                const double hzA = tr.hz[(size_t) k0], slope = (tr.hz[(size_t) k1] - hzA) / m.hop;
                const double th = tr.ph[(size_t) k0] + 2.0 * M_PI * (hzA * dt + 0.5 * slope * dt * dt) / m.sr;
                zr[s] = (float) std::cos (th); zi[s] = (float) std::sin (th);
            }
            else if (syncNow)
            {
                const int q0 = (int) m.frameAt (trPos), j0 = q0 - tr.start;
                if (j0 >= 0 && j0 < tr.len())
                {
                    const int j1 = std::min (j0 + 1, tr.len() - 1);
                    const double dt = trPos - m.frameTime (q0), hzA = tr.hz[(size_t) j0], slope = (tr.hz[(size_t) j1] - hzA) / m.hop;
                    const double th = tr.ph[(size_t) j0] + 2.0 * M_PI * (hzA * dt + 0.5 * slope * dt * dt) / m.sr;
                    zr[s] = (float) std::cos (th); zi[s] = (float) std::sin (th);
                }
            }
            float x = zr[s], y = zi[s], a0 = amp[0][s], a1 = amp[1][s];
            float t0 = a[0] * g, t1 = a[1] * g;
            if (blurC > 0.0f) { t0 = a0 * blurC + t0 * (1.0f - blurC); t1 = a1 * blurC + t1 * (1.0f - blurC); }
            const float d0 = (t0 - a0) / n, d1 = (t1 - a1) / n;
            auto rightGain = rot[s] * a1;
            const auto step = (spatial * t1 - rightGain) / (float) n;
            const bool centred = rot[s] == std::complex<float> (1, 0) && spatial == rot[s];
            rot[s] = spatial;
            const float bwp = std::clamp (bwv * st.noisiness, 0.0f, 0.98f);
            if (bwp < 0.02f && ! centred)
                for (int t = 0; t < n; ++t)
                {
                    const float nx = x * c - y * sn; y = x * sn + y * c; x = nx;
                    a0 += d0; rightGain += step;
                    outL[t] += a0 * y;
                    outR[t] += rightGain.real() * y + rightGain.imag() * x;
                }
            else if (bwp < 0.02f)
                for (int t = 0; t < n; ++t) { const float nx = x * c - y * sn; y = x * sn + y * c; x = nx; a0 += d0; a1 += d1; outL[t] += a0 * y; outR[t] += a1 * y; }
            else
            {   // noise-modulated sine: sqrt (1 - bw) sine + sqrt (bw) x (sine x unit-variance ~60 Hz low-passed noise)
                const float cs = std::sqrt (1.0f - bwp), cn = std::sqrt (bwp) * nNorm;
                float z = nz[s];
                for (int t = 0; t < n; ++t)
                {
                    const float nx = x * c - y * sn; y = x * sn + y * c; x = nx; a0 += d0; a1 += d1;
                    rng = rng * 1664525u + 1013904223u; z += nK * ((float) (rng >> 8) / 8388608.0f - 1.0f - z);
                    const float v = y * (cs + cn * z);
                    outL[t] += a0 * v;
                    rightGain += step;
                    outR[t] += centred ? a1 * v : (rightGain.real() * y + rightGain.imag() * x) * (cs + cn * z);
                }
                nz[s] = z;
            }
            const float k = 1.5f - 0.5f * (x * x + y * y); zr[s] = x * k; zi[s] = y * k; amp[0][s] = t0; amp[1][s] = t1;
        };
        if (st.tonal > 0.0f)
        {
            const auto& L0 = m.live[(size_t) f0i];
            const int cap = std::min ((int) L0.size(), st.shape.maxPartials);
            for (int i = 0; i < cap; ++i) voice (L0[(size_t) i], 1.0f);
            for (int i = cap; i < (int) L0.size(); ++i)   // budgeted away: counts as lost partial energy (noise guard)
            { const auto& t = m.tracks[(size_t) L0[(size_t) i]]; const int k = f0i - t.start; eAll += 0.5 * ((double) t.a[0][(size_t) k] * t.a[0][(size_t) k] + (double) t.a[1][(size_t) k] * t.a[1][(size_t) k]); }
            if (f1i != f0i)   // tracks born in the next frame fade in
            {
                const auto& L1 = m.live[(size_t) f1i];
                for (int i = 0, used = 0; i < (int) L1.size() && used < st.shape.maxPartials; ++i)
                    if (m.tracks[(size_t) L1[(size_t) i]].start == f1i) { voice (L1[(size_t) i], ft); ++used; }
            }
        }
        // v29.34 partial morph: the partials only B has, at B's place in the harmonic / inharmonic series of A's fundamental
        if (morphing)
        {
            static thread_local char bTouched[kMaxSlots]; std::fill (bTouched, bTouched + kMaxSlots, (char) 0);
            auto bVoice = [&] (int s, double f, float t0, float t1, std::complex<float> targetRot)
            {
                const float w = (float) (2.0 * M_PI * std::min (f, ny) / outSr), c = std::cos (w), sn = std::sin (w);
                auto right = bRot[s] * bAmp[1][s];
                const auto delta = (targetRot * t1 - right) / (float) n;
                bRot[s] = targetRot;
                float x = bzr[s], y = bzi[s], a0 = bAmp[0][s], a1 = bAmp[1][s]; const float d0 = (t0 - a0) / n, d1 = (t1 - a1) / n;
                for (int t = 0; t < n; ++t) { const float nx = x * c - y * sn; y = x * sn + y * c; x = nx; a0 += d0; a1 += d1; outL[t] += a0 * y; right += delta; outR[t] += right.real() * y + right.imag() * x; }
                const float k = 1.5f - 0.5f * (x * x + y * y); bzr[s] = x * k; bzi[s] = y * k; bAmp[0][s] = t0; bAmp[1][s] = t1;
            };
            if (mb != nullptr && st.tonal > 0.0f)
            {
                int used = 0;
                for (int ti : mb->live[(size_t) bf0])
                {
                    const int s = mb->tracks[(size_t) ti].slot;
                    if (bPaired[s]) continue;
                    if (++used > st.shape.maxPartials) break;
                    float hb, ab[2]; trackB (ti, hb, ab);
                    const float h = hb / fundB; double f = (double) h * fundA * st.rho; if (f >= ny) continue;
                    float g = st.tonal * mo * std::min (1.0f, (float) ((ny - f) / (0.04 * outSr)));
                    if (st.formant > 0.0f) g *= std::exp (st.formant * std::clamp (bandInterp (*mb, EB, (float) (f / st.formantShift), true) - bandInterp (*mb, EB, hb, true), -12.0f, 6.0f));
                    if (st.shape.tilt != 0.0f) g *= std::exp2 (st.shape.tilt / 6.02f * std::log2 (std::max (0.25f, h)));
                    if (st.hook != nullptr) { float hg = 1.0f, hm = 1.0f; st.hook (st.hookCtx, h, (float) f, 0.5f * (ab[0] + ab[1]) * g, hg, hm); g *= hg; f *= hm; }
                    if (bOwner[s] != ti) { bOwner[s] = ti; const float ph = (float) M_PI * rnd(); bzr[s] = std::cos (ph); bzi[s] = std::sin (ph); bAmp[0][s] = bAmp[1][s] = 0.0f; }
                    bTouched[s] = 1; bVoice (s, f, ab[0] * g, ab[1] * g, mb->tracks[ti].rotation (bf0 - mb->tracks[ti].start, bft));
                }
            }
            for (int s = 0; s < kMaxSlots; ++s)
                if (! bTouched[s] && (bAmp[0][s] > 0.0f || bAmp[1][s] > 0.0f))
                { bVoice (s, mModel != nullptr && bOwner[s] >= 0 ? (double) mModel->tracks[(size_t) bOwner[s]].hz.back() / fundB * fundA * st.rho : 0.0, 0.0f, 0.0f, bRot[s]); bOwner[s] = -1; }
        }
        // slots that fell silent: ramp down
        for (int s = 0; s < m.slots; ++s)
            if (! touched[s] && (amp[0][s] > 0.0f || amp[1][s] > 0.0f))
            {
                float x = zr[s], y = zi[s], a0 = amp[0][s], a1 = amp[1][s];
                const float w = (float) (2.0 * M_PI * (owner[s] >= 0 ? m.tracks[(size_t) owner[s]].hz.back() * st.rho : 0.0) / outSr), c = std::cos (w), sn = std::sin (w);
                const float d0 = a0 / n, d1 = a1 / n;
                for (int t = 0; t < n; ++t) { const float nx = x * c - y * sn; y = x * sn + y * c; x = nx; a0 -= d0; a1 -= d1; outL[t] += a0 * y; outR[t] += a1 * (rot[s].real() * y + rot[s].imag() * x); }
                zr[s] = x; zi[s] = y; amp[0][s] = amp[1][s] = 0; owner[s] = -1;
            }
        // noise
        // v29.33 noise guard: on a mostly tonal sound, when high notes push partials past Nyquist or the budget drops them,
        // the noise is scaled down with them - the noise layer never takes over a sound that was tonal
        float nGuard = 1.0f;
        if (m.noiseShare < 0.5f && eAll > 1e-12) nGuard = (float) std::sqrt (std::clamp (eKept / eAll, 0.0, 1.0));
        const bool noiseB = mb != nullptr && ! mb->noiseless;
        if (st.noise > 0.0f && ((! m.noiseless && nGuard > 0.001f) || noiseB))
        {
            const float nshift = std::pow (st.rho, 1.0f - st.formant) * std::pow (st.formantShift, st.formant);
            const float* N0[2] = { &m.noise[0][(size_t) f0i * kBands], &m.noise[1][(size_t) f0i * kBands] };
            const float* N1[2] = { &m.noise[0][(size_t) f1i * kBands], &m.noise[1][(size_t) f1i * kBands] };
            for (int t = 0; t < n; ++t)
            {
                if (nRead >= M / 2)
                {   // next frame: random phases, magnitude from the density (variance per Hz) at the shifted frequency
                    std::complex<float> sharedPhase[M / 2];
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        float D[kBands]; for (int b = 0; b < kBands; ++b) D[b] = (N0[ch][b] + (N1[ch][b] - N0[ch][b]) * ft) * nGuard * nGuard;
                        if (mb != nullptr) for (int b = 0; b < kBands; ++b) { const float b0 = mb->noise[ch][(size_t) bf0 * kBands + (size_t) b], b1 = mb->noise[ch][(size_t) bf1 * kBands + (size_t) b]; D[b] = D[b] * (1.0f - mo) + (b0 + (b1 - b0) * bft) * mo; }
                        if (paintOn) for (int b = 0; b < kBands; ++b) D[b] *= std::pow (10.0f, st.paint->at (posN, b) / 10.0f);   // power
                        if (st.noiseLn != nullptr) for (int b = 0; b < kBands; ++b) D[b] *= std::exp (2.0f * std::clamp (st.noiseLn[b], -12.0f, 4.0f));
                        std::fill (nsc, nsc + M, std::complex<float> (0, 0));
                        const double bw = outSr / M;
                        for (int j = 1; j < M / 2; ++j)
                        {
                            const float srcHz = (float) (j * bw) / nshift;
                            if (srcHz < m.bandHz[0] || srcHz >= m.bandHz[kBands]) continue;
                            const float v = bandInterp (m, D, srcHz, false) * (float) bw;      // variance in this bin
                            const float mg = std::sqrt (0.5f * v) * st.noise;
                            const float ph = (float) M_PI * rnd();
                            const auto unit = std::polar (1.f, ph);
                            if (ch == 0) { sharedPhase[j] = unit; nsc[j] = mg * unit; }
                            else
                            {
                                auto corr = [] (const Model& src, int i, int j1, float t, float hz)
                                {
                                    if (src.coherence.empty()) return std::complex<float> (1, 0);
                                    const int b = bandOf (src, hz);
                                    return src.coherence[(size_t) i * kBands + b] * (1 - t)
                                         + src.coherence[(size_t) j1 * kBands + b] * t;
                                };
                                auto z = corr (m, f0i, f1i, ft, srcHz);
                                if (mb) z += (corr (*mb, bf0, bf1, bft, srcHz) - z) * mo;
                                nsc[j] = mg * (z * sharedPhase[j] + std::sqrt (std::max (0.f, 1 - std::norm (z))) * unit);
                            }
                            nsc[M - j] = std::conj (nsc[j]);
                        }
                        sg::FFT::get (M).perform (nsc, true);
                        // shift the buffer and overlap-add (sine window: w^2 + w^2(shifted) = 1)
                        std::memmove (nbuf[ch], nbuf[ch] + M / 2, sizeof (float) * (M / 2));
                        std::fill (nbuf[ch] + M / 2, nbuf[ch] + M, 0.0f);
                        for (int i = 0; i < M; ++i) nbuf[ch][i] += nsc[i].real() * std::sin ((float) M_PI * (i + 0.5f) / M);
                    }
                    nRead = 0;
                }
                outL[t] += nbuf[0][nRead]; outR[t] += nbuf[1][nRead]; ++nRead;
            }
        }
        // transients: the original attack (pitched by rho) crossfaded over the rebuild
        const double posEnd = pos + advance * n;
        mixAttack (m.onsets, m.audio[0].data(), m.audio[1].data(), m.length, m.sr,
                   pos, advance, st.rho, outSr, st.transients, 1.0f, outL, outR, n);
        pos = std::clamp (posEnd, 0.0, (double) m.length);
    }
};

//------------------------------------------------------------------------------ analysis entry: the window that fits the sound
// v29.34: steady, dense sounds (supersaws, stacked chords, ensembles) hold partials closer together than the 85 ms window can
// separate; a 171 ms window resolves them but smears attacks. Sounds with few onsets and many partials are tried with both on
// a short excerpt: each model is played back and compared with the source (analysis by synthesis), and the better one is kept.
inline double rebuildError (const Model& m, const float* l, const float* r, int from, int n)
{
    auto pl = std::make_unique<Player>(); Settings st; st.transients = 0.0f;
    const int lead = std::min (from, 4096);
    pl->start (m, from - lead, 1);
    std::vector<float> y ((size_t) (lead + n) + 64), b2 (64);
    for (int i = 0; i < lead + n; i += 64) { pl->render (m, st, y.data() + i, b2.data(), 64, 1.0, m.sr); for (int t = 0; t < 64; ++t) y[(size_t) (i + t)] = 0.5f * (y[(size_t) (i + t)] + b2[(size_t) t]); }
    double err = 0; int sizes = 0;
    for (int W : { 1024, 4096 })
    {
        if (n < 2 * W) continue;
        const auto& fft = sg::FFT::get (W);
        std::vector<std::complex<float>> X ((size_t) W), Y ((size_t) W); std::vector<float> all; float top = 1e-9f;
        for (int s = 0; s + W <= n; s += W / 2)
        {
            for (int i = 0; i < W; ++i)
            {
                const float w = 0.5f - 0.5f * std::cos (2.0f * (float) M_PI * i / W);
                X[(size_t) i] = { 0.5f * (l[from + s + i] + r[from + s + i]) * w, 0.0f }; Y[(size_t) i] = { y[(size_t) (lead + s + i)] * w, 0.0f };
            }
            fft.perform (X.data(), false); fft.perform (Y.data(), false);
            for (int k = 1; k < W / 2; ++k) { const float a = std::abs (X[(size_t) k]); top = std::max (top, a); all.push_back (a); all.push_back (std::abs (Y[(size_t) k])); }
        }
        double e = 0; long c = 0;
        for (size_t i = 0; i + 1 < all.size(); i += 2)
            if (all[i] > top * 1e-3f) { e += std::abs (20.0 * std::log10 ((all[i] + top * 1e-5) / (all[i + 1] + top * 1e-5))); ++c; }
        err += e / (double) std::max (1L, c); ++sizes;
    }
    return sizes > 0 ? err / sizes : 0.0;
}
inline std::shared_ptr<const Model> analyse (const float* l, const float* r, int len, double sr)
{
    auto m = analyseWindow (l, r, len, sr, 1);
    const double secs = len / std::max (1.0, sr);
    if (secs < 0.5 || (double) m->onsets.size() > 1.0 + secs) return m;
    double liveSum = 0; for (const auto& v : m->live) liveSum += (double) v.size();
    if (liveSum < 24.0 * m->frames) return m;
    const int n = std::min ((int) (1.5 * sr), len * 3 / 4), from = (len - n) / 2, pad = std::min (from, m->N), end = std::min (len, from + n + m->N);
    const double e1 = rebuildError (*m, l, r, from, n);
    if (e1 < 1.0) return m;                                    // already (nearly) exact
    auto longer = analyseWindow (l + from - pad, r + from - pad, end - from + pad, sr, 2);
    const double e2 = rebuildError (*longer, l + from - pad, r + from - pad, pad, n);
    if (e2 > e1 - 0.3) return m;
    return analyseWindow (l, r, len, sr, 2);
}
}