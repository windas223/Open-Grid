#include "SGStereoSource.h"
// =============================================================================
//  Spectra Grid - Resynth X (v16.9), see SGResynthX.h. Original implementation.
// =============================================================================
#include "SGResynthX.h"
#include <complex>
#include <algorithm>
#include <numeric>
#include <chrono>
#include <array>
#include <cstdlib>

namespace sg
{
namespace rx
{
namespace
{
using cpx = std::complex<float>;
inline float lerp (float a, float b, float t) noexcept { return a + (b - a) * t; }

// interpolated read of a per-band array (log envelope) at a band position
inline float bandAt (const float* v, float bp) noexcept
{
    bp = clampf (bp, 0.0f, (float) (NB - 1));
    const int i = std::min ((int) bp, NB - 2);
    const float t = bp - (float) i;
    return v[i] + (v[i + 1] - v[i]) * t;
}

void fillEmptyBands (float* v, const int* cnt, float emptyVal)
{
    // bands without bins (lowest bands at small FFT sizes) take the nearest filled neighbour
    for (int b = 0; b < NB; ++b)
        if (cnt[b] == 0)
        {
            int lo = b - 1, hi = b + 1;
            while (lo >= 0 && cnt[lo] == 0) --lo;
            while (hi < NB && cnt[hi] == 0) ++hi;
            if (lo >= 0 && hi < NB) v[b] = lerp (v[lo], v[hi], (float) (b - lo) / (float) (hi - lo));
            else if (lo >= 0) v[b] = v[lo];
            else if (hi < NB) v[b] = v[hi];
            else v[b] = emptyVal;
        }
}

// harmonic sieve: f0 of a set of peaks (Hz), 0 if unvoiced
float estimateF0 (const std::vector<std::pair<float, float>>& pk)   // (freq, amp)
{
    if (pk.size() < 2) return pk.size() == 1 && pk[0].first < 1200.0f ? pk[0].first : 0.0f;
    double total = 0; for (auto& p : pk) total += std::sqrt (p.second);
    if (total <= 0) return 0.0f;
    float best = 0, bestF = 0;
    for (float c = 40.0f; c < 1200.0f; c *= 1.00725f)          // 1/8 semitone steps
    {
        float s = 0;
        for (auto& p : pk)
        {
            const float r = p.first / c;
            const float n = std::round (r);
            if (n < 1.0f || n > 24.0f) continue;
            const float dev = (r - n) / 0.06f;
            const float w = 1.0f - dev * dev;
            if (w > 0) s += std::sqrt (p.second) * w * std::pow (n, -0.35f);
        }
        if (s > best) { best = s; bestF = c; }
    }
    if (best < 0.5f * (float) total) return 0.0f;
    // refine: least squares over the matched harmonics
    double num = 0, den = 0;
    for (auto& p : pk)
    {
        const float n = std::round (p.first / bestF);
        if (n < 1.0f || n > 24.0f || std::abs (p.first / bestF - n) > 0.04f) continue;
        const double w = std::sqrt (p.second);
        num += w * p.first * n; den += w * n * n;
    }
    return den > 0 ? (float) (num / den) : bestF;
}
} // namespace

//==============================================================================
std::unique_ptr<Model> analyzeAudio (std::vector<float> mono, float sr, const std::string& name, const std::atomic<bool>* cancel, std::vector<float> right)
{
    auto m = std::make_unique<Model>();
    m->name = name; m->sampleRate = sr;
    if (mono.size() > (size_t) (sr * 30.0f)) mono.resize ((size_t) (sr * 30.0f));
    if (right.size() > mono.size()) right.resize (mono.size());
    (void) hq::Kernel::get();
    sgstereo::prepare (mono, right, m->left, m->right);
    // 8192-point analysis (5.9 Hz bins at 48 kHz; 16384 above 64 kHz) tracks up to K=1200 simultaneous peaks.
    // 16x overlap keeps ~94 frames a second; attacks the long window smears are replayed by the transient layer.
    const int N = sr > 64000.0f ? 16384 : 8192, hop = N / 16, bins = N / 2 + 1;
    const int len = (int) mono.size();
    m->frames = std::max (1, len / hop + 1);
    m->frameRate = sr / (float) hop;
    m->duration = (float) len / sr;
    m->noiseToRms = 1.0f / std::sqrt (0.375f * (float) N);
    const int F = m->frames;
    m->fr.assign ((size_t) F * K, 0.0f); m->am.assign ((size_t) F * K, 0.0f); m->bw.assign ((size_t) F * K, 0.0f); m->pan.clear();
    m->rank.assign ((size_t) F * K, 0xffff); m->f0.assign ((size_t) F, 0.0f);
    m->noise.assign ((size_t) F * NB, 0.0f); m->timbre.assign ((size_t) F * NB, -16.0f); m->spec.assign ((size_t) F * S, 0.0f);
    m->flux.assign ((size_t) F, 0.0f);
    const auto& fft = FFT::get (N);
    std::vector<cpx> buf ((size_t) N);
    std::vector<float> win ((size_t) N), lg ((size_t) bins), prevLg ((size_t) bins, -30.0f), resid ((size_t) bins), flux ((size_t) F, 0.0f), tmp;
    std::vector<float> mags ((size_t) F * (size_t) bins);
    std::vector<uint8_t> mask ((size_t) bins);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (kTwoPi * (float) i / (float) N);
    // v29.15 distribution derivative method (DDM, order 2; cf. "DDM" sinusoidal modelling, DAFx 2026): with the window's
    // derivative w' and the time-weighted window t*w, each peak's instantaneous frequency AT THE FRAME CENTRE (and its
    // amplitude slope) is solved from  r1 X_w + 2 r2 X_tw = -X_w' + j omega X_w  over the peak's three bins. The long
    // 8192 window (170 ms) averaged a singer's vibrato almost away when the frequency was read off the smeared peak.
    // order Q = 5 (a 170 ms frame holds most of a vibrato cycle: order 2 only models a straight glide; tested on a
    // 5.5 Hz +-60 cent vibrato: frame-centre error 1.5 Hz parabolic, 1.9 Hz order 2, 0.011 Hz order 5)
    constexpr int Q = 5;
    std::vector<float> winD ((size_t) N), winQ ((size_t) (Q - 1) * (size_t) N);
    for (int i = 0; i < N; ++i)
    {
        winD[(size_t) i] = (float) (3.14159265358979323846 / N * std::sin (2.0 * 3.14159265358979323846 * i / N));
        const double tn = (i - 0.5 * N) / N;
        double tp = 1.0;
        for (int q = 2; q <= Q; ++q) { tp *= tn; winQ[(size_t) (q - 2) * (size_t) N + (size_t) i] = (float) (tp * win[(size_t) i]); }
    }
    std::vector<cpx> bufD ((size_t) N), bufQ ((size_t) (Q - 1) * (size_t) N);
    const bool useDdm = std::getenv ("SG_NO_DDM") == nullptr;
    std::vector<int> binBand ((size_t) bins), specBin ((size_t) S + 1);
    for (int k = 0; k < bins; ++k) binBand[(size_t) k] = std::clamp ((int) std::lround (bandPos ((float) k * sr / (float) N)), 0, NB - 1);
    for (int s = 0; s <= S; ++s) specBin[(size_t) s] = std::clamp ((int) (30.0f * std::pow (600.0f, ((float) s - 0.5f) / (float) (S - 1)) / sr * (float) N), 1, bins - 1);
    struct Peak { float f, a; int bin; };
    std::vector<Peak> peaks;
    // tracking state: the previous frame's partials sorted by frequency (fast nearest search for K partials)
    std::vector<std::pair<float, int>> prev, cur;
    std::vector<uint8_t> claimed ((size_t) K, uint8_t{0}), wasLive ((size_t) K, uint8_t{0});
    std::vector<int> freeSlots;
    float gMaxDb = -200.0f;
    const float absFloor = 1.0e-6f * (float) N / 4.0f;
    for (int f = 0; f < F; ++f)
    {
        if (cancel != nullptr && (f & 31) == 0 && cancel->load()) return nullptr;
        const int start = f * hop - N / 2;
        for (int i = 0; i < N; ++i)
        {
            const int si = start + i;
            buf[(size_t) i] = { (si >= 0 && si < len ? mono[(size_t) si] : 0.0f) * win[(size_t) i], 0.0f };
        }
        if (useDdm)
            for (int i = 0; i < N; ++i)
            {
                const int si = start + i;
                const float x = si >= 0 && si < len ? mono[(size_t) si] : 0.0f;
                bufD[(size_t) i] = { x * winD[(size_t) i], 0.0f };
                for (int q = 0; q < Q - 1; ++q) bufQ[(size_t) q * (size_t) N + (size_t) i] = { x * winQ[(size_t) q * (size_t) N + (size_t) i], 0.0f };
            }
        fft.perform (buf.data(), false);
        if (useDdm) { fft.perform (bufD.data(), false); for (int q = 0; q < Q - 1; ++q) fft.perform (bufQ.data() + (size_t) q * (size_t) N, false); }
        float* mag = &mags[(size_t) f * (size_t) bins];
        float fmax = 0;
        m->fieldStereo.measure (f, F, start, N, sr, win.data(), m->left, m->right, mag, 1.0f);
        for (int k = 0; k < bins; ++k) { if (! m->fieldStereo.active()) mag[k] = std::abs (buf[(size_t) k]); lg[(size_t) k] = std::log (mag[k] + 1.0e-12f); fmax = std::max (fmax, mag[k]); }
        for (int s = 0; s < S; ++s)
        {
            float mm = 0;
            for (int k = specBin[(size_t) s]; k <= std::max (specBin[(size_t) s], specBin[(size_t) s + 1] - 1); ++k) mm = std::max (mm, mag[k]);
            const float db = 20.0f * std::log10 (mm * 4.0f / (float) N + 1.0e-9f);
            m->spec[(size_t) f * S + (size_t) s] = db;
            gMaxDb = std::max (gMaxDb, db);
        }
        {
            double fl = 0;
            const float thr = std::log (absFloor * 10.0f);
            for (int k = 2; k < bins; ++k) if (lg[(size_t) k] > thr) fl += std::max (0.0f, lg[(size_t) k] - std::max (prevLg[(size_t) k], thr));
            flux[(size_t) f] = (float) (fl / (double) bins);
            prevLg = lg;
        }
        // peaks that stand 9 dB out of the local floor (median of +-12 bins), at most 70 dB under the frame's loudest bin
        peaks.clear();
        const float thr = std::max (fmax * 3.16e-4f, absFloor);
        for (int k = 2; k < bins - 2; ++k)
        {
            const float v = mag[k];
            if (v <= thr || v <= mag[k - 1] || v < mag[k + 1] || v <= mag[k - 2] || v < mag[k + 2]) continue;
            tmp.clear();
            for (int j = std::max (0, k - 12); j <= std::min (bins - 1, k + 12); ++j) tmp.push_back (mag[j]);
            std::nth_element (tmp.begin(), tmp.begin() + (long) tmp.size() / 2, tmp.end());
            const float med = tmp[tmp.size() / 2];
            if (v < med * 2.8f)
            {
                // dense spectra (clusters, low voices): accept a peak with deep valleys on both sides (10 dB) above the floor
                int l = k - 1; while (l > 0 && k - l < 8 && mag[l - 1] < mag[l]) --l;
                int r = k + 1; while (r < bins - 1 && r - k < 8 && mag[r + 1] < mag[r]) ++r;
                std::nth_element (tmp.begin(), tmp.begin() + (long) tmp.size() / 5, tmp.end());
                const float low = tmp[tmp.size() / 5];                    // 20th percentile: the floor between the peaks
                if (! (v > std::max (mag[l], mag[r]) * 3.16f && v > med * 1.5f && v > low * 5.6f)) continue;
            }
            const float a = lg[(size_t) k - 1], b = lg[(size_t) k], c = lg[(size_t) k + 1];
            const float den = a - 2.0f * b + c;
            const float d = std::abs (den) > 1.0e-9f ? clampf (0.5f * (a - c) / den, -0.5f, 0.5f) : 0.0f;
            const float pl = b - 0.25f * (a - c) * d;
            float hz = ((float) k + d) * sr / (float) N;
            if (useDdm && k - Q >= 1 && k + Q < bins - 1)
            {
                // least squares over bins k-Q..k+Q:  sum_q r_q q X_{t^(q-1) w}(j) = -X_w'(j) + i w_j X_w(j)   (t in frame units)
                using C = std::complex<double>;
                C M[Q][Q] {}, rhsVector[Q] {};
                for (int j = k - Q; j <= k + Q; ++j)
                {
                    C row[Q];
                    row[0] = C (buf[(size_t) j].real(), buf[(size_t) j].imag());
                    for (int q = 2; q <= Q; ++q) { const auto& z = bufQ[(size_t) (q - 2) * (size_t) N + (size_t) j]; row[q - 1] = (double) q * C (z.real(), z.imag()); }
                    const double om = 2.0 * 3.14159265358979323846 * j / N;
                    const C rhs = -C (bufD[(size_t) j].real(), bufD[(size_t) j].imag()) + C (0.0, om) * row[0];
                    for (int rowIndex = 0; rowIndex < Q; ++rowIndex) { for (int columnIndex = 0; columnIndex < Q; ++columnIndex) M[rowIndex][columnIndex] += std::conj (row[rowIndex]) * row[columnIndex]; rhsVector[rowIndex] += std::conj (row[rowIndex]) * rhs; }
                }
                // Gaussian elimination with partial pivoting (5 x 5, complex)
                bool okSolve = true;
                for (int pivotColumn = 0; pivotColumn < Q && okSolve; ++pivotColumn)
                {
                    int pv = pivotColumn; for (int r = pivotColumn + 1; r < Q; ++r) if (std::abs (M[r][pivotColumn]) > std::abs (M[pv][pivotColumn])) pv = r;
                    if (std::abs (M[pv][pivotColumn]) < 1e-300) { okSolve = false; break; }
                    if (pv != pivotColumn) { for (int columnIndex = 0; columnIndex < Q; ++columnIndex) std::swap (M[pivotColumn][columnIndex], M[pv][columnIndex]); std::swap (rhsVector[pivotColumn], rhsVector[pv]); }
                    for (int r = pivotColumn + 1; r < Q; ++r) { const C fct = M[r][pivotColumn] / M[pivotColumn][pivotColumn]; for (int columnIndex = pivotColumn; columnIndex < Q; ++columnIndex) M[r][columnIndex] -= fct * M[pivotColumn][columnIndex]; rhsVector[r] -= fct * rhsVector[pivotColumn]; }
                }
                if (okSolve)
                {
                    C x[Q];
                    for (int r = Q - 1; r >= 0; --r) { C acc = rhsVector[r]; for (int columnIndex = r + 1; columnIndex < Q; ++columnIndex) acc -= M[r][columnIndex] * x[columnIndex]; x[r] = acc / M[r][r]; }
                    const double binEst = x[0].imag() * N / (2.0 * 3.14159265358979323846);
                    if (std::isfinite (binEst) && std::abs (binEst - (k + d)) < 1.5) hz = (float) (binEst * sr / N);
                }
            }
            if (hz < 25.0f || hz > sr * 0.48f) continue;
            peaks.push_back ({ hz, 4.0f * std::exp (pl) / (float) N, k });
        }
        std::sort (peaks.begin(), peaks.end(), [] (const Peak& x, const Peak& y) { return x.a > y.a; });
        if ((int) peaks.size() > K) peaks.resize ((size_t) K);
        // tracking (loudest first): the nearest unclaimed partial of the previous frame within ~half a semitone, else a free slot
        std::fill (claimed.begin(), claimed.end(), uint8_t { 0 });
        freeSlots.clear();
        for (int s = K - NC - 1; s >= 0; --s) if (! wasLive[(size_t) s]) freeSlots.push_back (s);   // the top NC slots are the air bank
        float* FR = &m->fr[(size_t) f * K]; float* AM = &m->am[(size_t) f * K];
        cur.clear();
        for (auto& pk : peaks)
        {
            int best = -1; float bd = 0.03f;
            auto it = std::lower_bound (prev.begin(), prev.end(), std::make_pair (pk.f, -1));
            for (auto jt = it; jt != prev.end(); ++jt)
            {
                const float d = std::log2 (jt->first / pk.f);
                if (d >= bd) break;
                if (! claimed[(size_t) jt->second]) { bd = d; best = jt->second; break; }
            }
            for (auto jt = it; jt != prev.begin();)
            {
                --jt;
                const float d = std::log2 (pk.f / jt->first);
                if (d >= bd) break;
                if (! claimed[(size_t) jt->second]) { bd = d; best = jt->second; break; }
            }
            if (best < 0)
            {
                while (! freeSlots.empty() && claimed[(size_t) freeSlots.back()]) freeSlots.pop_back();
                if (freeSlots.empty()) continue;
                best = freeSlots.back(); freeSlots.pop_back();
            }
            claimed[(size_t) best] = 1;
            FR[best] = pk.f; AM[best] = pk.a;
            cur.push_back ({ pk.f, best });
        }
        std::sort (cur.begin(), cur.end());
        prev.swap (cur);
        for (int s = 0; s < K; ++s) wasLive[(size_t) s] = claimed[(size_t) s];
    }
    // prune short tracks: a sinusoid lasts; noise peaks come and go (they go to the noise model instead)
    {
        const int minLen = std::max (3, (N / hop) * 5 / 8);        // ~10 frames: noise peaks rarely last a window
        for (int s = 0; s < K; ++s)
        {
            int f = 0;
            while (f < F)
            {
                if (m->am[(size_t) f * K + (size_t) s] <= 0.0f) { ++f; continue; }
                int e = f;
                while (e < F && m->am[(size_t) e * K + (size_t) s] > 0.0f
                       && (e == f || std::abs (std::log2 (m->fr[(size_t) e * K + (size_t) s] / m->fr[(size_t) (e - 1) * K + (size_t) s])) < 0.03f)) ++e;
                if (e - f < minLen) for (int j = f; j < e; ++j) { m->am[(size_t) j * K + (size_t) s] = 0.0f; m->fr[(size_t) j * K + (size_t) s] = 0.0f; }
                f = e;
            }
        }
    }
    // pass 2: ranks, residual noise, timbre, f0
    std::vector<int> idx ((size_t) K);
    for (int f = 0; f < F; ++f)
    {
        if (cancel != nullptr && (f & 31) == 0 && cancel->load()) return nullptr;
        const float* mag = &mags[(size_t) f * (size_t) bins];
        float* FR = &m->fr[(size_t) f * K]; float* AM = &m->am[(size_t) f * K]; uint16_t* RK = &m->rank[(size_t) f * K];
        std::iota (idx.begin(), idx.end(), 0);
        std::sort (idx.begin(), idx.end(), [AM] (int a, int b) { return AM[a] > AM[b]; });
        for (int r = 0; r < K; ++r) if (AM[idx[(size_t) r]] > 0.0f) RK[idx[(size_t) r]] = (uint16_t) r;
        std::fill (mask.begin(), mask.end(), uint8_t { 0 });
        for (int s = 0; s < K; ++s)
            if (AM[s] > 0.0f)
            {
                const int b0 = (int) std::lround (FR[s] / sr * (float) N);
                for (int j = -3; j <= 3; ++j) if (b0 + j >= 0 && b0 + j < bins) mask[(size_t) (b0 + j)] = 1;
            }
        for (int k = 0; k < bins;)
        {
            if (! mask[(size_t) k]) { resid[(size_t) k] = mag[k]; ++k; continue; }
            int e = k; while (e < bins && mask[(size_t) e]) ++e;
            const float l = k > 0 ? mag[k - 1] : (e < bins ? mag[e] : 0.0f), r = e < bins ? mag[e] : l;
            for (int j = k; j < e; ++j) resid[(size_t) j] = std::min (mag[j], lerp (l, r, (float) (j - k + 1) / (float) (e - k + 1)));
            k = e;
        }
        double nPow[NB] {}, tPow[NB] {}; int cnt[NB] {};
        for (int k = 1; k < bins; ++k)
        {
            const int b = binBand[(size_t) k];
            nPow[b] += (double) resid[(size_t) k] * resid[(size_t) k]; tPow[b] += (double) mag[k] * mag[k]; ++cnt[b];
        }
        float nz[NB], tb[NB];
        for (int b = 0; b < NB; ++b)
        {
            nz[b] = cnt[b] ? (float) std::sqrt (nPow[b] / cnt[b]) : 0.0f;
            tb[b] = cnt[b] ? std::log ((float) std::sqrt (tPow[b] / cnt[b]) * 4.0f / (float) N + 1.0e-7f) : -16.0f;
        }
        fillEmptyBands (nz, cnt, 0.0f); fillEmptyBands (tb, cnt, -16.0f);
        std::copy (nz, nz + NB, &m->noise[(size_t) f * NB]);
        std::copy (tb, tb + NB, &m->timbre[(size_t) f * NB]);
        std::vector<std::pair<float, float>> pf;
        for (int r = 0; r < K && pf.size() < 24; ++r)
        {
            const int s = idx[(size_t) r];
            if (AM[s] <= 0.0f) break;
            if (FR[s] < 5000.0f && AM[s] > AM[idx[0]] * 0.01f) pf.push_back ({ FR[s], AM[s] });
        }
        m->f0[(size_t) f] = estimateF0 (pf);

        // ---- bandwidth association (v30): every residual bin's energy goes to the tracked partial it surrounds
        // (within that partial's noise bandwidth), else to the nearest air partial. Energies are converted to the
        // amplitude of a sinusoid of equal power (Hann: one-sided bin energy E -> A = 2 sqrt (E / 0.375) / N).
        {
            std::vector<std::pair<float, int>>& live = cur;                 // reuse: (Hz, slot) of the frame's partials
            live.clear();
            for (int s2 = 0; s2 < K - NC; ++s2) if (AM[s2] > 0.0f) live.push_back ({ FR[s2], s2 });
            std::sort (live.begin(), live.end());
            static thread_local std::vector<double> pe, ce;
            pe.assign ((size_t) K, 0.0); ce.assign ((size_t) NC, 0.0);
            const float logSpan = std::log (20000.0f / 30.0f);
            for (int k = 1; k < bins; ++k)
            {
                const double e = (double) resid[(size_t) k] * resid[(size_t) k];
                if (e <= 0.0) continue;
                const float hz = (float) k * sr / (float) N;
                int best = -1; float bd = 1.0e9f;
                if (! live.empty())
                {
                    auto it = std::lower_bound (live.begin(), live.end(), std::make_pair (hz, -1));
                    if (it != live.end()) { bd = it->first - hz; best = it->second; }
                    if (it != live.begin()) { auto jt = std::prev (it); if (hz - jt->first < bd) { bd = hz - jt->first; best = jt->second; } }
                }
                if (best >= 0 && bd <= 2.0f * partialNoiseHz (FR[best])) pe[(size_t) best] += e;
                else
                {
                    const int j = std::clamp ((int) std::lround (std::log (std::max (hz, 30.0f) / 30.0f) / logSpan * (float) (NC - 1)), 0, NC - 1);
                    ce[(size_t) j] += e;
                }
            }
            const double toAmp = 2.0 / std::sqrt (0.375) / (double) N;
            float* BW = &m->bw[(size_t) f * K];
            for (auto& lv : live)
            {
                const int s2 = lv.second;
                const double an = std::sqrt (pe[(size_t) s2]) * toAmp, as = AM[s2];
                const double tot = std::sqrt (as * as + an * an);
                AM[s2] = (float) tot; BW[s2] = tot > 0.0 ? (float) (an * an / (tot * tot)) : 0.0f;
            }
            // time detail (v30): the 8192-point window smears hats and snares over ~170 ms. A 1024-point window at the same
            // centre measures each air band's energy in ~21 ms; the air partial follows that (short / long energy ratio)
            static thread_local std::vector<double> esh, elg;
            esh.assign ((size_t) NC, 0.0); elg.assign ((size_t) NC, 0.0);
            {
                constexpr int NS = 1024;
                const auto& sfft = FFT::get (NS);
                static thread_local std::vector<cpx> sb; sb.resize ((size_t) NS);
                const int st0 = f * hop - NS / 2;
                for (int i = 0; i < NS; ++i)
                {
                    const int si = st0 + i;
                    sb[(size_t) i] = { (si >= 0 && si < len ? mono[(size_t) si] : 0.0f) * (0.5f - 0.5f * std::cos (kTwoPi * (float) i / (float) NS)), 0.0f };
                }
                sfft.perform (sb.data(), false);
                const double sn = 4.0 / (0.375 * (double) NS * NS), ln = 4.0 / (0.375 * (double) N * N);   // bin energy -> amplitude^2
                auto bandOf = [&] (float hz) { return std::clamp ((int) std::lround (std::log (std::max (hz, 30.0f) / 30.0f) / logSpan * (float) (NC - 1)), 0, NC - 1); };
                for (int k = 1; k < NS / 2; ++k) esh[(size_t) bandOf ((float) k * sr / (float) NS)] += (double) std::norm (sb[(size_t) k]) * sn;
                for (int k = 1; k < bins; ++k) elg[(size_t) bandOf ((float) k * sr / (float) N)] += (double) mag[k] * mag[k] * ln;
            }
            for (int j = 0; j < NC; ++j)
            {
                const double tg = elg[(size_t) j] > 1.0e-18 ? std::sqrt (esh[(size_t) j] / elg[(size_t) j]) : 1.0;
                ce[(size_t) j] *= std::clamp (tg, 0.0, 4.0) * std::clamp (tg, 0.0, 4.0);
            }
            for (int j = 0; j < NC; ++j)
            {
                const float a = (float) (std::sqrt (ce[(size_t) j]) * toAmp);
                const int s2 = K - NC + j;
                if (a > absFloor * 4.0f / (float) N) { FR[s2] = carrierHz (j); AM[s2] = a; BW[s2] = 1.0f; RK[s2] = 0; }
                else { FR[s2] = 0.0f; AM[s2] = 0.0f; BW[s2] = 0.0f; }
            }
        }
    }
    // ---- analysis-by-synthesis refinement (v31): the engine renders its own partials, analyses the render with the
    // same window and corrects every partial's amplitude until the render's spectrum matches the source's (a damped
    // fixed-point iteration, like NMF's multiplicative updates). Frequencies stay with the peak estimates (their
    // error surface is non-convex); amplitudes and the air bank converge in a few passes. It also undoes most of
    // the long window's smearing, because render and source are smeared the same way.
    {
        const int iters = std::getenv ("SG_RX_ABS_ITERS") ? std::atoi (std::getenv ("SG_RX_ABS_ITERS")) : 2;
        std::vector<float> ren ((size_t) len, 0.0f);
        std::vector<std::pair<float, int>> live;
        std::vector<double> em ((size_t) K), er ((size_t) K);
        std::vector<double> emA ((size_t) F * NC), erA ((size_t) F * NC);   // air bank: energies per frame, level fixed over ~90 ms
        for (int it = 0; it < iters; ++it)
        {
            if (cancel != nullptr && cancel->load()) return nullptr;
            // 1. render (frame f sits at sample f * hop; amplitude and frequency interpolate linearly like the engine)
            std::fill (ren.begin(), ren.end(), 0.0f);
            for (int k = 0; k < K; ++k)
            {
                const bool air = k >= K - NC;
                double ph = (double) ((uint32_t) (k * 2654435761u) >> 8) / 16777216.0;
                uint32_t sd = 0x9e3779b9u ^ (uint32_t) (k * 7919 + 1);
                float n1 = 0.0f, n2 = 0.0f;
                for (int f = 0; f + 1 < F; ++f)
                {
                    const size_t q0 = (size_t) f * K + (size_t) k, q1 = q0 + (size_t) K;
                    const float a0 = m->am[q0], a1 = m->am[q1];
                    if (a0 <= 0.0f && a1 <= 0.0f) continue;
                    const float f0 = a0 > 0.0f ? m->fr[q0] : m->fr[q1], f1 = a1 > 0.0f ? m->fr[q1] : m->fr[q0];
                    const float b0 = m->bw[q0], b1 = m->bw[q1];
                    const int s0 = f * hop;
                    const float fc = air ? carrierNoiseHz (std::max (f0, 1.0f)) : partialNoiseHz (std::max (f0, 1.0f));
                    const float cc = 1.0f - std::exp (-kTwoPi * std::min (fc, 0.2f * sr) / sr), aa = 1.0f - cc;
                    const double gain = (double) cc * cc * cc * cc * (1.0 + (double) aa * aa) / std::pow (1.0 - (double) aa * aa, 3.0);
                    const float gnorm = (float) (1.0 / std::sqrt (std::max (1.0e-12, gain / 3.0))) * 4.656613e-10f;
                    for (int i = 0; i < hop; ++i)
                    {
                        const int si = s0 + i; if (si < 0) continue; if (si >= len) break;
                        const float t = (float) i / (float) hop;
                        const float a = a0 + (a1 - a0) * t, b = std::clamp (b0 + (b1 - b0) * t, 0.0f, 1.0f), fr = f0 + (f1 - f0) * t;
                        ph += (double) fr / sr; ph -= std::floor (ph);
                        float y = a * std::sqrt (1.0f - b);
                        if (b > 0.0f)
                        {
                            sd ^= sd << 13; sd ^= sd >> 17; sd ^= sd << 5;
                            n1 += cc * ((float) (int32_t) sd - n1); n2 += cc * (n1 - n2);
                            y += a * std::sqrt (b) * n2 * gnorm;
                        }
                        // fast sin (2 pi ph): quarter-wave odd polynomial, ~1e-5 error (only energies are compared)
                        float xq = (float) ph; if (xq > 0.5f) xq -= 1.0f;
                        if (xq > 0.25f) xq = 0.5f - xq; else if (xq < -0.25f) xq = -0.5f - xq;
                        const float tq = xq * 6.2831853f, t2 = tq * tq;
                        ren[(size_t) si] += y * tq * (1.0f + t2 * (-0.16666667f + t2 * (0.0083333f + t2 * (-0.00019841f + t2 * 2.7557e-6f))));
                    }
                }
            }
            // 2. analyse the render, 3. per partial region: gain = sqrt (source energy / render energy)
            for (int f = 0; f < F; ++f)
            {
                if (cancel != nullptr && (f & 31) == 0 && cancel->load()) return nullptr;
                const int start = f * hop - N / 2;
                for (int i = 0; i < N; ++i)
                {
                    const int si = start + i;
                    buf[(size_t) i] = { (si >= 0 && si < len ? ren[(size_t) si] : 0.0f) * win[(size_t) i], 0.0f };
                }
                fft.perform (buf.data(), false);
                const float* mag = &mags[(size_t) f * (size_t) bins];
                float* FR = &m->fr[(size_t) f * K]; float* AM = &m->am[(size_t) f * K];
                live.clear();
                for (int k = 0; k < K - NC; ++k) if (AM[k] > 0.0f) live.push_back ({ FR[k], k });
                std::sort (live.begin(), live.end());
                std::fill (em.begin(), em.end(), 0.0); std::fill (er.begin(), er.end(), 0.0);
                const float logSpan = std::log (20000.0f / 30.0f);
                for (int k = 1; k < bins; ++k)
                {
                    const float hz = (float) k * sr / (float) N;
                    int best = -1; float bd = 1.0e9f;
                    if (! live.empty())
                    {
                        auto lt = std::lower_bound (live.begin(), live.end(), std::make_pair (hz, -1));
                        if (lt != live.end()) { bd = lt->first - hz; best = lt->second; }
                        if (lt != live.begin()) { auto jt = std::prev (lt); if (hz - jt->first < bd) { bd = hz - jt->first; best = jt->second; } }
                    }
                    int owner;
                    if (best >= 0 && bd <= std::max (2.0f * partialNoiseHz (FR[best]), 3.0f * sr / (float) N)) owner = best;
                    else owner = K - NC + std::clamp ((int) std::lround (std::log (std::max (hz, 30.0f) / 30.0f) / logSpan * (float) (NC - 1)), 0, NC - 1);
                    em[(size_t) owner] += (double) mag[k] * mag[k];
                    er[(size_t) owner] += (double) std::norm (buf[(size_t) k]);
                }
                for (int j = 0; j < NC; ++j) { emA[(size_t) f * NC + (size_t) j] = em[(size_t) (K - NC + j)]; erA[(size_t) f * NC + (size_t) j] = er[(size_t) (K - NC + j)]; }
                for (int k = 0; k < K - NC; ++k)                              // the air bank keeps its short-window timing
                {
                    if (AM[k] <= 0.0f) continue;
                    if (er[(size_t) k] <= 1.0e-20) continue;
                    const double g = std::pow (std::clamp (em[(size_t) k] / er[(size_t) k], 1.0 / 16.0, 16.0), 0.5 * 0.8);   // damped
                    AM[k] = (float) (AM[k] * g);
                }
            }
            // air bank: level corrected with the energy ratio over +-8 frames, so the short-window time detail survives
            for (int f = 0; f < F; ++f)
                for (int j = 0; j < NC; ++j)
                {
                    float& a = m->am[(size_t) f * K + (size_t) (K - NC + j)];
                    if (a <= 0.0f) continue;
                    double se = 0, sr2 = 0;
                    for (int g2 = std::max (0, f - 8); g2 <= std::min (F - 1, f + 8); ++g2) { se += emA[(size_t) g2 * NC + (size_t) j]; sr2 += erA[(size_t) g2 * NC + (size_t) j]; }
                    if (sr2 > 1.0e-20) a = (float) (a * std::pow (std::clamp (se / sr2, 1.0 / 16.0, 16.0), 0.5 * 0.8));
                }
        }
    }
    mags.clear(); mags.shrink_to_fit();
    for (auto& v : m->spec) v = clampf ((v - (gMaxDb - 90.0f)) / 90.0f, 0.0f, 1.0f);
    {
        std::vector<float> sm ((size_t) F, 0.0f), w;
        for (int f = 0; f < F; ++f)
        {
            w.clear();
            for (int j = std::max (0, f - 3); j <= std::min (F - 1, f + 3); ++j) if (m->f0[(size_t) j] > 0) w.push_back (m->f0[(size_t) j]);
            if (m->f0[(size_t) f] > 0 && w.size() >= 3) { std::nth_element (w.begin(), w.begin() + (long) w.size() / 2, w.end()); sm[(size_t) f] = w[w.size() / 2]; }
        }
        m->f0 = sm;
        std::vector<float> pitches;
        for (int f = 0; f < F; ++f) if (m->f0[(size_t) f] > 0) pitches.push_back (69.0f + 12.0f * std::log2 (m->f0[(size_t) f] / 440.0f));
        if (! pitches.empty()) { std::nth_element (pitches.begin(), pitches.begin() + (long) pitches.size() / 2, pitches.end()); m->rootPitch = pitches[pitches.size() / 2]; }
    }
    {
        const float fmax = std::max (1.0e-9f, *std::max_element (flux.begin(), flux.end()));
        for (int f = 0; f < F; ++f) m->flux[(size_t) f] = clampf (flux[(size_t) f] / fmax, 0.0f, 1.0f);
        int last = -100000;
        const int gap = std::max (1, (int) (0.05f * m->frameRate));
        std::vector<float> w;
        for (int f = 1; f + 1 < F; ++f)
        {
            w.clear();
            for (int j = std::max (0, f - 10); j <= std::min (F - 1, f + 10); ++j) w.push_back (flux[(size_t) j]);
            std::nth_element (w.begin(), w.begin() + (long) w.size() / 2, w.end());
            const float th = w[w.size() / 2] * 1.8f + fmax * 0.12f;
            if (flux[(size_t) f] > th && flux[(size_t) f] >= flux[(size_t) f - 1] && flux[(size_t) f] > flux[(size_t) f + 1] && f - last >= gap)
            {
                // the analysis window is long (85 ms): find the actual attack in the audio - the 1 ms block with the biggest rise
                const int blk = std::max (8, (int) (sr * 0.001f));
                const int w0 = std::max (0, f * hop - N / 2), w1 = std::min (len, f * hop + N / 2);
                int att = f * hop; double bestRise = -1, prevRms = 0;
                for (int b0 = w0; b0 + blk <= w1; b0 += blk)
                {
                    double e = 0; for (int i = b0; i < b0 + blk; ++i) e += (double) mono[(size_t) i] * mono[(size_t) i];
                    const double rms = std::sqrt (e / blk);
                    if (b0 > w0 && rms - prevRms > bestRise) { bestRise = rms - prevRms; att = b0; }
                    prevRms = rms;
                }
                const int of = std::clamp ((int) std::lround ((double) att / hop), 0, F - 1);
                if (of - last >= gap || last < 0)
                {
                    m->onsetFrame.push_back (of);
                    m->onsetSample.push_back (att);
                    last = of;
                }
            }
        }
    }
    m->mono = std::move (mono);
    computeFeatures (*m);
    return m;
}

//==============================================================================
std::unique_ptr<Model> fromImage (int w, int h, std::vector<float> lum, std::vector<float> pan, const std::string& name, float seconds)
{
    auto m = std::make_unique<Model>();
    m->name = name; m->fromImage = true;
    if (w <= 0 || h <= 0 || (int) lum.size() < w * h) return nullptr;
    if ((int) pan.size() < w * h) pan.assign ((size_t) w * (size_t) h, 0.0f);
    // Up to K image rows map to partials; at most 512k pixels are kept (saved with the patch).
    const int H = std::min (h, K);
    const int W = std::max (1, std::min (w, std::min (1200, 524288 / H)));
    std::vector<float> L ((size_t) W * H, 0.0f), Pn ((size_t) W * H, 0.0f);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
        {
            const int x0 = x * w / W, x1 = std::max (x0 + 1, (x + 1) * w / W), y0 = y * h / H, y1 = std::max (y0 + 1, (y + 1) * h / H);
            double sl = 0, sp = 0; int n = 0; float mx = 0;
            for (int yy = y0; yy < y1; ++yy) for (int xx = x0; xx < x1; ++xx)
            { const float v = lum[(size_t) yy * w + xx]; sl += v; mx = std::max (mx, v); sp += pan[(size_t) yy * w + xx] * v; ++n; }
            L[(size_t) y * W + x] = 0.5f * (float) (sl / n) + 0.5f * mx;          // thin bright lines survive the downscale
            Pn[(size_t) y * W + x] = sl > 1.0e-6 ? (float) (sp / sl) : 0.0f;
        }
    m->imgW = W; m->imgH = H; m->imgLum = L; m->imgPan = Pn;
    m->frames = W;
    m->duration = seconds > 0 ? seconds : clampf ((float) W / 64.0f, 2.0f, 16.0f);
    m->frameRate = (float) W / m->duration;
    m->rootPitch = 60.0f;
    const int F = W, slots = std::min (K, H);
    m->fr.assign ((size_t) F * K, 0.0f); m->am.assign ((size_t) F * K, 0.0f); m->pan.assign ((size_t) F * K, 0.0f);
    m->rank.assign ((size_t) F * K, 0xffff); m->f0.assign ((size_t) F, 0.0f); m->flux.assign ((size_t) F, 0.0f);
    m->noise.assign ((size_t) F * NB, 0.0f); m->timbre.assign ((size_t) F * NB, -16.0f); m->spec.assign ((size_t) F * S, 0.0f);
    std::vector<float> slotHz ((size_t) slots);
    for (int k = 0; k < slots; ++k) slotHz[(size_t) k] = 261.6256f * std::exp2 ((-24.0f + 96.0f * (float) k / (float) std::max (1, slots - 1)) / 12.0f);
    double peakNorm = 0;
    for (int f = 0; f < F; ++f)
    {
        double e = 0;
        for (int k = 0; k < slots; ++k)
        {
            const int r0 = H - (k + 1) * H / slots, r1 = std::max (r0 + 1, H - k * H / slots);
            float l = 0, pw = 0, sumL = 0;
            for (int r = r0; r < r1; ++r) { const float v = L[(size_t) r * W + f]; l = std::max (l, v); pw += Pn[(size_t) r * W + f] * v; sumL += v; }
            const float a = l > 0.004f ? std::pow (10.0f, (l - 1.0f) * 3.0f) : 0.0f;
            m->fr[(size_t) f * K + (size_t) k] = slotHz[(size_t) k];
            m->am[(size_t) f * K + (size_t) k] = a;
            m->pan[(size_t) f * K + (size_t) k] = sumL > 1.0e-6f ? clampf (pw / sumL, -1.0f, 1.0f) : 0.0f;
            e += (double) a * a;
        }
        peakNorm = std::max (peakNorm, std::sqrt (e));
    }
    const float g = peakNorm > 0 ? (float) (0.6 / peakNorm) : 0.0f;
    std::vector<int> idx ((size_t) slots);
    double prevE = 0;
    for (int f = 0; f < F; ++f)
    {
        float* AM = &m->am[(size_t) f * K];
        double e = 0;
        for (int k = 0; k < slots; ++k) { AM[k] *= g; e += (double) AM[k] * AM[k]; }
        m->flux[(size_t) f] = clampf ((float) (std::sqrt (e) - std::sqrt (prevE)) * 4.0f, 0.0f, 1.0f);
        prevE = e;
        std::iota (idx.begin(), idx.end(), 0);
        std::sort (idx.begin(), idx.end(), [AM] (int a, int b) { return AM[a] > AM[b]; });
        for (int r = 0; r < slots; ++r) if (AM[idx[(size_t) r]] > 0.0f) m->rank[(size_t) f * K + (size_t) idx[(size_t) r]] = (uint16_t) r;
        double pw[NB] {}; int cnt[NB] {};
        for (int k = 0; k < slots; ++k) { const int b = std::clamp ((int) std::lround (bandPos (slotHz[(size_t) k])), 0, NB - 1); pw[b] += (double) AM[k] * AM[k]; ++cnt[b]; }
        float tb[NB];
        for (int b = 0; b < NB; ++b) tb[b] = cnt[b] ? std::log ((float) std::sqrt (pw[b] / cnt[b]) + 1.0e-7f) : -16.0f;
        fillEmptyBands (tb, cnt, -16.0f);
        std::copy (tb, tb + NB, &m->timbre[(size_t) f * NB]);
        for (int s = 0; s < S; ++s)
        {
            const float semis = 12.0f * std::log2 (specFreq (s) / 261.6256f);
            const float row = (1.0f - (semis + 24.0f) / 96.0f) * (float) (H - 1);
            m->spec[(size_t) f * S + (size_t) s] = row >= 0 && row <= (float) (H - 1) ? L[(size_t) std::lround (row) * W + f] : 0.0f;
        }
    }
    computeFeatures (*m);
    return m;
}

//==============================================================================
void computeFeatures (Model& m)
{
    constexpr int I = Net::I;
    m.features.assign ((size_t) m.frames * I, 0.0f);
    const float rootHz = 440.0f * std::exp2 ((m.rootPitch - 69.0f) / 12.0f);
    for (int f = 0; f < m.frames; ++f)
    {
        float* x = &m.features[(size_t) f * I];
        const float* FR = &m.fr[(size_t) f * K]; const float* AM = &m.am[(size_t) f * K];
        double pw[NB] {}; int live = 0;
        const float f0 = m.f0[(size_t) f];
        double dev = 0, wsum = 0;
        for (int k = 0; k < K; ++k)
        {
            if (AM[k] <= 0.0f) continue;
            ++live;
            const int b = std::clamp ((int) std::lround (bandPos (FR[k])), 0, NB - 1);
            pw[b] += (double) AM[k] * AM[k];
            if (f0 > 0.0f)
            {
                const float r = FR[k] / f0, n = std::round (r);
                if (n >= 1.0f && n <= 16.0f) { dev += std::abs (r - n) * AM[k]; wsum += AM[k]; }
            }
        }
        for (int b = 0; b < NB; ++b) x[feat::Tonal + b] = std::log ((float) std::sqrt (pw[b]) + 1.0e-6f);
        for (int b = 0; b < NB; ++b) x[feat::Noise + b] = std::log (m.noise[(size_t) f * NB + (size_t) b] * m.noiseToRms + 1.0e-6f);
        x[feat::Pitch] = f0 > 0.0f ? std::log2 (f0 / rootHz) : 0.0f;
        x[feat::Voiced] = f0 > 0.0f ? 1.0f : 0.0f;
        x[feat::Inharm] = wsum > 0 ? (float) (dev / wsum) * 4.0f : 0.0f;
        x[feat::Flux] = (size_t) f < m.flux.size() ? m.flux[(size_t) f] : 0.0f;
        x[feat::Density] = std::log1p ((float) live) / std::log1p ((float) K);
    }
}

//==============================================================================
// Net
void Net::encode (const float* x, float* z) const noexcept
{
    float xn[I], h[H];
    for (int i = 0; i < I; ++i) xn[i] = (x[i] - mean[i]) / scale[i];
    for (int j = 0; j < H; ++j) { float a = w[(size_t) (kB1 + j)]; for (int i = 0; i < I; ++i) a += w[(size_t) (kW1 + j * I + i)] * xn[i]; h[j] = std::tanh (a); }
    for (int q = 0; q < Z; ++q) { float a = w[(size_t) (kB2 + q)]; for (int j = 0; j < H; ++j) a += w[(size_t) (kW2 + q * H + j)] * h[j]; z[q] = a; }
}

void Net::decode (const float* z, float* x) const noexcept
{
    float h[H];
    for (int j = 0; j < H; ++j) { float a = w[(size_t) (kB3 + j)]; for (int q = 0; q < Z; ++q) a += w[(size_t) (kW3 + j * Z + q)] * z[q]; h[j] = std::tanh (a); }
    for (int i = 0; i < I; ++i) { float a = w[(size_t) (kB4 + i)]; for (int j = 0; j < H; ++j) a += w[(size_t) (kW4 + i * H + j)] * h[j]; x[i] = a * scale[i] + mean[i]; }
}

std::vector<float> Net::save() const
{
    std::vector<float> v = w;
    v.insert (v.end(), mean, mean + I); v.insert (v.end(), scale, scale + I); v.insert (v.end(), zStd, zStd + Z);
    v.push_back (loss); v.push_back ((float) steps); v.push_back (1.0f);
    return v;
}

bool Net::load (const std::vector<float>& v)
{
    if ((int) v.size() != kParams + 2 * I + Z + 3) return false;       // a net of another layout (older version): retrain
    for (float x : v) if (! std::isfinite (x)) return false;
    std::copy (v.begin(), v.begin() + kParams, w.begin());
    size_t o = (size_t) kParams;
    for (int i = 0; i < I; ++i) mean[i] = v[o++];
    for (int i = 0; i < I; ++i) scale[i] = std::max (1.0e-3f, v[o++]);
    for (int i = 0; i < Z; ++i) zStd[i] = std::max (1.0e-4f, v[o++]);
    loss = v[o++]; steps = (int) v[o++]; trained = v[o] > 0.5f;
    return true;
}

namespace
{
// eigen decomposition of a small symmetric matrix (cyclic Jacobi), columns of V = eigenvectors
template <int D>
void jacobi (double A[D][D], double V[D][D], double ev[D])
{
    for (int i = 0; i < D; ++i) for (int j = 0; j < D; ++j) V[i][j] = i == j ? 1.0 : 0.0;
    for (int sweep = 0; sweep < 80; ++sweep)
    {
        double off = 0; for (int i = 0; i < D; ++i) for (int j = i + 1; j < D; ++j) off += A[i][j] * A[i][j];
        if (off < 1.0e-22) break;
        for (int p = 0; p < D; ++p)
            for (int q = p + 1; q < D; ++q)
            {
                if (std::abs (A[p][q]) < 1.0e-300) continue;
                const double th = 0.5 * std::atan2 (2.0 * A[p][q], A[q][q] - A[p][p]);
                const double c = std::cos (th), s = std::sin (th);
                for (int k = 0; k < D; ++k) { const double akp = A[k][p], akq = A[k][q]; A[k][p] = c * akp - s * akq; A[k][q] = s * akp + c * akq; }
                for (int k = 0; k < D; ++k) { const double apk = A[p][k], aqk = A[q][k]; A[p][k] = c * apk - s * aqk; A[q][k] = s * apk + c * aqk; }
                for (int k = 0; k < D; ++k) { const double vkp = V[k][p], vkq = V[k][q]; V[k][p] = c * vkp - s * vkq; V[k][q] = s * vkp + c * vkq; }
            }
    }
    for (int i = 0; i < D; ++i) ev[i] = A[i][i];
}
}

bool train (Net& net, const std::vector<const Model*>& data, int steps, std::atomic<float>* progress, const std::atomic<bool>* cancel, uint32_t seed)
{
    constexpr int I = Net::I, H = Net::H, Z = Net::Z;
    std::vector<const float*> X;
    for (auto* m : data)
    {
        if (m == nullptr || (int) m->features.size() != m->frames * I) continue;
        int silent = 0;
        for (int f = 0; f < m->frames; ++f)
        {
            const float* t = &m->features[(size_t) f * I];
            const float mx = std::max (*std::max_element (t + feat::Tonal, t + feat::Tonal + NB), *std::max_element (t + feat::Noise, t + feat::Noise + NB));
            if (mx < -10.0f && (silent++ % 16) != 0) continue;
            X.push_back (t);
        }
    }
    if (X.size() < 4) return false;
    for (int i = 0; i < I; ++i)
    {
        double s = 0, s2 = 0;
        for (auto* x : X) { s += x[i]; s2 += (double) x[i] * x[i]; }
        const double mu = s / (double) X.size();
        net.mean[i] = (float) mu;
        // the flags and small features get a fixed scale so they are not blown up when they hardly change
        const double floorS = i < feat::Pitch ? 0.25 : 0.05;
        net.scale[i] = (float) std::max (floorS, std::sqrt (std::max (0.0, s2 / (double) X.size() - mu * mu)));
    }
    Rng rng (seed);
    auto& w = net.w;
    auto initLayer = [&] (int off, int fanIn, int fanOut) { const float r = std::sqrt (6.0f / (float) (fanIn + fanOut)); for (int i = 0; i < fanIn * fanOut; ++i) w[(size_t) (off + i)] = rng.nextBi() * r; };
    std::fill (w.begin(), w.end(), 0.0f);
    initLayer (Net::kW1, I, H); initLayer (Net::kW2, H, Z); initLayer (Net::kW3, Z, H); initLayer (Net::kW4, H, I);
    std::vector<float> g ((size_t) Net::kParams), m1 ((size_t) Net::kParams, 0.0f), m2 ((size_t) Net::kParams, 0.0f);
    const int batch = 32;
    const float lam = 1.0e-3f, b1 = 0.9f, b2 = 0.999f;
    float xn[I], h1[H], z[Z], h3[H], y[I], dy[I], dh3[H], dz[Z], dh1[H];
    for (int step = 1; step <= steps; ++step)
    {
        if (cancel != nullptr && (step & 15) == 0 && cancel->load()) return false;
        std::fill (g.begin(), g.end(), 0.0f);
        for (int bi = 0; bi < batch; ++bi)
        {
            const float* x = X[(size_t) (rng.nextU() % (uint32_t) X.size())];
            for (int i = 0; i < I; ++i) xn[i] = (x[i] - net.mean[i]) / net.scale[i];
            for (int j = 0; j < H; ++j) { float a = w[(size_t) (Net::kB1 + j)]; for (int i = 0; i < I; ++i) a += w[(size_t) (Net::kW1 + j * I + i)] * xn[i]; h1[j] = std::tanh (a); }
            for (int q = 0; q < Z; ++q) { float a = w[(size_t) (Net::kB2 + q)]; for (int j = 0; j < H; ++j) a += w[(size_t) (Net::kW2 + q * H + j)] * h1[j]; z[q] = a; }
            for (int j = 0; j < H; ++j) { float a = w[(size_t) (Net::kB3 + j)]; for (int q = 0; q < Z; ++q) a += w[(size_t) (Net::kW3 + j * Z + q)] * z[q]; h3[j] = std::tanh (a); }
            for (int i = 0; i < I; ++i)
            {
                float a = w[(size_t) (Net::kB4 + i)]; for (int j = 0; j < H; ++j) a += w[(size_t) (Net::kW4 + i * H + j)] * h3[j];
                y[i] = a; dy[i] = 2.0f * (y[i] - xn[i]) / (float) I;
            }
            std::fill (dh3, dh3 + H, 0.0f);
            for (int i = 0; i < I; ++i)
            {
                g[(size_t) (Net::kB4 + i)] += dy[i];
                for (int j = 0; j < H; ++j) { g[(size_t) (Net::kW4 + i * H + j)] += dy[i] * h3[j]; dh3[j] += w[(size_t) (Net::kW4 + i * H + j)] * dy[i]; }
            }
            for (int q = 0; q < Z; ++q) dz[q] = 2.0f * lam * z[q] / (float) Z;
            for (int j = 0; j < H; ++j)
            {
                const float da = dh3[j] * (1.0f - h3[j] * h3[j]);
                g[(size_t) (Net::kB3 + j)] += da;
                for (int q = 0; q < Z; ++q) { g[(size_t) (Net::kW3 + j * Z + q)] += da * z[q]; dz[q] += w[(size_t) (Net::kW3 + j * Z + q)] * da; }
            }
            std::fill (dh1, dh1 + H, 0.0f);
            for (int q = 0; q < Z; ++q)
            {
                g[(size_t) (Net::kB2 + q)] += dz[q];
                for (int j = 0; j < H; ++j) { g[(size_t) (Net::kW2 + q * H + j)] += dz[q] * h1[j]; dh1[j] += w[(size_t) (Net::kW2 + q * H + j)] * dz[q]; }
            }
            for (int j = 0; j < H; ++j)
            {
                const float da = dh1[j] * (1.0f - h1[j] * h1[j]);
                g[(size_t) (Net::kB1 + j)] += da;
                for (int i = 0; i < I; ++i) g[(size_t) (Net::kW1 + j * I + i)] += da * xn[i];
            }
        }
        const float lr = 0.0005f + 0.0045f * 0.5f * (1.0f + std::cos (kPi * (float) step / (float) steps));
        const float c1 = 1.0f - std::pow (b1, (float) step), c2 = 1.0f - std::pow (b2, (float) step);
        for (int i = 0; i < Net::kParams; ++i)
        {
            const float gi = g[(size_t) i] / (float) batch;
            m1[(size_t) i] = b1 * m1[(size_t) i] + (1.0f - b1) * gi;
            m2[(size_t) i] = b2 * m2[(size_t) i] + (1.0f - b2) * gi * gi;
            w[(size_t) i] -= lr * (m1[(size_t) i] / c1) / (std::sqrt (m2[(size_t) i] / c2) + 1.0e-8f);
        }
        if (progress != nullptr && (step & 31) == 0) progress->store ((float) step / (float) steps);
    }
    // rotate the latent space to its principal axes: Latent X = the main way the sound changes, Y the second
    {
        std::vector<std::array<float, Z>> zs;
        zs.reserve (X.size());
        for (auto* x : X) { std::array<float, Z> zz {}; net.encode (x, zz.data()); zs.push_back (zz); }
        double mu[Z] {}, C[Z][Z] {}, V[Z][Z], ev[Z];
        for (auto& zz : zs) for (int q = 0; q < Z; ++q) mu[q] += zz[(size_t) q];
        for (auto& v : mu) v /= (double) zs.size();
        for (auto& zz : zs) for (int a = 0; a < Z; ++a) for (int b = 0; b < Z; ++b) C[a][b] += (zz[(size_t) a] - mu[a]) * (zz[(size_t) b] - mu[b]);
        for (auto& r : C) for (auto& v : r) v /= (double) zs.size();
        jacobi<Z> (C, V, ev);
        int ord[Z]; for (int q = 0; q < Z; ++q) ord[q] = q;
        std::sort (ord, ord + Z, [&] (int a, int b) { return ev[a] > ev[b]; });
        double R[Z][Z];
        for (int n = 0; n < Z; ++n) for (int o = 0; o < Z; ++o) R[n][o] = V[o][ord[n]];
        std::vector<float> W2 ((size_t) Z * H), B2 ((size_t) Z), W3 ((size_t) H * Z), B3 ((size_t) H);
        for (int n = 0; n < Z; ++n)
        {
            double b = 0;
            for (int o = 0; o < Z; ++o) b += R[n][o] * (w[(size_t) (Net::kB2 + o)] - mu[o]);
            B2[(size_t) n] = (float) b;
            for (int j = 0; j < H; ++j) { double s = 0; for (int o = 0; o < Z; ++o) s += R[n][o] * w[(size_t) (Net::kW2 + o * H + j)]; W2[(size_t) (n * H + j)] = (float) s; }
        }
        for (int j = 0; j < H; ++j)
        {
            double b = w[(size_t) (Net::kB3 + j)];
            for (int o = 0; o < Z; ++o) b += w[(size_t) (Net::kW3 + j * Z + o)] * mu[o];
            B3[(size_t) j] = (float) b;
            for (int n = 0; n < Z; ++n) { double s = 0; for (int o = 0; o < Z; ++o) s += w[(size_t) (Net::kW3 + j * Z + o)] * R[n][o]; W3[(size_t) (j * Z + n)] = (float) s; }
        }
        std::copy (W2.begin(), W2.end(), w.begin() + Net::kW2); std::copy (B2.begin(), B2.end(), w.begin() + Net::kB2);
        std::copy (W3.begin(), W3.end(), w.begin() + Net::kW3); std::copy (B3.begin(), B3.end(), w.begin() + Net::kB3);
        for (int n = 0; n < Z; ++n) net.zStd[n] = (float) std::sqrt (std::max (1.0e-8, ev[ord[n]]));
        net.trained = true;
        // orientation: +X / +Y = brighter (more energy in the upper bands of the partials and the noise)
        for (int n = 0; n < Z; ++n)
        {
            float zp[Z] {}, zm[Z] {}, xp[I], xm[I];
            zp[n] = net.zStd[n]; zm[n] = -net.zStd[n];
            net.decode (zp, xp); net.decode (zm, xm);
            double tilt = 0;
            for (int b = 0; b < NB; ++b)
            {
                const double wgt = (double) b / (NB - 1) - 0.5;
                tilt += wgt * ((xp[feat::Tonal + b] - xm[feat::Tonal + b]) + 0.5 * (xp[feat::Noise + b] - xm[feat::Noise + b]));
            }
            if (tilt < 0)
            {
                for (int j = 0; j < H; ++j) w[(size_t) (Net::kW2 + n * H + j)] = -w[(size_t) (Net::kW2 + n * H + j)];
                w[(size_t) (Net::kB2 + n)] = -w[(size_t) (Net::kB2 + n)];
                for (int j = 0; j < H; ++j) w[(size_t) (Net::kW3 + j * Z + n)] = -w[(size_t) (Net::kW3 + j * Z + n)];
            }
        }
        // v29: when the first two principal axes have similar spread, PCA alone splits "brighter" between X and Y
        // (X came out as part pitch, part timbre). Rotate the X / Y plane so X points along the brightness gradient:
        // Latent X = brighter to the right, Y = the main change that does not alter brightness.
        if (Z >= 2)
        {
            auto tiltOf = [&] (int n)
            {
                float zp[Z] {}, zm[Z] {}, xp[I], xm[I];
                zp[n] = net.zStd[n]; zm[n] = -net.zStd[n];
                net.decode (zp, xp); net.decode (zm, xm);
                double tl = 0;
                for (int b = 0; b < NB; ++b)
                    tl += ((double) b / (NB - 1) - 0.5) * ((xp[feat::Tonal + b] - xm[feat::Tonal + b]) + 0.5 * (xp[feat::Noise + b] - xm[feat::Noise + b]));
                return tl / (2.0 * std::max (1.0e-6, (double) net.zStd[n]));          // per unit of z
            };
            const double g0 = tiltOf (0), g1 = tiltOf (1);
            if (std::abs (g0) + std::abs (g1) > 1.0e-9)
            {
                const double th = std::atan2 (g1, g0), cs = std::cos (th), sn = std::sin (th);
                auto rot = [&] (size_t i0, size_t i1)
                {
                    const double a0 = w[i0], a1 = w[i1];
                    w[i0] = (float) (cs * a0 + sn * a1); w[i1] = (float) (-sn * a0 + cs * a1);
                };
                for (int j = 0; j < H; ++j) rot ((size_t) (Net::kW2 + 0 * H + j), (size_t) (Net::kW2 + 1 * H + j));   // encoder rows
                rot ((size_t) (Net::kB2 + 0), (size_t) (Net::kB2 + 1));
                for (int j = 0; j < H; ++j) rot ((size_t) (Net::kW3 + j * Z + 0), (size_t) (Net::kW3 + j * Z + 1));   // decoder columns
                const double v0 = (double) net.zStd[0] * net.zStd[0], v1 = (double) net.zStd[1] * net.zStd[1];
                net.zStd[0] = (float) std::sqrt (std::max (1.0e-8, cs * cs * v0 + sn * sn * v1));
                net.zStd[1] = (float) std::sqrt (std::max (1.0e-8, sn * sn * v0 + cs * cs * v1));
            }
        }
    }
    {
        double l = 0; float zz[Z], yy[I];
        for (auto* x : X)
        {
            net.encode (x, zz); net.decode (zz, yy);
            for (int i = 0; i < I; ++i) { const float d = (yy[i] - x[i]) / net.scale[i]; l += d * d; }
        }
        net.loss = (float) (l / ((double) X.size() * I));
    }
    net.steps = steps;
    if (progress != nullptr) progress->store (1.0f);
    return true;
}

void encodeAll (const Net& net, Model& m)
{
    if ((int) m.features.size() != m.frames * Net::I) computeFeatures (m);
    m.lat.assign ((size_t) m.frames * Net::Z, 0.0f);
    for (int f = 0; f < m.frames; ++f) net.encode (&m.features[(size_t) f * Net::I], &m.lat[(size_t) f * Net::Z]);
}
} // namespace rx

//==============================================================================
// node
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

ResynthXNode::ResynthXNode (const NodeSpec& s) : Node (s) {}

ResynthXNode::~ResynthXNode()
{
    cancel.store (true);
    if (worker.joinable()) worker.join();
}

void ResynthXNode::prepare (float s)
{
    Node::prepare (s);
    vs.clear();
    reserveVoices (voiceReserve);
    // a fresh module plays something at once: a sung vowel, analysed (and learned by the net) in the background
    if (demoPending && modelA() == nullptr && stageV.load() == 0)
    {
        demoPending = false;
        startJob ([this]
        {
            auto a = rx::analyzeAudio (demoSound (48000.0f), 48000.0f, "Demo vowel", &cancel);
            if (a == nullptr) return;
            runTraining (std::shared_ptr<rx::Model> (std::move (a)), nullptr, nullptr);
        });
    }
}

std::vector<float> ResynthXNode::demoSound (float sr)
{
    // a voice-like source: band-limited pulse with vibrato through three formants that move from "a" to "o", plus breath and a soft attack
    const int len = (int) (sr * 3.0f);
    std::vector<float> y ((size_t) len);
    double ph = 0;
    float s1[3][2] {}; Rng rng (77);
    for (int i = 0; i < len; ++i)
    {
        const float t = (float) i / sr;
        const float f0 = 146.83f * std::exp2 (0.012f * std::sin (kTwoPi * 5.2f * t) * std::min (1.0f, t * 1.5f));
        ph += f0 / sr; ph -= std::floor (ph);
        float src = 0;
        for (int h = 1; h * f0 < sr * 0.45f && h < 60; ++h) src += std::sin (kTwoPi * (float) (ph * h)) / (float) h;
        src += rng.nextBi() * 0.05f;
        const float mv = clampf (t / 3.0f, 0.0f, 1.0f);
        const float fc[3] = { rx::lerp (730.0f, 570.0f, mv), rx::lerp (1090.0f, 840.0f, mv), rx::lerp (2440.0f, 2410.0f, mv) };
        const float gn[3] = { 1.0f, 0.5f, 0.25f };
        float out = 0;
        for (int k = 0; k < 3; ++k)
        {
            const float w0 = kTwoPi * fc[k] / sr, al = std::sin (w0) / (2.0f * 8.0f);
            const float yy = (al * src + 2.0f * std::cos (w0) * s1[k][0] - (1.0f - al) * s1[k][1]) / (1.0f + al);
            s1[k][1] = s1[k][0]; s1[k][0] = yy;
            out += yy * gn[k];
        }
        const float env = std::min (1.0f, t * 12.0f) * std::min (1.0f, (3.0f - t) * 4.0f);
        y[(size_t) i] = out * env * 0.35f;
    }
    return y;
}

void ResynthXNode::reserveVoices (int n)
{
    vs.ensure (n, [] (V& v, int i) { v.rng = Rng (0x9e3779b9u * (uint32_t) (i + 1)); });
    while ((int) ogp.size() < n * kMaxUni) ogp.push_back (std::make_unique<ogmodel::Player>());   // v29.31 one per unison voice
    if ((int) ogPrev.size() < n) ogPrev.resize ((size_t) n, -1.0);
    if ((int) ogZone.size() < n) ogZone.resize ((size_t) n, -1);
}

void ResynthXNode::startJob (std::function<void()> fn)
{
    cancel.store (true);
    if (worker.joinable()) worker.join();
    cancel.store (false);
    stageV.store (1); progressV.store (0.0f);
    worker = std::thread ([this, fn] { fn(); });
}

void ResynthXNode::runTraining (std::shared_ptr<rx::Model> a, std::shared_ptr<rx::Model> b, std::shared_ptr<rx::Net> pre)
{
    // playable at once (without the net) while it learns
    {
        std::lock_guard<std::mutex> g (lock);
        uiA = a; uiB = b; uiNet = nullptr;
        ready = std::make_unique<Bundle> (Bundle { a, b, nullptr, nullptr, nullptr });
    }
    // v29.30 the shared OG Model (cached per audio content): Synthesis = OG Model plays it
    std::shared_ptr<const ogmodel::Model> og, ogB;
    if (b != nullptr && ! b->fromImage && b->mono.size() > 64)
        ogB = ogmodel::get (b->channel (0), b->channel (1), (int) b->mono.size(), b->sampleRate);   // v29.34 for Morph "Partials (glide)"
    if (a != nullptr && ! a->fromImage && a->mono.size() > 64)
    {
        og = ogmodel::get (a->channel (0), a->channel (1), (int) a->mono.size(), a->sampleRate);
        std::lock_guard<std::mutex> g (lock);
        if (ready != nullptr) { ready->og = og; ready->ogB = ogB; }
        else ready = std::make_unique<Bundle> (Bundle { a, b, nullptr, og, ogB });
    }
    // v29.30 automatic setup on drop: the OG Model engine; a one-shot holds while the key is down, a sustained / looping
    // sound loops
    if (og != nullptr && autoSetup.exchange (false))
    {
        setParam (pSynthesis, 2.0f);
        setParam (pHoldMode, og->decays ? 1.0f : 0.0f);
        setParam (pPlay, og->decays ? 0.0f : 1.0f);
    }
    if (a == nullptr) { stageV.store (0); return; }
    stageV.store (2);
    auto net = pre;
    if (net == nullptr)
    {
        net = std::make_shared<rx::Net>();
        const int frames = a->frames + (b ? b->frames : 0);
        const int steps = std::clamp (1500 + frames, 2000, 5000);
        if (! rx::train (*net, { a.get(), b.get() }, steps, &progressV, &cancel)) { if (! cancel.load()) stageV.store (0); return; }
    }
    auto a2 = std::make_shared<rx::Model> (*a);
    rx::encodeAll (*net, *a2);
    std::shared_ptr<rx::Model> b2;
    if (b) { b2 = std::make_shared<rx::Model> (*b); rx::encodeAll (*net, *b2); }
    if (cancel.load()) return;
    {
        std::lock_guard<std::mutex> g (lock);
        uiA = a2; uiB = b2; uiNet = net;
        ready = std::make_unique<Bundle> (Bundle { a2, b2, net, og, ogB });
    }
    stageV.store (0);
}

void ResynthXNode::loadAudio (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right)
{
    demoPending = false;
    savedNet.clear();
    startJob ([this, mono = std::move (mono), right = std::move (right), sampleRate, name] () mutable
    {
        auto a = rx::analyzeAudio (std::move (mono), sampleRate, name, &cancel, std::move (right));
        if (a == nullptr) return;
        runTraining (std::shared_ptr<rx::Model> (std::move (a)), std::const_pointer_cast<rx::Model> (modelB()), nullptr);
    });
}

void ResynthXNode::loadAudioB (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right)
{
    demoPending = false;
    savedNet.clear();
    startJob ([this, mono = std::move (mono), right = std::move (right), sampleRate, name] () mutable
    {
        auto b = rx::analyzeAudio (std::move (mono), sampleRate, name, &cancel, std::move (right));
        if (b == nullptr) return;
        runTraining (std::const_pointer_cast<rx::Model> (modelA()), std::shared_ptr<rx::Model> (std::move (b)), nullptr);
    });
}

void ResynthXNode::loadImage (int w, int h, std::vector<float> lum, std::vector<float> pan, const std::string& name)
{
    demoPending = false;
    savedNet.clear();
    startJob ([this, w, h, lum = std::move (lum), pan = std::move (pan), name] () mutable
    {
        auto a = rx::fromImage (w, h, std::move (lum), std::move (pan), name);
        if (a == nullptr) { stageV.store (0); return; }
        runTraining (std::shared_ptr<rx::Model> (std::move (a)), std::const_pointer_cast<rx::Model> (modelB()), nullptr);
    });
}

void ResynthXNode::loadModelB (std::shared_ptr<rx::Model> b)
{
    demoPending = false;
    savedNet.clear();
    startJob ([this, b] { runTraining (std::const_pointer_cast<rx::Model> (modelA()), b, nullptr); });
}

void ResynthXNode::clearB()
{
    savedNet.clear();
    startJob ([this] { runTraining (std::const_pointer_cast<rx::Model> (modelA()), nullptr, nullptr); });
}

void ResynthXNode::retrain()
{
    savedNet.clear();
    startJob ([this] { runTraining (std::const_pointer_cast<rx::Model> (modelA()), std::const_pointer_cast<rx::Model> (modelB()), nullptr); });
}

void ResynthXNode::collectGarbage()
{
    std::unique_ptr<Bundle> r;
    { std::lock_guard<std::mutex> g (lock); r = std::move (ready); }
    if (r) pub.publish (std::move (r));
    pub.collect();
}

bool ResynthXNode::waitReady (int timeoutMs)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count() < timeoutMs)
    {
        collectGarbage();
        if (stageV.load() == 0) { if (worker.joinable()) worker.join(); collectGarbage(); return true; }
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    }
    return false;
}

//------------------------------------------------------------------------------
static void saveSource (ExtraData& d, const rx::Model& m, const std::string& pre)
{
    d.strings[pre + "name"] = m.name;
    if (m.fromImage)
    {
        d.arrays[pre + "imgWH"] = { (float) m.imgW, (float) m.imgH, m.duration };
        d.arrays[pre + "imgLum"] = m.imgLum;
        d.arrays[pre + "imgPan"] = m.imgPan;
    }
    else
    {
        d.arrays[pre + "mono"] = m.left.empty() ? m.mono : m.left;
        if (! m.right.empty()) d.arrays[pre + "right"] = m.right;
        d.arrays[pre + "sr"] = { m.sampleRate };
    }
}

static std::shared_ptr<rx::Model> loadSource (const ExtraData& d, const std::string& pre, const std::atomic<bool>* cancel)
{
    auto nm = d.strings.find (pre + "name");
    const std::string name = nm != d.strings.end() ? nm->second : "Sound";
    auto wh = d.arrays.find (pre + "imgWH"), lum = d.arrays.find (pre + "imgLum"), pan = d.arrays.find (pre + "imgPan");
    if (wh != d.arrays.end() && wh->second.size() >= 3 && lum != d.arrays.end())
    {
        const int w = (int) wh->second[0], h = (int) wh->second[1];
        auto m = rx::fromImage (w, h, lum->second, pan != d.arrays.end() ? pan->second : std::vector<float>(), name, wh->second[2]);
        return m ? std::shared_ptr<rx::Model> (std::move (m)) : nullptr;
    }
    auto mono = d.arrays.find (pre + "mono"), sr = d.arrays.find (pre + "sr");
    if (mono == d.arrays.end() || mono->second.empty()) return nullptr;
    auto right = d.arrays.find (pre + "right");
    auto m = rx::analyzeAudio (mono->second, sr != d.arrays.end() && ! sr->second.empty() ? sr->second[0] : 48000.0f, name, cancel, right == d.arrays.end() ? std::vector<float>() : right->second);
    return m ? std::shared_ptr<rx::Model> (std::move (m)) : nullptr;
}

namespace rx
{
const SpectralLut& lutPreset (int i)
{
    static const auto tables = []
    {
        std::array<SpectralLut, kLutPresets> t {};
        for (int r = 0; r < SpectralLut::NL; ++r)
            for (int c = 0; c < SpectralLut::NF; ++c)
            {
                const float db = SpectralLut::rowDb (r), hz = SpectralLut::colHz (c), oct = std::log2 (hz / 1000.0f);
                const int k = r * SpectralLut::NF + c;
                // 1 compressor: 4:1 above -36 dB, +6 dB make-up
                t[1].gainDb[k] = (db > -36.0f ? -(db + 36.0f) * 0.75f : 0.0f) + 6.0f;
                // 2 upward compressor: quiet partials (below -48 dB) lifted 2:1, at most +24 dB
                t[2].gainDb[k] = db < -48.0f ? std::min (24.0f, (-48.0f - db) * 0.5f) : 0.0f;
                // 3 expander / gate: below -60 dB pushed down 3:1 (noise-floor partials disappear)
                t[3].gainDb[k] = db < -60.0f ? std::max (-48.0f, (db + 60.0f) * 2.0f) : 0.0f;
                // 4 smile EQ: +6 dB at 50 Hz and 12 kHz, -3 dB around 1 kHz
                t[4].gainDb[k] = -3.0f + 9.0f * std::min (1.0f, (oct * oct) / 16.0f);
                // 5 loud partials up, quiet partials down (level-dependent pitch: +-7 semitones)
                t[5].semis[k] = std::clamp ((db + 48.0f) / 48.0f, -1.0f, 1.0f) * 7.0f;
                // 6 octave fold: above 2 kHz down an octave (soft over 1.4 .. 2.8 kHz), level kept
                t[6].semis[k] = -12.0f * std::clamp ((hz - 1400.0f) / 1400.0f, 0.0f, 1.0f);
                // 7 inharmonic stretch: partials spread like a stiff string / bell, +2 semitones per octave above 200 Hz
                t[7].semis[k] = std::max (0.0f, 2.0f * std::log2 (hz / 200.0f));
                // 8 quiet shimmer: quiet partials (below -50 dB) an octave up and lifted
                { const float q = std::clamp ((-44.0f - db) / 12.0f, 0.0f, 1.0f); t[8].semis[k] = 12.0f * q; t[8].gainDb[k] = 9.0f * q; }
            }
        return t;
    }();
    return tables[(size_t) std::clamp (i, 0, kLutPresets - 1)];
}
} // namespace rx

void ResynthXNode::saveExtra (ExtraData& d) const
{
    auto a = modelA(); auto b = modelB(); auto n = net();
    const bool demo = a && a->name == "Demo vowel" && ! a->fromImage;
    if (a && ! demo) saveSource (d, *a, "rxA_");
    if (b) saveSource (d, *b, "rxB_");
    if (n && n->trained && ! demo) d.arrays["rxNet"] = n->save();
    { const auto pm = paintCopy(); if (! pm.empty()) d.arrays["ogPaint"] = pm.dB; }   // v29.30
    {   // v29.10 custom LUT (only when edited)
        const auto t = customLut();
        bool any = false; for (int i = 0; i < rx::SpectralLut::NL * rx::SpectralLut::NF && ! any; ++i) any = t.gainDb[i] != 0.0f || t.semis[i] != 0.0f;
        if (any)
        {
            std::vector<float> v (t.gainDb, t.gainDb + rx::SpectralLut::NL * rx::SpectralLut::NF);
            v.insert (v.end(), t.semis, t.semis + rx::SpectralLut::NL * rx::SpectralLut::NF);
            d.arrays["rxLut"] = std::move (v);
        }
    }
}

void ResynthXNode::loadExtra (const ExtraData& d)
{
    if (auto it = d.arrays.find ("ogPaint"); it != d.arrays.end() && it->second.size() == (size_t) ogmodel::PaintMap::kCols * ogmodel::kBands)
    { ogmodel::PaintMap pm; pm.dB = it->second; setPaint (pm); }   // v29.30
    if (auto it = d.arrays.find ("rxLut"); it != d.arrays.end() && it->second.size() == (size_t) (2 * rx::SpectralLut::NL * rx::SpectralLut::NF))
    {
        rx::SpectralLut t; const int n = rx::SpectralLut::NL * rx::SpectralLut::NF;
        std::copy (it->second.begin(), it->second.begin() + n, t.gainDb); std::copy (it->second.begin() + n, it->second.end(), t.semis);
        setCustomLut (t);
    }
    if (d.arrays.find ("rxA_mono") == d.arrays.end() && d.arrays.find ("rxA_imgLum") == d.arrays.end() && d.arrays.find ("rxB_mono") == d.arrays.end()
        && d.arrays.find ("rxB_imgLum") == d.arrays.end()) return;          // nothing saved: keep (or make) the demo
    demoPending = false;
    std::shared_ptr<rx::Net> pre;
    if (auto it = d.arrays.find ("rxNet"); it != d.arrays.end())
    {
        auto n = std::make_shared<rx::Net>();
        if (n->load (it->second)) pre = n;
    }
    startJob ([this, d, pre]
    {
        auto a = loadSource (d, "rxA_", &cancel);
        auto b = loadSource (d, "rxB_", &cancel);
        if (cancel.load()) return;
        runTraining (a, b, a ? pre : nullptr);
    });
}

//------------------------------------------------------------------------------
void ResynthXNode::noteOn (int v, const VoiceInfo&)
{
    auto* V_ = vs.get (v);
    if (V_ == nullptr) return;
    auto& s = *V_;
    const Bundle* B = pub.peekAudio();
    const int F = B && B->a ? B->a->frames : 1;
    s.pos = (double) (clampf (p (pPosition), 0.0f, 1.0f) * (float) std::max (0, F - 1));
    s.dir = 1; s.active = true; s.fieldT = 0;
    if (v >= 0 && v < (int) ogPrev.size()) ogPrev[(size_t) v] = -1.0;   // v29.30 the OG player restarts
    if (v >= 0 && v < (int) ogZone.size()) ogZone[(size_t) v] = -1;
    s.attacks = {};
    s.attackEnd = -1.0;
}

// v29.18: B's frame for A's frame. Align Attacks: piecewise-linear between the two sounds' detected attacks (n-th attack of A
// meets the n-th attack of B), so a morph keeps the hits together; otherwise proportional (same relative position).
static float bFrameFor (const rx::Model& A, const rx::Model& Bm, float posA, bool align)
{
    const float FA = (float) std::max (1, A.frames - 1), FB = (float) std::max (1, Bm.frames - 1);
    const size_t M = align ? std::min (A.onsetFrame.size(), Bm.onsetFrame.size()) : 0;
    if (M == 0) return posA / FA * FB;
    float xa0 = 0, xb0 = 0;
    for (size_t j = 0; j <= M; ++j)
    {
        const float xa1 = j < M ? (float) A.onsetFrame[j] : FA, xb1 = j < M ? (float) Bm.onsetFrame[j] : FB;
        if (posA <= xa1 || j == M)
        {
            const float u = xa1 > xa0 ? std::clamp ((posA - xa0) / (xa1 - xa0), 0.0f, 1.0f) : 0.0f;
            return std::clamp (xb0 + u * (xb1 - xb0), 0.0f, FB);
        }
        xa0 = xa1; xb0 = xb1;
    }
    return FB;
}

void ResynthXNode::aspects (const Bundle& B, float posA, float morph, float neural, const float* latOff, Aspects& out) const noexcept
{
    // v16.10: the net works on every aspect of the sound. It is applied as a CHANGE: decode (the modified code) - decode (this
    // frame's code) - so Neural can stay on: with no morph / offset / drift the sound is exactly the analysed one.
    constexpr int I = rx::Net::I, Z = rx::Net::Z;
    out = Aspects {};
    const rx::Model& A = *B.a;
    if ((int) A.features.size() != A.frames * I) return;
    const int i0 = std::clamp ((int) posA, 0, A.frames - 1), i1 = std::min (A.frames - 1, i0 + 1);
    const float t = clampf (posA - (float) i0, 0.0f, 1.0f);
    float FA[I];
    for (int i = 0; i < I; ++i) FA[i] = rx::lerp (A.features[(size_t) i0 * I + (size_t) i], A.features[(size_t) i1 * I + (size_t) i], t);
    const rx::Model* Bm = B.b.get();
    const bool haveNet = B.net && B.net->trained && (int) A.lat.size() == A.frames * Z;
    const float nw = haveNet ? neural : 0.0f;
    float delta[I] {};
    int j0 = 0, j1 = 0; float u = 0;
    const bool haveB = Bm != nullptr && Bm->frames > 0 && (int) Bm->features.size() == Bm->frames * I;
    if (haveB)
    {
        const float pb = bFrameFor (A, *Bm, posA, pi (pAlign) == 1);
        j0 = std::clamp ((int) pb, 0, Bm->frames - 1); j1 = std::min (Bm->frames - 1, j0 + 1); u = clampf (pb - (float) j0, 0.0f, 1.0f);
        if (morph > 0.0f && nw < 1.0f)
            for (int i = 0; i < I; ++i)      // classic morph: straight towards B's features
                delta[i] += (1.0f - nw) * morph * (rx::lerp (Bm->features[(size_t) j0 * I + (size_t) i], Bm->features[(size_t) j1 * I + (size_t) i], u) - FA[i]);
    }
    if (nw > 0.0f)
    {
        float z0[Z], z[Z];
        for (int q = 0; q < Z; ++q) z0[q] = rx::lerp (A.lat[(size_t) i0 * Z + (size_t) q], A.lat[(size_t) i1 * Z + (size_t) q], t);
        for (int q = 0; q < Z; ++q) z[q] = z0[q];
        if (haveB && morph > 0.0f && (int) Bm->lat.size() == Bm->frames * Z)
            for (int q = 0; q < Z; ++q) z[q] = rx::lerp (z0[q], rx::lerp (Bm->lat[(size_t) j0 * Z + (size_t) q], Bm->lat[(size_t) j1 * Z + (size_t) q], u), morph);
        bool moved = false;
        for (int q = 0; q < Z; ++q) { z[q] += latOff[q] * B.net->zStd[q]; moved |= z[q] != z0[q]; }
        if (moved)
        {
            float D0[I], D1[I];
            B.net->decode (z0, D0); B.net->decode (z, D1);
            for (int i = 0; i < I; ++i) delta[i] += nw * (D1[i] - D0[i]);
        }
    }
    for (int b = 0; b < rx::NB; ++b)
    {
        out.tonal[b] = clampf (delta[rx::feat::Tonal + b], -4.0f, 2.3f);
        out.noise[b] = clampf (delta[rx::feat::Noise + b], -4.0f, 2.3f);
    }
    const float voiced = clampf (FA[rx::feat::Voiced] + delta[rx::feat::Voiced], 0.0f, 1.0f);
    out.semis = clampf (delta[rx::feat::Pitch] * 12.0f * (FA[rx::feat::Voiced] > 0.5f ? 1.0f : voiced), -12.0f, 12.0f);
    out.stretch = clampf (delta[rx::feat::Inharm] * 0.25f, -0.15f, 0.15f);
    out.trans = std::exp (clampf (delta[rx::feat::Flux] * 2.5f, -3.0f, 1.5f));
    out.density = std::exp (clampf (delta[rx::feat::Density] * std::log1p ((float) rx::K), -4.0f, 3.0f));
}

void ResynthXNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f);
    auto* sp = vs.get (c.voice);
    if (sp == nullptr || cur == nullptr || cur->a == nullptr || cur->a->frames < 1) return;
    auto& v = *sp;
    const Bundle& B = *cur;
    const rx::Model& A = *B.a;
    const int n = c.n, F = A.frames;
    const bool gate = SG_IN (1, 0)[0] > 0.0f;
    if (! v.active && ! gate && v.env < 1.0e-5f) return;
    v.fieldT += (double) n / (double) c.sr;                                // v29.18 partial field clock
    // envelope
    float envBuf[kMaxBlock];
    {
        const float atk = 1.0f - std::exp (-1.0f / (std::max (0.5f, p (pAttack)) * 0.001f * c.sr));
        const float rel = 1.0f - std::exp (-1.0f / (std::max (1.0f, p (pRelease)) * 0.001f * c.sr));
        for (int i = 0; i < n; ++i)
        {
            const bool g = SG_IN (1, 0)[i] > 0.0f;
            v.env += ((g ? 1.0f : 0.0f) - v.env) * (g ? atk : rel);
            envBuf[i] = v.env;
        }
        if (! gate && v.env < 1.0e-5f) { v.active = false; return; }
    }
    // position
    const int mode = pi (pPlay);
    const double ls = (double) (clampf (p (pLoopStart), 0.0f, 1.0f) * (float) (F - 1));
    const double le = std::max (ls + 1.0, (double) (clampf (p (pLoopEnd), 0.0f, 1.0f) * (float) (F - 1)));
    const bool freeze = SG_IN (8, 0)[0] > 0.5f;
    const double speed = freeze ? 0.0 : (double) SG_IN (3, 0)[0];
    const double adv = speed * (double) A.frameRate / (double) c.sr * (double) n;
    bool ended = false;
    const double prevPos = v.pos;
    if (mode == 3) v.pos += ((double) (clampf (SG_IN (2, 0)[0], 0.0f, 1.0f) * (float) (F - 1)) - v.pos) * 0.25;
    else if (mode == 2)
    {
        v.pos += adv * v.dir;
        if (v.pos >= le) { v.pos = std::max (ls, 2.0 * le - v.pos); v.dir = -1; }
        if (v.pos <= ls && v.dir < 0) { v.pos = std::min (le, 2.0 * ls - v.pos); v.dir = 1; }
    }
    else if (mode == 1)
    {
        v.pos += adv;
        if (v.pos >= le) { v.pos -= (le - ls); v.attackEnd = -1.0; }
        if (v.pos < ls && adv < 0) { v.pos += (le - ls); }
    }
    else
    {
        v.pos += adv;
        if (v.pos >= (double) (F - 1) || v.pos < 0.0) { ended = true; v.pos = std::clamp (v.pos, 0.0, (double) (F - 1)); }
    }
    v.pos = std::clamp (v.pos, 0.0, (double) (F - 1));
    const float pos = (float) v.pos;
    // loop crossfade: blend with the frame one loop earlier near the loop end
    float xw = 0.0f; float pos2 = pos;
    if (mode == 1)
    {
        const double fl = (double) clampf (p (pLoopFade), 0.0f, 0.5f) * (le - ls);
        if (fl > 0.5 && v.pos > le - fl) { xw = (float) ((v.pos - (le - fl)) / fl); pos2 = (float) std::max (0.0, v.pos - (le - ls)); }
    }
    // pitch
    const float root = p (pRoot) > 0.5f ? p (pRoot) : A.rootPitch;
    const float note = SG_IN (0, 0)[0];
    const float ratio = std::exp2 ((note - root + p (pTune) + p (pFine) / 100.0f) / 12.0f);
    const int i0 = std::clamp ((int) pos, 0, F - 1), i1 = std::min (F - 1, i0 + 1);
    const float ft = clampf (pos - (float) i0, 0.0f, 1.0f);
    const float f0 = A.f0[(size_t) (ft < 0.5f ? i0 : i1)];
    const float rootHz = 440.0f * std::exp2 ((root - 69.0f) / 12.0f);
    const float track = clampf (p (pPitchTrack), 0.0f, 1.0f);
    const float trackRatio = (f0 > 0.0f && track < 1.0f) ? std::pow (rootHz / f0, 1.0f - track) : 1.0f;
    const float lockAmount = clampf (p (pLock), 0.0f, 1.0f), stretch = clampf (SG_IN (11, 0)[0], -1.0f, 1.0f);
    const float driftAmount = clampf (SG_IN (10, 0)[0], 0.0f, 1.0f);
    // timbre: neural / morph gains (per band, log) and the formant envelope
    float drift[rx::Net::Z] {};
    if (driftAmount > 0.0f)
    {
        for (int q = 0; q < rx::Net::Z; ++q)
        {
            v.driftV[q] = v.driftV[q] * 0.995f + v.rng.nextBi() * 0.004f;
            v.drift[q] = clampf (v.drift[q] * 0.9995f + v.driftV[q], -1.5f, 1.5f);
            drift[q] = v.drift[q] * driftAmount * 1.5f;
        }
    }
    float latOff[rx::Net::Z] {};
    latOff[0] = clampf (SG_IN (5, 0)[0], -1.0f, 1.0f) * 2.0f;
    latOff[1] = clampf (SG_IN (6, 0)[0], -1.0f, 1.0f) * 2.0f;
    for (int q = 0; q < rx::Net::Z; ++q) latOff[q] += drift[q];
    const float morph = clampf (SG_IN (4, 0)[0], 0.0f, 1.0f), neural = clampf (SG_IN (9, 0)[0], 0.0f, 1.0f);
    Aspects asp;
    const bool partialMorph = pi (pMorphMode) == 1 && B.b != nullptr && B.b->frames > 0 && morph > 0.0f;
    aspects (B, pos, partialMorph ? 0.0f : morph, neural, latOff, asp);
    // v29.18 partial-level morph: B's partials by harmonic number at the (aligned) B frame; A's partials take B's level and
    // glide to B's frequency (geometric interpolation); harmonics only B has are added in the harmonic engine
    static thread_local std::array<float, rx::K> bAmp {}, bRat {};
    int bTop = 0;
    if (partialMorph)
    {
        const rx::Model& Bm = *B.b;
        const float pb = bFrameFor (A, Bm, pos, pi (pAlign) == 1);
        const int j0 = std::clamp ((int) pb, 0, Bm.frames - 1), j1 = std::min (Bm.frames - 1, j0 + 1); const float u = clampf (pb - (float) j0, 0.0f, 1.0f);
        const float bf0 = Bm.f0[(size_t) (u < 0.5f ? j0 : j1)] > 0.0f ? Bm.f0[(size_t) (u < 0.5f ? j0 : j1)] : 440.0f * std::exp2 ((Bm.rootPitch - 69.0f) / 12.0f);
        std::fill (bAmp.begin(), bAmp.end(), 0.0f);
        for (int q = 0; q < 2; ++q)
        {
            const int j = q == 0 ? j0 : j1; const float wq = q == 0 ? 1.0f - u : u;
            if (wq <= 0.0f) continue;
            for (int k = 0; k < rx::K - rx::NC; ++k)
            {
                const size_t i = (size_t) j * rx::K + (size_t) k;
                const float a = Bm.am[i], hz = Bm.fr[i];
                if (a <= 0.0f || hz <= 0.0f) continue;
                const int h = (int) std::lround (hz / bf0);
                if (h < 1 || h > rx::K) continue;
                bAmp[(size_t) h - 1] += wq * a; bRat[(size_t) h - 1] = hz / bf0; bTop = std::max (bTop, h);
            }
        }
    }
    float E[rx::NB];
    for (int b = 0; b < rx::NB; ++b) E[b] = rx::lerp (A.timbre[(size_t) i0 * rx::NB + (size_t) b], A.timbre[(size_t) i1 * rx::NB + (size_t) b], ft) + asp.tonal[b];
    v.semis += (asp.semis - v.semis) * 0.3f;                                   // pitch changes from the net glide a little
    const float pitchMul = std::exp2 (v.semis / 12.0f);
    // v29.30 Synthesis = OG Model: the shared engine plays the sample's OG Model (sines + noise + original attacks),
    // with this module's controls mapped onto it (Partials, Tonal, Noisiness, Transients, Formant, Formant Shift,
    // Brightness = tilt, Stretch, Drift = motion, Freeze, Position / Speed / Loop, Attack / Release, Level)
    if (pi (pSynthesis) == 2 && B.og != nullptr && B.og->frames > 0 && (c.voice + 1) * kMaxUni <= (int) ogp.size())
    {
        const ogmodel::Model& M = *B.og;
        const double toSrc = M.sr / std::max (1.0f, A.frameRate);          // rx frames -> source samples
        double from = prevPos * toSrc;
        double to = v.pos * toSrc;
        double& last = ogPrev[(size_t) c.voice];
        int& zone = ogZone[(size_t) c.voice];
        const int U = std::clamp (pi (pUnison), 1, kMaxUni);
        // v29.31 multi-zone: a new note picks the zone (note of the phrase) nearest to the played key and starts there;
        // the key is then pitched relative to that zone's own note
        const bool zonesOn = pi (pZones) == 1 && ! M.zones.empty();
        if (last < 0.0)
        {
            zone = -1;
            if (zonesOn)
            {
                float bd = 1e9f;
                for (size_t z = 0; z < M.zones.size(); ++z) { const float d = std::abs (M.zones[z].midi - note); if (d < bd) { bd = d; zone = (int) z; } }
                from = (double) M.zones[(size_t) zone].start; to = from + (to - prevPos * toSrc);
                v.pos = to / toSrc;
            }
        }
        if (zone >= 0 && zonesOn)
        {   // hold at the end of the zone while the key is down; stop there after release
            const double ze = (double) M.zones[(size_t) zone].end - 0.01 * M.sr;
            if (to >= ze) { to = std::max (from, ze); v.pos = to / toSrc; if (! gate) ended = true; }
        }
        // v29.30 Hold macro: Hold = stop at the sustain point while the key is down (release plays on); Freeze = stay put
        const int holdMode = pi (pHoldMode);
        if (holdMode == 2) { to = from; v.pos = prevPos; }
        else if (holdMode == 1 && gate && to > from && to >= (double) M.sustain) { to = std::max (from, std::min (to, (double) std::max (M.sustain, 1))); v.pos = to / toSrc; }
        if (last < 0.0 || std::abs (from - last) > 0.05 * M.sr)   // note start / loop wrap / scan jump
            for (int u = 0; u < U; ++u) ogp[(size_t) (c.voice * kMaxUni + u)]->start (M, from, (uint32_t) c.voice * 131u + 7u + 7919u * (uint32_t) u);
        ogmodel::Settings st;
        st.rho = ratio * trackRatio * pitchMul;
        if (zone >= 0 && zonesOn) st.rho = std::exp2 ((note - M.zones[(size_t) zone].midi + p (pTune) + p (pFine) / 100.0f) / 12.0f) * pitchMul;
        // v29.31 neural / latent / morph: the same per-band timbre gains the Tracked engine uses, resampled to the model bands
        float tLn[ogmodel::kBands], nLn[ogmodel::kBands];
        for (int b2 = 0; b2 < ogmodel::kBands; ++b2)
        {
            const float hz = std::sqrt (M.bandHz[b2] * M.bandHz[b2 + 1]);
            const float bp = rx::bandPos (hz);
            tLn[b2] = rx::bandAt (asp.tonal, bp); nLn[b2] = rx::bandAt (asp.noise, bp);
        }
        st.tonalLn = tLn; st.noiseLn = nLn;

        st.formant = clampf (p (pFormant), 0.0f, 1.0f);
        st.formantShift = std::exp2 (clampf (SG_IN (7, 0)[0], -24.0f, 24.0f) / 12.0f);
        st.tonal = p (pTonal); st.noise = p (pNoise); st.transients = clampf (p (pTrans) * asp.trans, 0.0f, 1.0f);   // v29.34: with the net's / morph's attack gain (it was overwritten here)
        st.shape.tilt = clampf (SG_IN (12, 0)[0], -12.0f, 12.0f);
        st.shape.stretch = clampf (SG_IN (11, 0)[0], -1.0f, 1.0f);
        st.shape.motion = clampf (SG_IN (10, 0)[0], 0.0f, 1.0f);
        st.shape.maxPartials = std::clamp (pi (pPartials), 1, ogmodel::kMaxSlots);
        st.paint = &paintBuf[paintIdx.load (std::memory_order_acquire)];
        {   // v29.30 macros: Tone/Noise balance (-1 = only partials, +1 = only noise); Real/Synthetic (0 = original attacks
            // and exact phases, 1 = fully resynthesised and alive: no original attacks, slow partial motion)
            const float tn = clampf (p (pToneNoise), -1.0f, 1.0f), rs = clampf (p (pRealSynth), 0.0f, 1.0f);
            if (tn > 0.0f) st.tonal *= 1.0f - tn; else st.noise *= 1.0f + tn;
            st.transients *= 1.0f - rs;
            st.shape.motion = std::max (st.shape.motion, 0.5f * rs);
        }
        if (partialMorph && B.ogB != nullptr)
        {   // v29.34 Morph Mode "Partials (glide)" on the OG Model: A's partials glide to B's, A's original attacks fade with it
            const rx::Model& Bm = *B.b;
            st.morphB = B.ogB.get(); st.morph = morph;
            st.morphPos = (double) bFrameFor (A, Bm, (float) (to / toSrc), pi (pAlign) == 1) * B.ogB->sr / std::max (1.0f, Bm.frameRate);
            st.refA = rootHz; st.refB = 440.0f * std::exp2 ((Bm.rootPitch - 69.0f) / 12.0f);
            st.transients *= 1.0f - morph;
        }
        const double advance = (to - from) / std::max (1, n);
        const float lvl = p (pLevel);
        float tl[64], tr[64];
        // v29.32 the rest of Spectra X's partial controls on the shared engine: Blur, Harmonic Lock, the spectral LUT and
        // the per-partial modulation field (one hook per partial: harmonic number, output Hz, level -> gain, Hz factor)
        st.blur = clampf (p (pBlur), 0.0f, 1.0f);
        st.noisiness = clampf (p (pNoise), 0.0f, 2.0f);
        struct HookCtx { const rx::SpectralLut* lut = nullptr; float lutAmt = 0, lutFreqMul = 1, lutLevelOff = 0, level = 1, lock = 0; bool lutOn = false, fieldOn = false; pfield::Field field; double t = 0; } hc;
        {
            const int lutSel = std::clamp (pi (pLut), 0, rx::kLutPresets - 1);
            hc.lutAmt = clampf (SG_IN (13, 0)[0], 0.0f, 1.0f);
            hc.lutOn = lutSel != 0 && hc.lutAmt > 0.0f;
            hc.lut = lutSel == rx::kLutPresets - 1 ? &lutBuf[lutIdx.load (std::memory_order_acquire)] : &rx::lutPreset (lutSel);
            hc.lutFreqMul = std::exp2 (-clampf (p (pLutFreq), -4.0f, 4.0f)); hc.lutLevelOff = -clampf (p (pLutLevel), -48.0f, 48.0f);
            const int b0 = pField0;
            hc.field.amount = clampf (p (b0), 0, 1); hc.field.attack = std::max (0.0f, p (b0 + 1)); hc.field.attackTilt = p (b0 + 2); hc.field.decay = std::max (0.02f, p (b0 + 3));
            hc.field.decayTilt = p (b0 + 4); hc.field.sustain = clampf (p (b0 + 5), 0, 1); hc.field.rate = p (b0 + 6); hc.field.rateSpread = p (b0 + 7); hc.field.phaseSpread = p (b0 + 8);
            hc.field.ampDepth = clampf (p (b0 + 9), 0, 1); hc.field.pitchCents = p (b0 + 10); hc.field.oddEven = p (b0 + 11); hc.field.focus = p (b0 + 12); hc.field.width = p (b0 + 13);
            hc.fieldOn = hc.field.active(); hc.t = v.fieldT; hc.level = lvl;
            hc.lock = clampf (p (pLock), 0.0f, 1.0f);
        }
        if (hc.lutOn || hc.fieldOn || hc.lock > 0.0f)
        {
            st.hookCtx = &hc;
            st.hook = [] (const void* cx, float h, float hz, float level, float& gain, float& hzMul)
            {
                const auto& k = *static_cast<const HookCtx*> (cx);
                if (k.lock > 0.0f && h >= 0.5f) hzMul *= std::pow (std::max (1.0f, std::round (h)) / h, k.lock);   // pull towards the harmonic series
                if (k.fieldOn) { float fg, fm; k.field.eval (h, k.t, fg, fm); gain *= fg; hzMul *= fm; }
                if (k.lutOn)
                {
                    const float db = 20.0f * std::log10 (std::max (level * k.level, 1.0e-6f)) + k.lutLevelOff;
                    float g, stp; k.lut->lookup (hz * hzMul * k.lutFreqMul, db, g, stp);
                    gain *= std::exp (k.lutAmt * g * 0.11513f); hzMul *= std::exp2 (k.lutAmt * stp / 12.0f);
                }
            };
        }
        // v29.31 unison: U players, detuned over +-Detune x 35 cents, spread over the stereo field by Stereo
        const float det = clampf (p (pDetune), 0.0f, 1.0f), wid = clampf (p (pStereo), 0.0f, 1.0f), ug = 1.0f / std::sqrt ((float) U);
        const float rho0 = st.rho;
        for (int u = 0; u < U; ++u)
        {
            auto& P = *ogp[(size_t) (c.voice * kMaxUni + u)];
            const float spreadPosition = U == 1 ? 0.0f : (float) u / (float) (U - 1) * 2.0f - 1.0f;
            st.rho = rho0 * std::exp2 (spreadPosition * det * 0.35f / 12.0f);
            if (u > 0) st.transients = 0.0f;                          // the original attack once, not U times
            const float gl = ug * std::sqrt (0.5f * (1.0f - spreadPosition * wid)) * 1.41421f, gr = ug * std::sqrt (0.5f * (1.0f + spreadPosition * wid)) * 1.41421f;
            P.pos = from;
            for (int i = 0; i < n; i += 64)
            {
                const int m = std::min (64, n - i);
                P.render (M, st, tl, tr, m, advance, c.sr);
                for (int t = 0; t < m; ++t)
                {
                    const float g = envBuf[i + t] * lvl * (ended ? 0.0f : 1.0f);
                    if (u == 0) { SG_OUT (0, 0)[i + t] = 0.0f; SG_OUT (0, 1)[i + t] = 0.0f; }
                    SG_OUT (0, 0)[i + t] += tl[t] * g * gl; SG_OUT (0, 1)[i + t] += tr[t] * g * gr;
                }
            }
        }
        last = to;
        head.store (pos);
        activePartials.store ((int) std::min<size_t> (M.live[(size_t) M.frameAt (to)].size(), (size_t) st.shape.maxPartials) * U, std::memory_order_relaxed);   // v29.32 the editor's partial count
        return;
    }
    const float stretchAll = stretch * 0.1f + asp.stretch;
    const float preserve = clampf (p (pFormant), 0.0f, 1.0f);
    const float fsh = std::exp2 (clampf (SG_IN (7, 0)[0], -24.0f, 24.0f) / 12.0f);
    const bool formantOn = preserve > 0.0f || std::abs (fsh - 1.0f) > 1.0e-4f;
    const float bright = clampf (SG_IN (12, 0)[0], -12.0f, 12.0f);
    // v29.10 spectral LUT
    const int lutSel = std::clamp (pi (pLut), 0, rx::kLutPresets - 1);
    const float lutAmt = clampf (SG_IN (13, 0)[0], 0.0f, 1.0f);
    const bool lutOn = lutSel != 0 && lutAmt > 0.0f;
    const rx::SpectralLut& lut = lutSel == rx::kLutPresets - 1 ? lutBuf[lutIdx.load (std::memory_order_acquire)] : rx::lutPreset (lutSel);
    const float lutFreqMul = std::exp2 (-clampf (p (pLutFreq), -4.0f, 4.0f)), lutLevelOff = -clampf (p (pLutLevel), -48.0f, 48.0f);
    const int maxRank = std::clamp ((int) std::lround ((float) std::clamp (pi (pPartials), 1, rx::K) * asp.density), 1, rx::K);
    const bool harmonicEngine = pi (pSynthesis) != 0;
    const float tonal = p (pTonal), level = p (pLevel);
    const float blur = clampf (p (pBlur), 0.0f, 1.0f);
    const float blurC = blur > 0.0f ? std::pow (blur, 0.35f) * 0.985f : 0.0f;
    const int U = std::clamp (pi (pUnison), 1, kMaxUni);
    const float detune = p (pDetune), stereo = clampf (p (pStereo), 0.0f, 1.0f);
    const float uniG = 1.0f / std::sqrt ((float) U);
    const float nyq = 0.45f * c.sr;
    const float transLvl = p (pTrans) * asp.trans;
    // v29.18 partial field and unison detune settings
    pfield::Field field;
    {
        const int b0 = pField0;
        field.amount = clampf (p (b0), 0, 1); field.attack = std::max (0.0f, p (b0 + 1)); field.attackTilt = p (b0 + 2); field.decay = std::max (0.02f, p (b0 + 3));
        field.decayTilt = p (b0 + 4); field.sustain = clampf (p (b0 + 5), 0, 1); field.rate = p (b0 + 6); field.rateSpread = p (b0 + 7); field.phaseSpread = p (b0 + 8);
        field.ampDepth = clampf (p (b0 + 9), 0, 1); field.pitchCents = p (b0 + 10); field.oddEven = p (b0 + 11); field.focus = p (b0 + 12); field.width = p (b0 + 13);
    }
    const bool fieldOn = field.active();
    const float beatLock = clampf (p (pBeatLock), 0, 1), detTilt = clampf (p (pDetTilt), -1, 1), detRnd = clampf (p (pDetRnd), 0, 1);
    const bool advDetune = beatLock > 0.0f || detTilt != 0.0f || detRnd > 0.0f;
    // ---- partial / harmonic targets for this block (up to K=1200)
    const float* FR0 = &A.fr[(size_t) i0 * rx::K]; const float* FR1 = &A.fr[(size_t) i1 * rx::K];
    const float* AM0 = &A.am[(size_t) i0 * rx::K]; const float* AM1 = &A.am[(size_t) i1 * rx::K];
    const bool hasBw = (int) A.bw.size() == F * rx::K;
    const float* BW0 = hasBw ? &A.bw[(size_t) i0 * rx::K] : nullptr; const float* BW1 = hasBw ? &A.bw[(size_t) i1 * rx::K] : nullptr;
    const float noisiness = p (pNoise);                                      // v30: scales every partial's bandwidth
    const bool spatial = A.fieldStereo.active() || (B.b && B.b->fieldStereo.active() && morph > 0);
    const int stereoB = spatial && B.b ? std::clamp ((int) bFrameFor (A, *B.b, pos, pi (pAlign) == 1), 0, B.b->frames - 1) : 0;
    const float* PN0 = A.pan.empty() ? nullptr : &A.pan[(size_t) i0 * rx::K];
    const uint16_t* RK0 = &A.rank[(size_t) i0 * rx::K]; const uint16_t* RK1 = &A.rank[(size_t) i1 * rx::K];
    const float* AMx = nullptr; const float* FRx = nullptr;
    if (xw > 0.0f) { const int x0 = std::clamp ((int) std::lround (pos2), 0, F - 1); AMx = &A.am[(size_t) x0 * rx::K]; FRx = &A.fr[(size_t) x0 * rx::K]; }
    alignas (32) float outL[kMaxBlock] {}, outR[kMaxBlock] {};
    const float inv = 1.0f / (float) n;
    // gathered (structure-of-arrays) oscillator state of the sounding partials: the sample loop runs 8 partials at a time
    constexpr size_t cap = (size_t) rx::K * (size_t) kMaxUni + 8;
    // Fixed thread-local storage avoids first-use heap allocations in the audio callback.
    static thread_local std::array<float, cap> gzr {}, gzi {}, gwr {}, gwi {}, gaL {}, gaR {}, gdL {}, gdR {};
    static thread_local std::array<int, cap> gk {}, gu {};
    static thread_local std::array<float, cap> gbL {}, gbR {}, geL {}, geR {}, gc {}, gg {}, g1 {}, g2 {};
    static thread_local std::array<uint32_t, cap> gs {};
    static thread_local std::array<int, cap> hk {}, hu {};
    static thread_local std::array<float, cap> hzr {}, hzi {}, hwr {}, hwi {}, haL {}, haR {}, hdL {}, hdR {};
    static thread_local std::array<float, cap> gCos {}, gSin {}, hCos {}, hSin {};
    int mN = 0;                                                              // noisy (bandwidth-enhanced) oscillators
    float harmonicAmp[rx::K] {}, harmonicNoise[rx::K] {};
    float harmonicPan[rx::K] {}, harmonicPanWeight[rx::K] {};
    const float harmonicBase = f0 > 0.0f ? f0 : rootHz;
    if (harmonicEngine && harmonicBase > 1.0f)
    {
        for (int source = 0; source < rx::K - rx::NC; ++source)
        {
            const float a0 = AM0[source], a1 = AM1[source];
            float sourceAmp = rx::lerp (a0, a1, ft);
            float sourceHz = a0 <= 0.0f ? FR1[source] : (a1 <= 0.0f ? FR0[source] : rx::lerp (FR0[source], FR1[source], ft));
            if (AMx != nullptr)
            {
                sourceAmp = sourceAmp * (1.0f - xw) + AMx[source] * xw;
                if (xw > 0.5f && AMx[source] > 0.0f) sourceHz = FRx[source];
            }
            if (sourceAmp <= 0.0f || sourceHz <= 0.0f) continue;
            const int harmonic = (int) std::lround (sourceHz / harmonicBase);
            if (harmonic < 1 || harmonic > maxRank) continue;
            const float exactHz = harmonicBase * (float) harmonic;
            if (std::abs (std::log2 (sourceHz / exactHz)) > 0.045f) continue;
            const int slot = harmonic - 1;
            harmonicAmp[slot] += sourceAmp * sourceAmp;
            if (BW0 != nullptr) harmonicNoise[slot] += sourceAmp * sourceAmp * rx::lerp (BW0[source], BW1[source], ft);
            if (PN0 != nullptr)
            {
                const float pan = PN0[source];
                harmonicPan[slot] += pan * sourceAmp;
                harmonicPanWeight[slot] += sourceAmp;
            }
        }
        for (int h = 0; h < maxRank; ++h)
        {
            if (harmonicAmp[h] > 0.0f) harmonicNoise[h] /= harmonicAmp[h];       // -> bandwidth 0..1
            harmonicAmp[h] = std::sqrt (harmonicAmp[h]);
            if (partialMorph) harmonicAmp[h] += (bAmp[(size_t) h] - harmonicAmp[h]) * morph;   // v29.18
            if (harmonicPanWeight[h] > 1.0e-9f) harmonicPan[h] /= harmonicPanWeight[h];
        }
    }
    int m = 0;
    for (int k = 0; k < rx::K; ++k)
    {
        float fs = 0.0f, a = 0.0f, bwk = 0.0f;
        const bool air = k >= rx::K - rx::NC;
        if (harmonicEngine && ! air)
        {
            fs = harmonicBase * (float) (k + 1);
            a = harmonicAmp[k]; bwk = harmonicNoise[k];
        }
        else
        {
            const float a0 = AM0[k], a1 = AM1[k];
            if (a0 <= 0.0f && a1 <= 0.0f && (AMx == nullptr || AMx[k] <= 0.0f) && ! v.live[k] && v.sm[k] <= 1.0e-7f) continue;
            fs = a0 <= 0.0f ? FR1[k] : (a1 <= 0.0f ? FR0[k] : rx::lerp (FR0[k], FR1[k], ft));
            a = rx::lerp (a0, a1, ft);
            if (AMx != nullptr) { a = a * (1.0f - xw) + AMx[k] * xw; if (xw > 0.5f && AMx[k] > 0.0f) fs = FRx[k]; }
            if (! air && maxRank < rx::K && std::min (RK0[k], RK1[k]) >= maxRank) a = 0.0f;      // only the loudest tracked partials
            if (BW0 != nullptr) bwk = a0 <= 0.0f ? BW1[k] : (a1 <= 0.0f ? BW0[k] : rx::lerp (BW0[k], BW1[k], ft));
        }
        if (air) bwk = 1.0f;
        float target = ended ? 0.0f : a * level;
        float fout = 0.0f, hNum = (float) (k + 1);
        if (target > 0.0f && fs > 0.0f)
        {
            float fsrc = fs;
            if (f0 > 0.0f && (lockAmount > 0.0f || stretchAll != 0.0f))
            {
                const float hn = std::max (1.0f, std::round (fsrc / f0));
                fsrc = rx::lerp (fsrc, f0 * hn, lockAmount);
                if (stretchAll != 0.0f) fsrc = f0 * std::pow (fsrc / f0, 1.0f + stretchAll);
            }
            // v29.18 harmonic number of this partial (for the partial morph, the field and the unison detune)
            hNum = harmonicBase > 1.0f ? std::max (1.0f, fsrc / harmonicBase) : (float) (k + 1);
            if (partialMorph && ! air)
            {
                const int h = std::clamp ((int) std::lround (hNum), 1, rx::K);
                const float ba = bAmp[(size_t) h - 1];
                if (! harmonicEngine) target += (ba * level - target) * morph;     // (the harmonic engine blended its slots)
                if (ba > 0.0f) fsrc = std::exp (rx::lerp (std::log (fsrc), std::log (bRat[(size_t) h - 1] * harmonicBase), morph));
            }
            fout = fsrc * ratio * trackRatio * pitchMul;
            if (fieldOn && ! air) { float fg, fm; field.eval (hNum, v.fieldT, fg, fm); target *= fg; fout *= fm; }
            float lg = rx::bandAt (asp.tonal, rx::bandPos (fs));
            if (formantOn)
            {
                const float es = rx::bandAt (E, rx::bandPos (fs));
                lg += preserve * (rx::bandAt (E, rx::bandPos (fout / fsh)) - es) + (1.0f - preserve) * (rx::bandAt (E, rx::bandPos (fs / fsh)) - es);
            }
            if (bright != 0.0f) lg += bright * 0.11513f * std::log2 (std::max (fout, 20.0f) / 1000.0f);
            if (lutOn && ! air)
            {
                // the partial's place in the map: its output frequency and its level (dBFS), moved by the offsets
                const float db = 20.0f * std::log10 (std::max (a * level, 1.0e-6f)) + lutLevelOff;
                float g, st; lut.lookup (fout * lutFreqMul, db, g, st);
                lg += lutAmt * g * 0.11513f;
                fout *= std::exp2 (lutAmt * st / 12.0f);
            }
            target *= std::exp (clampf (lg, -7.0f, 3.0f));
            if (air) fout = fs * std::pow (ratio * pitchMul, 1.0f - preserve) * fsh;   // the air bank follows the formants, not the pitch
            if (fout > nyq) target = 0.0f;
            else if (fout > nyq * 0.92f) target *= (nyq - fout) / (nyq * 0.08f);
        }
        if (blurC > 0.0f) { v.sm[k] = v.sm[k] * blurC + target * (1.0f - blurC); target = v.sm[k]; }
        else v.sm[k] = target;
        if (target <= 1.0e-7f && ! v.live[k]) continue;
        // bandwidth enhancement: sine part (Tonal) and noise part (Noisiness, shaped per band by the net)
        const float bwc = clampf (bwk, 0.0f, 1.0f);
        const float noiseT = target * std::sqrt (bwc) * noisiness * (fs > 0.0f ? std::exp (clampf (rx::bandAt (asp.noise, rx::bandPos (fs)), -7.0f, 3.0f)) : 1.0f);
        target *= std::sqrt (1.0f - bwc) * tonal;
        if (! v.live[k])
        {
            v.live[k] = true;
            for (int u = 0; u < U; ++u)
            {
                const float ph = v.rng.next01() * kTwoPi; v.zr[u][k] = std::cos (ph); v.zi[u][k] = std::sin (ph); v.aL[u][k] = v.aR[u][k] = 0.0f;
                v.bL[u][k] = v.bR[u][k] = 0.0f; v.n1[u][k] = v.n2[u][k] = 0.0f;
                if (v.seed[u][k] == 0) v.seed[u][k] = 0x9e3779b9u ^ (uint32_t) (k * 7919 + u * 104729 + 1);
            }
        }
        sgstereo::Image image;
        if (spatial) image = A.fieldStereo.at (i0, fs).blend (A.fieldStereo.at (i1, fs), ft);
        if (spatial && B.b && morph > 0) image = image.blend (B.b->fieldStereo.at (stereoB, fs), morph);
        const float phaseCos = spatial ? std::cos (image.phase) : 1.f;
        const float phaseSin = spatial ? std::sin (image.phase) : 0.f;
        const float sourcePan = image.pan + (harmonicEngine ? harmonicPan[k] : (PN0 ? PN0[k] : 0.0f));
        const float basePan = clampf (sourcePan + (U == 1 ? ((k & 1) ? 0.5f : -0.5f) * stereo : 0.0f), -1.0f, 1.0f);
        bool any = false;
        for (int u = 0; u < U; ++u)
        {
            const float spread = U > 1 ? (float) u / (float) (U - 1) * 2.0f - 1.0f : 0.0f;
            float fu = fout * std::exp2 (spread * detune * 30.0f / 1200.0f);
            if (advDetune && U > 1)
            {   // v29.18: Detune Random (per-partial offsets), Beat Lock (0 cents .. 1 equal beating), Detune Tilt (lows vs highs)
                const float o = (1.0f - detRnd) * spread + detRnd * pfield::Field::hash11 (0x68e31da4u + (uint32_t) (k * 4099 + u * 31));
                const float sc = std::pow (hNum, -beatLock) * std::exp2 (4.0f * detTilt * std::log2 (hNum) / 11.0f);
                fu = fout * (1.0f + (std::exp2 (detune * 30.0f / 1200.0f) - 1.0f) * o * sc);
            }
            const float pan = clampf (basePan + spread * stereo, -1.0f, 1.0f);
            const float gl = std::cos ((pan + 1.0f) * kPi * 0.25f) * 1.41421f, gr = std::sin ((pan + 1.0f) * kPi * 0.25f) * 1.41421f;
            const float tL = target * gl * uniG, tR = target * gr * uniG;
            const float nL = noiseT * gl * uniG, nR = noiseT * gr * uniG;
            const float w = kTwoPi * std::min (fu, nyq) / c.sr;
            // a noise part 34 dB under the sine part is inaudible: such partials stay in the cheap pure-sine loop
            const bool wantNoise = (nL > 1.0e-7f || nR > 1.0e-7f) && (air || noiseT > 0.02f * target);
            const bool noisy = wantNoise || v.bL[u][k] > 1.0e-7f || v.bR[u][k] > 1.0e-7f;
            const float nLe = wantNoise ? nL : 0.0f, nRe = wantNoise ? nR : 0.0f;
            if (noisy)
            {
                const size_t q = (size_t) mN;
                hzr[q] = v.zr[u][k]; hzi[q] = v.zi[u][k]; hwr[q] = std::cos (w); hwi[q] = std::sin (w);
                haL[q] = v.aL[u][k]; haR[q] = v.aR[u][k]; hdL[q] = (tL - v.aL[u][k]) * inv; hdR[q] = (tR - v.aR[u][k]) * inv;
                gbL[q] = v.bL[u][k]; gbR[q] = v.bR[u][k]; geL[q] = (nLe - v.bL[u][k]) * inv; geR[q] = (nRe - v.bR[u][k]) * inv;
                // 2-pole low-pass noise modulator, normalised to unit variance (uniform input, variance 1/3)
                const float fcut = air ? rx::carrierNoiseHz (std::max (fu, 1.0f)) : rx::partialNoiseHz (std::max (fu, 1.0f));
                const float cc = 1.0f - std::exp (-kTwoPi * std::min (fcut, 0.2f * c.sr) / c.sr), aa = 1.0f - cc;
                const double gain = (double) cc * cc * cc * cc * (1.0 + (double) aa * aa) / std::pow (1.0 - (double) aa * aa, 3.0);
                gc[q] = cc; gg[q] = (float) (1.0 / std::sqrt (std::max (1.0e-12, gain / 3.0))) * 4.656613e-10f;   // includes int32 -> -1..1
                g1[q] = v.n1[u][k]; g2[q] = v.n2[u][k]; gs[q] = v.seed[u][k];
                if (spatial) { hCos[q] = phaseCos; hSin[q] = phaseSin; }
                hk[q] = k; hu[q] = u;
                v.bL[u][k] = nLe; v.bR[u][k] = nRe;
                ++mN;
            }
            else
            {
                gzr[(size_t) m] = v.zr[u][k]; gzi[(size_t) m] = v.zi[u][k];
                gwr[(size_t) m] = std::cos (w); gwi[(size_t) m] = std::sin (w);
                gaL[(size_t) m] = v.aL[u][k]; gaR[(size_t) m] = v.aR[u][k];
                gdL[(size_t) m] = (tL - v.aL[u][k]) * inv; gdR[(size_t) m] = (tR - v.aR[u][k]) * inv;
                if (spatial) { gCos[m] = phaseCos; gSin[m] = phaseSin; }
                gk[(size_t) m] = k; gu[(size_t) m] = u;
                ++m;
            }
            v.aL[u][k] = tL; v.aR[u][k] = tR;
            any |= tL > 1.0e-7f || tR > 1.0e-7f || nL > 1.0e-7f || nR > 1.0e-7f;
        }
        if (! any) v.live[k] = false;
    }
    // padding to a multiple of 8 (silent lanes)
    const int m8 = (m + 7) & ~7;
    for (int j = m; j < m8; ++j) { gzr[(size_t) j] = 1.0f; gzi[(size_t) j] = 0.0f; gwr[(size_t) j] = 1.0f; gwi[(size_t) j] = 0.0f; gaL[(size_t) j] = gaR[(size_t) j] = gdL[(size_t) j] = gdR[(size_t) j] = 0.0f; }
    // Dispatch once per voice so the mono SIMD loops carry no spatial branches.
    auto renderBanks = [&] (auto stereoTag)
    {
        constexpr bool useRotation = decltype (stereoTag)::value;
        for (int c8 = 0; c8 < m8; c8 += 8)
        {
            alignas (32) float zr[8], zi[8], wr[8], wi[8], aL[8], aR[8], dL[8], dR[8];
            for (int j = 0; j < 8; ++j)
            {
                zr[j] = gzr[(size_t) (c8 + j)]; zi[j] = gzi[(size_t) (c8 + j)]; wr[j] = gwr[(size_t) (c8 + j)]; wi[j] = gwi[(size_t) (c8 + j)];
                aL[j] = gaL[(size_t) (c8 + j)]; aR[j] = gaR[(size_t) (c8 + j)]; dL[j] = gdL[(size_t) (c8 + j)]; dR[j] = gdR[(size_t) (c8 + j)];
            }
            for (int i = 0; i < n; ++i)
            {
                alignas (32) float sL[8], sR[8];
                for (int j = 0; j < 8; ++j)
                {
                    const float nr = zr[j] * wr[j] - zi[j] * wi[j];
                    zi[j] = zr[j] * wi[j] + zi[j] * wr[j]; zr[j] = nr;
                    aL[j] += dL[j]; aR[j] += dR[j];
                    sL[j] = aL[j] * zi[j]; sR[j] = aR[j] * (useRotation ? zi[j] * gCos[c8+j] + zr[j] * gSin[c8+j] : zi[j]);
                }
                outL[i] += ((sL[0] + sL[1]) + (sL[2] + sL[3])) + ((sL[4] + sL[5]) + (sL[6] + sL[7]));
                outR[i] += ((sR[0] + sR[1]) + (sR[2] + sR[3])) + ((sR[4] + sR[5]) + (sR[6] + sR[7]));
            }
            for (int j = 0; j < 8 && c8 + j < m; ++j)
            {
                const float mg = 1.5f - 0.5f * (zr[j] * zr[j] + zi[j] * zi[j]);
                v.zr[gu[(size_t) (c8 + j)]][gk[(size_t) (c8 + j)]] = zr[j] * mg;
                v.zi[gu[(size_t) (c8 + j)]][gk[(size_t) (c8 + j)]] = zi[j] * mg;
            }
        }
        // bandwidth-enhanced oscillators: y = zi * (a + b * z), z = 2-pole low-passed white noise (unit variance)
        const int n8 = (mN + 7) & ~7;
        for (int j = mN; j < n8; ++j)
        {
            hzr[(size_t) j] = 1.0f; hzi[(size_t) j] = 0.0f; hwr[(size_t) j] = 1.0f; hwi[(size_t) j] = 0.0f;
            haL[(size_t) j] = haR[(size_t) j] = hdL[(size_t) j] = hdR[(size_t) j] = 0.0f;
            gbL[(size_t) j] = gbR[(size_t) j] = geL[(size_t) j] = geR[(size_t) j] = 0.0f; gc[(size_t) j] = 0.5f; gg[(size_t) j] = 0.0f;
            g1[(size_t) j] = g2[(size_t) j] = 0.0f; gs[(size_t) j] = 1u;
        }
        for (int c8 = 0; c8 < n8; c8 += 8)
        {
            alignas (32) float zr[8], zi[8], wr[8], wi[8], aL[8], aR[8], dL[8], dR[8], bL[8], bR[8], eL[8], eR[8], cf[8], gn[8], s1[8], s2[8];
            alignas (32) uint32_t sd[8];
            for (int j = 0; j < 8; ++j)
            {
                const size_t q = (size_t) (c8 + j);
                zr[j] = hzr[q]; zi[j] = hzi[q]; wr[j] = hwr[q]; wi[j] = hwi[q]; aL[j] = haL[q]; aR[j] = haR[q]; dL[j] = hdL[q]; dR[j] = hdR[q];
                bL[j] = gbL[q]; bR[j] = gbR[q]; eL[j] = geL[q]; eR[j] = geR[q]; cf[j] = gc[q]; gn[j] = gg[q]; s1[j] = g1[q]; s2[j] = g2[q]; sd[j] = gs[q];
            }
            for (int i = 0; i < n; ++i)
            {
                alignas (32) float sL[8], sR[8];
                for (int j = 0; j < 8; ++j)
                {
                    sd[j] ^= sd[j] << 13; sd[j] ^= sd[j] >> 17; sd[j] ^= sd[j] << 5;
                    const float wn = (float) (int32_t) sd[j];
                    s1[j] += cf[j] * (wn - s1[j]); s2[j] += cf[j] * (s1[j] - s2[j]);
                    const float z = s2[j] * gn[j];
                    const float nr = zr[j] * wr[j] - zi[j] * wi[j];
                    zi[j] = zr[j] * wi[j] + zi[j] * wr[j]; zr[j] = nr;
                    aL[j] += dL[j]; aR[j] += dR[j]; bL[j] += eL[j]; bR[j] += eR[j];
                    sL[j] = (aL[j] + bL[j] * z) * zi[j]; sR[j] = (aR[j] + bR[j] * z) * (useRotation ? zi[j] * hCos[c8+j] + zr[j] * hSin[c8+j] : zi[j]);
                }
                outL[i] += ((sL[0] + sL[1]) + (sL[2] + sL[3])) + ((sL[4] + sL[5]) + (sL[6] + sL[7]));
                outR[i] += ((sR[0] + sR[1]) + (sR[2] + sR[3])) + ((sR[4] + sR[5]) + (sR[6] + sR[7]));
            }
            for (int j = 0; j < 8 && c8 + j < mN; ++j)
            {
                const size_t q = (size_t) (c8 + j);
                const float mg = 1.5f - 0.5f * (zr[j] * zr[j] + zi[j] * zi[j]);
                v.zr[hu[q]][hk[q]] = zr[j] * mg; v.zi[hu[q]][hk[q]] = zi[j] * mg;
                v.n1[hu[q]][hk[q]] = s1[j]; v.n2[hu[q]][hk[q]] = s2[j]; v.seed[hu[q]][hk[q]] = sd[j];
            }
        }
    };
    if (spatial) renderBanks (std::true_type {});
    else renderBanks (std::false_type {});
    activePartials.store (m + mN, std::memory_order_relaxed);
    // ---- transients: the original attacks, replayed when the playhead passes them
    if (mode != 3 && speed > 0 && v.pos >= prevPos && transLvl > 0 && ! A.onsetSample.empty())
    {
        const double start = prevPos * A.sampleRate / A.frameRate;
        const double step = speed * A.sampleRate / c.sr;
        if (v.attackEnd < 0 || std::abs (start - v.attackEnd) > 0.5)
        {
            v.attacks = {};
            v.attacks.nextOnset = (int) (std::lower_bound (A.onsetSample.begin(), A.onsetSample.end(), start - 0.5)
                                          - A.onsetSample.begin());
        }
        v.attacks.mixAttack (A.onsetSample, A.channel (0), A.channel (1), (int) A.mono.size(),
                             A.sampleRate, start, step, ratio * pitchMul * trackRatio, c.sr,
                             transLvl, level, outL, outR, n);
        v.attackEnd = start + step * n;
    }
    else v.attackEnd = -1.0;
    for (int i = 0; i < n; ++i)
    {
        const float e = envBuf[i];
        SG_OUT (0, 0)[i] = std::isfinite (outL[i]) ? clampf (outL[i] * e, -8.0f, 8.0f) : 0.0f;
        SG_OUT (0, 1)[i] = std::isfinite (outR[i]) ? clampf (outR[i] * e, -8.0f, 8.0f) : 0.0f;
    }
    if (ended && ! gate) v.active = false;
    // what the editor shows: the newest voice
    const uint64_t age = c.vi ? c.vi->age : 0;
    if (age >= headAge.load (std::memory_order_relaxed))
    {
        headAge.store (age, std::memory_order_relaxed);
        head.store (pos, std::memory_order_relaxed);
        if (B.net && B.net->trained && (int) A.lat.size() == F * rx::Net::Z)
            for (int q = 0; q < 2; ++q)
                headLat[q].store (rx::lerp (A.lat[(size_t) i0 * rx::Net::Z + (size_t) q], A.lat[(size_t) i1 * rx::Net::Z + (size_t) q], ft) / std::max (1.0e-4f, B.net->zStd[q]) + latOff[q],
                                  std::memory_order_relaxed);
    }
}

//==============================================================================
void registerResynthXModules (Registry& r)
{
    NodeSpec s;
    s.id = "resynth_x"; s.name = "Spectra X"; s.cat = Category::Spectral; s.editor = "resynthx";
    s.help = "Next-generation resynthesis: drop audio or an IMAGE on it. Up to 1200 bandwidth-enhanced partials (each a sine with its own noisiness: breath, bow and air live inside the partials, no separate noise layer; Noisiness scales it), or dynamically generated harmonics, plus the original "
             "transients, played back at any speed and pitch: One-shot, Loop (crossfaded), Ping-pong or Scan. A light neural net learns the "
             "whole sound in the background (timbre, noise, pitch, inharmonicity, attacks, density): Latent X / Y / Drift explore what it learned, "
             "Morph A/B blends to a second sound through it, Neural sets how much it acts. "
             "Formant preserve and shift, harmonic lock, stretch, blur, unison. Images: x = time, y = pitch (8 octaves), brightness = level, "
             "red / green = left / right. Double-click for the editor.";
    s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 2, 1), prmInt ("Root (0=auto)", 0, 128, 0),
                 prm ("Position", 0, 1, 0), prm ("Speed", -4, 4, 1, "x"), choice ("Playback", { "One-shot", "Loop", "Ping-pong", "Scan" }, 0),
                 prm ("Loop Start", 0, 1, 0), prm ("Loop End", 0, 1, 1), prm ("Loop Fade", 0, 0.5f, 0.1f),
                 prmInt ("Partials", 1, rx::K, rx::K), prm ("Tonal", 0, 2, 1), prm ("Noisiness", 0, 2, 1.0f), prm ("Transients", 0, 2, 1),
                 prm ("Brightness", -12, 12, 0, "dB/oct"), prm ("Pitch Track", 0, 1, 1), prm ("Harmonic Lock", 0, 1, 0), prm ("Stretch", -1, 1, 0),
                 prm ("Formant", 0, 1, 1), prm ("Formant Shift", -24, 24, 0, "st"), prm ("Blur", 0, 1, 0),
                 prm ("Neural", 0, 1, 1), prm ("Latent X", -1, 1, 0), prm ("Latent Y", -1, 1, 0), prm ("Drift", 0, 1, 0), prm ("Morph A/B", 0, 1, 0),
                 prmInt ("Unison", 1, ResynthXNode::kMaxUni, 1), prm ("Detune", 0, 1, 0.3f), prm ("Stereo", 0, 1, 0.3f),
                 prm ("Attack", 0, 2000, 2, "ms", 0.35f), prm ("Release", 1, 5000, 120, "ms", 0.35f),
                 choice ("Synthesis", { "Tracked", "Harmonic", "OG Model" }, 2),
                 choice ("LUT", { "Off", "Spectral Compressor", "Upward Compressor", "Expander / Gate", "Smile EQ", "Loud Up / Quiet Down",
                                  "Octave Fold", "Inharmonic Stretch", "Quiet Shimmer", "Custom" }, 0),
                 prm ("LUT Amount", 0, 1, 1), prm ("LUT Freq Offset", -4, 4, 0, "oct"), prm ("LUT Level Offset", -48, 48, 0, "dB"),
                 // v29.18: per-partial modulation field, partial-level A/B morph, attack alignment, advanced unison detune
                 prm ("Field Amount", 0, 1, 0), prm ("Field Attack", 0, 4, 0, "s", 0.4f), prm ("Attack Tilt", -1, 1, 0), prm ("Field Decay", 0.02f, 30, 2, "s", 0.3f),
                 prm ("Decay Tilt", -1, 1, 0), prm ("Field Sustain", 0, 1, 1), prm ("Field Rate", 0.02f, 20, 1, "Hz", 0.4f), prm ("Rate Spread", 0, 1, 0),
                 prm ("Phase Spread", 0, 1, 0), prm ("Field Amp LFO", 0, 1, 0), prm ("Field Pitch LFO", 0, 100, 0, "ct"), prm ("Field Odd/Even", -1, 1, 0),
                 prm ("Field Focus", 1, 1024, 1, "harm", 0.25f), prm ("Field Width", 0.1f, 10, 10, "oct"),
                 choice ("Morph Mode", { "Neural / Features", "Partials (glide)" }, 0), choice ("Align Attacks", { "Off", "On" }, 0),
                 prm ("Beat Lock", 0, 1, 0), prm ("Detune Tilt", -1, 1, 0), prm ("Detune Random", 0, 1, 0),
                 // v29.30 OG Model macros
                 prm ("Tone/Noise", -1, 1, 0), prm ("Real/Synthetic", 0, 1, 0), choice ("Hold", { "Off", "Hold", "Freeze" }, 0),
                 choice ("Zones", { "Off", "On" }, 0) };   // v29.31 multi-zone: a played phrase becomes one zone per note
    s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
              pin ("Position", SigType::Mod, ResynthXNode::pPosition), pin ("Speed", SigType::Mod, ResynthXNode::pSpeed),
              pin ("Morph", SigType::Mod, ResynthXNode::pMorph), pin ("Latent X", SigType::Mod, ResynthXNode::pLatX),
              pin ("Latent Y", SigType::Mod, ResynthXNode::pLatY), pin ("Formant Shift", SigType::Mod, ResynthXNode::pFShift), pin ("Freeze", SigType::Gate),
              pin ("Neural", SigType::Mod, ResynthXNode::pNeural), pin ("Drift", SigType::Mod, ResynthXNode::pDrift),
              pin ("Stretch", SigType::Mod, ResynthXNode::pStretch), pin ("Brightness", SigType::Mod, ResynthXNode::pBright),
              pin ("LUT Amount", SigType::Mod, ResynthXNode::pLutAmt) };
    s.outs = { pout ("Out", SigType::Audio) };
    reg<ResynthXNode> (r, s);

    // The same trained neural resynthesis engine as a pitch/gate-driven oscillator.
    // Keep its own id and category so patches can distinguish it from the Spectra X sample instrument.
    NodeSpec mlOsc = s;
    mlOsc.id = "ml_osc";
    mlOsc.name = "ML Osc";
    mlOsc.cat = Category::Osc;
    mlOsc.help = "Neural oscillator: drop audio or an image to train a timbre model, then play it from MIDI Pitch / Gate. "
                 "Position, Speed, Morph, Latent X / Y, Formant Shift, Neural amount, Drift, Stretch and Brightness have modulation ports. "
                 "Double-click to open the model, partial and latent editor.";
    reg<ResynthXNode> (r, std::move (mlOsc));
}
} // namespace sg
