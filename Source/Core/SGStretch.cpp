#include "SGStereoSource.h"
// =============================================================================
//  Spectra Grid - SGStretch (see SGStretch.h for the method)
// =============================================================================
#include "SGStretch.h"
#include "SGBeatNet.h"
#include "SGTempoRank.h"
#include "SGLocalML.h"
#include "SGCore.h"
#include "SGBandLimited.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <functional>
#include <map>
#include <cstdio>
#include <mutex>
#include <cstring>
#include <cctype>

namespace sg
{
namespace stretch
{
using cd = std::complex<double>;

namespace
{
// ---------------------------------------------------------------- double precision radix-2 FFT plans (cached per size)
class Plan
{
public:
    explicit Plan (size_t size) : n (size)
    {
        tw.resize (n / 2);
        for (size_t k = 0; k < n / 2; ++k) { const double ang = 2.0 * kPiD * (double) k / (double) n; tw[k] = cd (std::cos (ang), -std::sin (ang)); }
        rev.resize (n);
        for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; rev[i] = (uint32_t) j; }
    }
    void run (cd* a, bool inverse) const noexcept
    {
        for (size_t i = 1; i < n; ++i) if (i < rev[i]) std::swap (a[i], a[rev[i]]);
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const size_t half = len >> 1, step = n / len;
            for (size_t i = 0; i < n; i += len)
                for (size_t k = 0; k < half; ++k)
                {
                    const cd w = inverse ? std::conj (tw[k * step]) : tw[k * step];
                    const cd v = a[i + k + half] * w, u = a[i + k];
                    a[i + k] = u + v; a[i + k + half] = u - v;
                }
        }
    }
    // thread-safe cache (analysis runs on background threads)
    static const Plan& get (size_t size)
    {
        static std::mutex m;
        static std::map<size_t, std::unique_ptr<Plan>> cache;
        std::lock_guard<std::mutex> lk (m);
        auto& p = cache[size];
        if (! p) p = std::make_unique<Plan> (size);
        return *p;
    }
private:
    size_t n;
    std::vector<cd> tw;
    std::vector<uint32_t> rev;
};

size_t nextPow2 (size_t v) { size_t p = 1; while (p < v) p <<= 1; return p; }

inline double erb (double f) { return 24.7 * (4.37 * f / 1000.0 + 1.0); }

// band centres: 20 Hz apart at the bottom, then half a critical band (ERB) apart
std::vector<double> bandCentres (double nyq)
{
    std::vector<double> c { 0.0 };
    for (;;)
    {
        const double f = c.back();
        const double nf = f + std::max (20.0, 0.5 * erb (f));
        if (nf > nyq * 0.985) break;
        c.push_back (nf);
    }
    return c;
}

// raised-cosine partition of unity over the band centres
inline double bandWeight (const std::vector<double>& c, int k, double f)
{
    const int K = (int) c.size();
    if (k == K - 1 && f >= c[(size_t) k]) return 1.0;
    if (f >= c[(size_t) k])
    {
        if (k + 1 >= K) return 0.0;
        const double t = (f - c[(size_t) k]) / (c[(size_t) k + 1] - c[(size_t) k]);
        if (t >= 1.0) return 0.0;
        const double w = std::cos (0.5 * kPiD * t);
        return w * w;
    }
    if (k == 0) return f >= 0.0 ? 1.0 : 0.0;
    const double t = (f - c[(size_t) k - 1]) / (c[(size_t) k] - c[(size_t) k - 1]);
    if (t <= 0.0) return 0.0;
    const double w = std::sin (0.5 * kPiD * t);
    return w * w;
}

inline void catmull (double f, double w[4], double d[4]) noexcept
{
    const double f2 = f * f, f3 = f2 * f;
    w[0] = -0.5 * f3 + f2 - 0.5 * f;
    w[1] = 1.5 * f3 - 2.5 * f2 + 1.0;
    w[2] = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
    w[3] = 0.5 * f3 - 0.5 * f2;
    if (d != nullptr)
    {
        d[0] = -1.5 * f2 + 2.0 * f - 0.5;
        d[1] = 4.5 * f2 - 5.0 * f;
        d[2] = -4.5 * f2 + 4.0 * f + 0.5;
        d[3] = 1.5 * f2 - f;
    }
}

// exact carrier phasor e^(j w_k n) for a fractional analysis time n (integer part done modulo the FFT size)
inline cd carrier (const Analysis& a, const Band& bd, double n) noexcept
{
    const double fl = std::floor (n);
    const int64_t N = a.fftSize;
    int64_t ni = (int64_t) fl % N; if (ni < 0) ni += N;
    const int64_t m = (bd.carrierBin % N) * ni % N;          // < 2^50: fits in 64 bits
    const double ph = 2.0 * kPiD * ((double) m / (double) N + (double) bd.carrierBin * (n - fl) / (double) N);
    return cd (std::cos (ph), std::sin (ph));
}
} // namespace

//==============================================================================
// ANALYSIS
//==============================================================================
namespace
{
struct RawPeak { float f, a, ph; std::complex<float> cL, cR; int track = -1, prev = -1, next = -1; float prom = 0; };

// ---- multi-resolution sinusoidal analysis (offline). Long windows resolve low partials, short ones follow the highs.
struct SineAnalysis
{
    std::vector<std::vector<RawPeak>> frames;
    std::vector<float> flux;           // onset function (log spectral flux of the shortest window), one value per frame
};

SineAnalysis analyseSines (const float* L, const float* R, int len, float sr, int hop, const std::atomic<bool>* cancel, bool wantPeaks)
{
    SineAnalysis out;
    const int F = len / hop + 2;
    out.frames.resize ((size_t) F);
    out.flux.assign ((size_t) F, 0.0f);
    const bool stereo = R != nullptr;
    // Use the same projection in DDM, envelope analysis and phase recovery.
    // Complex channel ratios below still reference the original L/R bins.
    const double sign = stereo ? sgstereo::projection (L, R, len) : 1.0;
    const double scale = sr / 48000.0;
    struct Res { int Nw; double lo, hi; };
    // v48: a 4th, longer window for the lowest octaves - dense chords and bass in complex loops need ~6 Hz resolution
    std::vector<Res> res = { { (int) nextPow2 ((size_t) std::lround (8192 * scale)), 0.0, 380.0 },
                             { (int) nextPow2 ((size_t) std::lround (4096 * scale)), 380.0, 1100.0 },
                             { (int) nextPow2 ((size_t) std::lround (2048 * scale)), 1100.0, 4200.0 },
                             { (int) nextPow2 ((size_t) std::lround (1024 * scale)), 4200.0, sr * 0.5 } };
    std::vector<float> prevLog;
    // v52 temporal envelope restoration. The long windows that resolve low partials (up to 186 ms) average a partial's
    // amplitude over their whole length: gated, plucked or arpeggiated notes were smeared into each other, and the
    // residual (= source - partials) then held the inverse smear, which no longer cancels once stretched - the
    // "phasing" / washy sound. Each partial's amplitude is now re-shaped by the short-time (11.6 ms) envelope of its
    // own frequency region: gain = A_short(t) / (window-weighted mean of A_short), like the ear hears it.
    const int NwS = (int) nextPow2 ((size_t) std::lround (512 * scale)), NfS = 2 * NwS;
    const int binsS = std::min (NfS / 2, (int) std::ceil (4600.0 * NfS / sr) + 4);
    const Plan& planS = Plan::get ((size_t) NfS);
    std::vector<double> wS ((size_t) NwS);
    for (int i = 0; i < NwS; ++i) wS[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPiD * (i + 0.5) / NwS);
    constexpr int kRing = 256;
    std::vector<float> ringE ((size_t) kRing * (size_t) binsS, 0.0f);     // |S|^2 of short frames
    std::vector<int> ringTag ((size_t) kRing, -1);
    std::vector<cd> bufS ((size_t) NfS);
    auto shortFrame = [&] (int j) -> const float*
    {
        const int slot = ((j % kRing) + kRing) % kRing;
        float* e = ringE.data() + (size_t) slot * (size_t) binsS;
        if (ringTag[(size_t) slot] == j) return e;
        ringTag[(size_t) slot] = j;
        std::fill (bufS.begin(), bufS.end(), cd());
        const int c = j * hop;
        for (int i = 0; i < NwS; ++i)
        {
            const int n = c - NwS / 2 + i;
            if (n < 0 || n >= len) continue;
            const double v = stereo ? 0.5 * ((double) L[n] + sign * (double) R[n]) : (double) L[n];
            bufS[(size_t) ((i - NwS / 2 + NfS) % NfS)] = cd (v * wS[(size_t) i], 0.0);
        }
        planS.run (bufS.data(), false);
        for (int b = 0; b < binsS; ++b) e[b] = (float) std::norm (bufS[(size_t) b]);
        return e;
    };
    auto shortAmp = [&] (int j, int b0, int b1) -> double
    {
        if (j < 0 || j * hop >= len) return 0.0;
        const float* e = shortFrame (j);
        double sum = 0; for (int b = b0; b <= b1; ++b) sum += e[b];
        return std::sqrt (sum);
    };
    for (size_t ri = 0; ri < res.size(); ++ri)
    {
        const auto& rs = res[ri];
        const int Nw = rs.Nw, Nf = 2 * Nw;
        const bool fluxRes = ri + 1 == res.size();
        if (! wantPeaks && ! fluxRes) continue;
        const Plan& plan = Plan::get ((size_t) Nf);
        std::vector<double> w ((size_t) Nw);
        const bool useDdm = wantPeaks;
        // v29.34 distribution derivative method (order 2), as in the OG Model: the window's derivative and the time-weighted
        // window give each peak's frequency, level and phase at the frame centre even while it glides inside the window
        std::vector<double> wD (useDdm ? (size_t) Nw : 0), wT (useDdm ? (size_t) Nw : 0);
        std::vector<cd> bufD (useDdm ? (size_t) Nf : 0), bufT (useDdm ? (size_t) Nf : 0);
        double wsum = 0;
        for (int i = 0; i < Nw; ++i)
        {
            const double x = 2.0 * kPiD * i / Nw;
            if (useDdm) wD[(size_t) i] = 2.0 * kPiD / Nw * (0.48829 * std::sin (x) - 2 * 0.14128 * std::sin (2 * x) + 3 * 0.01168 * std::sin (3 * x));
            w[(size_t) i] = 0.35875 - 0.48829 * std::cos (x) + 0.14128 * std::cos (2 * x) - 0.01168 * std::cos (3 * x);
            wsum += w[(size_t) i];
            if (useDdm) wT[(size_t) i] = ((double) (i - Nw / 2) / Nw) * w[(size_t) i];
        }
        const int bLo = std::max (3, (int) std::floor (rs.lo * Nf / sr)), bHi = std::min (Nf / 2 - 3, (int) std::ceil (rs.hi * Nf / sr));
        std::vector<cd> buf ((size_t) Nf);
        std::vector<float> mdb ((size_t) Nf / 2 + 1);
        std::vector<cd> XL ((size_t) Nf / 2 + 1), XR ((size_t) Nf / 2 + 1), XM ((size_t) Nf / 2 + 1);
        std::vector<int> erbBand; std::vector<double> bandE; int numErb = 0;
        float fluxNorm = 0;
        for (int k = 0; k < F; ++k)
        {
            if (cancel != nullptr && (k & 63) == 0 && cancel->load()) return out;
            const int c = k * hop;
            std::fill (buf.begin(), buf.end(), cd());
            for (int i = 0; i < Nw; ++i)
            {
                const int n = c - Nw / 2 + i;
                if (n < 0 || n >= len) continue;
                const int dst = (i - Nw / 2 + Nf) % Nf;            // window centre at index 0 -> zero phase
                buf[(size_t) dst] = cd (L[n] * w[(size_t) i], stereo ? R[n] * w[(size_t) i] : 0.0);
            }
            plan.run (buf.data(), false);
            if (useDdm)
            {
                std::fill (bufD.begin(), bufD.end(), cd()); std::fill (bufT.begin(), bufT.end(), cd());
                for (int i = 0; i < Nw; ++i)
                {
                    const int n = c - Nw / 2 + i;
                    if (n < 0 || n >= len) continue;
                    const double x = stereo ? 0.5 * ((double) L[n] + sign * (double) R[n]) : (double) L[n]; const size_t dst = (size_t) ((i - Nw / 2 + Nf) % Nf);
                    bufD[dst] = cd (x * wD[(size_t) i], 0.0); bufT[dst] = cd (x * wT[(size_t) i], 0.0);
                }
                plan.run (bufD.data(), false); plan.run (bufT.data(), false);
            }
            for (int bb = 0; bb <= Nf / 2; ++bb)
            {
                const cd y = buf[(size_t) bb], ym = std::conj (buf[(size_t) ((Nf - bb) % Nf)]);
                if (stereo) { XL[(size_t) bb] = 0.5 * (y + ym); XR[(size_t) bb] = cd (0, -0.5) * (y - ym); XM[(size_t) bb] = 0.5 * (XL[(size_t) bb] + sign * XR[(size_t) bb]); }
                else XL[(size_t) bb] = XR[(size_t) bb] = XM[(size_t) bb] = y;
                mdb[(size_t) bb] = (float) (20.0 * std::log10 (std::abs (XM[(size_t) bb]) + 1e-12));
            }
            if (fluxRes)
            {
                // onset function: positive change of log energy per critical band (1 ERB wide, equal weight each),
                // so a kick counts as much as a hi-hat that covers hundreds of bins
                if (erbBand.empty())
                {
                    erbBand.resize ((size_t) Nf / 2 + 1);
                    for (int bb = 0; bb <= Nf / 2; ++bb) { const double f = bb * sr / Nf; erbBand[(size_t) bb] = (int) std::floor (21.4 * std::log10 (1.0 + 0.00437 * f)); }
                    numErb = erbBand.back() + 1;
                    prevLog.assign ((size_t) numErb, 0.0f);
                    bandE.assign ((size_t) numErb, 0.0);
                }
                std::fill (bandE.begin(), bandE.end(), 0.0);
                for (int bb = 1; bb < Nf / 2; ++bb) bandE[(size_t) erbBand[(size_t) bb]] += stereo
                    ? 0.5 * (std::norm (XL[bb]) + std::norm (XR[bb])) : std::norm (XM[bb]);
                double fl = 0;
                const double ref = (double) wsum * wsum * 1e-8;
                for (int e = 1; e < numErb; ++e)
                {
                    const float v = (float) std::log (1.0 + bandE[(size_t) e] / ref);
                    // beat perception leans on lows and mids (kick, snare, bass, chords) more than on cymbals
                    const float bandWeight = e < 18 ? 1.0f : e < 26 ? 0.6f : 0.35f;
                    fl += bandWeight * std::max (0.0f, v - prevLog[(size_t) e]);
                    prevLog[(size_t) e] = v;
                }
                out.flux[(size_t) k] = (float) fl;
                fluxNorm = std::max (fluxNorm, (float) fl);
            }
            if (! wantPeaks) continue;
            auto& fr = out.frames[(size_t) k];
            for (int bb = bLo; bb < bHi; ++bb)
            {
                const float m = mdb[(size_t) bb];
                if (! (m > mdb[(size_t) bb - 1] && m >= mdb[(size_t) bb + 1] && m > mdb[(size_t) bb - 2] && m >= mdb[(size_t) bb + 2])) continue;
                // prominence over the surrounding valleys (a sinusoid stands well above its neighbourhood)
                float minL = m, minR = m;
                for (int j = 1; j <= 12; ++j) { minL = std::min (minL, mdb[(size_t) std::max (0, bb - j)]); minR = std::min (minR, mdb[(size_t) std::min (Nf / 2, bb + j)]); }
                const float prom = m - std::max (minL, minR);
                if (prom < 6.0f) continue;                                // v48: 6 dB (was 9) - many more weak partials
                const double al = mdb[(size_t) bb - 1], be = m, ga = mdb[(size_t) bb + 1];
                const double den = al - 2 * be + ga;
                const double p = std::abs (den) > 1e-12 ? std::clamp (0.5 * (al - ga) / den, -0.5, 0.5) : 0.0;
                double fHz = (bb + p) * sr / Nf;
                if (fHz < rs.lo * 0.97 || fHz >= rs.hi * 1.03) continue;     // overlap; duplicates are removed below
                const double adb = be - 0.25 * (al - ga) * p;
                double A = std::pow (10.0, adb / 20.0) * 2.0 / wsum, phFix = 0.0;
                if (A < 1e-6) continue;
                const cd xm = XM[(size_t) bb];
                if (std::abs (xm) < 1e-15) continue;
                if (useDdm && bb > 4 && bb + 4 < Nf / 2)
                {   // least squares over the main lobe:  r1 X_w + 2 r2 X_tw = -X_w' + j (w - w_k) X_w
                    double m00 = 0, m11 = 0; cd m01 = 0, v0 = 0, v1 = 0;
                    for (int j = bb - 4; j <= bb + 4; ++j)
                    {
                        const cd X = XM[(size_t) j], T = 2.0 * bufT[(size_t) j], rhs = cd (0.0, 2.0 * kPiD * (j - bb) / Nf) * X - bufD[(size_t) j];
                        m00 += std::norm (X); m11 += std::norm (T); m01 += std::conj (X) * T; v0 += std::conj (X) * rhs; v1 += std::conj (T) * rhs;
                    }
                    const double det = m00 * m11 - std::norm (m01);
                    if (det > 1e-9 * m00 * m11)
                    {
                        const cd r1 = (v0 * m11 - m01 * v1) / det, r2 = (v1 * m00 - std::conj (m01) * v0) / det;
                        const double dk = r1.imag() * Nf / (2.0 * kPiD);
                        if (std::isfinite (dk) && std::isfinite (r2.real()) && std::isfinite (r2.imag()) && std::abs (dk - p) < 1.5)
                        {
                            constexpr int PN = 64; cd g = 0; double ws = 0, lim = 0;
                            for (int i = 0; i < PN; ++i)
                            {
                                const double tn = (double) i / PN - 0.5, x = 2.0 * kPiD * i / PN;
                                const double ww = 0.35875 - 0.48829 * std::cos (x) + 0.14128 * std::cos (2 * x) - 0.01168 * std::cos (3 * x);
                                const cd e = (r1 * tn + r2 * tn * tn) * (double) Nw; ws += ww; lim = std::max (lim, std::abs (e.real()));
                                g += ww * std::exp (cd (std::clamp (e.real(), -6.0, 6.0), e.imag()));
                            }
                            g /= ws; const double ag = std::abs (g);
                            if (ag > 0.15 && ag < 4.0 && lim < 5.0)
                            {
                                // only where the partial really moves inside the window (frequency change in window bins): a
                                // steady one is already exact, and close neighbours leaking into the lobe would disturb it

                                const double glide = std::abs (2.0 * r2.imag()) * Nw / (2.0 * kPiD);
                                double u = std::clamp (glide - 1.0, 0.0, 1.0); u = u * u * (3.0 - 2.0 * u);
                                fHz += ((bb + dk) * sr / Nf - fHz) * u; phFix = -std::arg (g) * u;
                                A *= std::pow (std::abs (xm) * 2.0 / wsum / ag / A, u);
                            }
                        }
                    }
                }
                double envGain = 1.0;
                if (Nw > NwS * 2 && fHz < 4600.0)
                {
                    // short-time envelope of this partial's region (+-3 % or one short bin) vs its mean under the long window
                    const double binS = sr / NfS;
                    const int bc = (int) std::lround (fHz / binS), half = std::max (1, (int) std::lround (0.03 * fHz / binS));
                    const int b0 = std::max (1, bc - half), b1 = std::min (binsS - 1, bc + half);
                    const int span = Nw / 2 / hop;
                    // lightly smoothed (3 short frames) so beating between close partials is not imposed on them
                    auto sm = [&] (int j) { return 0.25 * shortAmp (j - 1, b0, b1) + 0.5 * shortAmp (j, b0, b1) + 0.25 * shortAmp (j + 1, b0, b1); };
                    const double now = 0.5 * (sm (k) + shortAmp (k, b0, b1));
                    double num = 0, wTot = 0, lo = 1e30, hi = 0;
                    for (int j = -span; j <= span; ++j)
                    {
                        const int wi = std::clamp (Nw / 2 + j * hop, 0, Nw - 1);
                        const double ww = w[(size_t) wi];
                        const double raw = shortAmp (k + j, b0, b1), v = 0.5 * (sm (k + j) + raw);
                        num += ww * v; wTot += ww;
                        if (ww > 0.25) { lo = std::min (lo, raw); hi = std::max (hi, raw); }
                    }
                    const double mean = wTot > 0 ? num / wTot : 0.0;
                    // only where the envelope really moves under the window (gates, plucks, note changes: > 8 dB),
                    // fully from 14 dB; steady and beating partials are left as the long window measured them
                    const double dynDb = 20.0 * std::log10 ((hi + 1e-12) / (lo + 1e-12));
                    const double depth = std::clamp ((dynDb - 8.0) / 6.0, 0.0, 1.0);
                    if (mean > 1e-9 && depth > 0.0) envGain = std::pow (std::clamp (now / mean, 0.0, 3.0), depth);
                }
                RawPeak pk;
                pk.track = (int) ri;                                       // resolution index (until tracking)
                pk.prom = prom;
                pk.f = (float) fHz; pk.a = (float) (A * envGain); pk.ph = (float) std::remainder (std::arg (xm) + phFix, 2.0 * kPiD);
                pk.cL = std::complex<float> (XL[(size_t) bb] / xm); pk.cR = std::complex<float> (XR[(size_t) bb] / xm);
                fr.push_back (pk);
            }
        }
        (void) fluxNorm;
    }
    // de-duplicate the overlap: keep the peak of the resolution whose own range holds it
    for (auto& fr : out.frames)
    {
        std::sort (fr.begin(), fr.end(), [] (auto& a, auto& b) { return a.f < b.f; });
        std::vector<RawPeak> keep;
        for (auto& p : fr)
        {
            const auto own = [&] (const RawPeak& q) { return q.f >= res[(size_t) q.track].lo && q.f < res[(size_t) q.track].hi; };
            if (! keep.empty() && std::abs (keep.back().f - p.f) < std::max (0.006f * p.f, 4.0f))
            {
                if (own (p) && ! own (keep.back())) keep.back() = p;
                continue;
            }
            keep.push_back (p);
        }
        for (auto& p : keep) p.track = -1;
        fr.swap (keep);
    }
    return out;
}

// ---- partial tracking with a phase-consistency test (a real sinusoid's phase advances by its frequency)
void trackPeaks (SineAnalysis& sa, float sr, int hop, int& numTracks)
{
    auto& fr = sa.frames;
    const int F = (int) fr.size();
    float mx = 0;
    for (auto& f : fr) for (auto& p : f) mx = std::max (mx, p.a);
    const float thr = mx * std::pow (10.0f, -96.0f / 20.0f);
    for (auto& f : fr)
    {
        f.erase (std::remove_if (f.begin(), f.end(), [thr] (const RawPeak& p) { return p.a < thr; }), f.end());
        if (f.size() > 1200) { std::sort (f.begin(), f.end(), [] (auto& a, auto& b) { return a.a > b.a; }); f.resize (1200); }   // v48: 1200 (was 400)
        std::sort (f.begin(), f.end(), [] (auto& a, auto& b) { return a.f < b.f; });
    }
    int nextId = 0;
    std::vector<int> order;
    for (int k = 0; k < F; ++k)
    {
        auto& cur = fr[(size_t) k];
        if (k > 0)
        {
            auto& prv = fr[(size_t) k - 1];
            order.resize (cur.size()); std::iota (order.begin(), order.end(), 0);
            std::sort (order.begin(), order.end(), [&] (int a, int b) { return cur[(size_t) a].a > cur[(size_t) b].a; });
            for (int ci : order)
            {
                auto& c = cur[(size_t) ci];
                const double tol = std::clamp (0.01 * c.f, 9.0, 60.0);
                double best = 1e9; int bi = -1;
                auto it = std::lower_bound (prv.begin(), prv.end(), c.f - tol, [] (const RawPeak& p, double f) { return p.f < f; });
                for (; it != prv.end() && it->f <= c.f + tol; ++it)
                {
                    if (it->next >= 0) continue;
                    const double df = std::abs (it->f - c.f);
                    const double pred = it->ph + kPiD * (it->f + c.f) * hop / sr;
                    double e = c.ph - pred; e -= 2 * kPiD * std::round (e / (2 * kPiD));
                    // a stationary (or slowly gliding) sinusoid predicts its own phase within a few tenths of a radian;
                    // noise peaks do not (they would become "birdies" when stretched)
                    // very prominent peaks are sinusoids whatever their phase says (leakage from neighbours biases it)
                    const double phTol = std::min (it->prom, c.prom) > 24.0f ? 1.3 : 0.4;
                    if (std::abs (e) > phTol) continue;
                    const double la = std::abs (std::log ((it->a + 1e-9) / (c.a + 1e-9)));
                    if (la > 1.4) continue;                                       // > ~12 dB jump between frames: not the same partial
                    const double cost = df / tol + std::abs (e) / phTol + 0.3 * la;
                    if (cost < best) { best = cost; bi = (int) (it - prv.begin()); }
                }
                if (bi >= 0) { prv[(size_t) bi].next = ci; c.prev = bi; c.track = prv[(size_t) bi].track; }
            }
        }
        // gap bridging: an unmatched peak continues a track that ended 2..4 frames ago (interference between close
        // partials can hide a peak for a frame or two). The gap is filled with interpolated peaks.
        for (int ci = 0; ci < (int) cur.size(); ++ci)
        {
            auto& c = cur[(size_t) ci];
            if (c.prev >= 0) continue;
            const double tol = std::clamp (0.006 * c.f, 4.0, 30.0);
            bool done = false;
            for (int g = 2; g <= 4 && ! done && k - g >= 0; ++g)
            {
                auto& old = fr[(size_t) (k - g)];
                for (int oi = 0; oi < (int) old.size() && ! done; ++oi)
                {
                    auto& o = old[(size_t) oi];
                    if (o.next >= 0 || std::abs (o.f - c.f) > tol) continue;
                    if (std::abs (std::log ((o.a + 1e-9) / (c.a + 1e-9))) > 1.0) continue;
                    const double adv = kPiD * (o.f + c.f) * g * hop / sr;
                    double e = c.ph - (o.ph + adv); e -= 2 * kPiD * std::round (e / (2 * kPiD));
                    if (std::abs (e) > (std::min (o.prom, c.prom) > 24.0f ? 1.6 : 0.6)) continue;
                    // fill frames k-g+1 .. k-1
                    int prevFrame = k - g, prevIdx = oi;
                    for (int j = 1; j < g; ++j)
                    {
                        const float t = (float) j / (float) g;
                        RawPeak q;
                        q.f = o.f + (c.f - o.f) * t; q.a = o.a + (c.a - o.a) * t;
                        q.ph = (float) (o.ph + adv * t + e * t);
                        q.cL = o.cL + (c.cL - o.cL) * t; q.cR = o.cR + (c.cR - o.cR) * t;
                        q.prom = std::min (o.prom, c.prom); q.track = o.track;
                        auto& gf = fr[(size_t) (k - g + j)];
                        q.prev = prevIdx;
                        gf.push_back (q);
                        const int qi = (int) gf.size() - 1;
                        fr[(size_t) prevFrame][(size_t) prevIdx].next = qi;
                        prevFrame = k - g + j; prevIdx = qi;
                    }
                    fr[(size_t) prevFrame][(size_t) prevIdx].next = ci;
                    c.prev = prevIdx; c.track = o.track;
                    done = true;
                }
            }
        }
        for (auto& c : cur) if (c.track < 0) c.track = nextId++;
    }
    numTracks = nextId;
}

// ---- McAulay-Quatieri resynthesis of the tracks (cubic phase between frames) into the channel buffers
void synthTracksImpl (const Analysis& a, float* sL, float* sR, int len)
{
    const int hop = a.hop;
    const double sr = a.sampleRate;
    auto add = [&] (int n0, int n1, auto&& phaseAt, auto&& ampAt, std::complex<float> c0L, std::complex<float> c1L, std::complex<float> c0R, std::complex<float> c1R)
    {
        n0 = std::max (n0, 0); n1 = std::min (n1, len);
        for (int nb = n0; nb < n1; nb += 8)
        {
            const int ne = std::min (n1, nb + 8);
            // exact phase every 8 samples, rotation by the local frequency in between
            const double th0 = phaseAt ((double) nb), th1 = phaseAt ((double) nb + 1.0);
            cd ph (std::cos (th0), std::sin (th0));
            const cd rot = std::polar (1.0, th1 - th0);
            for (int n = nb; n < ne; ++n)
            {
                const double A = ampAt ((double) n);
                const double t = (double) (n - n0) / std::max (1, n1 - n0);
                const std::complex<double> cl = std::complex<double> (c0L) * (1 - t) + std::complex<double> (c1L) * t;
                sL[n] += (float) (A * (cl.real() * ph.real() - cl.imag() * ph.imag()));
                if (sR != nullptr)
                {
                    const std::complex<double> cr = std::complex<double> (c0R) * (1 - t) + std::complex<double> (c1R) * t;
                    sR[n] += (float) (A * (cr.real() * ph.real() - cr.imag() * ph.imag()));
                }
                ph *= rot;
            }
        }
    };
    for (int k = 0; k < a.numFrames; ++k)
        for (uint32_t i = a.frameStart[(size_t) k]; i < a.frameStart[(size_t) k + 1]; ++i)
        {
            const auto& P = a.peaks[i];
            const double nk = (double) k * hop;
            const double w0 = 2 * kPiD * P.f / sr;
            if (P.prev < 0)
            {
                // birth: fade in over the previous hop, phase extrapolated backwards
                add ((int) nk - hop, (int) nk, [&] (double n) { return P.ph + w0 * (n - nk); }, [&] (double n) { return P.a * (1.0 - (nk - n) / hop); }, P.cL, P.cL, P.cR, P.cR);
            }
            if (P.next < 0)
            {
                add ((int) nk, (int) nk + hop, [&] (double n) { return P.ph + w0 * (n - nk); }, [&] (double n) { return P.a * (1.0 - (n - nk) / hop); }, P.cL, P.cL, P.cR, P.cR);
                continue;
            }
            const auto& Q = a.peaks[(size_t) P.next];
            const double w1 = 2 * kPiD * Q.f / sr, H = hop;
            const double M = std::round (((P.ph + w0 * H - Q.ph) + (w1 - w0) * H / 2) / (2 * kPiD));
            const double d = Q.ph + 2 * kPiD * M - P.ph - w0 * H;
            const double al = 3.0 / (H * H) * d - (w1 - w0) / H;
            const double be = -2.0 / (H * H * H) * d + (w1 - w0) / (H * H);
            add ((int) nk, (int) nk + hop, [&] (double n) { const double t = n - nk; return P.ph + w0 * t + al * t * t + be * t * t * t; },
                 [&] (double n) { return P.a + (Q.a - P.a) * (n - nk) / H; }, P.cL, Q.cL, P.cR, Q.cR);
        }
}

struct OnsetResult { std::vector<double> pos; std::vector<float> strength; std::vector<float> odf; int hop = 256; };

// v77 tonal onset function for the beat tracker (SuperFlux, Boeck & Widmer 2013): log magnitude on a
// 1/4-semitone scale (60 Hz .. 5 kHz) from a 85 ms window, compared with a maximum-filtered frame mu frames back.
// The pitch resolution sees chord / note changes that the critical-band flux misses on sustained material (beating
// partials inside one ERB band make that flux noisy), the maximum filter ignores vibrato and beating.
std::vector<float> tonalFlux (const std::vector<float>& mono, float sr, int hop, int F)
{
    std::vector<float> out ((size_t) F, 0.0f);
    const int Nw = (int) nextPow2 ((size_t) std::lround (4096.0 * sr / 48000.0));
    const Plan& plan = Plan::get ((size_t) Nw);
    std::vector<double> w ((size_t) Nw);
    for (int i = 0; i < Nw; ++i) w[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPiD * (i + 0.5) / Nw);
    const double fLo = 60.0, fHi = std::min (5000.0, 0.45 * sr);
    const int perOct = 48;
    const int NB = (int) std::floor (perOct * std::log2 (fHi / fLo)) + 1;
    std::vector<int> bandOf ((size_t) Nw / 2, -1);
    for (int b = 1; b < Nw / 2; ++b)
    {
        const double f = b * (double) sr / Nw;
        if (f >= fLo && f < fHi) bandOf[(size_t) b] = std::min (NB - 1, (int) std::floor (perOct * std::log2 (f / fLo)));
    }
    const int mu = std::max (1, (int) std::lround (0.25 * Nw / hop / 2.0));
    std::vector<std::vector<float>> hist ((size_t) mu + 1, std::vector<float> ((size_t) NB, 0.0f));
    std::vector<double> e ((size_t) NB);
    std::vector<cd> buf ((size_t) Nw);
    const int len = (int) mono.size();
    for (int k = 0; k < F; ++k)
    {
        const int c = k * hop;
        for (int i = 0; i < Nw; ++i) { const int n = c - Nw / 2 + i; buf[(size_t) i] = cd (n >= 0 && n < len ? mono[(size_t) n] * w[(size_t) i] : 0.0, 0.0); }
        plan.run (buf.data(), false);
        std::fill (e.begin(), e.end(), 0.0);
        for (int b = 1; b < Nw / 2; ++b) { const int q = bandOf[(size_t) b]; if (q >= 0) e[(size_t) q] = std::max (e[(size_t) q], std::abs (buf[(size_t) b])); }
        // empty bands (below the bin spacing at the bottom) take their neighbour
        for (int q = 1; q < NB; ++q) if (e[(size_t) q] == 0.0) e[(size_t) q] = e[(size_t) q - 1];
        auto& cur = hist[(size_t) (k % (mu + 1))];
        for (int q = 0; q < NB; ++q) cur[(size_t) q] = (float) std::log1p (1000.0 * e[(size_t) q] / (0.5 * Nw));
        if (k >= mu)
        {
            const auto& old = hist[(size_t) ((k - mu) % (mu + 1))];
            double fl = 0;
            for (int q = 0; q < NB; ++q)
            {
                float m = old[(size_t) q];
                for (int j = std::max (0, q - 2); j <= std::min (NB - 1, q + 2); ++j) m = std::max (m, old[(size_t) j]);
                fl += std::max (0.0f, cur[(size_t) q] - m);
            }
            // centred on the change (the window sees it mu / 2 frames early on average)
            const int at = std::clamp (k - mu / 2, 0, F - 1);
            out[(size_t) at] = std::max (out[(size_t) at], (float) fl);
        }
    }
    return out;
}

// beat-tracking onset function: the critical-band flux fused with the tonal flux, each normalised by its mean. On drums
// the band flux dominates (its peaks are far above its mean), on sustained material the tonal changes carry the beat.
std::vector<float> beatOdf (const std::vector<float>& flux, const std::vector<float>& tonal)
{
    const size_t F = std::min (flux.size(), tonal.size());
    auto peakiness = [&] (const std::vector<float>& v, double& mean)
    {
        mean = 0; for (size_t i = 0; i < F; ++i) mean += v[i]; mean /= std::max<size_t> (1, F);
        std::vector<float> s (v.begin(), v.begin() + (long) F);
        std::nth_element (s.begin(), s.begin() + (long) (s.size() * 95 / 100), s.end());
        return s.empty() ? 0.0 : s[s.size() * 95 / 100] / std::max (1e-12, mean);
    };
    double mF = 0, mT = 0;
    const double pF = peakiness (flux, mF), pT = peakiness (tonal, mT);
    // the more peaked (clearer) function gets the larger share
    const double wF = pF / std::max (1e-12, pF + pT), wT = 1.0 - wF;
    std::vector<float> o (F);
    for (size_t i = 0; i < F; ++i) o[i] = (float) (wF * flux[i] / std::max (1e-12, mF) + wT * tonal[i] / std::max (1e-12, mT));
    return o;
}

// onset peaks of the flux function, refined to the exact sample on the waveform
OnsetResult findOnsets (const std::vector<float>& flux, const std::vector<float>& mono, int hop, float sr)
{
    OnsetResult r; r.hop = hop; r.odf = flux;
    const int F = (int) flux.size();
    double mean = 0; for (float v : flux) mean += v; mean /= std::max (1, F);
    double var = 0; for (float v : flux) var += (v - mean) * (v - mean); const double sd = std::sqrt (var / std::max (1, F));
    const int wMax = std::max (2, (int) std::lround (0.03 * sr / hop));
    const int wMean = std::max (4, (int) std::lround (0.1 * sr / hop));
    const int minGap = std::max (2, (int) std::lround (0.045 * sr / hop));
    float odfMax = 0; for (float v : flux) odfMax = std::max (odfMax, v);
    int last = -100000;
    std::vector<int> peaks;
    for (int i = 0; i < F - 1; ++i)
    {
        const float v = flux[(size_t) i];
        if (v < 0.025f * odfMax) continue;          // v29.24: quieter attacks (ghost notes, soft hats) count too (was 0.06)
        bool isMax = true;
        for (int j = std::max (0, i - wMax); j <= std::min (F - 1, i + wMax) && isMax; ++j) if (flux[(size_t) j] > v) isMax = false;
        if (! isMax) continue;
        double lm = 0; int cnt = 0;
        for (int j = std::max (0, i - wMean); j <= std::min (F - 1, i + wMean); ++j) { lm += flux[(size_t) j]; ++cnt; }
        lm /= std::max (1, cnt);
        if (v < lm + 0.25 * sd || i - last < minGap) continue;     // v29.24: was 0.4 sd
        peaks.push_back (i); last = i;
    }
    const int len = (int) mono.size();
    const int g = std::max (4, (int) std::lround (0.0005 * sr));
    for (int pk : peaks)
    {
        // the flux at frame k compares the window at k with k-1: the attack lies within about a window before the centre
        const int c0 = std::max (2, pk * hop - (int) (0.024 * sr)), c1 = std::min (len - 2, pk * hop + hop);
        if (c1 <= c0 + 4) continue;
        const int e0 = std::max (1, c0 - 8 * g), e1 = std::min (len - 1, c1 + 8 * g);
        std::vector<float> e ((size_t) (e1 - e0 + 1));
        const float k = 1.0f - std::exp (-1.0f / (0.0001f * sr));          // 0.1 ms, forward + backward
        float st = 0;
        for (int n = e0; n <= e1; ++n) { const float d = std::abs (mono[(size_t) n] - mono[(size_t) n - 1]) + std::abs (mono[(size_t) n]); st += (d - st) * k; e[(size_t) (n - e0)] = st; }
        st = e.back();
        for (int n = e1; n >= e0; --n) { st += (e[(size_t) (n - e0)] - st) * k; e[(size_t) (n - e0)] = st; }
        float emax = 1e-9f; for (float v : e) emax = std::max (emax, v);
        double best = -1e9; int bestN = -1;
        for (int n = c0; n <= c1; ++n)
        {
            const int ia = n - e0 - g, ib = n - e0 + g;
            if (ia < 0 || ib >= (int) e.size()) continue;
            const double rise = std::log ((e[(size_t) ib] + 1e-3 * emax) / (e[(size_t) ia] + 1e-3 * emax));
            if (rise > best) { best = rise; bestN = n; }
        }
        if (bestN < 0) continue;
        double on = bestN;
        if (best > 0.4)
        {
            // the attack starts at the first sample that clearly leaves the floor before it (raw waveform, no smoothing):
            // above 4x the floor's RMS and 5 % of the peak right after
            double fl2 = 0; int fc = 0;
            for (int n = std::max (0, bestN - 8 * g); n < std::max (0, bestN - 3 * g); ++n) { fl2 += (double) mono[(size_t) n] * mono[(size_t) n]; ++fc; }
            const float floorRms = fc > 0 ? (float) std::sqrt (fl2 / fc) : 0.0f;
            float pkA = 0; for (int n = bestN; n < std::min (len, bestN + 6 * g); ++n) pkA = std::max (pkA, std::abs (mono[(size_t) n]));
            const float th = std::max (4.0f * floorRms, 0.05f * pkA);
            on = bestN;
            for (int n = std::max (1, bestN - 3 * g); n <= std::min (len - 1, bestN + 3 * g); ++n)
                if (std::abs (mono[(size_t) n]) > th)
                {
                    // sub-sample: where the rectified waveform crosses the threshold between n - 1 and n
                    const float a0 = std::abs (mono[(size_t) n - 1]), a1 = std::abs (mono[(size_t) n]);
                    const double frac = a1 > a0 ? std::clamp ((double) (th - a0) / (double) (a1 - a0), 0.0, 1.0) : 1.0;
                    on = (double) (n - 1) + frac;
                    break;
                }
        }
        else on = (double) (pk * hop - hop / 2);
        r.pos.push_back (std::max (0.0, on));
        r.strength.push_back (flux[(size_t) pk] / std::max (1e-9f, odfMax));
    }
    // keep them ordered and apart
    std::vector<size_t> ord (r.pos.size()); std::iota (ord.begin(), ord.end(), 0);
    std::sort (ord.begin(), ord.end(), [&] (size_t a, size_t b) { return r.pos[a] < r.pos[b]; });
    OnsetResult s; s.hop = r.hop; s.odf = std::move (r.odf);
    for (size_t i : ord) if (s.pos.empty() || r.pos[i] - s.pos.back() > 0.02 * sr) { s.pos.push_back (r.pos[i]); s.strength.push_back (r.strength[i]); }
    return s;
}

// tempo + beat grid from the onset function and the refined onsets
BeatInfo trackBeats (const OnsetResult& o, int length, float sr, double tempoHint)
{
    BeatInfo bi;
    const auto& odf = o.odf;
    const int F = (int) odf.size();
    const double fr = sr / (double) o.hop;
    if (F < (int) (fr * 1.5) || o.pos.size() < 3) return bi;
    std::vector<double> x ((size_t) F);
    double mean = 0; for (float v : odf) mean += v; mean /= F;
    for (int i = 0; i < F; ++i) x[(size_t) i] = odf[(size_t) i] - mean;
    const int lagMax = std::min (F - 2, (int) std::ceil (60.0 * fr / 40.0) + 4);
    std::vector<double> ac ((size_t) lagMax + 2, 0.0);
    for (int L = 1; L <= lagMax + 1 && L < F; ++L)
    {
        double s = 0;
        for (int i = L; i < F; ++i) s += x[(size_t) i] * x[(size_t) i - L];
        ac[(size_t) L] = s / (double) (F - L);
    }
    auto acAt = [&] (double L)
    {
        const int i = (int) std::floor (L); const double f = L - i;
        if (i < 1 || i + 1 > lagMax + 1) return -1e300;
        // the strongest value within +-2 % (tolerates small tempo drift and lag quantisation)
        double best = ac[(size_t) i] * (1 - f) + ac[(size_t) i + 1] * f;
        for (int j = (int) std::floor (L * 0.98); j <= (int) std::ceil (L * 1.02); ++j) if (j >= 1 && j <= lagMax + 1) best = std::max (best, ac[(size_t) j]);
        return best;
    };
    // 1) the strongest periodicity between 60 and 300 BPM
    const int l300 = std::max (2, (int) std::floor (60.0 * fr / 300.0)), l60 = std::min (lagMax, (int) std::ceil (60.0 * fr / 60.0));
    double bestAc = -1e300; int bestL = l300;
    for (int L = l300; L <= l60; ++L)
        if (ac[(size_t) L] > bestAc && ac[(size_t) L] >= ac[(size_t) L - 1] && ac[(size_t) L] >= ac[(size_t) L + 1]) { bestAc = ac[(size_t) L]; bestL = L; }
    // 2) the beat is a power-of-two relative of it: the fastest level whose grid lands on strong onsets about as well as
    //    the best one (a backbeat of kick + snare beats a grid of kicks only; offbeat hi-hats make eighths weaker)
    std::vector<double> sm ((size_t) F);
    {
        const int gw = std::max (1, (int) std::lround (0.01 * fr));
        for (int i = 0; i < F; ++i) { double a2 = 0; int c = 0; for (int j = -gw; j <= gw; ++j) { const int q = i + j; if (q >= 0 && q < F) { a2 = std::max (a2, (double) odf[(size_t) q]); ++c; } } sm[(size_t) i] = a2; }
    }
    auto gridScore = [&] (double T)
    {
        double best = 0;
        for (double ph = 0; ph < T; ph += 1.0)
        {
            double sum = 0; int cnt = 0;
            for (double t = ph; t < F - 1; t += T) { const int i = (int) t; const double f = t - i; sum += sm[(size_t) i] * (1 - f) + sm[(size_t) i + 1] * f; ++cnt; }
            if (cnt > 0) best = std::max (best, sum / cnt);
        }
        return best;
    };
    // candidates: every strong periodicity (AC peaks) and its octave relatives, kept in the 70..200 BPM range.
    // (the strongest peak alone can be a dotted or triplet relation of the beat)
    double maxAc = 0; for (int L = l300; L <= l60; ++L) maxAc = std::max (maxAc, ac[(size_t) L]);
    std::vector<double> fam;
    auto addOne = [&] (double t)
    {
        if (t < 2.0 || t > F / 2 || 60.0 * fr / t >= 200.0 || 60.0 * fr / t < 70.0) return;
        for (double q : fam) if (std::abs (q / t - 1.0) < 0.02) return;
        fam.push_back (t);
    };
    auto addCand = [&] (double t)
    {
        while (60.0 * fr / t >= 200.0) t *= 2.0;
        while (60.0 * fr / t < 70.0) t /= 2.0;
        addOne (t); addOne (t * 2.0); addOne (t / 2.0);
    };
    for (int L = std::max (2, l300); L <= l60; ++L)
        if (ac[(size_t) L] >= 0.25 * maxAc && ac[(size_t) L] >= ac[(size_t) L - 1] && ac[(size_t) L] >= ac[(size_t) L + 1]) addCand ((double) L);
    if (fam.empty()) { fam.push_back ((double) bestL); }
    std::sort (fam.begin(), fam.end(), std::greater<double>());           // slow -> fast (rbegin = fastest)
    double tau = fam.front();
    // the beat level: the fastest grid whose odd and even points are comparably strong. At eighth-note level, strong
    // beats alternate with weak off-beats; at the beat level, kick and snare (or chord hits) are on a par.
    auto alternation = [&] (double T)
    {
        double bestPh = 0, best = -1;
        for (double ph = 0; ph < T; ph += 1.0)
        {
            double sum = 0; int cnt = 0;
            for (double t = ph; t < F - 1; t += T) { const int i = (int) t; const double f = t - i; sum += sm[(size_t) i] * (1 - f) + sm[(size_t) i + 1] * f; ++cnt; }
            if (cnt > 0 && sum / cnt > best) { best = sum / cnt; bestPh = ph; }
        }
        double ev = 0, od = 0; int ne = 0, no = 0, j = 0;
        for (double t = bestPh; t < F; t += T, ++j)
        {
            const double v = sm[(size_t) std::min (F - 1, (int) std::lround (t))];
            if (j % 2 == 0) { ev += v; ++ne; } else { od += v; ++no; }
        }
        ev /= std::max (1, ne); od /= std::max (1, no);
        return std::min (ev, od) / std::max (1e-12, std::max (ev, od));
    };
    // refine every candidate to sub-frame precision by its grid fit (an integer lag drifts off the beats over a loop)
    for (auto& t : fam)
    {
        double bt = t, bs = gridScore (t);
        for (double c = t * 0.985; c <= t * 1.015; c += 0.02) { const double g = gridScore (c); if (g > bs) { bs = g; bt = c; } }
        t = bt;
    }
    double bestG = 0; for (double t : fam) bestG = std::max (bestG, gridScore (t));
   #ifdef SG_STRETCH_DEBUG
    for (double t : fam) std::fprintf (stderr, "cand %.2f BPM grid %.3f alt %.3f (best %.3f)\n", 60.0 * fr / t, gridScore (t), alternation (t), bestG);
   #endif
    bool chosen = false;
    // v56 loop prior: a sample cut as a loop holds a whole number of bars (8 / 16 / 32 / 64 / 128 beats, or 12 / 24 / 48).
    // On sustained material (leads, pads) the onset grid is ambiguous and the tracker drifted to unrelated tempi
    // (a 140 BPM loop read as 195). If the length gives such a tempo between 85 and 180 BPM that starts on an onset
    // and fits the onsets at least 80 % as well as the best candidate, it wins.
    {
        const double secs = (double) length / sr;
        const double firstOn = o.pos.empty() ? 1e9 : o.pos.front();
        double bestT = 0, bestScore = 0;
        if (secs > 1.0 && firstOn < 0.03 * sr)
            for (int nb : { 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 512 })
            {
                const double bpm = 60.0 * nb / secs;
                if (bpm < 85.0 || bpm > 180.0) continue;
                const double T = fr * 60.0 / bpm;
                const double g = gridScore (T);
                const double pref = 1.0 - 0.1 * std::abs (std::log2 (bpm / 128.0));   // mild preference for ~128
                if (g >= 0.8 * bestG && g * pref > bestScore) { bestScore = g * pref; bestT = T; }
            }
        if (bestT > 0) { tau = bestT; chosen = true; }
    }
    // v60: a tempo from the file name / metadata / the user's learned corrections is authoritative (when in range)
    if (tempoHint >= 40.0 && tempoHint <= 320.0) { tau = fr * 60.0 / tempoHint; chosen = true; }
    for (auto it = fam.rbegin(); it != fam.rend() && ! chosen; ++it)          // fastest first
        if (gridScore (*it) >= 0.75 * bestG && alternation (*it) >= 0.8) { tau = *it; chosen = true; }
    if (! chosen)
        for (auto it = fam.rbegin(); it != fam.rend(); ++it) if (gridScore (*it) >= 0.85 * bestG) { tau = *it; break; }
    if (! chosen || true) {   // parabolic refinement (keeps within +-2 %)
        const int L = (int) std::lround (tau);
        int Lb = L;
        for (int j = std::max (2, (int) std::floor (tau * 0.98)); j <= std::min (lagMax, (int) std::ceil (tau * 1.02)); ++j) if (ac[(size_t) j] > ac[(size_t) Lb]) Lb = j;
        if (Lb > 1 && Lb < lagMax)
        {
            const double a0 = ac[(size_t) Lb - 1], a1 = ac[(size_t) Lb], a2 = ac[(size_t) Lb + 1];
            const double den = a0 - 2 * a1 + a2;
            tau = Lb + (std::abs (den) > 1e-20 ? std::clamp (0.5 * (a0 - a2) / den, -0.5, 0.5) : 0.0);
        }
    }
    // 3) dynamic-programming beat tracking (Ellis 2007)
    std::vector<double> local ((size_t) F), cum ((size_t) F), back ((size_t) F, -1);
    {
        const int gw = std::max (1, (int) (tau / 16));
        for (int i = 0; i < F; ++i)
        {
            double s = 0, ws = 0;
            for (int j = -2 * gw; j <= 2 * gw; ++j)
            {
                const int q = i + j; if (q < 0 || q >= F) continue;
                const double w = std::exp (-0.5 * (double) j * j / ((double) gw * gw));
                s += w * odf[(size_t) q]; ws += w;
            }
            local[(size_t) i] = s / ws;
        }
    }
    const double tight = 100.0;
    for (int i = 0; i < F; ++i)
    {
        double best = 0; int arg = -1;
        for (int p = i - (int) std::round (2 * tau); p <= i - (int) std::round (tau / 2); ++p)
        {
            if (p < 0) continue;
            const double lg = std::log ((double) (i - p) / tau);
            const double sc = cum[(size_t) p] - tight * lg * lg;
            if (arg < 0 || sc > best) { best = sc; arg = p; }
        }
        cum[(size_t) i] = local[(size_t) i] + (arg >= 0 ? std::max (0.0, best) : 0.0);
        back[(size_t) i] = arg >= 0 && best > 0 ? arg : -1;
    }
    int endI = F - 1; double endBest = -1;
    for (int i = std::max (0, F - (int) std::round (tau) - 1); i < F; ++i) if (cum[(size_t) i] > endBest) { endBest = cum[(size_t) i]; endI = i; }
    std::vector<int> beats;
    for (int i = endI; i >= 0; i = (int) back[(size_t) i]) { beats.push_back (i); if (back[(size_t) i] < 0) break; }
    std::reverse (beats.begin(), beats.end());
    if (beats.size() < 2) return bi;
    // 4) beats -> nearest sample-accurate onsets -> robust line fit, then every onset on a sixteenth grid
    const double Ts = tau * o.hop;
    std::vector<double> bt;
    for (int bh : beats)
    {
        const double c = (double) bh * o.hop - 0.01 * sr;
        double best = 1e300, bp = c;
        for (double op : o.pos) { const double d = std::abs (op - c); if (d < best) { best = d; bp = op; } }
        bt.push_back (best < Ts / 6 ? bp : c);
    }
    auto fit = [] (const std::vector<double>& idx, const std::vector<double>& y, const std::vector<double>& w0, double& t0, double& T)
    {
        std::vector<double> w = w0;
        for (int it = 0; it < 8; ++it)
        {
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (size_t i = 0; i < y.size(); ++i) { sw += w[i]; sx += w[i] * idx[i]; sy += w[i] * y[i]; sxx += w[i] * idx[i] * idx[i]; sxy += w[i] * idx[i] * y[i]; }
            const double den = sw * sxx - sx * sx;
            if (std::abs (den) < 1e-12) return;
            T = (sw * sxy - sx * sy) / den; t0 = (sy - T * sx) / sw;
            std::vector<double> res (y.size());
            for (size_t i = 0; i < y.size(); ++i) res[i] = std::abs (y[i] - (t0 + T * idx[i]));
            auto sorted = res; std::nth_element (sorted.begin(), sorted.begin() + (long) sorted.size() / 2, sorted.end());
            const double c = std::max (1.0, 1.5 * 1.4826 * sorted[sorted.size() / 2]);
            for (size_t i = 0; i < y.size(); ++i) w[i] = w0[i] * (res[i] <= c ? 1.0 : c / res[i]);
        }
    };
    double t0 = bt.front(), T = Ts;
    {
        std::vector<double> idx, w;
        for (size_t i = 0; i < bt.size(); ++i) { idx.push_back ((double) i); w.push_back (1.0); }
        fit (idx, bt, w, t0, T);
    }
    // v52: the beat tracker may lock onto a different spacing on very regular material (a steady 1/16 gate has an
    // onset on every sixteenth). The chosen tempo was validated by its grid fit above: if the tracked beats drift more
    // than 3 % away from it, keep the validated period and take only the phase from the tracker (the median offset).
    if (std::abs (T / Ts - 1.0) > 0.03)
    {
        T = Ts;
        std::vector<double> ph;
        for (double b : bt) { double r = std::fmod (b - bt.front(), T); if (r > T / 2) r -= T; ph.push_back (r); }
        std::nth_element (ph.begin(), ph.begin() + (long) ph.size() / 2, ph.end());
        t0 = bt.front() + ph[ph.size() / 2];
    }
    for (int pass = 0; pass < 2; ++pass)
    {
        std::vector<double> idx, y, w;
        for (size_t j = 0; j < o.pos.size(); ++j)
        {
            const double q = (o.pos[j] - t0) / (T / 4.0);
            const double rq = std::round (q);
            if (std::abs (q - rq) > 0.15) continue;
            idx.push_back (rq / 4.0); y.push_back (o.pos[j]); w.push_back (0.25 + o.strength[j]);
        }
        if (y.size() >= 4) { double t1 = t0, T1 = T; fit (idx, y, w, t1, T1); if (std::abs (T1 / T - 1.0) < 0.03) { t0 = t1; T = T1; } }
    }
    // 5) a loop cut on the beat: its length is a whole number of beats -> exact tempo
    {
        const double nb = (double) length / T;
        const double rn = std::round (nb);
        const bool goodCount = rn >= 2 && (std::fmod (rn, 4.0) == 0.0 || rn == 2 || rn == 3 || rn == 6);
        const double firstOn = o.pos.empty() ? 1e9 : o.pos.front();
        if (goodCount && std::abs (nb - rn) / rn < 0.02 && firstOn < T / 8.0)
        {
            T = (double) length / rn;
            t0 = 0.0;
            bi.loopSnapped = true;
            bi.beatsInSample = (int) rn;
        }
    }
    while (t0 - T >= -0.5) t0 -= T;
    while (t0 < -0.5) t0 += T;
    {
        double on = 0, off = 0; int cn = 0;
        for (double t = t0; t < length; t += T)
        {
            const int i = (int) std::lround (t / o.hop), i2 = (int) std::lround ((t + T / 2) / o.hop);
            if (i >= 0 && i < F) { on += local[(size_t) i]; ++cn; }
            if (i2 >= 0 && i2 < F) off += local[(size_t) i2];
        }
        bi.confidence = cn > 0 ? std::clamp ((on - off) / (on + off + 1e-12), 0.0, 1.0) : 0.0;
    }
    bi.period = T; bi.firstBeat = t0; bi.bpm = 60.0 * sr / T;
    if (bi.beatsInSample == 0) bi.beatsInSample = (int) std::floor ((length - t0) / T + 1e-6);
    for (double t = t0; t < length; t += T) bi.beats.push_back (t);
    return bi;
}

// v29.8: beat grid from the neural tracker's beats (sample-accurate, possibly tempo-varying)
BeatInfo gridFromNeural (const beatnet::Result& nr, int length, float sr, const std::vector<double>& onsets, const std::vector<float>& strength)
{
    BeatInfo bi;
    const auto& bt = nr.beats;
    const size_t n = bt.size();
    if (n < 3) return bi;
    // robust line fit beat index -> position (iteratively reweighted)
    double t0 = bt.front(), T = (bt.back() - bt.front()) / (double) (n - 1);
    std::vector<double> w (n, 1.0);
    for (int it = 0; it < 8; ++it)
    {
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < n; ++i) { const double x = (double) i; sw += w[i]; sx += w[i] * x; sy += w[i] * bt[i]; sxx += w[i] * x * x; sxy += w[i] * x * bt[i]; }
        const double den = sw * sxx - sx * sx; if (std::abs (den) < 1e-12) break;
        T = (sw * sxy - sx * sy) / den; t0 = (sy - T * sx) / sw;
        std::vector<double> res (n); for (size_t i = 0; i < n; ++i) res[i] = std::abs (bt[i] - (t0 + T * (double) i));
        auto srt = res; std::nth_element (srt.begin(), srt.begin() + (long) n / 2, srt.end());
        const double c = std::max (1.0, 1.5 * 1.4826 * srt[n / 2]);
        for (size_t i = 0; i < n; ++i) w[i] = res[i] <= c ? 1.0 : c / res[i];
    }
    if (T <= 1.0) return bi;
    // steady: every interval within 2 % of the fitted period (allowing the odd outlier)
    int bad = 0;
    for (size_t i = 1; i < n; ++i) if (std::abs ((bt[i] - bt[i - 1]) / T - 1.0) > 0.02) ++bad;
    bi.steadyTempo = bad <= (int) (n / 10);
    // steady tempo: refine the grid on every sample-accurate onset that sits on a sixteenth (as the DSP tracker does),
    // weighted by onset strength - the beats alone are a handful of points, the onsets on the grid are many
    if (bi.steadyTempo)
        for (int pass = 0; pass < 2; ++pass)
        {
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0; int cnt = 0;
            for (size_t j = 0; j < onsets.size(); ++j)
            {
                const double q = (onsets[j] - t0) / (T / 4.0), rq = std::round (q);
                if (std::abs (q - rq) > 0.15) continue;
                const double x = rq / 4.0, ww = 0.25 + (j < strength.size() ? strength[j] : 0.5f);
                sw += ww; sx += ww * x; sy += ww * onsets[j]; sxx += ww * x * x; sxy += ww * x * onsets[j]; ++cnt;
            }
            const double den = sw * sxx - sx * sx;
            if (cnt < 4 || std::abs (den) < 1e-12) break;
            const double T1 = (sw * sxy - sx * sy) / den, t1 = (sy - T1 * sx) / sw;
            if (std::abs (T1 / T - 1.0) < 0.03) { T = T1; t0 = t1; } else break;
        }
    // a loop cut on the beat: its length is a whole number of beats -> exact tempo (as the DSP tracker does)
    if (bi.steadyTempo)
    {
        const double nb = (double) length / T, rn = std::round (nb);
        const bool goodCount = rn >= 2 && (std::fmod (rn, 4.0) == 0.0 || rn == 2 || rn == 3 || rn == 6);
        const double firstOn = onsets.empty() ? 1e9 : onsets.front();
        if (goodCount && std::abs (nb - rn) / rn < 0.02 && firstOn < T / 8.0 && [&] { const double r = std::fmod (std::fmod (t0, T) + T, T); return std::min (r, T - r) < T / 8.0; }())
        { T = (double) length / rn; t0 = 0.0; bi.loopSnapped = true; bi.beatsInSample = (int) rn; }
    }
    while (t0 - T >= -0.5) t0 -= T;
    while (t0 < -0.5) t0 += T;
    bi.period = T; bi.firstBeat = t0; bi.bpm = 60.0 * sr / T;
    if (bi.beatsInSample == 0) bi.beatsInSample = (int) std::floor ((length - t0) / T + 1e-6);
    if (bi.steadyTempo) for (double t = t0; t < length; t += T) bi.beats.push_back (t);
    else bi.beats = bt;
    // downbeats: the tracker's bar positions, mapped onto the (possibly regularised) beats
    bi.beatsPerBar = nr.beatsPerBar;
    for (size_t i = 0; i < n; ++i)
        if (nr.beatInBar[i] == 1)
        {
            double best = 1e300, at = bt[i];
            for (double b : bi.beats) if (std::abs (b - bt[i]) < best) { best = std::abs (b - bt[i]); at = b; }
            if (bi.downbeats.empty() || at > bi.downbeats.back() + 0.5 * T) bi.downbeats.push_back (at);
        }
    if (bi.steadyTempo && ! bi.downbeats.empty())
    {   // regular bars from the first downbeat
        const double d0 = bi.downbeats.front(), bar = T * bi.beatsPerBar;
        bi.downbeats.clear();
        double d = d0; while (d - bar >= -0.5) d -= bar;
        for (; d < length; d += bar) bi.downbeats.push_back (d);
    }
    bi.confidence = std::clamp (nr.meanActivation, 0.0, 1.0);
    bi.neural = true;
    return bi;
}

// v29.9 SELEBI-style percussive sharpening (after Akaishi, Holighaus & Yatabe 2026: percussion smears in a stretched
// phase vocoder because its magnitude comes from long, time-smeared analysis while the new phase is localised). The
// narrow low bands of the filterbank see an attack through their long time kernel (~2 / bandwidth): energy before the
// hit, a blurred peak. Where the separation network hears percussion, each such band's magnitude is re-shaped to the
// short-window (5 ms) envelope of its own frequency region: z_S = z * A_short / (A_short smoothed over the band's
// kernel). Phase is untouched; the gain is band-limited to the band's baseband rate. Stored as a separate copy of the
// affected bands only, played while stretching / shifting (1:1 keeps the exact decomposition).
void sharpenPercussion (Analysis& a, const float* res, int len, const std::vector<float>& mask, int maskFrames)
{
    const int B = beatnet::numBands();
    if (maskFrames <= 0 || (int) mask.size() < maskFrames * B) return;
    const double sr = a.sampleRate;
    const int Ns = (int) nextPow2 ((size_t) std::lround (256.0 * sr / 48000.0)), hs = Ns / 4;
    const int Fs = len / hs + 2;
    const Plan& plan = Plan::get ((size_t) Ns);
    std::vector<double> win ((size_t) Ns);
    for (int i = 0; i < Ns; ++i) win[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPiD * (i + 0.5) / Ns);
    // short-time power spectrum of the residual (only the bins below 2.5 kHz are needed)
    const int nb = std::min (Ns / 2, (int) std::ceil (2500.0 * Ns / sr) + 2);
    std::vector<float> P ((size_t) Fs * nb);
    std::vector<cd> buf ((size_t) Ns);
    for (int j = 0; j < Fs; ++j)
    {
        const int c = j * hs;
        for (int i = 0; i < Ns; ++i) { const int n = c - Ns / 2 + i; buf[(size_t) i] = cd (n >= 0 && n < len ? res[n] * win[(size_t) i] : 0.0, 0.0); }
        plan.run (buf.data(), false);
        for (int b = 0; b < nb; ++b) P[(size_t) j * nb + b] = (float) std::norm (buf[(size_t) b]);
    }
    const double binHz = sr / Ns;
    int64_t total = 0;
    std::vector<int> shaped;
    for (int k = 0; k < (int) a.bands.size(); ++k)
    {
        auto& bd = a.bands[(size_t) k];
        const double bw = std::max (1.0, bd.hi - bd.lo);
        const double kernel = 2.0 * sr / bw;                    // the band's time support (samples)
        if (bd.fc > 2000.0 || kernel < 3.0 * Ns) { bd.shOffset = -1; continue; }
        bd.shOffset = total; total += bd.L; shaped.push_back (k);
    }
    if (shaped.empty()) return;
    for (int ch = 0; ch < a.channels; ++ch) a.zS[ch].assign ((size_t) total, std::complex<float>());
    std::vector<double> As ((size_t) Fs), Al ((size_t) Fs);
    for (int k : shaped)
    {
        auto& bd = a.bands[(size_t) k];
        // the frequency region: the band, at least 1.5 bins wide
        const double half = std::max (0.5 * (bd.hi - bd.lo), 1.5 * binHz);
        const int b0 = std::max (1, (int) std::floor ((bd.fc - half) / binHz)), b1 = std::min (nb - 1, (int) std::ceil ((bd.fc + half) / binHz));
        for (int j = 0; j < Fs; ++j) { double e = 0; for (int b = b0; b <= b1; ++b) e += P[(size_t) j * nb + b]; As[(size_t) j] = std::sqrt (e); }
        // the long (band-kernel) view of the same envelope: Hann over the kernel length
        const int Lk = std::max (1, (int) std::lround (2.0 * sr / std::max (1.0, bd.hi - bd.lo) / hs));
        double amax = 1e-30; for (double v : As) amax = std::max (amax, v);
        for (int j = 0; j < Fs; ++j)
        {
            double sum = 0, ws = 0;
            for (int q = -Lk / 2; q <= Lk / 2; ++q)
            {
                const int jj = j + q; if (jj < 0 || jj >= Fs) continue;
                const double w = 0.5 + 0.5 * std::cos (2.0 * kPiD * q / (Lk + 1));
                sum += w * As[(size_t) jj]; ws += w;
            }
            Al[(size_t) j] = sum / std::max (1e-12, ws);
        }
        const int lb = std::clamp ((int) std::floor (beatnet::kBandsPerOct * std::log2 (std::max (beatnet::kFLo, bd.fc) / beatnet::kFLo)), 0, B - 1);
        for (int i = 0; i < bd.L; ++i)
        {
            const double t = (double) i * bd.D - a.pad;                    // source time of this baseband sample
            double g = 1.0;
            if (t >= 0 && t < len)
            {
                // envelope ratio averaged over one baseband sample (keeps the gain inside the band's bandwidth)
                const double j0 = (t - 0.5 * bd.D) / hs, j1 = (t + 0.5 * bd.D) / hs;
                double rs = 0, rl = 0; int cnt = 0;
                for (int j = std::max (0, (int) std::floor (j0)); j <= std::min (Fs - 1, (int) std::ceil (j1)); ++j) { rs += As[(size_t) j]; rl += Al[(size_t) j]; ++cnt; }
                if (cnt > 0 && rl > 1e-4 * amax)
                {
                    const double raw = std::clamp (rs / rl, 0.0, 3.0);
                    const double fr = t / sr * beatnet::kFps;
                    const int f0 = std::clamp ((int) fr, 0, maskFrames - 1), f1 = std::min (maskFrames - 1, f0 + 1);
                    const double ft = std::clamp (fr - f0, 0.0, 1.0);
                    const double p = (1.0 - ft) * mask[(size_t) f0 * B + lb] + ft * mask[(size_t) f1 * B + lb];
                    // only clearly percussive regions are sharpened (soft knee 0.35 .. 0.75)
                    const double pw = std::clamp ((p - 0.35) / 0.4, 0.0, 1.0);
                    g = 1.0 + pw * (raw - 1.0);
                }
            }
            for (int ch = 0; ch < a.channels; ++ch)
                a.zS[ch][(size_t) (bd.shOffset + i)] = a.z[ch][(size_t) (bd.offset + i)] * (float) g;
        }
    }
}

// ---- frameless ERB filterbank of a signal (one FFT of the whole thing)
void filterbank (Analysis& a, const float* const* chans, int len, const std::atomic<bool>* cancel, bool& cancelled)
{
    const float sampleRate = a.sampleRate;
    const size_t N = nextPow2 ((size_t) len + 2 * (size_t) a.pad);
    a.fftSize = (int64_t) N;
    const double nyq = sampleRate * 0.5;
    const auto c = bandCentres (nyq);
    const int K = std::min ((int) c.size(), Player::kMaxBands);
    int64_t total = 0;
    a.bands.clear();
    for (int k = 0; k < K; ++k)
    {
        Band bd;
        bd.fc = c[(size_t) k];
        bd.lo = k > 0 ? c[(size_t) k - 1] : 0.0;
        bd.hi = k + 1 < (int) c.size() ? c[(size_t) k + 1] : nyq;
        bd.carrierBin = (int64_t) std::llround (bd.fc * (double) N / sampleRate);
        bd.omega = 2.0 * kPiD * (double) bd.carrierBin / (double) N;
        const int64_t loB = (int64_t) std::ceil (bd.lo * (double) N / sampleRate), hiB = std::min ((int64_t) N / 2, (int64_t) std::floor (bd.hi * (double) N / sampleRate));
        const int64_t half = std::max (bd.carrierBin - loB, hiB - bd.carrierBin) + 1;
        bd.L = (int) std::min ((size_t) N, nextPow2 ((size_t) (4 * half + 4)));
        bd.D = (int) (N / (size_t) bd.L);
        bd.offset = total;
        total += bd.L;
        a.bands.push_back (bd);
    }
    std::vector<cd> X (N), Bf;
    Plan bigPlan (N);                       // not cached: large
    const Plan& big = bigPlan;
    for (int ch = 0; ch < a.channels; ++ch)
    {
        if (cancel != nullptr && cancel->load()) { cancelled = true; return; }
        const float* src = chans[ch];
        std::fill (X.begin(), X.end(), cd());
        for (int i = 0; i < len; ++i) X[(size_t) (i + a.pad)] = cd (src[i], 0.0);
        if (a.circular)
        {
            // v56: the loop's tail before the start and its head after the end: band signals at the loop point then
            // continue exactly into each other (the residual clicked at every loop wrap and at the very start)
            for (int j = 1; j <= a.pad && j <= len; ++j)
            {
                X[(size_t) (a.pad - j)] = cd (src[len - j], 0.0);
                X[(size_t) (a.pad + len - 1 + j)] = cd (src[j - 1], 0.0);
            }
        }
        big.run (X.data(), false);
        a.z[ch].assign ((size_t) total, std::complex<float>());
        for (int k = 0; k < K; ++k)
        {
            const auto& bd = a.bands[(size_t) k];
            Bf.assign ((size_t) bd.L, cd());
            const int64_t loB = std::max<int64_t> (0, (int64_t) std::ceil (bd.lo * (double) N / sampleRate) - 1);
            const int64_t hiB = std::min ((int64_t) N / 2, (int64_t) std::floor (bd.hi * (double) N / sampleRate) + 1);
            for (int64_t bin = loB; bin <= hiB; ++bin)
            {
                const double f = (double) bin * sampleRate / (double) N;
                const double w = bandWeight (c, k, f);
                if (w <= 0.0) continue;
                const double sc = (bin == 0 || bin == (int64_t) N / 2) ? 1.0 : 2.0;
                const int64_t m = bin - bd.carrierBin;
                const int64_t idx = ((m % bd.L) + bd.L) % bd.L;
                Bf[(size_t) idx] += X[(size_t) bin] * (w * sc);
            }
            Plan::get ((size_t) bd.L).run (Bf.data(), true);
            const double norm = 1.0 / (double) N;
            for (int j = 0; j < bd.L; ++j) a.z[ch][(size_t) (bd.offset + j)] = std::complex<float> (Bf[(size_t) j] * norm);
        }
    }
    float pk = 0;
    for (auto& bd : a.bands)
    {
        const auto* left = a.z[0].data() + bd.offset;
        const auto* right = a.channels > 1 ? a.z[1].data() + bd.offset : nullptr;
        if (right)
        {
            double mid = 0, side = 0;
            for (int j = 0; j < bd.L; ++j)
            {
                mid += std::norm (left[j] + right[j]);
                side += std::norm (left[j] - right[j]);
            }
            bd.sideReference = side > 4 * mid;
        }
        for (int j = 0; j < bd.L; ++j)
            pk = std::max (pk, std::abs (right ? (bd.sideReference ? left[j] - right[j] : left[j] + right[j]) : left[j]));
    }
    a.peakAmp = pk;
}
} // namespace

std::unique_ptr<Analysis> Analysis::analyze (const float* l, const float* r, int len, float sampleRate,
                                              const std::atomic<bool>* cancel, double maxSeconds, bool sines, double tempoHint)
{
    auto a = std::make_unique<Analysis>();
    a->sampleRate = sampleRate;
    len = std::max (0, std::min (len, (int) (maxSeconds * sampleRate)));
    a->length = len;
    if (len < 64) return a;
    bool stereo = r != nullptr && r != l;
    if (stereo) { stereo = false; for (int i = 0; i < len; ++i) if (l[i] != r[i]) { stereo = true; break; } }
    a->channels = stereo ? 2 : 1;
    a->pad = (int) std::lround (0.35 * sampleRate);
    {
        // v56: sound at both ends (not a one-shot fading in / out) = a loop
        auto rmsOf = [&] (int from, int n) { double e = 0; for (int i = from; i < from + n; ++i) { e += (double) l[i] * l[i] + (stereo ? (double) r[i] * r[i] : 0.0); } return std::sqrt (e / std::max (1, n)); };
        const int n = std::min (len / 4, (int) (0.02 * sampleRate));
        const double all = rmsOf (0, len);
        a->circular = n > 16 && all > 1e-6 && rmsOf (len - n, n) > 0.12 * all;   // loud at the end: it will be looped (or it is cut)
    }
    a->hop = std::max (64, (int) nextPow2 ((size_t) std::lround (256.0 * sampleRate / 48000.0)));
    if (a->hop > (int) std::lround (320.0 * sampleRate / 48000.0)) a->hop /= 2;
    // 1. partials (multi-resolution, phase-consistent tracks) + onset function
    auto sa = analyseSines (l, stereo ? r : nullptr, len, sampleRate, a->hop, cancel, sines);
    if (cancel != nullptr && cancel->load()) return nullptr;
    a->numFrames = (int) sa.frames.size();
    std::vector<float> mono ((size_t) len);
    if (stereo) sgstereo::guide (l, r, len, mono.data());
    else std::copy_n (l, len, mono.data());
    const auto on = findOnsets (sa.flux, mono, a->hop, sampleRate);
    std::vector<float> resL (l, l + len), resR;
    if (stereo) resR.assign (r, r + len);
    if (sines)
    {
        trackPeaks (sa, sampleRate, a->hop, a->numTracks);
        // onset-aware trimming: the long low-frequency windows see an attack up to half a window early, so a partial
        // that is born just before an attack would start too soon (stretched, that is pre-echo). Such partials start at
        // the attack; partials that were already sounding before the window reached it are left alone.
        {
            const int span = (int) std::ceil (std::lround (4096.0 * sampleRate / 48000.0) * 0.5 / a->hop) + 1;
            for (size_t oi = 0; oi < on.pos.size(); ++oi)
            {
                if (on.strength[oi] < 0.15f) continue;
                const int kOn = (int) std::ceil (on.pos[oi] / a->hop);
                if (kOn <= 0 || kOn >= a->numFrames) continue;
                for (size_t ci = 0; ci < sa.frames[(size_t) kOn].size(); ++ci)
                {
                    auto& c = sa.frames[(size_t) kOn][ci];
                    if (c.prev < 0) continue;
                    // walk back to the track's start
                    int k = kOn, idx = (int) ci, steps = 0;
                    while (sa.frames[(size_t) k][(size_t) idx].prev >= 0 && steps <= span) { idx = sa.frames[(size_t) k][(size_t) idx].prev; --k; ++steps; }
                    if (steps > span) continue;                       // sounding long before: keep
                    // cut: everything before kOn leaves the partial (it stays in the residual, where it belongs)
                    k = kOn; idx = (int) ci;
                    int pidx = c.prev; c.prev = -1;
                    for (int kk = kOn - 1; kk >= 0 && pidx >= 0; --kk)
                    {
                        auto& p = sa.frames[(size_t) kk][(size_t) pidx];
                        const int nx = p.prev;
                        p.track = -2; p.next = -1; p.prev = -1;
                        pidx = nx;
                    }
                }
            }
        }
        // keep tracks of at least 5 frames (~27 ms), 8 above 5 kHz: shorter ones are noise and stay in the residual
        std::vector<int> tlen ((size_t) a->numTracks, 0), tstart ((size_t) a->numTracks, 1 << 30), tend ((size_t) a->numTracks, -1);
        std::vector<float> tf ((size_t) a->numTracks, 0.0f);
        for (int k = 0; k < a->numFrames; ++k) for (auto& p : sa.frames[(size_t) k]) { if (p.track < 0) continue; ++tlen[(size_t) p.track]; tf[(size_t) p.track] += p.f; tstart[(size_t) p.track] = std::min (tstart[(size_t) p.track], k); tend[(size_t) p.track] = std::max (tend[(size_t) p.track], k); }
        std::vector<int> remap ((size_t) a->numTracks, -1);
        int nt = 0;
        for (int t = 0; t < a->numTracks; ++t)
        {
            const float mf = tlen[(size_t) t] > 0 ? tf[(size_t) t] / (float) tlen[(size_t) t] : 0.0f;
            if (tlen[(size_t) t] >= (mf > 5000.0f ? 8 : 5)) remap[(size_t) t] = nt++;
        }
        // oscillator slots: interval colouring, a track occupies [start - 1, end + 1] (fade in / out hops)
        std::vector<int> slotOf ((size_t) nt, 0);
        {
            std::vector<int> order; for (int t = 0; t < a->numTracks; ++t) if (remap[(size_t) t] >= 0) order.push_back (t);
            // (tracks that lost their head to an onset keep their id; their start frame is recomputed above)
            std::sort (order.begin(), order.end(), [&] (int x, int y) { return tstart[(size_t) x] < tstart[(size_t) y]; });
            std::vector<int> slotEnd;   // last occupied frame per slot
            for (int t : order)
            {
                int s = -1;
                for (size_t q = 0; q < slotEnd.size(); ++q) if (slotEnd[q] < tstart[(size_t) t] - 1) { s = (int) q; break; }
                if (s < 0 && (int) slotEnd.size() >= Player::kMaxSlots) { remap[(size_t) t] = -1; continue; }   // too dense: stays in the residual
                if (s < 0) { s = (int) slotEnd.size(); slotEnd.push_back (0); }
                slotEnd[(size_t) s] = tend[(size_t) t] + 1;
                slotOf[(size_t) remap[(size_t) t]] = s;
            }
            a->numSlots = (int) slotEnd.size();
        }
        a->numTracks = nt;
        a->frameStart.assign ((size_t) a->numFrames + 1, 0);
        std::vector<std::vector<int>> newIdx ((size_t) a->numFrames);
        for (int k = 0; k < a->numFrames; ++k)
        {
            a->frameStart[(size_t) k] = (uint32_t) a->peaks.size();
            auto& fr = sa.frames[(size_t) k];
            newIdx[(size_t) k].assign (fr.size(), -1);
            for (size_t i = 0; i < fr.size(); ++i)
            {
                const auto& p = fr[i];
                if (p.track < 0) continue;
                const int t = remap[(size_t) p.track];
                if (t < 0) continue;
                newIdx[(size_t) k][i] = (int) a->peaks.size();
                Peak q; q.f = p.f; q.a = p.a; q.ph = p.ph; q.cL = p.cL; q.cR = p.cR; q.track = (uint32_t) t; q.slot = slotOf[(size_t) t];
                a->peaks.push_back (q);
            }
        }
        a->frameStart[(size_t) a->numFrames] = (uint32_t) a->peaks.size();
        for (int k = 0; k < a->numFrames; ++k)
        {
            auto& fr = sa.frames[(size_t) k];
            for (size_t i = 0; i < fr.size(); ++i)
            {
                const int me = newIdx[(size_t) k][i];
                if (me < 0) continue;
                if (fr[i].next >= 0 && k + 1 < a->numFrames) a->peaks[(size_t) me].next = newIdx[(size_t) k + 1][(size_t) fr[i].next];
                if (fr[i].prev >= 0 && k > 0) a->peaks[(size_t) me].prev = newIdx[(size_t) k - 1][(size_t) fr[i].prev];
            }
        }
        // smooth the frequency along each track ([1 2 1]): estimation jitter would become FM once time is stretched.
        // (the residual absorbs the difference, the decomposition stays exact)
        {
            // amplitude too, where the partial is steady (neighbours within 1.5 dB): leakage from neighbouring partials
            // makes the estimate wobble with their beating, which stretching would turn into audible AM. Attacks stay.
            for (int pass = 0; pass < 2; ++pass)
            {
                std::vector<float> fs (a->peaks.size()), as (a->peaks.size());
                for (size_t i = 0; i < a->peaks.size(); ++i)
                {
                    const auto& P = a->peaks[i];
                    fs[i] = P.f; as[i] = P.a;
                    if (P.prev < 0 || P.next < 0) continue;
                    const auto &A = a->peaks[(size_t) P.prev], &C = a->peaks[(size_t) P.next];
                    fs[i] = 0.25f * A.f + 0.5f * P.f + 0.25f * C.f;
                    if (std::abs (std::log (A.a / P.a)) < 0.17f && std::abs (std::log (C.a / P.a)) < 0.17f) as[i] = 0.25f * A.a + 0.5f * P.a + 0.25f * C.a;
                }
                for (size_t i = 0; i < a->peaks.size(); ++i) { a->peaks[i].f = fs[i]; a->peaks[i].a = as[i]; }
            }
        }
        // 2. residual = signal - resynthesized partials
        std::vector<float> sL ((size_t) len, 0.0f), sR (stereo ? (size_t) len : 0, 0.0f);
        synthTracksImpl (*a, sL.data(), stereo ? sR.data() : nullptr, len);
        double ex = 0, er = 0;
        for (int i = 0; i < len; ++i)
        {
            ex += (double) l[i] * l[i];
            resL[(size_t) i] -= sL[(size_t) i];
            er += (double) resL[(size_t) i] * resL[(size_t) i];
            if (stereo) { ex += (double) r[i] * r[i]; resR[(size_t) i] -= sR[(size_t) i]; er += (double) resR[(size_t) i] * resR[(size_t) i]; }
        }
        a->sineEnergy = ex > 0 ? (float) std::clamp (1.0 - er / ex, 0.0, 1.0) : 0.0f;
        for (auto& p : a->peaks) a->sineMax = std::max (a->sineMax, p.a);
    }
    else a->frameStart.assign ((size_t) a->numFrames + 1, 0);
    if (cancel != nullptr && cancel->load()) return nullptr;
    // 3. the residual (noise, transients, whatever the partials missed) through the frameless filterbank
    {
        const float* chans[2] = { resL.data(), stereo ? resR.data() : resL.data() };
        bool cancelled = false;
        filterbank (*a, chans, len, cancel, cancelled);
        if (cancelled) return nullptr;
    }
    // v29.9 neural percussive / tonal separation -> SELEBI-style sharpening of the smeared low bands
    std::vector<float> percMask, percEnergy; int percFrames = 0;
    if (percussiveSharpening().load())
    {
        percMask = beatnet::percussiveMask (mono.data(), len, sampleRate, percFrames, &percEnergy);
        std::vector<float> resMid (resL);
        if (stereo) sgstereo::guide (resL.data(), resR.data(), len, resMid.data());
        sharpenPercussion (*a, resMid.data(), len, percMask, percFrames);
    }
    // 4. onsets + beat grid
    a->onsets = on.pos; a->onsetStrength = on.strength;
    // v77: the beat grid runs on the fused (band + tonal) onset function, the onset positions stay the refined ones
    // Both grids are tracked; the band-flux grid (whose strong / weak pattern picks the metrical level on percussive
    // material) is kept unless the fused one is clearly more confident (sustained, chordal material).
    OnsetResult onB = on;
    a->beat = trackBeats (on, len, sampleRate, tempoHint);
    {
        OnsetResult onT = on;
        onT.odf = beatOdf (on.odf, tonalFlux (mono, sampleRate, a->hop, (int) on.odf.size()));
        const auto bt = trackBeats (onT, len, sampleRate, tempoHint);
        if (bt.bpm > 0 && (a->beat.bpm <= 0 || bt.confidence > a->beat.confidence + 0.1 && bt.confidence >= 0.55)) { a->beat = bt; onB = std::move (onT); }
    }
    // v29.8 neural beat / downbeat tracker (SGBeatNet): replaces the DSP grid unless a tempo hint is authoritative or
    // the network sees no beat (mean activation at the decoded beats below 0.25)
    const double dspBpm = a->beat.bpm;
    beatnet::Result nr;
    if (neuralBeats().load() && tempoHint <= 0.0)
    {
        nr = beatnet::track (mono.data(), len, sampleRate, on.pos, a->beat.bpm);
        if (nr.ok && nr.meanActivation >= 0.25)
        {
            auto g = gridFromNeural (nr, len, sampleRate, on.pos, on.strength);
            const auto& dsp = a->beat;
            // both agree on a steady tempo and its phase: the DSP grid (fitted on every sample-accurate onset, sub-sample
            // exact) stays, the network adds the bar (downbeats, meter)
            bool agree = g.bpm > 0 && dsp.bpm > 0 && std::abs (g.bpm / dsp.bpm - 1.0) < 0.01;
            if (agree)
            {
                // every neural beat near the DSP grid (90 % within 50 ms): a tempo change pulls them away from it
                std::vector<double> dev;
                for (double b : nr.beats) dev.push_back (std::abs (std::remainder (b - dsp.firstBeat, dsp.period)));
                std::sort (dev.begin(), dev.end());
                agree = ! dev.empty() && dev[dev.size() * 9 / 10] < (nr.meanActivation >= 0.5 ? 0.05 : 0.1) * sampleRate;   // an unsure network scatters more
            }
            if (agree)
            {
                BeatInfo m = dsp;
                m.beatsPerBar = g.beatsPerBar; m.neural = true; m.steadyTempo = true;
                if (! g.downbeats.empty() && ! m.beats.empty())
                {
                    // the bar phase: the DSP beat nearest to the network's first downbeat
                    size_t k0 = 0; double bd = 1e300;
                    for (size_t k = 0; k < m.beats.size(); ++k) if (std::abs (m.beats[k] - g.downbeats.front()) < bd) { bd = std::abs (m.beats[k] - g.downbeats.front()); k0 = k; }
                    for (size_t k = k0 % (size_t) m.beatsPerBar; k < m.beats.size(); k += (size_t) m.beatsPerBar) m.downbeats.push_back (m.beats[k]);
                }
                a->beat = std::move (m);
            }
            else if (g.bpm > 0) a->beat = std::move (g);
        }
    }
    // which multiple of the pulse is the tempo: a model trained on loops with a known tempo (SGTempoRank.h). Music whose tempo changes
    // keeps the network's beats, and a sample without a tempo so far (too short, too few onsets) stays without one.
    if (tempoHint <= 0.0 && a->beat.bpm > 0.0)
    {
        temporank::Input ti; ti.odf = &on.odf; ti.hop = a->hop; ti.onsets = &on.pos; ti.strength = &on.strength; ti.pb = &nr.pb; ti.pd = &nr.pd;
        ti.length = len; ti.sr = sampleRate; ti.dspBpm = dspBpm; ti.curBpm = a->beat.bpm; ti.loudEnd = a->circular;
        const auto c = temporank::choose (ti);
        const bool steady = ! a->beat.neural || a->beat.steadyTempo;
        if (c.bpm > 0.0 && (steady ? std::abs (c.bpm / a->beat.bpm - 1.0) > 0.01 : c.beats > 0 && temporank::gridFit (c) >= temporank::steadyFit))
        {
            auto g = trackBeats (onB, len, sampleRate, c.bpm);
            if (c.beats > 0 && ! on.pos.empty() && on.pos.front() < 0.03 * sampleRate)
            {   // cut on the beat: the length gives the exact grid
                const double conf = g.confidence;
                g = BeatInfo(); g.confidence = conf;
                g.period = (double) len / c.beats; g.firstBeat = 0.0; g.bpm = 60.0 * sampleRate / g.period;
                g.loopSnapped = true; g.beatsInSample = c.beats;
                for (int k = 0; k < c.beats; ++k) g.beats.push_back (k * g.period);
            }
            if (g.bpm > 0.0)
            {
                if (std::abs (g.bpm / a->beat.bpm - 1.0) < 0.02) g.beatsPerBar = a->beat.beatsPerBar;   // same beat: keep the meter
                a->beat = std::move (g);
            }
        }
    }
    // v60 learning: no hint given, but the user's history says this detected tempo is really another one
    if (tempoHint <= 0.0 && a->beat.bpm > 0.0)
        if (const double lt = learnedTempo (a->beat.bpm); lt > 0.0 && std::abs (lt / a->beat.bpm - 1.0) > 0.01)
            a->beat = trackBeats (onB, len, sampleRate, lt);
    // v67 local ML (SGLocalML.h): the onset classifier removes the candidates that are not real hits / note starts
    // (vibrato, tremolo, bow changes, swells, legato pitch moves) from the transient set the player reacts to. The
    // tempo / beat grid above still uses every candidate. Strong flux peaks are always kept (dense drum mixes are
    // outside the synthetic training data).
    if (ml::enabled().load (std::memory_order_relaxed) && ! a->onsets.empty())
    {
        // v68 hybrid decision (SGLocalML.h): DSP-protected transients and out-of-range inputs are always kept, the
        // network may only remove a weak candidate it is confident about (stricter in dense, loop-like material)
        ml::OnsetContext ctx; ctx.candidatesPerSecond = (float) (a->onsets.size() * sampleRate / std::max (1, len));
        std::vector<double> kp; std::vector<float> ks;
        for (size_t i = 0; i < a->onsets.size(); ++i)
        {
            const float st = i < a->onsetStrength.size() ? a->onsetStrength[i] : 0.5f;
            if (ml::judgeOnset (mono.data(), len, a->onsets[i], sampleRate, st, ctx).keep) { kp.push_back (a->onsets[i]); ks.push_back (st); }
        }
        a->onsets.swap (kp); a->onsetStrength.swap (ks);
    }
    a->computeTrackLen();
    // v29.9: percussive share of every onset (mask just after it, averaged over the bands that rose)
    if (percFrames > 0)
    {
        const int B = beatnet::numBands();
        for (double o : a->onsets)
        {
            // the frames just after the onset, each band weighted by how much it rose (its new energy)
            double s = 0, ws = 0;
            for (int df = 0; df <= 2; ++df)
            {
                const int f0 = std::clamp ((int) std::lround (o / sampleRate * beatnet::kFps) + df, 0, percFrames - 1);
                const int fp = std::max (0, f0 - 3);
                for (int q = 0; q < B; ++q)
                {
                    const double w = std::max (0.0f, percEnergy[(size_t) f0 * B + q] - percEnergy[(size_t) fp * B + q]) + 0.05 * percEnergy[(size_t) f0 * B + q];
                    s += w * percMask[(size_t) f0 * B + q]; ws += w;
                }
            }
            a->onsetPerc.push_back ((float) (ws > 1e-9 ? s / ws : 1.0));
        }
    }
    return a;
}


//==============================================================================
// v60 analysis cache, content hash, tempo from file names, learned tempo corrections
//==============================================================================
namespace
{
constexpr uint32_t kCacheMagic = 0x53474131u;   // "SGA1"
constexpr uint32_t kCacheVersion = 77u; // bump when the analysis changes: old cache files are ignored
// v67: the Neural analysis switch changes the onsets, so it is part of the cache version; so are the tempo-rank
// weights (public / local private build, SGTempoRank.h): an analysis made with the other set is not reused
inline uint32_t cacheVersionNow() { return kCacheVersion + (temporank::kPrivateWeights ? 0u : 1u << 16) + (ml::enabled().load() ? 1u + 10u * (uint32_t) ml::userNetVersion().load() : 1000u); }
template <typename T> void putPod (std::FILE* f, const T& v) { std::fwrite (&v, sizeof (T), 1, f); }
template <typename T> bool getPod (std::FILE* f, T& v) { return std::fread (&v, sizeof (T), 1, f) == 1; }
template <typename T> void putVec (std::FILE* f, const std::vector<T>& v)
{
    const uint64_t n = v.size(); putPod (f, n);
    if (n) std::fwrite (v.data(), sizeof (T), (size_t) n, f);
}
template <typename T> bool getVec (std::FILE* f, std::vector<T>& v, uint64_t maxN)
{
    uint64_t n = 0; if (! getPod (f, n) || n > maxN) return false;
    v.resize ((size_t) n);
    return n == 0 || std::fread (v.data(), sizeof (T), (size_t) n, f) == (size_t) n;
}
}

bool Analysis::save (const std::string& path) const
{
    std::FILE* f = std::fopen ((path + ".tmp").c_str(), "wb");
    if (f == nullptr) return false;
    putPod (f, kCacheMagic); putPod (f, cacheVersionNow());
    putPod (f, sampleRate); putPod (f, length); putPod (f, pad); putPod (f, circular); putPod (f, fftSize); putPod (f, channels);
    putPod (f, hop); putPod (f, numFrames); putPod (f, numSlots); putPod (f, numTracks); putPod (f, sineEnergy); putPod (f, sineMax); putPod (f, peakAmp);
    putVec (f, frameStart); putVec (f, peaks); putVec (f, bands); putVec (f, z[0]); putVec (f, z[1]); putVec (f, onsets); putVec (f, onsetStrength);
    putPod (f, beat.bpm); putPod (f, beat.period); putPod (f, beat.firstBeat); putPod (f, beat.confidence); putPod (f, beat.loopSnapped); putPod (f, beat.beatsInSample);
    putVec (f, beat.beats);
    putVec (f, beat.downbeats); putPod (f, beat.beatsPerBar); putPod (f, beat.neural); putPod (f, beat.steadyTempo);
    putVec (f, zS[0]); putVec (f, zS[1]); putVec (f, onsetPerc);
    const bool ok = std::ferror (f) == 0;
    std::fclose (f);
    if (! ok) { std::remove ((path + ".tmp").c_str()); return false; }
    std::remove (path.c_str());
    return std::rename ((path + ".tmp").c_str(), path.c_str()) == 0;
}

std::unique_ptr<Analysis> Analysis::load (const std::string& path)
{
    std::FILE* f = std::fopen (path.c_str(), "rb");
    if (f == nullptr) return nullptr;
    auto a = std::make_unique<Analysis>();
    uint32_t magic = 0, ver = 0;
    const uint64_t big = (uint64_t) 1 << 34;
    bool ok = getPod (f, magic) && getPod (f, ver) && magic == kCacheMagic && ver == cacheVersionNow()
           && getPod (f, a->sampleRate) && getPod (f, a->length) && getPod (f, a->pad) && getPod (f, a->circular) && getPod (f, a->fftSize) && getPod (f, a->channels)
           && getPod (f, a->hop) && getPod (f, a->numFrames) && getPod (f, a->numSlots) && getPod (f, a->numTracks) && getPod (f, a->sineEnergy) && getPod (f, a->sineMax) && getPod (f, a->peakAmp)
           && getVec (f, a->frameStart, big) && getVec (f, a->peaks, big) && getVec (f, a->bands, 4096) && getVec (f, a->z[0], big) && getVec (f, a->z[1], big)
           && getVec (f, a->onsets, big) && getVec (f, a->onsetStrength, big)
           && getPod (f, a->beat.bpm) && getPod (f, a->beat.period) && getPod (f, a->beat.firstBeat) && getPod (f, a->beat.confidence) && getPod (f, a->beat.loopSnapped) && getPod (f, a->beat.beatsInSample)
           && getVec (f, a->beat.beats, big)
           && getVec (f, a->beat.downbeats, big) && getPod (f, a->beat.beatsPerBar) && getPod (f, a->beat.neural) && getPod (f, a->beat.steadyTempo)
           && getVec (f, a->zS[0], big) && getVec (f, a->zS[1], big) && getVec (f, a->onsetPerc, big);
    std::fclose (f);
    if (! ok || a->length <= 0 || a->frameStart.size() != (size_t) a->numFrames + 1) return nullptr;
    // v72 security: a damaged or crafted cache file must never index outside its own arrays
    if (a->channels < 1 || a->channels > 2 || a->sampleRate <= 0 || a->sampleRate > 768000) return nullptr;
    for (size_t i = 0; i + 1 < a->frameStart.size(); ++i)
        if (a->frameStart[i] > a->frameStart[i + 1]) return nullptr;
    if (! a->frameStart.empty() && (size_t) a->frameStart.back() > a->peaks.size()) return nullptr;
    if (a->channels > 1 && a->z[1].size() != a->z[0].size()) return nullptr;
    for (const auto& b : a->bands)
        if (b.D < 1 || b.L < 0 || b.offset < 0 || (size_t) (b.offset + b.L) > a->z[0].size()) return nullptr;
    for (const auto& b : a->bands)       // v29.9 sharpened copies must lie inside zS
        if (b.shOffset >= 0 && (size_t) (b.shOffset + b.L) > a->zS[0].size()) return nullptr;
    a->computeTrackLen();
    return a;
}

uint64_t audioHash (const float* l, const float* r, int len, float sampleRate)
{
    uint64_t h = 1469598103934665603ull ^ (uint64_t) len ^ ((uint64_t) std::lround (sampleRate) << 32);
    auto mix = [&h] (const float* p, int n) { for (int i = 0; i < n; ++i) { uint32_t b; std::memcpy (&b, p + i, 4); h = (h ^ b) * 1099511628211ull; } };
    mix (l, len);
    if (r != nullptr && r != l) mix (r, len);
    return h;
}

double tempoFromName (const std::string& name)
{
    // numbers in the name; the one next to "bpm" wins, else a lone 2-3 digit number between 60 and 200 (not a key / take
    // number pattern like "13" or "1010072")
    std::string low; for (char c : name) low += (char) std::tolower ((unsigned char) c);
    std::vector<std::pair<size_t, double>> nums;
    for (size_t i = 0; i < low.size();)
    {
        if (std::isdigit ((unsigned char) low[i]))
        {
            size_t j = i; while (j < low.size() && (std::isdigit ((unsigned char) low[j]) || low[j] == '.')) ++j;
            nums.push_back ({ i, std::atof (low.substr (i, j - i).c_str()) });
            const std::string after = low.substr (j, 5), before = low.substr (i >= 4 ? i - 4 : 0, i >= 4 ? 4 : i);
            const bool bpmAfter = after.find ("bpm") != std::string::npos && after.find ("bpm") <= 2;
            const bool bpmBefore = before.find ("bpm") != std::string::npos;
            const double v = nums.back().second;
            if ((bpmAfter || bpmBefore) && v >= 40.0 && v <= 320.0) return v;
            i = j;
        }
        else ++i;
    }
    double found = 0; int count = 0;
    for (size_t k = 0; k < nums.size(); ++k)
    {
        const double v = nums[k].second;
        const size_t pos = nums[k].first;
        const bool delimited = (pos == 0 || ! std::isalpha ((unsigned char) low[pos - 1]));
        if (delimited && v >= 60.0 && v <= 200.0 && std::floor (v) == v) { found = v; ++count; }
    }
    return count == 1 ? found : 0.0;
}

namespace
{
std::mutex gLearnMutex;
std::vector<std::pair<double, double>> gLearned;     // (detected, confirmed)
std::string gLearnPath;
}

void setLearningFile (const std::string& path)
{
    const std::lock_guard<std::mutex> lk (gLearnMutex);
    gLearnPath = path; gLearned.clear();
    if (std::FILE* f = std::fopen (path.c_str(), "r"))
    {
        double d, c;
        while (std::fscanf (f, "%lf %lf", &d, &c) == 2) if (d > 0 && c > 0) gLearned.push_back ({ d, c });
        std::fclose (f);
    }
}

void learnTempoCorrection (double detected, double confirmed)
{
    if (detected <= 0 || confirmed <= 0) return;
    const std::lock_guard<std::mutex> lk (gLearnMutex);
    gLearned.push_back ({ detected, confirmed });
    if (gLearned.size() > 2000) gLearned.erase (gLearned.begin(), gLearned.begin() + 500);
    if (! gLearnPath.empty())
        if (std::FILE* f = std::fopen (gLearnPath.c_str(), "w"))
        {
            for (auto& [d, c] : gLearned) std::fprintf (f, "%.4f %.4f\n", d, c);
            std::fclose (f);
        }
}

double learnedTempo (double detected)
{
    const std::lock_guard<std::mutex> lk (gLearnMutex);
    // corrections of detections within 4 % of this one; the most common ratio (to 2 %) needs 2+ votes and a majority
    std::vector<double> ratios;
    for (auto& [d, c] : gLearned) if (std::abs (d / detected - 1.0) < 0.04) ratios.push_back (c / d);
    if (ratios.size() < 2) return 0.0;
    double best = 1.0; int bestVotes = 0;
    for (double r : ratios)
    {
        int v = 0; for (double q : ratios) if (std::abs (q / r - 1.0) < 0.02) ++v;
        if (v > bestVotes) { bestVotes = v; best = r; }
    }
    if (bestVotes < 2 || bestVotes * 2 <= (int) ratios.size() || std::abs (best - 1.0) < 0.01) return 0.0;
    return detected * best;
}

void synthTracks (const Analysis& a, float* sL, float* sR, int len) { synthTracksImpl (a, sL, sR, len); }
void Analysis::computeTrackLen()
{
    trackLen.assign ((size_t) std::max (0, numTracks), 0);
    for (const auto& P : peaks) if (P.track < trackLen.size() && trackLen[P.track] < 65535) ++trackLen[P.track];
}
std::atomic<bool>& neuralBeats() { static std::atomic<bool> on { true }; return on; }
std::atomic<bool>& percussiveSharpening() { static std::atomic<bool> on { true }; return on; }

BeatInfo detectBeats (const float* l, const float* r, int len, float sampleRate)
{
    // tempo only needs the onset function: skip the partials and keep the analysis light
    auto a = Analysis::analyze (l, r, len, sampleRate, nullptr, 900.0, false);
    return a ? a->beat : BeatInfo();
}

//==============================================================================
// PLAYER
//==============================================================================
Player::Player()
{
    b.resize (kMaxBands); amp.resize (kMaxBands); logEnv.resize (kMaxBands); logEnvRaw.resize (kMaxBands); logEnvS.resize (kMaxBands); winst.resize (kMaxBands); sineBand.resize (kMaxBands); gatedPow.assign ((size_t) kMaxBands, 0.0f);
    osc.resize (kMaxSlots); oscOut.resize (kMaxSlots); seen.resize (kMaxSlots); oscList.reserve (kMaxSlots); born.reserve (kMaxSlots);
}

std::complex<double> Player::zAt (const Analysis& a, int ch, int k, double n, cd* deriv) const noexcept
{
    const auto& bd = a.bands[(size_t) k];
    const double u = n / bd.D;
    const double fl = std::floor (u);
    const int i = (int) fl;
    double w[4], d[4];
    catmull (u - fl, w, deriv != nullptr ? d : nullptr);
    const auto* Z = bandZ (a, ch, k);
    cd acc, dacc;
    for (int t = 0; t < 4; ++t)
    {
        const int q = i - 1 + t;
        if (q < 0 || q >= bd.L) continue;
        const cd v (Z[q]);
        acc += v * w[t];
        if (deriv != nullptr) dacc += v * d[t];
    }
    if (deriv != nullptr) *deriv = dacc;
    return acc;
}

std::complex<double> Player::midAt (const Analysis& a, int k, double n, cd* deriv) const noexcept
{
    if (a.channels < 2) return zAt (a, 0, k, n, deriv);
    cd d0, d1;
    const cd l = zAt (a, 0, k, n, deriv ? &d0 : nullptr);
    const cd r = zAt (a, 1, k, n, deriv ? &d1 : nullptr);
    const bool side = a.bands[k].sideReference;
    if (deriv != nullptr) *deriv = side ? d0 - d1 : d0 + d1;
    return side ? l - r : l + r;
}

float Player::directRead (const float* d, int len, double pos) const noexcept
{
    hq::Coeffs k; k.set (pos);
    return k.applyFinite (d, len);
}

// value of a partial track at a source position (amplitude, frequency, stereo coefficients, analysis phase)
Player::TrackVal Player::evalTrack (const Analysis& a, int peakIdx, int k, double spos)
{
    TrackVal v { 0, 0, { 1, 0 }, { 1, 0 }, 0, false };
    if (peakIdx < 0) return v;
    const double H = a.hop, sr = a.sampleRate;
    const int kt = (int) std::floor (spos / H);
    int p = peakIdx;
    while (k > kt && a.peaks[(size_t) p].prev >= 0) { p = a.peaks[(size_t) p].prev; --k; }
    while (k < kt && a.peaks[(size_t) p].next >= 0) { p = a.peaks[(size_t) p].next; ++k; }
    const auto& P = a.peaks[(size_t) p];
    const double nk = (double) k * H, t = spos - nk;
    const double w0 = 2 * kPiD * P.f / sr;
    if (k > kt)
    {
        // before the track's first frame: the birth fade (and silence before it, the phase still well defined)
        v = { (float) std::max (0.0, P.a * (1.0 - (nk - spos) / H)), P.f, P.cL, P.cR, P.ph + w0 * t, true };
        return v;
    }
    if (k < kt || P.next < 0)
    {
        // after the last frame: the death fade
        v = { (float) std::max (0.0, P.a * (1.0 - t / H)), P.f, P.cL, P.cR, P.ph + w0 * t, true };
        return v;
    }
    const auto& Q = a.peaks[(size_t) P.next];
    const double w1 = 2 * kPiD * Q.f / sr;
    const double M = std::round (((P.ph + w0 * H - Q.ph) + (w1 - w0) * H / 2) / (2 * kPiD));
    const double d = Q.ph + 2 * kPiD * M - P.ph - w0 * H;
    const double al = 3.0 / (H * H) * d - (w1 - w0) / H, be = -2.0 / (H * H * H) * d + (w1 - w0) / (H * H);
    const float fr = (float) (t / H);
    v.a = P.a + (Q.a - P.a) * fr;
    v.f = (float) ((w0 + 2 * al * t + 3 * be * t * t) * sr / (2 * kPiD));     // instantaneous frequency of the cubic phase
    v.cL = P.cL + (Q.cL - P.cL) * fr; v.cR = P.cR + (Q.cR - P.cR) * fr;
    v.ph = P.ph + w0 * t + al * t * t + be * t * t * t;
    v.ok = true;
    return v;
}

void Player::reset (const Analysis& a, const Settings& st, double startPos, int direction)
{
    const int K = std::min ((int) a.bands.size(), kMaxBands);
    s = startPos; dir = direction >= 0 ? 1 : -1;
    debt = 0; done = false; tickLeft = 0; tickLen = 0;
    ghostLeft = ghostTotal = 0;
    lastPitch = st.pitch;
    for (int k = 0; k < K; ++k) { auto& q = b[(size_t) k]; q = B(); q.R = cd (1, 0); q.gain = 1; q.splice = 1; }
    for (auto& o : osc) o = Osc();
    numOut = 0; oscList.clear(); spliceMatch = false; spliceTotal = spliceDone = 0;
    nextOnset = size_t (std::lower_bound (a.onsets.begin(), a.onsets.end(), s + 0.004 * a.sampleRate) - a.onsets.begin());
    assessedOnset = size_t (-1);
    onsetMax = 0.0f; for (float x : a.onsetStrength) onsetMax = std::max (onsetMax, x);
    const auto first = std::lower_bound (a.onsets.begin(), a.onsets.end(), s - 0.002 * a.sampleRate);
    vSmooth = -1.0;
    markersOn = warpActive (st);
    transientUntil = dir > 0 && st.transients > 0.0f && ! (markersOn && st.warpMarkerCount > 2)
        && first != a.onsets.end() && *first <= s + 0.004 * a.sampleRate ? s + 0.015 * a.sampleRate : -1.0;
    pendingReset = false; resetFading = false;
    rEff = st.speed; spliceLeft = 0; synthOn = false;
    const bool unity = std::abs (st.pitch - st.unityPitch) < 1e-9 && std::abs (st.speed - st.unitySpeed) < 1e-9;
    unityLocked = true;
    directW = directTarget = unity && st.allowDirect ? 1.0f : 0.0f;
}

void Player::resetPhases (const Analysis& a, double onsetPos)
{
    // v48: an attack only resets the bands it actually raises (>= +3 dB from the pre-roll to 6 ms after the onset).
    // Bands that just sustain through the onset keep their stretched phase: resetting them made every onset of
    // tonal material click and wobble (two phasors of different phase crossfaded) - the main cause of stutter and
    // pitch instability on dense material, where onsets come every 60 - 120 ms.
    const int K = std::min ((int) a.bands.size(), kMaxBands);
    const double nb = s + a.pad, na = onsetPos + 0.006 * a.sampleRate + a.pad;
    bool any = false;
    for (int k = 0; k < K; ++k)
    {
        auto& q = b[(size_t) k];
        const double before = std::abs (midAt (a, k, nb)), after = std::abs (midAt (a, k, na));
        if (after > 1.41 * before + 1e-9)
        {
            cd from = q.R;
            if (q.fading && q.fadeW < 1.0f) { from = q.R * (double) q.fadeW + q.Rold * (1.0 - q.fadeW); const double fm = std::abs (from); from = fm > 1e-6 ? from / fm : q.R; }
            q.Rold = from; q.R = cd (1, 0); q.fading = true; q.fadeW = 0.0f; any = true;
        }
    }
    resetFading = any;
}

void Player::loopJump (const Analysis& a, double to)
{
    vSmooth = -1.0;
    // the outgoing material is carried by the ghost: here everything simply starts afresh at 'to'
    numOut = 0;
    for (int sl : oscList) osc[(size_t) sl] = Osc();
    oscList.clear();
    spliceMatch = false; spliceTotal = 0; spliceDone = 0; spliceLeft = 0;
    for (auto& q : b) { q.splice = 1.0f; q.fading = false; q.fadeW = 1.0f; }
    s = to;
    nextOnset = size_t (std::lower_bound (a.onsets.begin(), a.onsets.end(), to) - a.onsets.begin());
    assessedOnset = size_t (-1);
    transientUntil = -1; debt = 0;
    tickLeft = 0;                 // next tick re-reads everything at the new position
}

void Player::jumpCrossfade (const Analysis& a, double to, int xfadeOut)
{
    if (isGhost || done) { loopJump (a, to); return; }
    if (ghost == nullptr) ghost = std::make_shared<Player>();
    auto keep = ghost;
    *ghost = *this;
    ghost->ghost = nullptr; ghost->isGhost = true;
    ghost = keep;
    ghostFree = true;
    ghostPitch = lastPitch;
    ghostSpeed = rEff;
    ghostTotal = ghostLeft = std::max (1, xfadeOut);
    loopJump (a, to);
}

void Player::handleBoundary (const Analysis& a, const Settings& st)
{
    const double loopLen = st.loopE - st.loopS;
    const bool loop = st.loopMode > 0 && loopLen > 16.0;
    auto phaseJump = [&] (double from, double to, bool turn)
    {
        // residual bands: keep every band's output phase continuous across the jump and fade the magnitude
        const int K = std::min ((int) a.bands.size(), kMaxBands);
        const double nf = from + a.pad, nt = to + a.pad;
        for (int k = 0; k < K; ++k)
        {
            auto& q = b[(size_t) k];
            const cd zf = midAt (a, k, nf) * carrier (a, a.bands[(size_t) k], nf);
            const cd zt = midAt (a, k, nt) * carrier (a, a.bands[(size_t) k], nt);
            const double mf = std::abs (zf), mt = std::abs (zt);
            if (! turn) { if (mf > 1e-12 && mt > 1e-12) q.R *= (zf / mf) / (zt / mt); }
            else if (mf > 1e-12) { const cd u = zf / mf; q.R *= u * u; }
            // v53: bounded and non-cumulative. With a short loop (or loop knobs being moved) the jumps came faster than the
            // easing back, and every jump multiplied the band gain again (up to 20x each): the level ran away.
            const float ratio = (float) std::clamp (mt > 1e-12 ? mf / mt : 1.0, 0.25, 4.0);
            const float base = std::abs (q.splice) > 1e-6f ? q.gain / q.splice : q.gain;   // gain without a pending splice
            q.splice = ratio;
            q.gain = std::min (base * ratio, 4.0f * std::max (base, 1e-4f));
            q.Rold = q.R; q.fading = false; q.fadeW = 1.0f;
        }
        spliceLeft = (int) std::max (0.01 * st.outRate, std::max (st.xfade, 0.01 * a.sampleRate) / std::max (1e-6, std::abs (rEff)));
        if (loop) spliceLeft = std::min (spliceLeft, std::max (16, (int) (0.45 * loopLen / std::max (1e-6, std::abs (rEff)))));   // ease back within half a loop
        if (! turn)
        {
            // partials: the old ones fade out, the new ones fade in; equal frequencies hand their phase over (gapless)
            numOut = 0;
            for (int sl : oscList) { auto& o = osc[(size_t) sl]; if (! o.on) continue; oscOut[(size_t) numOut] = o; oscOut[(size_t) numOut].da = -o.a / (float) spliceLeft; ++numOut; o = Osc(); }
            oscList.clear();
            spliceMatch = true; spliceTotal = spliceLeft; spliceDone = 0;
        }
        nextOnset = size_t (std::lower_bound (a.onsets.begin(), a.onsets.end(), to) - a.onsets.begin());
        assessedOnset = size_t (-1);
        transientUntil = -1;
    };
    if (dir > 0 && s >= (loop ? st.loopE : st.endS))
    {
        if (! loop) { done = true; return; }
        // v53: a loop end moved behind the playhead lands inside the loop (was: s - loopLen, which could stay past the end
        // and jump again every tick)
        if (st.loopMode == 1) { const double to = st.loopS + std::fmod (std::max (0.0, s - st.loopS), loopLen); if (! unityLocked) phaseJump (s, to, false); s = to; }
        else { const double to = std::clamp (st.loopE - (s - st.loopE), st.loopS, st.loopE); if (! unityLocked) phaseJump (s, to, true); s = to; dir = -1; }
    }
    else if (dir < 0 && s < (loop ? st.loopS : st.startS))
    {
        if (! loop) { done = true; return; }
        if (st.loopMode == 1) { const double to = st.loopE - std::fmod (std::max (0.0, st.loopE - s), loopLen); if (! unityLocked) phaseJump (s, to, false); s = std::min (to, st.loopE - 1.0); }
        else { const double to = std::clamp (st.loopS + (st.loopS - s), st.loopS, st.loopE); if (! unityLocked) phaseJump (s, to, true); s = to; dir = 1; }
    }
}

void Player::sineTick (const Analysis& a, const Settings& st, int len, double s0, double s1, bool reset)
{
    ++tickId;
    const int K = std::min ((int) a.bands.size(), kMaxBands);
    std::fill (sineBand.begin(), sineBand.begin() + K, 0.0f);
    std::fill (gatedPow.begin(), gatedPow.begin() + K, 0.0f);
    if (a.peaks.empty()) { oscList.clear(); return; }
    const double H = a.hop, sr = a.sampleRate;
    const double fpos = s1 / H;
    const int k = (int) std::floor (fpos);
    const float fr = (float) (fpos - k);
    const float spliceGain = spliceTotal > 0 ? std::min (1.0f, (float) (spliceDone + len) / (float) spliceTotal) : 1.0f;
    const float spliceGain0 = spliceTotal > 0 ? std::min (1.0f, (float) spliceDone / (float) spliceTotal) : 1.0f;
    const float inv = 1.0f / (float) len;
    auto bandOf = [&] (float f)
    {
        int lo = 0, hi = K - 1;
        while (lo < hi) { const int m = (lo + hi + 1) / 2; if (a.bands[(size_t) m].fc <= f) lo = m; else hi = m - 1; }
        return lo;
    };
    const double sMid = 0.5 * (s0 + s1);
    // v48: "time not stretched" means the PLAYBACK is unstretched, not just this tick: the elastic attacks run at the
    // original speed for ~27 ms inside a stretched playback, and switching to the source's cubic phase there made
    // every partial jump to the source phase at every onset (pitch blips, clicks - the stutter on dense material)
    const bool cubicFreq = std::abs (rEff - st.unitySpeed) < 1e-9 && std::abs (st.speed - st.unitySpeed) < 1e-9 && ! markersOn;
    const bool phaseLock = cubicFreq && unityLocked && std::abs (st.pitch - st.unityPitch) < 1e-9;      // nothing changed: follow the source's phase
    auto use = [&] (int peakIdx, int frame, float ta, float tf, std::complex<float> tl, std::complex<float> trr)
    {
        if (cubicFreq)
        {   // time not stretched: follow the cubic phase track exactly (phase-accurate, matches the source)
            const auto vm = evalTrack (a, peakIdx, frame, sMid);
            if (vm.ok && vm.f > 0.0f) tf = vm.f;
        }
        else
        {   // stretched: the smooth (linearly interpolated) frequency at the tick middle - the cubic's tiny in-hop
            // wiggle would turn into audible FM sidebands once time runs slower or faster
            // phase-derived average frequency of the hop: exact on average (the phases were measured), smooth
            int pi0 = peakIdx; double fm = sMid / H - frame;
            if (fm < 0.0 && a.peaks[(size_t) pi0].prev >= 0) { pi0 = a.peaks[(size_t) pi0].prev; fm += 1.0; }
            const auto& P0 = a.peaks[(size_t) pi0];
            if (P0.next >= 0 && fm >= 0.0 && fm <= 1.0)
            {
                const auto& Q0 = a.peaks[(size_t) P0.next];
                const double w0 = 2 * kPiD * P0.f / sr, w1 = 2 * kPiD * Q0.f / sr;
                const double M = std::round (((P0.ph + w0 * H - Q0.ph) + (w1 - w0) * H / 2) / (2 * kPiD));
                const double avg = (Q0.ph + 2 * kPiD * M - P0.ph) / H;
                tf = (float) (avg * sr / (2 * kPiD));
            }
            else tf = P0.f;
        }
        const auto& P = a.peaks[(size_t) peakIdx];
        auto& o = osc[(size_t) P.slot];
        seen[(size_t) P.slot] = tickId;
        if (dir < 0) { tl = std::conj (tl); trr = std::conj (trr); }
        // v29.11 extreme slow-down. (a) A partial track shorter than ~5 frames x ratio / 2 (at most 107 ms) is usually a
        // noise peak that happened to line up; stretched 8x+ it became a whistle. It fades out (the band noise covers
        // its energy). (b) The frequency is smoothed in proportion to the stretch: estimation jitter would be slow FM.
        {
            const double ratio = st.unitySpeed / std::max (1e-9, std::abs (st.speed));
            if (ratio > 2.0 && ! cubicFreq)
            {
                if (P.track < a.trackLen.size())
                {
                    const float minLen = 5.0f * (float) std::min (4.0, ratio / 2.0);
                    const float gate = std::clamp (((float) a.trackLen[P.track] - 0.6f * minLen) / (0.4f * minLen), 0.0f, 1.0f);
                    if (gate < 1.0f && tf > 0.0f) { const float rem = ta * (1.0f - gate); gatedPow[(size_t) bandOf (tf)] += rem * rem; }
                    ta *= gate;
                }
                if (o.on && o.track == P.track && o.f > 0.0f) tf = o.f + (tf - o.f) * (float) std::min (1.0, 2.0 / ratio);
            }
        }
        const double w = st.pitch * 2.0 * kPiD * tf / sr;          // rad per output sample
        if (w > 0.995 * kPiD) ta = 0.0f;
        if (o.track != P.track || ! o.on)
        {
            // a track enters: start where the source is (amplitude and phase at the tick start)
            const auto v0 = evalTrack (a, peakIdx, frame, s0);
            o = Osc();
            o.track = P.track; o.on = true; o.f = 0.0f;
            o.a = v0.ok ? v0.a : 0.0f;
            if (w > 0.995 * kPiD) o.a = 0.0f;
            const double ph = dir > 0 ? v0.ph : -v0.ph;
            o.pr = (float) std::cos (ph); o.pi = (float) std::sin (ph);
            std::complex<float> cl = v0.ok ? v0.cL : tl, cr = v0.ok ? v0.cR : trr;
            if (dir < 0) { cl = std::conj (cl); cr = std::conj (cr); }
            o.lr = cl.real(); o.li = cl.imag(); o.rr = cr.real(); o.ri = cr.imag();
            bool matched = false;
            if (spliceMatch && numOut > 0)
            {
                // loop splice: continue an outgoing partial of (nearly) the same frequency instead of fading
                const float tol = std::max (0.01f * tf, 6.0f);
                for (int j = 0; j < numOut; ++j)
                {
                    auto& q = oscOut[(size_t) j];
                    const float qf = (float) (std::atan2 (q.di, q.dr) / (st.pitch * 2.0 * kPiD) * sr);
                    if (q.a > 0.0f && std::abs (qf - tf) < tol)
                    {
                        o.pr = q.pr; o.pi = q.pi; o.a = q.a;
                        q.a = 0.0f; q.da = 0.0f;
                        matched = true; break;
                    }
                }
            }
            if (! matched && spliceTotal > 0) { o.a *= spliceGain0; o.spliceIn = true; }
        }
        else if (reset)
        {
            // attack: the phase goes back to the source's (crossfaded over this tick) - v48: only for partials the
            // attack raises (>= +4 dB); a partial sustaining through the onset keeps its phase (no click, no wobble)
            const auto v0 = evalTrack (a, peakIdx, frame, s0);
            const auto va = evalTrack (a, peakIdx, frame, resetOnset + 0.008 * sr);
            if (v0.ok && va.ok && va.a > 1.58f * v0.a)
            {
                if (! o.fading) { o.or_ = o.pr; o.oi = o.pi; }       // (a sliding partial: or_ was set to its current phasor above)
                o.fading = true;
                const double ph = dir > 0 ? v0.ph : -v0.ph;
                o.pr = (float) std::cos (ph); o.pi = (float) std::sin (ph);
            }
        }
        if (o.track == P.track && o.f == 0.0f) born.push_back (P.slot);
        o.f = tf;
        // renormalize, set the rotation and the ramps to the tick end
        const float m = std::sqrt (o.pr * o.pr + o.pi * o.pi); if (m > 0) { o.pr /= m; o.pi /= m; }
        double wUse = w;
        if (phaseLock && ! (o.track == P.track && o.f == 0.0f))
        {
            // land exactly on the analysed phase at the tick end (no drift between the synthesis and the source)
            const auto v1 = evalTrack (a, peakIdx, frame, s1);
            if (v1.ok)
            {
                const double th1 = dir > 0 ? v1.ph : -v1.ph;
                const double cur = std::atan2 ((double) o.pi, (double) o.pr);
                double d = th1 - (cur + w * len);
                d -= 2.0 * kPiD * std::round (d / (2.0 * kPiD));
                wUse = w + d / len;
            }
        }
        o.dr = (float) std::cos (wUse); o.di = (float) std::sin (wUse);
        const float target = o.spliceIn ? ta * spliceGain : ta;
        if (spliceTotal == 0) o.spliceIn = false;
        o.da = (target - o.a) * inv;
        o.dlr = (tl.real() - o.lr) * inv; o.dli = (tl.imag() - o.li) * inv;
        o.drr = (trr.real() - o.rr) * inv; o.dri = (trr.imag() - o.ri) * inv;
        if (tf > 0) sineBand[(size_t) bandOf (tf)] += std::max (o.a, target);
    };
    if (reset && fadeW < 1.0f)
        // v48: a new reset while partials still slide: their slide restarts from where they are now (no jump back)
        for (int sl : oscList)
        {
            auto& o = osc[(size_t) sl];
            if (! o.fading) continue;
            float er = o.pr * fadeW + o.or_ * (1.0f - fadeW), ei = o.pi * fadeW + o.oi * (1.0f - fadeW);
            const float em = std::sqrt (er * er + ei * ei);
            if (em > 1e-3f) { o.or_ = er / em; o.oi = ei / em; } else { o.or_ = o.pr; o.oi = o.pi; }
        }
    if (k >= 0 && k < a.numFrames)
        for (uint32_t i = a.frameStart[(size_t) k]; i < a.frameStart[(size_t) k + 1]; ++i)
        {
            const auto& P = a.peaks[i];
            if (P.next >= 0)
            {
                const auto& Q = a.peaks[(size_t) P.next];
                use ((int) i, k, P.a + (Q.a - P.a) * fr, P.f + (Q.f - P.f) * fr, P.cL + (Q.cL - P.cL) * fr, P.cR + (Q.cR - P.cR) * fr);
            }
            else use ((int) i, k, P.a * (1.0f - fr), P.f, P.cL, P.cR);
        }
    if (k + 1 >= 0 && k + 1 < a.numFrames)
        for (uint32_t i = a.frameStart[(size_t) k + 1]; i < a.frameStart[(size_t) k + 2]; ++i)
        {
            const auto& Q = a.peaks[i];
            if (Q.prev < 0) use ((int) i, k + 1, Q.a * fr, Q.f, Q.cL, Q.cR);
        }
    // phase continuation: while stretching, a partial born where a nearly identical one ends takes over its phase
    // and level (track breaks would otherwise dip and beat)
    if (! cubicFreq && ! born.empty())
        for (int sl : oscList)
        {
            auto& e = osc[(size_t) sl];
            if (! e.on || seen[(size_t) sl] == tickId || e.a <= 0.0f) continue;
            for (int bs : born)
            {
                auto& nb = osc[(size_t) bs];
                if (nb.inherited || std::abs (nb.f - e.f) > std::max (0.006f * e.f, 3.0f)) continue;
                nb.pr = e.pr; nb.pi = e.pi; nb.a = e.a; nb.da = (nb.a + nb.da * (float) len - e.a) * inv;
                nb.inherited = true;
                e.a = 0.0f; e.da = 0.0f; e.on = false;
                break;
            }
        }
    born.clear();
    // partials that ended: fade out, then free the slot
    oscList.clear();
    for (int sl = 0; sl < a.numSlots && sl < kMaxSlots; ++sl)
    {
        auto& o = osc[(size_t) sl];
        if (! o.on) continue;
        if (seen[(size_t) sl] != tickId)
        {
            if (o.a <= 1e-9f) { o.on = false; continue; }
            o.da = -o.a * inv; o.dlr = o.dli = o.drr = o.dri = 0;
        }
        oscList.push_back (sl);
    }
    // v48: the partials' reset fade lasts 4 ms whatever the tick length (continues over the next ticks)
    if (reset) { fadeW = 0.0f; dFadeW = 1.0f / (float) std::max ((double) len, 0.004 * st.outRate); }
    else if (fadeW >= 1.0f) dFadeW = 0.0f;
    if (spliceTotal > 0) { spliceDone += len; if (spliceDone >= spliceTotal) { spliceTotal = 0; spliceMatch = false; } }
    if (! spliceMatch) for (int j = 0; j < numOut; ++j) if (oscOut[(size_t) j].a <= 0.0f) { oscOut[(size_t) j] = oscOut[(size_t) numOut - 1]; --numOut; --j; }
}

void Player::sineSynth (float* outL, float* outR, int m)
{
    const bool fading = fadeW < 1.0f;
    for (int sl : oscList)
    {
        auto& o = osc[(size_t) sl];
        float pr = o.pr, pi = o.pi, a = o.a, lr = o.lr, li = o.li, rr = o.rr, ri = o.ri;
        const float dr = o.dr, di = o.di, da = o.da, dlr = o.dlr, dli = o.dli, drr = o.drr, dri = o.dri;
        if (fading && o.fading)
        {
            float qr = o.or_, qi = o.oi, fw = fadeW;
            for (int t = 0; t < m; ++t)
            {
                // v48: the crossfaded phasor keeps unit length (the phase slides, the level does not dip)
                float er = pr * fw + qr * (1 - fw), ei = pi * fw + qi * (1 - fw);
                const float em = std::sqrt (er * er + ei * ei);
                if (em > 1e-3f) { er /= em; ei /= em; } else { er = pr; ei = pi; }
                outL[t] += a * (lr * er - li * ei);
                outR[t] += a * (rr * er - ri * ei);
                const float npr = pr * dr - pi * di; pi = pr * di + pi * dr; pr = npr;
                const float nqr = qr * dr - qi * di; qi = qr * di + qi * dr; qr = nqr;
                a += da; lr += dlr; li += dli; rr += drr; ri += dri; fw += dFadeW;
            }
            o.or_ = qr; o.oi = qi;
            if (fw >= 0.999f) o.fading = false;
        }
        else
        {
            for (int t = 0; t < m; ++t)
            {
                outL[t] += a * (lr * pr - li * pi);
                outR[t] += a * (rr * pr - ri * pi);
                const float npr = pr * dr - pi * di; pi = pr * di + pi * dr; pr = npr;
                a += da; lr += dlr; li += dli; rr += drr; ri += dri;
            }
        }
        o.pr = pr; o.pi = pi; o.a = std::max (0.0f, a); o.lr = lr; o.li = li; o.rr = rr; o.ri = ri;
    }
    if (fading) fadeW = std::min (1.0f, fadeW + dFadeW * m);
    // outgoing partials after a loop splice
    for (int j = 0; j < numOut; ++j)
    {
        auto& o = oscOut[(size_t) j];
        float pr = o.pr, pi = o.pi, a = o.a;
        for (int t = 0; t < m && a > 0.0f; ++t)
        {
            outL[t] += a * (o.lr * pr - o.li * pi);
            outR[t] += a * (o.rr * pr - o.ri * pi);
            const float npr = pr * o.dr - pi * o.di; pi = pr * o.di + pi * o.dr; pr = npr;
            a += o.da;
        }
        o.pr = pr; o.pi = pi; o.a = std::max (0.0f, a);
    }
}

void Player::beginTick (const Analysis& a, const Settings& st)
{
    const int K = std::min ((int) a.bands.size(), kMaxBands);
    if (tickLen > 0)
        for (int k = 0; k < K; ++k)
        {
            auto& q = b[(size_t) k];
            if (q.rho != 0.0) { const cd rot = std::polar (1.0, q.rho * tickLen); q.R *= rot; if (q.fading) q.Rold *= rot; }
            const double m = std::abs (q.R); if (m > 0) q.R /= m;
            const double mo = std::abs (q.Rold); if (mo > 0) q.Rold /= mo;
            // v48: a phase reset / lock change slides over a fixed 4 ms, across ticks (a tick can be 1 sample long
            // right before an onset - the old one-tick crossfade then was a hard phase jump = click)
            if (q.fadeW >= 0.999f) q.fading = false;
        }
    if (resetFading)
    {
        resetFading = false;
        if (std::abs (st.pitch - st.unityPitch) < 1e-9) unityLocked = true;     // a reset at 1:1 pitch is the source again
    }
    handleBoundary (a, st);
    if (done) return;

    // ---- time map: elastic transients. The attack (from 12 ms before the onset to 15 ms after) runs at the original
    // speed; the time is planned ahead so that the onset itself lands exactly where the plain stretch puts it.
    double v = st.speed;
    double nextAnchor = s;
    // v29.13: identity markers = the plain ratio (bit-identical); real markers: local slope x global factor
    markersOn = warpActive (st);
    const bool anchored = markersOn && st.warpMarkerCount > 2;
    if (markersOn)
    {
        // segment containing s (binary search: thousands of markers cost the same as a few)
        const double* e = st.warpSource + st.warpMarkerCount;
        const auto boundary = dir > 0 ? std::upper_bound (st.warpSource, e, s) : std::lower_bound (st.warpSource, e, s);
        const int m = int (boundary - st.warpSource) - 1;
        if (m >= 0 && m + 1 < st.warpMarkerCount)
        {
            const double s0 = st.warpSource[m], s1 = st.warpSource[m + 1];
            const double t0 = st.warpTarget[m], t1 = st.warpTarget[m + 1];
            nextAnchor = dir > 0 ? s1 : s0;
            if (s1 > s0 + 1.0 && t1 > t0 + 1.0)
            {
                v *= (s1 - s0) / (t1 - t0);
                // Marker slope is authoritative; do not clamp the time map.
            }
        }
    }
    const double unit = st.unitySpeed;
    const double preS = 0.012 * a.sampleRate;
    bool doReset = false;
    const bool useTr = dir > 0 && st.transients > 0.0f;
    const auto elasticOnset = [&]
    {
        if (nextOnset >= a.onsets.size() || v > 2.0 * unit
            || std::abs (v / unit - 1.0) <= 0.03) return false;
        const auto strength = nextOnset < a.onsetStrength.size() ? a.onsetStrength[nextOnset] : 1.0f;
        if (strength < 0.5f * onsetMax) return false;
        // v29.9: an onset the separation network hears as tonal (a note / chord start) keeps the plain stretch - an
        // elastic attack only pays off on percussion, on tonal starts it is a small tempo stutter
        if (nextOnset < a.onsetPerc.size() && a.onsetPerc[nextOnset] < 0.3f) return false;
        if (assessedOnset != nextOnset)
        {
            assessedOnset = nextOnset;
            const double on = a.onsets[nextOnset];
            const double before = nextOnset > 0 ? on - a.onsets[nextOnset - 1] : a.sampleRate;
            const double after = nextOnset + 1 < a.onsets.size() ? a.onsets[nextOnset + 1] - on : a.sampleRate;
            onsetGap = std::min (before, after);
            const auto frameAmp = [&](double at)
            {
                const int k = std::clamp (int (at / a.hop), 0, int (a.frameStart.size()) - 2);
                double sum = 0;
                for (uint32_t q = a.frameStart[size_t (k)]; q < a.frameStart[size_t (k) + 1]; ++q) sum += a.peaks[q].a;
                return sum;
            };
            onsetFromQuiet = a.hop > 0 && a.frameStart.size() > 2
                && frameAmp (on - 0.008 * a.sampleRate) < 0.18 * frameAmp (on + 0.020 * a.sampleRate);
        }
        return onsetGap > (v / unit < 0.85 && onsetFromQuiet ? 0.06 : 0.12) * a.sampleRate;
    };
    if (useTr && nextOnset < a.onsets.size())
    {
        // A fast seek or compressed tick can cross several onsets. Reset at
        // the latest crossing instead of replaying obsolete resets on later ticks.
        const double crossedPosition = s + preS + 1e-9;
        if (nextOnset + 1 < a.onsets.size() && a.onsets[nextOnset + 1] <= crossedPosition)
        {
            const auto crossed = std::upper_bound (a.onsets.begin() + nextOnset + 1, a.onsets.end(), crossedPosition);
            nextOnset = size_t (crossed - a.onsets.begin() - 1);
        }
        const double ev = a.onsets[nextOnset] - preS;
        if (s >= ev - 1e-9)
        {
            // (at 1:1 the phases are the source's already: nothing to reset)
            doReset = std::abs (debt) < 0.15 * a.sampleRate && ! (unityLocked && std::abs (st.pitch - st.unityPitch) < 1e-9 && std::abs (v - unit) < 1e-9);
            const double on = a.onsets[nextOnset];
            const double nxt = nextOnset + 1 < a.onsets.size() ? a.onsets[nextOnset + 1] : on + a.sampleRate;
            const bool elastic = doReset && elasticOnset();
            transientUntil = elastic ? on + std::min (0.015 * a.sampleRate, 0.3 * (nxt - on)) : -1.0;
            ++nextOnset;
        }
    }
    const double tr = (double) st.transients;
    // v29.11: elastic attacks also while following warp markers (BPM sync). The debt is planned to be zero at each
    // marker: the catch-up horizon never reaches past the next marker, so the beats still land on them.
    const bool inTransient = useTr && s < transientUntil;
    if (!useTr) { rEff = v; debt = 0; }
    else if (inTransient) rEff = v + (unit - v) * tr;
    else
    {
        // debt = ideal - actual position. Before an attack we want to be behind by exactly what the pre-roll gains.
        double want = 0.0;
        if (nextOnset < a.onsets.size())
        {
            const double toPre = a.onsets[nextOnset] - preS - s;
            const double anticipation = 0.12 * a.sampleRate;
            if (toPre < anticipation && elasticOnset())
            {
                const double u = std::clamp (1.0 - toPre / anticipation, 0.0, 1.0);
                const double preGain = preS * (1.0 - v / (v + (unit - v) * tr));
                want = preGain * u * u * (3.0 - 2.0 * u);
            }
        }
        // v48: the lost time is made up gently - spread until the next attack (80 ms .. 0.4 s), the rate stays
        // within 0.6 .. 1.6 x (was: within 40 ms, 0.2 .. 3 x - audible as a tempo stutter after every attack)
        double horizon = 0.4 * st.outRate;
        if (nextOnset < a.onsets.size())
            horizon = std::clamp ((a.onsets[nextOnset] - preS - s) / std::max (1e-6, v), 0.08 * st.outRate, 0.4 * st.outRate);
        if (anchored) horizon = std::min (horizon, std::max (1.0, (nextAnchor - s) * dir / std::max (1e-6, v)));   // settle before the next marker
        // v29.13: between warp segments the rate glides (20 ms) instead of jumping; the debt (ideal - actual, built
        // from the exact piecewise map) pulls the position back, so hits still land on their markers
        double vb = v;
        if (anchored)
        {
            if (vSmooth < 0.0) vSmooth = v;
            vSmooth += (v - vSmooth) * (1.0 - std::exp (-(double) kTick / (0.02 * st.outRate)));
            vb = vSmooth;
        }
        else vSmooth = -1.0;
        rEff = std::clamp (vb + (debt - want) / horizon, 0.6 * vb, 1.6 * vb);
    }

    int len = kTick;
    auto limitTo = [&] (double target)
    {
        const double d = (target - s) * dir;
        const double rate = std::max (1e-9, rEff);
        if (d > 0 && d < rate * len) len = std::max (1, int (std::ceil (d / rate)));
    };
    if (useTr && nextOnset < a.onsets.size()) limitTo (a.onsets[nextOnset] - preS);
    limitTo (nextAnchor);
    if (inTransient) limitTo (transientUntil);
    {
        const bool loop = st.loopMode > 0 && st.loopE - st.loopS > 16.0;
        limitTo (dir > 0 ? (loop ? st.loopE : st.endS) : (loop ? st.loopS : st.startS));
    }
    tickLen = len; tickLeft = len;
    debt += (v - rEff) * len;

    if (doReset) { resetOnset = a.onsets[nextOnset - 1]; resetPhases (a, resetOnset); }
    const bool pitchUnity = std::abs (st.pitch - st.unityPitch) < 1e-9;
    // v29.9: the percussion-sharpened bands play whenever time or pitch is changed (requested rate, not the elastic
    // per-tick rate: the source stays the same through an attack); at exactly 1:1 the analysis stays bit-exact
    useShaped = ! (pitchUnity && std::abs (v - unit) < 1e-9);
    const bool speedUnity = std::abs (rEff - unit) < 1e-9;
    unityLocked = unityLocked && pitchUnity && speedUnity && ! doReset;
    directTarget = unityLocked && ! resetFading && st.allowDirect ? 1.0f : 0.0f;
    // At unity pitch a direct attack avoids spectral pre-echo. A pitched
    // note stays in the synthesizer so its attack and sustain agree in pitch.
    attackDirect = inTransient && pitchUnity && st.transients >= 0.999f
        && std::abs (rEff - unit) < 1e-9 && st.allowDirect;
    if (attackDirect) directTarget = 1.0f;
    const bool wasSynth = synthOn;
    synthOn = ! (directTarget >= 1.0f && directW >= 1.0f) || attackDirect;      // keep the shifted synthesis running under an unshifted attack
    if (! synthOn)
    {
        activeBands = 0;
        for (int k = 0; k < K; ++k) b[(size_t) k].rho = 0.0;
        for (auto& o : osc) o.on = false;           // re-enter at the source's phases when the synthesis resumes
        oscList.clear(); numOut = 0;
        return;
    }
    const double s1 = s + dir * rEff * len;
    sineTick (a, st, len, s, s1, doReset && wasSynth);

    // ---- residual bands: amplitudes, peaks, locking, instantaneous frequencies
    const double n0 = s + a.pad;
    cd zd[kMaxBands], zv[kMaxBands];
    for (int k = 0; k < K; ++k)
    {
        zv[k] = midAt (a, k, n0, &zd[k]);
        amp[(size_t) k] = (float) std::abs (zv[k]);
    }
    // A strict uphill walk cannot change direction. Resolve all walks in
    // two passes, keeping the original tie-break toward the left neighbour.
    for (int k = 0; k < K; ++k)
    {
        const float here = amp[size_t (k)];
        const float left = k > 0 ? amp[size_t (k - 1)] : -1.0f;
        const float right = k + 1 < K ? amp[size_t (k + 1)] : -1.0f;
        b[size_t (k)].lockTo = left > here && left >= right ? b[size_t (k - 1)].lockTo
            : right > here ? k + 1 : k;
    }
    for (int k = K - 2; k >= 0; --k)
        if (b[size_t (k)].lockTo == k + 1) b[size_t (k)].lockTo = b[size_t (k + 1)].lockTo;
    const float ref = std::max (a.peakAmp, a.sineMax);
    const float floorAmp = std::max (1e-7f, ref * 1.0e-5f);          // -100 dB below the loudest component
    const double pOnly = st.pitch / std::max (1e-12, st.unityPitch);
    // v48 formant engine. Output envelope: Keep -> the source's envelope (moved by Formant Shift);
    // Shift -> the envelope follows the pitch (and Formant Shift on top). Content from source frequency f plays at
    // f * pOnly; its gain is E_out (f * pOnly) / E (f) = E (f * envRatio) / E (f), scaled in log by Formant Amt.
    const double fRatio = std::exp2 ((double) st.formantShift / 12.0);
    const bool shiftOn = std::abs (st.formantShift) > 1e-3;
    const double envRatio = st.keepFormants ? pOnly / fRatio : 1.0 / fRatio;
    const double fAmt = (double) st.formantAmount;
    const bool formants = fAmt > 1e-3 && ((st.keepFormants && std::abs (pOnly - 1.0) > 1e-6) || shiftOn);
    if (formants)
    {
        // v48 formant envelope. The old one (band levels smoothed over +-2 bands) still held the harmonic peaks of
        // low notes, so a lowered pitch was forced back onto the ORIGINAL harmonic positions: partials landing between
        // them were cut by up to 24 dB and the gains jumped tick by tick (smeared spectrum, pitch artefacts).
        // Now: 1. peak envelope over the harmonic spacing (max over +-max(250 Hz, 20 %)), so the envelope runs
        // through the harmonics instead of dipping between them; 2. triangular smoothing over +-3 bands;
        // 3. smoothing in time (30 ms); the correction is limited to +-12 dB.
        for (int k = 0; k < K; ++k) logEnvRaw[(size_t) k] = std::log (amp[(size_t) k] + sineBand[(size_t) k] + floorAmp);
        int lo = 0, hi = 0;
        for (int k = 0; k < K; ++k)
        {
            const double fc = a.bands[(size_t) k].fc, W = std::max (250.0, 0.2 * fc);
            while (lo < k && a.bands[(size_t) lo].fc < fc - W) ++lo;
            while (hi + 1 < K && a.bands[(size_t) hi + 1].fc <= fc + W) ++hi;
            float m = logEnvRaw[(size_t) k];
            for (int j = lo; j <= hi; ++j) m = std::max (m, logEnvRaw[(size_t) j]);
            logEnv[(size_t) k] = m;
        }
        for (int k = 0; k < K; ++k) logEnvRaw[(size_t) k] = logEnv[(size_t) k];
        const float al = envInit ? (float) (1.0 - std::exp (-(double) len / (0.03 * st.outRate))) : 1.0f;
        for (int k = 0; k < K; ++k)
        {
            double acc = 0, ws = 0;
            for (int j = -3; j <= 3; ++j) { const int q = std::clamp (k + j, 0, K - 1); const double w = 4.0 - std::abs (j); acc += w * logEnvRaw[(size_t) q]; ws += w; }
            logEnvS[(size_t) k] += al * ((float) (acc / ws) - logEnvS[(size_t) k]);
            logEnv[(size_t) k] = logEnvS[(size_t) k];
        }
        envInit = true;
    }
    else envInit = false;
    auto envAt = [&] (double f)
    {
        if (f <= a.bands[0].fc) return (double) logEnv[0];
        if (f >= a.bands[(size_t) K - 1].fc) return (double) logEnv[(size_t) K - 1];
        int lo = 0, hi = K - 1;
        while (hi - lo > 1) { const int m = (lo + hi) / 2; if (a.bands[(size_t) m].fc <= f) lo = m; else hi = m; }
        const double t = (f - a.bands[(size_t) lo].fc) / (a.bands[(size_t) hi].fc - a.bands[(size_t) lo].fc);
        return (double) logEnv[(size_t) lo] + t * (double) (logEnv[(size_t) hi] - logEnv[(size_t) lo]);
    };
    for (int k = 0; k < K; ++k)
    {
        const auto& bd = a.bands[(size_t) k];
        const double m2 = std::norm (zv[k]);
        double dev = m2 > 1e-30 ? (zd[k].imag() * zv[k].real() - zd[k].real() * zv[k].imag()) / m2 / bd.D : 0.0;
        const double hb = 2.0 * kPiD * 0.5 * (bd.hi - bd.lo) / a.sampleRate;
        winst[(size_t) k] = bd.omega + std::clamp (dev, -hb, hb);
    }
    // v77 coherence compensation. Neighbouring bands overlap (raised-cosine partition), so in the source their analytic
    // signals add coherently: power = Sum |x_k|^2 + 2 Sum Re (x_k x*_k+1). Once stretching turns their phases
    // independently (different peaks, fresh noise phasors) those cross terms average out and noise-like content lost
    // 1.8 .. 3 dB (more on kick sweeps). Each band's share of the source power is compared with the share the output
    // will have with the current phase corrections and noise blend; the ratio (smoothed over 25 ms, +-6 dB) corrects
    // its gain. At 1:1 every correction is exactly 1 (bit-transparent paths are unchanged).
    float comp[kMaxBands];
    {
        cd xs[kMaxBands], xo[kMaxBands];
        double self[kMaxBands];
        for (int k = 0; k < K; ++k)
        {
            const auto& q = b[(size_t) k];
            const int pk = q.lockTo >= 0 ? q.lockTo : k;
            const cd Rk = b[(size_t) pk].R;
            xs[k] = zv[k] * carrier (a, a.bands[(size_t) k], n0);
            const double nw = std::clamp ((double) q.noiseTarget, 0.0, 1.0);
            xo[k] = xs[k] * Rk * std::sqrt (1.0 - nw);          // the coherent share (the fresh noise share has no cross terms)
            self[k] = std::norm (xs[k]);
        }
        const double al = 1.0 - std::exp (-(double) len / (0.025 * st.outRate));
        for (int k = 0; k < K; ++k)
        {
            double ps = self[k], po = self[k];
            if (k > 0)     { ps += (xs[k] * std::conj (xs[k - 1])).real(); po += (xo[k] * std::conj (xo[k - 1])).real(); }
            if (k + 1 < K) { ps += (xs[k] * std::conj (xs[k + 1])).real(); po += (xo[k] * std::conj (xo[k + 1])).real(); }
            auto& q = b[(size_t) k];
            if (q.pSrc < 0.0) { q.pSrc = ps; q.pOut = po; }
            q.pSrc += al * (ps - q.pSrc); q.pOut += al * (po - q.pOut);
            const double fl = 1e-30 + 1e-9 * self[k];
            double r = (std::max (q.pSrc, 0.0) + fl) / (std::max (q.pOut, 0.0) + fl);
            if (q.pSrc <= 0.0 || q.pOut <= 0.0) r = 1.0;        // a cancelling neighbourhood: leave it alone
            q.comp = (float) std::sqrt (std::clamp (r, 0.25, 4.0));
            comp[k] = q.comp;
        }
    }
    int live = 0;
    int envIdx = 0;
    for (int k = 0; k < K; ++k)
    {
        auto& q = b[(size_t) k];
        const auto& bd = a.bands[(size_t) k];
        // masking: far below everything, 40 dB+ under a neighbouring residual band, or 30 dB+ under partials in this band
        static const float spread[7] = { 1.0f, 0.0025119f, 0.00063096f, 0.00015849f, 3.9811e-05f, 1.0e-05f, 2.5119e-06f };   // -(40 + 12 d) dB
        float mask = floorAmp;
        for (int j = std::max (0, k - 6); j <= std::min (K - 1, k + 6); ++j)
            if (j != k) mask = std::max (mask, amp[(size_t) j] * spread[std::abs (j - k)]);
        mask = std::max (mask, sineBand[(size_t) k] * 0.0316f);
        q.wasLive = q.live;
        const bool audible = amp[(size_t) k] > (st.cull ? mask : 0.0f);
        q.live = audible || q.fading || q.gain > 1e-4f;
        const int pk = q.lockTo;
        if (pk != k && pk >= 0)
        {
            const cd want = b[(size_t) pk].R;
            if (std::norm (want - q.R) > 1e-10)
            {
                // start the slide from where the output is now (also in the middle of another slide: no jump)
                cd from = q.R;
                if (q.fading && q.fadeW < 1.0f) { from = q.R * (double) q.fadeW + q.Rold * (1.0 - q.fadeW); const double fm = std::abs (from); from = fm > 1e-6 ? from / fm : q.R; }
                q.Rold = from; q.R = want; q.fading = true; q.fadeW = 0.0f;
            }
        }
        q.rho = (st.pitch - rEff) * winst[(size_t) (pk >= 0 ? pk : k)];
        double g = 1.0;
        if (formants)
        {
            // spectral envelope at the shifted frequency (monotonic in k: a single forward walk over the bands)
            const double fq = bd.fc * envRatio;
            while (envIdx + 1 < K && a.bands[(size_t) envIdx + 1].fc < fq) ++envIdx;
            double e;
            if (fq <= a.bands[0].fc) e = logEnv[0];
            else if (envIdx + 1 >= K) e = logEnv[(size_t) K - 1];
            else
            {
                const double t = (fq - a.bands[(size_t) envIdx].fc) / (a.bands[(size_t) envIdx + 1].fc - a.bands[(size_t) envIdx].fc);
                e = logEnv[(size_t) envIdx] + t * (logEnv[(size_t) envIdx + 1] - logEnv[(size_t) envIdx]);
            }
            g = std::exp (fAmt * std::clamp (e - (double) logEnv[(size_t) k], -2.0, 2.0));
        }
        {   // anti-alias: fade a band out as its shifted centre approaches Nyquist (never at the original pitch)
            const double wc = st.pitch / std::max (1e-12, st.unityPitch) * bd.omega;
            const double hw = std::max (1e-6, 2.0 * kPiD * 0.5 * (bd.hi - bd.lo) / a.sampleRate);
            if (st.pitch > st.unityPitch * (1.0 + 1e-9)) g *= std::clamp ((kPiD - wc) / hw, 0.0, 1.0);
        }
        if (spliceLeft > 0) { const float t = std::min (1.0f, (float) len / (float) spliceLeft); q.splice += (1.0f - q.splice) * t; }
        else q.splice = 1.0f;
        const float target = audible ? (float) g * q.splice * comp[k] : 0.0f;
        q.dGain = (target - q.gain) / (float) len;
        if (q.live) ++live;
        const cd cr = carrier (a, bd, n0);
        q.P = cr * (dir > 0 ? q.R : std::conj (q.R));
        q.Pold = cr * (dir > 0 ? q.Rold : std::conj (q.Rold));
        q.dP = std::polar (1.0, (double) dir * (rEff * bd.omega + q.rho));
        {
            // v48: extreme slow-down. A noise band stretched 4x and more turns into slow, blobby warbles (its own fine
            // fluctuations slowed down). Below 0.4x of the original speed the band blends into fresh noise with the
            // same level and centre: a phasor whose frequency random-walks inside the band (fully below 0.15x).
            // Bands that a partial dominates stay coherent (their level is the partial's leftover, not noise).
            const double slow = std::abs (rEff) / std::max (1e-9, std::abs (unit));
            // v56: from 0.7x (fully at 0.35x): at 1/3 speed noisy material (hats, cymbals, breath, the top of supersaws)
            // was still mostly the slowed-down original - bubbly, phasey blobs
            const float wN = (float) std::clamp ((0.7 - slow) / 0.35, 0.0, 1.0);
            q.gatedAmp = (size_t) k < gatedPow.size() ? std::sqrt (gatedPow[(size_t) k]) : 0.0f;
            if (a.channels > 1 && (q.noiseW > 0.0f || wN > 0.0f || q.noiseTarget > 0.0f))
            {
                const cd zl = zAt (a, 0, k, n0), zr = zAt (a, 1, k, n0);
                const double al = 1.0 - std::exp (-(double) len / (0.03 * st.outRate));
                const cd x = zl * std::conj (zr);
                q.cxr += al * (x.real() - q.cxr); q.cxi += al * (x.imag() - q.cxi);
                q.pwl += al * (std::norm (zl) - q.pwl); q.pwr += al * (std::norm (zr) - q.pwr);
                const double den = std::sqrt (q.pwl * q.pwr);
                double ccr = den > 1e-30 ? q.cxr / den : 0.0, cci = den > 1e-30 ? q.cxi / den : 0.0;
                const double cm = std::hypot (ccr, cci); if (cm > 1.0) { ccr /= cm; cci /= cm; }
                q.cohR = (float) ccr; q.cohI = (float) cci; q.cohS = (float) std::sqrt (std::max (0.0, 1.0 - ccr * ccr - cci * cci));
            }
            const bool noisy = sineBand[(size_t) k] < 2.0f * (amp[(size_t) k] + q.gatedAmp);
            // (the blend glides over 30 ms - a band switching between "noisy" and "tonal" must not jump)
            const float tgtN = noisy ? wN : 0.0f;
            q.noiseTarget += (tgtN - q.noiseTarget) * (float) std::min (1.0, len / (0.03 * st.outRate));
            q.dNoise = (q.noiseTarget - q.noiseW) / (float) len;
            if (q.noiseW > 0.0f || q.noiseTarget > 0.0f)
            {
                noiseSeed = noiseSeed * 1664525u + 1013904223u;
                const double r01 = (double) (noiseSeed >> 8) / 16777216.0 * 2.0 - 1.0;
                const double half = 2.0 * kPiD * 0.5 * (bd.hi - bd.lo) / a.sampleRate * st.pitch;
                (void) r01;
                // v29.11: the carrier sits at the band's frequency; the randomness is the band noise itself (synth)
                q.ndP = std::polar (1.0, (double) dir * st.pitch * winst[(size_t) k]);
                const double hbHz = std::max (2.0, 0.5 * (bd.hi - bd.lo) * st.pitch * st.outRate / a.sampleRate * a.sampleRate / st.outRate);
                // two cascaded one-poles (-12 dB / octave: a one-pole's skirts spread a kick band's noise far up)
                const double aa = 1.0 - std::exp (-2.0 * kPiD * hbHz / st.outRate), rr = (1.0 - aa) * (1.0 - aa);
                const double pg = aa * aa * aa * aa * (1.0 + rr) / ((1.0 - rr) * (1.0 - rr) * (1.0 - rr));   // power gain of the cascade
                q.nzA = (float) aa;
                q.nzS = (float) std::sqrt (1.5 / pg);   // uniform [-1,1] (var 1/3) -> var 1/2 per axis at the output
                if (q.nzSeed == 1) q.nzSeed = 0x9E3779B9u ^ (uint32_t) (k * 2654435761u + 12345u);
                (void) half;
            }
        }
        if (! q.fading) q.fadeW = 1.0f;
        q.dFade = q.fading ? 1.0f / (float) std::max ((double) len, 0.004 * st.outRate) : 0.0f;
        q.u = n0 / bd.D;
    }
    if (spliceLeft > 0) spliceLeft = std::max (0, spliceLeft - len);
    activeBands = live + (int) oscList.size();
    // partial gains for formant preservation
    if (formants)
        for (int sl : oscList)
        {
            auto& o = osc[(size_t) sl];
            const float f = o.f;
            const float g = (float) std::exp (fAmt * std::clamp (envAt (f * envRatio) - envAt (f), -2.0, 2.0));
            const float tgt = (o.a + o.da * (float) len) * g;
            o.da = (tgt - o.a) / (float) len;
        }
}

void Player::synth (const Analysis& a, float* outL, float* outR, int m)
{
    const int K = std::min ((int) a.bands.size(), kMaxBands);
    const bool st2 = a.channels > 1;
    // v66 fast path: bands with the same decimation D share their baseband position (u), so their taps change at the
    // same samples and the cubic weights are the same. The steady bands (live, not fading, no noise blend) of such a
    // group are synthesised together, band-parallel (vectorisable), instead of one band at a time - same result,
    // several times less CPU (the Sampler's Stretch / Granular modes spend most of their time here).
    bool handled[kMaxBands] {};
    {
        alignas (32) float tr0[kMaxBands], ti0[kMaxBands], tr1[kMaxBands], ti1[kMaxBands], tr2[kMaxBands], ti2[kMaxBands], tr3[kMaxBands], ti3[kMaxBands];
        alignas (32) float sr0[kMaxBands], si0[kMaxBands], sr1[kMaxBands], si1[kMaxBands], sr2[kMaxBands], si2[kMaxBands], sr3[kMaxBands], si3[kMaxBands];
        alignas (32) float PR[kMaxBands], PI[kMaxBands], DR[kMaxBands], DI[kMaxBands], G[kMaxBands], DG[kMaxBands], YL[kMaxBands + 8], YR[kMaxBands + 8];
        alignas (32) float QR[kMaxBands], QI[kMaxBands], FW[kMaxBands], DFW[kMaxBands], FM[kMaxBands];
        auto sum8 = [] (const float* y, int n) noexcept
        {   // 8 independent partial sums (short dependency chains; the order is fixed, so the result is deterministic)
            float a0 = 0, a1 = 0, a2 = 0, a3 = 0, a4 = 0, a5 = 0, a6 = 0, a7 = 0;
            int j = 0;
            for (; j + 8 <= n; j += 8) { a0 += y[j]; a1 += y[j + 1]; a2 += y[j + 2]; a3 += y[j + 3]; a4 += y[j + 4]; a5 += y[j + 5]; a6 += y[j + 6]; a7 += y[j + 7]; }
            for (; j < n; ++j) a0 += y[j];
            return ((a0 + a1) + (a2 + a3)) + ((a4 + a5) + (a6 + a7));
        };
        int idx[kMaxBands];
        int g0 = 0;
        bool anyFade = false;
        while (g0 < K)
        {
            int g1 = g0 + 1;
            while (g1 < K && a.bands[(size_t) g1].D == a.bands[(size_t) g0].D && a.bands[(size_t) g1].L == a.bands[(size_t) g0].L) ++g1;
            int nb = 0;
            const double u0 = b[(size_t) g0].u;
            for (int k = g0; k < g1; ++k)
            {
                const auto& q = b[(size_t) k];
                if (! q.live || q.noiseW > 0.0f || q.noiseTarget > 0.0f) continue;
                if (std::abs (q.u - u0) > 1.0e-9) continue;
                idx[nb++] = k;
            }
            anyFade = false;
            if (nb >= 4)
            {
                const auto& bd0 = a.bands[(size_t) g0];
                const int Lb = bd0.L;
                const double du = (double) dir * rEff / bd0.D;
                for (int j = 0; j < nb; ++j)
                {
                    const auto& q = b[(size_t) idx[j]];
                    PR[j] = (float) q.P.real(); PI[j] = (float) q.P.imag(); DR[j] = (float) q.dP.real(); DI[j] = (float) q.dP.imag();
                    G[j] = q.gain; DG[j] = q.dGain;
                    QR[j] = (float) q.Pold.real(); QI[j] = (float) q.Pold.imag(); FW[j] = q.fadeW; DFW[j] = q.dFade;
                    FM[j] = (q.fading && q.fadeW < 1.0f) ? 1.0f : 0.0f;
                    if (FM[j] > 0.0f) anyFade = true;
                    handled[idx[j]] = true;
                }
                double u = u0;
                int currentIndex = -100;
                // the phasor actually applied: during a phase-reset fade it is blended from the old one, level-kept (v48)
                auto effPhasor = [&] (int j, float pr, float pim, float& er, float& ei) noexcept
                {
                    const float fw = FW[j];
                    const float e0r = pr * fw + QR[j] * (1.0f - fw), e0i = pim * fw + QI[j] * (1.0f - fw);
                    const float pm2 = pr * pr + pim * pim, em2 = e0r * e0r + e0i * e0i;
                    const bool ok = em2 > 1.0e-6f * pm2;
                    const float sc = ok ? std::sqrt (pm2 / std::max (em2, 1.0e-30f)) : 0.0f;
                    er = ok ? e0r * sc : pr; ei = ok ? e0i * sc : pim;
                    const float nq = QR[j] * DR[j] - QI[j] * DI[j]; QI[j] = QR[j] * DI[j] + QI[j] * DR[j]; QR[j] = nq; FW[j] = fw + DFW[j];
                };
                for (int t = 0; t < m; ++t)
                {
                    const double fl = std::floor (u);
                    const int i = (int) fl;
                    if (i != currentIndex)
                    {
                        currentIndex = i;
                        const bool in = i >= 1 && i + 2 < Lb;
                        for (int j = 0; j < nb; ++j)
                        {
                            if (in)
                            {
                                const auto* z0 = bandZ (a, 0, idx[j]) + i - 1;
                                const auto* z1 = st2 ? bandZ (a, 1, idx[j]) + i - 1 : z0;
                                tr0[j] = z0[0].real(); ti0[j] = z0[0].imag(); tr1[j] = z0[1].real(); ti1[j] = z0[1].imag();
                                tr2[j] = z0[2].real(); ti2[j] = z0[2].imag(); tr3[j] = z0[3].real(); ti3[j] = z0[3].imag();
                                sr0[j] = z1[0].real(); si0[j] = z1[0].imag(); sr1[j] = z1[1].real(); si1[j] = z1[1].imag();
                                sr2[j] = z1[2].real(); si2[j] = z1[2].imag(); sr3[j] = z1[3].real(); si3[j] = z1[3].imag();
                            }
                            else tr0[j] = ti0[j] = tr1[j] = ti1[j] = tr2[j] = ti2[j] = tr3[j] = ti3[j] = sr0[j] = si0[j] = sr1[j] = si1[j] = sr2[j] = si2[j] = sr3[j] = si3[j] = 0.0f;
                        }
                    }
                    const float f = (float) (u - fl), f2 = f * f, f3 = f2 * f;
                    const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.0f, w2 = -1.5f * f3 + 2.0f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                    float accL = 0.0f, accR = 0.0f;
                    if (anyFade)
                    {   // rare: some bands are in a phase-reset fade (scalar, exact per-band semantics)
                        for (int j = 0; j < nb; ++j)
                        {
                            const float ar = w0 * tr0[j] + w1 * tr1[j] + w2 * tr2[j] + w3 * tr3[j], ai = w0 * ti0[j] + w1 * ti1[j] + w2 * ti2[j] + w3 * ti3[j];
                            const float pr = PR[j], pim = PI[j], gg = G[j];
                            float er = pr, ei = pim;
                            if (FM[j] > 0.0f) effPhasor (j, pr, pim, er, ei);
                            YL[j] = (ar * er - ai * ei) * gg;
                            if (st2)
                            {
                                const float br = w0 * sr0[j] + w1 * sr1[j] + w2 * sr2[j] + w3 * sr3[j], bi = w0 * si0[j] + w1 * si1[j] + w2 * si2[j] + w3 * si3[j];
                                YR[j] = (br * er - bi * ei) * gg;
                            }
                            PR[j] = pr * DR[j] - pim * DI[j]; PI[j] = pr * DI[j] + pim * DR[j]; G[j] = gg + DG[j];
                        }
                        accL = sum8 (YL, nb); accR = st2 ? sum8 (YR, nb) : accL;
                    }
                    else if (st2)
                    {
                        for (int j = 0; j < nb; ++j)        // no reduction inside: compilers vectorise this loop
                        {
                            const float ar = w0 * tr0[j] + w1 * tr1[j] + w2 * tr2[j] + w3 * tr3[j], ai = w0 * ti0[j] + w1 * ti1[j] + w2 * ti2[j] + w3 * ti3[j];
                            const float br = w0 * sr0[j] + w1 * sr1[j] + w2 * sr2[j] + w3 * sr3[j], bi = w0 * si0[j] + w1 * si1[j] + w2 * si2[j] + w3 * si3[j];
                            const float pr = PR[j], pim = PI[j], gg = G[j];
                            YL[j] = (ar * pr - ai * pim) * gg;
                            YR[j] = (br * pr - bi * pim) * gg;
                            PR[j] = pr * DR[j] - pim * DI[j]; PI[j] = pr * DI[j] + pim * DR[j]; G[j] = gg + DG[j];
                        }
                        accL = sum8 (YL, nb); accR = sum8 (YR, nb);
                    }
                    else
                    {
                        for (int j = 0; j < nb; ++j)
                        {
                            const float ar = w0 * tr0[j] + w1 * tr1[j] + w2 * tr2[j] + w3 * tr3[j], ai = w0 * ti0[j] + w1 * ti1[j] + w2 * ti2[j] + w3 * ti3[j];
                            const float pr = PR[j], pim = PI[j], gg = G[j];
                            YL[j] = (ar * pr - ai * pim) * gg;
                            PR[j] = pr * DR[j] - pim * DI[j]; PI[j] = pr * DI[j] + pim * DR[j]; G[j] = gg + DG[j];
                        }
                        accL = sum8 (YL, nb); accR = accL;
                    }
                    outL[t] += accL; outR[t] += accR;
                    u += du;
                }
                for (int j = 0; j < nb; ++j)
                {
                    auto& q = b[(size_t) idx[j]];
                    q.P = cd (PR[j], PI[j]); q.u = u; q.gain = G[j];
                    if (FM[j] > 0.0f) { q.Pold = cd (QR[j], QI[j]); q.fadeW = std::min (1.0f, FW[j]); }
                    q.noiseW = 0.0f; q.levS = q.levSR = -1.0f;          // as the per-band path does for a steady band
                }
            }
            g0 = g1;
        }
    }
    for (int k = 0; k < K; ++k)
    {
        if (handled[k]) continue;
        auto& q = b[(size_t) k];
        const auto& bd = a.bands[(size_t) k];
        if (! q.live)
        {
            q.P *= std::pow (q.dP, m); q.Pold *= std::pow (q.dP, m);
            q.u += (double) dir * rEff / bd.D * m; q.gain += q.dGain * m; q.fadeW = std::min (1.0f, q.fadeW + q.dFade * m);
            q.noiseW = std::clamp (q.noiseW + q.dNoise * (float) m, 0.0f, 1.0f);
            continue;
        }
        const auto* Z0 = bandZ (a, 0, k);
        const auto* Z1 = st2 ? bandZ (a, 1, k) : Z0;
        const double du = (double) dir * rEff / bd.D;
        double u = q.u;
        float pr = (float) q.P.real(), pim = (float) q.P.imag(), qr = (float) q.Pold.real(), qi = (float) q.Pold.imag();
        const float dr = (float) q.dP.real(), di = (float) q.dP.imag();
        float g = q.gain, fw = q.fadeW;
        const float dg = q.dGain, dfw = q.dFade;
        const bool fade = q.fading && fw < 1.0f;
        const int Lb = bd.L;
        float nw = q.noiseW;
        const float dnw = q.dNoise;
        const float levA = (float) (1.0 - std::exp (-std::abs (rEff) / std::max (4.0, 2.0 * a.sampleRate / std::max (1.0, bd.hi - bd.lo))));
        const bool noiseOn = nw > 0.0f || q.noiseTarget > 0.0f;
        float nr = (float) q.nP.real(), ni = (float) q.nP.imag();
        float nr2 = ni, ni2 = -nr;                                  // the right channel's noise: 90 degrees away (decorrelated)
        const float ndr = (float) q.ndP.real(), ndi = (float) q.ndP.imag();
        int magIndex = -100; float m0 = 0, m1 = 0, m2 = 0, m3 = 0, n0m = 0, n1m = 0, n2m = 0, n3m = 0;   // tap magnitudes (cached)
        // the baseband index advances slowly (D source samples per value): keep the 4 taps and refetch on change
        int currentIndex = -100;
        float t0r = 0, t0i = 0, t1r = 0, t1i = 0, t2r = 0, t2i = 0, t3r = 0, t3i = 0;
        float s0r = 0, s0i = 0, s1r = 0, s1i = 0, s2r = 0, s2i = 0, s3r = 0, s3i = 0;
        bool silentTaps = false;
        for (int t = 0; t < m; ++t)
        {
            const double fl = std::floor (u);
            const int i = (int) fl;
            if (i != currentIndex)
            {
                currentIndex = i;
                if (i >= 1 && i + 2 < Lb)
                {
                    const auto *z0 = Z0 + i - 1, *z1 = Z1 + i - 1;
                    t0r = z0[0].real(); t0i = z0[0].imag(); t1r = z0[1].real(); t1i = z0[1].imag(); t2r = z0[2].real(); t2i = z0[2].imag(); t3r = z0[3].real(); t3i = z0[3].imag();
                    s0r = z1[0].real(); s0i = z1[0].imag(); s1r = z1[1].real(); s1i = z1[1].imag(); s2r = z1[2].real(); s2i = z1[2].imag(); s3r = z1[3].real(); s3i = z1[3].imag();
                }
                else t0r = t0i = t1r = t1i = t2r = t2i = t3r = t3i = s0r = s0i = s1r = s1i = s2r = s2i = s3r = s3i = 0.0f;
                // v66: a band that is silent at these taps (below -120 dBFS) adds nothing audible: skip its synthesis
                // until the next tap, only its phasors / position / gain advance (keeps everything continuous)
                const float e = t0r * t0r + t0i * t0i + t1r * t1r + t1i * t1i + t2r * t2r + t2i * t2i + t3r * t3r + t3i * t3i
                              + s0r * s0r + s0i * s0i + s1r * s1r + s1i * s1i + s2r * s2r + s2i * s2i + s3r * s3r + s3i * s3i;
                silentTaps = e < 1.0e-12f;
            }
            if (silentTaps && ! fade)
            {
                if (noiseOn)
                {
                    const float nn = nr * ndr - ni * ndi; ni = nr * ndi + ni * ndr; nr = nn;
                    const float nn2 = nr2 * ndr - ni2 * ndi; ni2 = nr2 * ndi + ni2 * ndr; nr2 = nn2;
                    nw = std::clamp (nw + dnw, 0.0f, 1.0f);
                    q.levS = q.levS < 0.0f ? q.levS : q.levS * (1.0f - levA); q.levSR = q.levSR < 0.0f ? q.levSR : q.levSR * (1.0f - levA);
                }
                const float np = pr * dr - pim * di; pim = pr * di + pim * dr; pr = np;
                u += du; g += dg;
                continue;
            }
            const float f = (float) (u - fl), f2 = f * f, f3 = f2 * f;
            const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.0f, w2 = -1.5f * f3 + 2.0f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
            const float ar = w0 * t0r + w1 * t1r + w2 * t2r + w3 * t3r, ai = w0 * t0i + w1 * t1i + w2 * t2i + w3 * t3i;
            float er = pr, ei = pim;
            if (fade)
            {
                er = pr * fw + qr * (1.0f - fw); ei = pim * fw + qi * (1.0f - fw);
                const float pm = std::sqrt (pr * pr + pim * pim), em = std::sqrt (er * er + ei * ei);   // v48: no level dip
                if (em > 1e-3f * pm) { er *= pm / em; ei *= pm / em; } else { er = pr; ei = pim; }
                const float nq = qr * dr - qi * di; qi = qr * di + qi * dr; qr = nq; fw += dfw;
            }
            float yl = (ar * er - ai * ei) * g;
            float br = 0, bi = 0;
            if (st2) { br = w0 * s0r + w1 * s1r + w2 * s2r + w3 * s3r; bi = w0 * s0i + w1 * s1i + w2 * s2i + w3 * s3i; }
            float yr = st2 ? (br * er - bi * ei) * g : yl;
            if (noiseOn)
            {
                // slow-stretch noise: the band's level on a fresh phasor
                // on a fresh phasor; the coherent part fades out by the same amount
                // (cubic over the taps' magnitudes: continuous, smoother than the complex interpolation's magnitude)
                if (magIndex != currentIndex)
                {
                    magIndex = currentIndex;
                    m0 = std::sqrt (t0r * t0r + t0i * t0i); m1 = std::sqrt (t1r * t1r + t1i * t1i); m2 = std::sqrt (t2r * t2r + t2i * t2i); m3 = std::sqrt (t3r * t3r + t3i * t3i);
                    if (st2) { n0m = std::sqrt (s0r * s0r + s0i * s0i); n1m = std::sqrt (s1r * s1r + s1i * s1i); n2m = std::sqrt (s2r * s2r + s2i * s2i); n3m = std::sqrt (s3r * s3r + s3i * s3i); }
                }
                float lev = std::max (0.0f, w0 * m0 + w1 * m1 + w2 * m2 + w3 * m3);
                float levR = st2 ? std::max (0.0f, w0 * n0m + w1 * n1m + w2 * n2m + w3 * n3m) : lev;
                // v56: the band's own random fluctuations, slowed down, are the blobs: its level is smoothed over the time
                // those fluctuations take in the source (2 / bandwidth), so only the real envelope is stretched
                if (q.levS < 0.0f) { q.levS = lev * lev; q.levSR = levR * levR; }
                q.levS += (lev * lev - q.levS) * levA; q.levSR += (levR * levR - q.levSR) * levA;
                lev = std::sqrt (q.levS + q.gatedAmp * q.gatedAmp); levR = std::sqrt (q.levSR + q.gatedAmp * q.gatedAmp);
                // v77: equal-power blend (the fresh phasor is uncorrelated with the band: a linear blend dipped 3 dB mid-way)
                const float cC = std::sqrt (1.0f - nw), cN = std::sqrt (nw);
                {
                    auto u01 = [&q] { q.nzSeed = q.nzSeed * 1664525u + 1013904223u; return (float) (q.nzSeed >> 8) * (2.0f / 16777216.0f) - 1.0f; };
                    q.n1r += q.nzA * (u01() * q.nzS - q.n1r); q.n1i += q.nzA * (u01() * q.nzS - q.n1i);
                    q.n1r2 += q.nzA * (u01() * q.nzS - q.n1r2); q.n1i2 += q.nzA * (u01() * q.nzS - q.n1i2);
                    q.nzr += q.nzA * (q.n1r - q.nzr); q.nzi += q.nzA * (q.n1i - q.nzi);
                    q.nzr2 += q.nzA * (q.n1r2 - q.nzr2); q.nzi2 += q.nzA * (q.n1i2 - q.nzi2);
                }
                yl = yl * cC + lev * (nr * q.nzr - ni * q.nzi) * g * cN;
                {   // right noise = conj (c) * left noise + sqrt (1 - |c|^2) * independent noise (the source's L/R coherence)
                    const float rr = q.cohR * q.nzr + q.cohI * q.nzi + q.cohS * q.nzr2, ri = q.cohR * q.nzi - q.cohI * q.nzr + q.cohS * q.nzi2;
                    yr = yr * cC + levR * (nr * rr - ni * ri) * g * cN;
                }
                const float nn = nr * ndr - ni * ndi; ni = nr * ndi + ni * ndr; nr = nn;
                const float nn2 = nr2 * ndr - ni2 * ndi; ni2 = nr2 * ndi + ni2 * ndr; nr2 = nn2;
                nw = std::clamp (nw + dnw, 0.0f, 1.0f);
            }
            outL[t] += yl;
            outR[t] += yr;
            const float np = pr * dr - pim * di; pim = pr * di + pim * dr; pr = np;
            u += du; g += dg;
        }
        const cd P (pr, pim), Po (qr, qi);
        q.P = P; q.Pold = Po; q.u = u; q.gain = g; q.fadeW = std::min (1.0f, fw);
        q.noiseW = noiseOn ? nw : 0.0f;
        if (! noiseOn) q.levS = q.levSR = -1.0f;
        if (noiseOn) { const double nm = std::sqrt ((double) nr * nr + (double) ni * ni); q.nP = nm > 1e-9 ? std::complex<double> (nr / nm, ni / nm) : std::complex<double> (1.0, 0.0); }
    }
}

bool Player::render (const Analysis& a, const Settings& st, float* outL, float* outR, int n, const float* srcL, const float* srcR, int srcLen)
{
    lastPitch = st.pitch;
    // v56: forward loops are crossfaded instead of spliced (the splice clicked on material that does not continue
    // seamlessly across the loop points): from (loop end - X) a ghost copy finishes the loop while this player
    // already plays from (loop start - X); X = the Crossfade knob (at least 10 ms, at most 45 % of the loop)
    if (! isGhost && ghostLeft <= 0 && ! done && dir > 0 && st.loopMode == 1 && ! unityLocked)
    {
        const double loopLen = st.loopE - st.loopS;
        double X = loopLen > 64.0
            ? std::clamp (std::max (st.xfade, 0.01 * a.sampleRate), 16.0, 0.45 * loopLen) : 0.0;
        // v29.20: the crossfade needs material before Loop Start (the new pass starts X early). Without that pre-roll
        // (loop from the sample start - the usual full-sample loop) the jump was clamped to the start: every pass lost X
        // (rhythm drifted against the metronome) and the first and last X were faded away. Now X is limited to the
        // pre-roll; with none the loop wraps exactly at Loop End (sample-accurate, no fades).
        X = std::min (X, st.loopS - st.startS);
        if (X >= 16.0 && loopLen > 64.0 && s >= st.loopE - X && s < st.loopE)
        {
            if (ghost == nullptr) ghost = std::make_shared<Player>();
            auto keep = ghost;
            *ghost = *this;
            ghost->ghost = nullptr; ghost->isGhost = true;
            ghost = keep;
            const double remain = st.loopE - s;
            ghostSpeed = std::max (1e-6, std::abs (rEff));
            const double fadeSamples = std::clamp (remain / ghostSpeed, 1.0, std::max (1.0, st.outRate * 0.1));
            ghostTotal = ghostLeft = int (std::lround (fadeSamples));
            ghostFree = false;
            loopJump (a, std::max (st.startS, s - loopLen));
        }
    }
    if (ghostLeft > 0 && ghost != nullptr)
    {
        // render this player, then the ghost into a scratch buffer, and crossfade
        Settings gs = st; gs.loopMode = 0;
        gs.speed = ghostSpeed;
        gs.warpMarkerCount = 0;
        gs.transients = 0.0f;
        if (! ghostFree) gs.endS = std::max (st.loopE, gs.startS + 2.0);
        else if (ghostPitch > 0.0) gs.pitch = ghostPitch;
        int done0 = 0;
        const bool alive = renderCore (a, st, outL, outR, n, srcL, srcR, srcLen);
        while (done0 < n && ghostLeft > 0)
        {
            const int m = std::min ({ 256, n - done0, ghostLeft });     // v66: the ghost stops rendering when its fade is over
            ghost->renderCore (a, gs, gBufL, gBufR, m, srcL, srcR, srcLen);
            for (int t = 0; t < m; ++t)
            {
                if (ghostLeft <= 0) break;
                const float w = std::clamp ((float) (ghostTotal - ghostLeft + 0.5f) / (float) ghostTotal, 0.0f, 1.0f);
                const float gin = std::sin (w * 1.5707963f), gout = std::cos (w * 1.5707963f);
                outL[done0 + t] = outL[done0 + t] * gin + gBufL[t] * gout;
                outR[done0 + t] = outR[done0 + t] * gin + gBufR[t] * gout;
                --ghostLeft;
            }
            done0 += m;
        }
        return alive;
    }
    return renderCore (a, st, outL, outR, n, srcL, srcR, srcLen);
}

bool Player::renderCore (const Analysis& a, const Settings& st, float* outL, float* outR, int n, const float* srcL, const float* srcR, int srcLen)
{
    int pos = 0;
    while (pos < n)
    {
        if (done) { std::fill (outL + pos, outL + n, 0.0f); std::fill (outR + pos, outR + n, 0.0f); return false; }
        if (tickLeft <= 0) { beginTick (a, st); if (done) continue; }
        const int m = std::min (tickLeft, n - pos);
        float* L = outL + pos; float* R = outR + pos;
        std::fill (L, L + m, 0.0f); std::fill (R, R + m, 0.0f);
        const bool needDirect = directW > 0.0f || directTarget > 0.0f;
        const float directFadeStep = needDirect && directW != directTarget
            ? float (1.0 / std::max (1.0, st.outRate * (directTarget > directW ? 0.00133 : 0.003))) : 0.0f;
        if (synthOn) { if (st.parts & 2) synth (a, L, R, m); if (st.parts & 1) sineSynth (L, R, m); }
        const double loopLen = st.loopE - st.loopS;
        const double xfEff = std::min (st.xfade, st.loopS - st.startS);         // v29.20: only with pre-roll before Loop Start
        const bool xfLoop = st.loopMode == 1 && xfEff > 1.0 && loopLen > 16.0;
        const bool oneShot = st.loopMode <= 0 || loopLen <= 16.0;
        const double edge = dir > 0 ? st.endS : st.startS;
        const double fadeSpan = rEff * std::max (1.0, st.outRate * 0.003);
        const bool fadeEnd = oneShot && fadeSpan > 0 && (edge - s) * dir < fadeSpan + rEff * m;
        double sp = s;
        for (int t = 0; t < m; ++t)
        {
            const float w = directW;
            if (directW != directTarget) directW = directTarget > directW ? std::min (directTarget, directW + directFadeStep) : std::max (directTarget, directW - directFadeStep);
            if (needDirect && w > 0.0f)
            {
                float dl = directRead (srcL, srcLen, sp), dr = srcR != srcL ? directRead (srcR, srcLen, sp) : dl;
                if (xfLoop && dir > 0 && sp > st.loopE - xfEff)
                {
                    const float tt = (float) ((sp - (st.loopE - xfEff)) / xfEff);
                    const float ga = std::cos (tt * 1.5707963f), gb = std::sin (tt * 1.5707963f);
                    const double alt = sp - loopLen;
                    dl = dl * ga + directRead (srcL, srcLen, alt) * gb;
                    dr = dr * ga + (srcR != srcL ? directRead (srcR, srcLen, alt) : directRead (srcL, srcLen, alt)) * gb;
                }
                L[t] = L[t] * (1.0f - w) + dl * w;
                R[t] = R[t] * (1.0f - w) + dr * w;
            }
            if (fadeEnd)
            {
                const float gain = float (std::clamp (((edge - sp) * dir - rEff) / fadeSpan, 0.0, 1.0));
                L[t] *= gain;
                R[t] *= gain;
            }
            sp += dir * rEff;
        }
        s = sp;
        tickLeft -= m; pos += m;
    }
    return ! done;
}

} // namespace stretch
} // namespace sg
