// =============================================================================
//  Spectra Grid - spectral tables (band-limited mip-mapped partial tables)
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGBandLimited.h"
#include "SGCurve.h"

namespace sg
{
constexpr int kMaxPartials = 2048;

inline int nextPow2 (int x) { int p = 1; while (p < x) p <<= 1; return p; }

//------------------------------------------------------------------------------
// One single-cycle waveform stored at several band-limited resolutions.
class MipTable
{
public:
    // amps/phases indexed 1..numPartials (index 0 ignored)
    void build (const float* amps, const float* phases, int numPartials, bool normalize = true, float fixedGain = 1.0f)
    {
        maxP = std::clamp (numPartials, 1, kMaxPartials);
        levels.clear();
        std::vector<std::complex<float>> scratch;
        float gain = fixedGain;
        const auto counts = hq::mipPartialCounts (maxP);              // v65: quarter-octave levels (was one per octave)
        for (int l = 0; l < (int) counts.size(); ++l)
        {
            const int pc = counts[(size_t) l];
            const int n  = std::max (256, hq::tableSizeFor (pc));      // >= 4 samples per partial (high-precision read)
            Level lv; lv.partials = pc; lv.size = n; lv.data.assign ((size_t) n + 1, 0.0f);
            scratch.resize ((size_t) n);
            FFT::get (n).synthHarmonics (amps, phases, pc, lv.data.data(), scratch.data());
            if (l == 0 && normalize)
            {
                float pk = 0; for (int i = 0; i < n; ++i) pk = std::max (pk, std::abs (lv.data[(size_t) i]));
                gain = pk > 1e-9f ? 1.0f / pk : 1.0f;
            }
            for (int i = 0; i < n; ++i) lv.data[(size_t) i] *= gain;
            lv.data[(size_t) n] = lv.data[0];
            levels.push_back (std::move (lv));
        }
        normGain = gain;
    }

    // v65: the safe level l (all partials below Nyquist) plus a crossfade weight toward the next richer level l - 1,
    // so the brightness follows the pitch smoothly instead of stepping between table levels. The extra partials of
    // l - 1 that pass Nyquist fold back only into the top few kHz (above ~20 kHz at 44.1 / 48 kHz) and fade in gradually.
    int levelForXF (float freq, float sr, float& wRicher) const noexcept
    {
        const int l = levelFor (freq, sr);
        wRicher = 0.0f;
        if (l == 0) return l;
        const float allowed = 0.5f * sr / std::max (freq, 1.0f);
        const float pl = (float) levels[(size_t) l].partials, pr = (float) levels[(size_t) l - 1].partials;
        wRicher = std::clamp ((allowed - pl) / std::max (1.0f, pr - pl), 0.0f, 1.0f);
        return l;
    }
    // crossfaded read for a fundamental of 'freq'
    inline float readXF (double phase, int level, float wRicher) const noexcept
    {
        const float a = read (phase, level);
        return wRicher > 0.0f && level > 0 ? a + (read (phase, level - 1) - a) * wRicher : a;
    }
    int levelFor (float freq, float sr) const noexcept
    {
        const float allowed = 0.5f * sr / std::max (freq, 1.0f);
        int l = 0;
        while (l + 1 < (int) levels.size() && (float) levels[(size_t) l].partials > allowed) ++l;
        return l;
    }

    // 16-tap windowed-sinc read at a double-precision phase (>= 110 dB below the signal; was linear interpolation)
    inline float read (double phase, int level) const noexcept
    {
        const auto& lv = levels[(size_t) level];
        return hq::readPeriodic (lv.data.data(), lv.size, phase);
    }
    // two tables of the same size read at the same phase share the sinc coefficients
    int sizeOf (int level) const noexcept { return levels[(size_t) level].size; }
    const float* dataOf (int level) const noexcept { return levels[(size_t) level].data.data(); }
    bool empty() const noexcept { return levels.empty(); }
    float gain() const noexcept { return normGain; }
    int numLevels() const noexcept { return (int) levels.size(); }

private:
    struct Level { int partials = 1, size = 256; std::vector<float> data; };
    std::vector<Level> levels;
    int maxP = 1;
    float normGain = 1.0f;
};

//------------------------------------------------------------------------------
// A wavetable = sequence of frames
struct WaveBank
{
    std::string name;
    std::vector<MipTable> frames;
    int numFrames() const noexcept { return (int) frames.size(); }

    // build from time-domain frames (any length, power of two recommended)
    static std::unique_ptr<WaveBank> fromWaveforms (const std::vector<std::vector<float>>& waves, const std::string& name, int maxPartials = 1024)
    {
        auto b = std::make_unique<WaveBank>();
        b->name = name;
        std::vector<float> amps ((size_t) maxPartials + 1), phs ((size_t) maxPartials + 1);
        float globalGain = 0;
        for (const auto& w : waves)
        {
            const int n = nextPow2 ((int) w.size());
            std::vector<std::complex<float>> buf ((size_t) n);
            for (int i = 0; i < n; ++i) buf[(size_t) i] = { w[(size_t) (i * (int) w.size() / n)], 0.0f };
            FFT::get (n).perform (buf.data(), false);
            const int np = std::min (maxPartials, n / 2 - 1);
            std::fill (amps.begin(), amps.end(), 0.0f);
            for (int k = 1; k <= np; ++k)
            {
                amps[(size_t) k] = 2.0f * std::abs (buf[(size_t) k]) / (float) n;
                phs[(size_t) k]  = std::arg (buf[(size_t) k]) + kPi * 0.5f;
            }
            MipTable t; t.build (amps.data(), phs.data(), maxPartials, true);
            globalGain = std::max (globalGain, 1.0f / std::max (t.gain(), 1e-9f));
            b->frames.push_back (std::move (t));
        }
        return b;
    }
};

//------------------------------------------------------------------------------
// Additive / spectral shaping applied to a base partial spectrum
struct SpectralShape
{
    float tilt = 0;          // dB / octave
    float oddEven = 0;       // -1 odd only .. +1 even only
    float cutoff = 2048;     // harmonic index
    float resonance = 0;     // 0..1
    float slope = 12;        // dB / octave above cutoff
    float combDensity = 0, combDepth = 0, combPhase = 0;
    float formantHz = 800, formantAmt = 0, formantWidth = 1;
    int   partialLimit = kMaxPartials;
    int   harmShift = 0;
    float phaseSpread = 0;

    bool operator== (const SpectralShape& o) const
    {
        return tilt == o.tilt && oddEven == o.oddEven && cutoff == o.cutoff && resonance == o.resonance && slope == o.slope
            && combDensity == o.combDensity && combDepth == o.combDepth && combPhase == o.combPhase
            && formantHz == o.formantHz && formantAmt == o.formantAmt && partialLimit == o.partialLimit
            && harmShift == o.harmShift && phaseSpread == o.phaseSpread;
    }

    // base: amps[1..], out: amps (1..K)
    void apply (const float* baseAmps, int K, float f0, float* outAmps) const noexcept
    {
        static const std::vector<float> log2k = []
        {
            std::vector<float> v ((size_t) kMaxPartials + 2, 0.0f);
            for (int k = 1; k <= kMaxPartials + 1; ++k) v[(size_t) k] = std::log2 ((float) k);
            return v;
        }();
        const float tiltOct = tilt / 6.0206f;
        const float logCut = std::log2 (std::max (cutoff, 1.0f));
        const float slopeOct = slope / 6.0206f;
        const float resG = resonance * 4.0f;
        const float formantK = formantHz / std::max (f0, 1.0f);
        const float lim = (float) std::min (partialLimit, kMaxPartials);
        for (int k = 1; k <= K; ++k)
        {
            const int src = k - harmShift;
            if (src < 1 || (float) k > lim) { outAmps[k] = 0.0f; continue; }
            float a = baseAmps[src];
            if (a == 0.0f) { outAmps[k] = 0.0f; continue; }
            const float lk = log2k[(size_t) k];
            float e = tiltOct * lk;
            // lowpass with resonant bump (in log-frequency)
            const float d = lk - logCut;
            if (d > 0.0f) e -= slopeOct * d * 2.0f;
            if (resG > 0.0f) e += std::log2 (1.0f + resG * std::exp (-d * d * 18.0f));
            a *= std::exp2 (e);
            if (oddEven != 0.0f) a *= (k & 1) ? (oddEven > 0 ? 1.0f - oddEven : 1.0f) : (oddEven < 0 ? 1.0f + oddEven : 1.0f);
            if (combDepth > 0.0f)
            {
                const float cyc = (float) k * (combDensity * 0.5f) + combPhase;
                a *= 1.0f - combDepth * (0.5f + 0.5f * std::cos (cyc * kTwoPi));
            }
            if (formantAmt > 0.0f)
            {
                const float r = std::log2 ((float) k / std::max (formantK, 0.01f)) / std::max (formantWidth, 0.05f);
                a *= (1.0f - formantAmt) + formantAmt * 3.0f * std::exp (-r * r * 2.0f);
            }
            outAmps[k] = a;
        }
        outAmps[0] = 0.0f;
    }
};

//------------------------------------------------------------------------------
// Spectral warps on a harmonic amplitude array.
// in / out: amplitudes [1..Kw]; phs: phase offsets [1..Kw] (radians), only Phase Disperse writes them.
namespace spwarp
{
enum Mode { Off, Vocode, FormantScale, HarmonicStretch, InharmonicScale, Smear, RandomAmps, LowPass, HighPass,
            PhaseDisperse, Shepard, Skew, Decimate,
            Custom, Fold, OctaveStack, Gate, Spread, NumModes };          // v16.13: drawn warp map + four more
inline const std::vector<std::string>& names()
{
    static const std::vector<std::string> n { "Off", "Vocode", "Formant Scale", "Harmonic Stretch", "Inharmonic Scale", "Smear", "Random Amps",
                                              "Low Pass", "High Pass", "Phase Disperse", "Shepard", "Skew", "Decimate",
                                              "Custom (drawn map)", "Fold", "Octave Stack", "Spectral Gate", "Spread" };
    return n;
}

inline void splat (float* out, int Kw, float dest, float a) noexcept
{
    if (dest < 1.0f || dest >= (float) Kw) return;
    const int i = (int) dest; const float fr = dest - (float) i;
    out[i] += a * (1.0f - fr);
    if (i + 1 <= Kw) out[i + 1] += a * fr;
}

inline float readAt (const float* a, int Kw, float x) noexcept
{
    if (x < 1.0f || x > (float) Kw) return 0.0f;
    const int i = (int) x; const float fr = x - (float) i;
    return a[i] + (i + 1 <= Kw ? a[i + 1] - a[i] : -a[i]) * fr;
}

// spectral envelope by a third-octave moving average (prefix sums: O(Kw))
inline void envelope (const float* in, int Kw, float* env, float* sum) noexcept
{
    sum[0] = 0.0f;
    for (int k = 1; k <= Kw; ++k) sum[k] = sum[k - 1] + in[k];
    for (int k = 1; k <= Kw; ++k)
    {
        const int lo = std::max (1, (int) ((float) k / 1.26f)), hi = std::min (Kw, (int) ((float) k * 1.26f) + 1);
        env[k] = (sum[hi] - sum[lo - 1]) / (float) (hi - lo + 1) + 1.0e-9f;
    }
}

// scratch must hold 2 * (Kw + 2) floats; map: the drawn warp map (Custom), x = source harmonic, y = destination (both log 1..2048)
inline void apply (int mode, float amt, const float* in, float* out, float* phs, int Kw, float* scratch, const CurveTable* map = nullptr) noexcept
{
    amt = clampf (amt, 0.0f, 1.0f);
    for (int k = 0; k <= Kw; ++k) out[k] = 0.0f;
    switch (mode)
    {
        case Vocode:
        {
            // move the formants (the spectral envelope) by +-2 octaves, keep the harmonics
            float* env = scratch; float* sum = scratch + Kw + 2;
            envelope (in, Kw, env, sum);
            const float sh = std::exp2 ((amt - 0.5f) * 4.0f);
            for (int k = 1; k <= Kw; ++k)
            {
                const float e2 = readAt (env, Kw, (float) k / sh);
                out[k] = in[k] * std::min (8.0f, e2 / env[k]);
            }
            break;
        }
        case FormantScale:
        {
            const float sc = std::exp2 ((amt - 0.5f) * 3.0f);
            for (int k = 1; k <= Kw; ++k) out[k] = readAt (in, Kw, (float) k / sc);
            break;
        }
        case HarmonicStretch:
        {
            const float st = (amt - 0.5f) * 0.6f;
            for (int k = 1; k <= Kw; ++k) if (in[k] != 0.0f) splat (out, Kw, std::pow ((float) k, 1.0f + st), in[k]);
            break;
        }
        case InharmonicScale:
        {
            const float sc = std::exp2 ((amt - 0.5f) * 2.0f);
            out[1] = in[1];
            for (int k = 2; k <= Kw; ++k) if (in[k] != 0.0f) splat (out, Kw, 1.0f + (float) (k - 1) * sc, in[k]);
            break;
        }
        case Smear:
        {
            const float a = amt * 0.97f;
            float acc = 0.0f, eIn = 0.0f, eOut = 0.0f;
            for (int k = 1; k <= Kw; ++k) { acc = acc * a + in[k] * (1.0f - a); out[k] = acc; eIn += in[k] * in[k]; eOut += acc * acc; }
            const float g = eOut > 1.0e-12f ? std::sqrt (eIn / eOut) : 1.0f;
            for (int k = 1; k <= Kw; ++k) out[k] *= g;
            break;
        }
        case RandomAmps:
            for (int k = 1; k <= Kw; ++k)
            {
                const float r = std::sin ((float) k * 12.9898f) * 43758.5453f;
                const float u = r - std::floor (r);
                out[k] = in[k] * ((1.0f - amt) + amt * 2.0f * u);
            }
            break;
        case LowPass:
        {
            // cutoff over the audible harmonics (Kw holds twice as many as are played)
            const float c = std::exp2 (std::log2 ((float) std::max (2, Kw / 2)) * (1.0f - amt));
            for (int k = 1; k <= Kw; ++k) out[k] = (float) k <= c ? in[k] : in[k] * std::exp2 (-std::log2 ((float) k / c) * 6.0f);
            break;
        }
        case HighPass:
        {
            const float c = std::exp2 (std::log2 ((float) std::max (2, Kw / 2)) * amt * 0.8f);
            for (int k = 1; k <= Kw; ++k) out[k] = (float) k >= c ? in[k] : in[k] * std::exp2 (-std::log2 (c / (float) k) * 3.0f);
            break;
        }
        case PhaseDisperse:
            for (int k = 1; k <= Kw; ++k) { out[k] = in[k]; phs[k] += amt * kTwoPi * 0.5f * (float) k * (float) k / (float) std::max (8, Kw); }
            break;
        case Shepard:
            for (int k = 1; k <= Kw; ++k) out[k] = (1.0f - amt) * in[k] + ((k & 1) == 0 ? amt * in[k / 2] : 0.0f);
            break;
        case Skew:
        {
            const float sk = (amt - 0.5f) * 2.0f, lk = std::log2 ((float) std::max (2, Kw));
            for (int k = 1; k <= Kw; ++k) if (in[k] != 0.0f) splat (out, Kw, (float) k * std::exp2 (sk * std::log2 ((float) k) / lk), in[k]);
            break;
        }
        case Decimate:
        {
            const int n = 1 + (int) std::lround (amt * 15.0f);
            for (int k = 1; k <= Kw; ++k) out[k] = ((k - 1) % n) == 0 ? in[k] : 0.0f;
            break;
        }
        case Custom:
        {
            // every harmonic moves to where the drawn map sends it (log axis); Amt blends from no change to the full map
            const float lmax = std::log2 (2048.0f);
            for (int k = 1; k <= Kw; ++k)
            {
                if (in[k] == 0.0f) continue;
                const float x = std::log2 ((float) k) / lmax;
                const float y = map != nullptr ? map->read (x) : x;
                splat (out, Kw, std::exp2 ((x + (y - x) * amt) * lmax), in[k]);
            }
            break;
        }
        case Fold:
        {
            // harmonics above the fold point are mirrored back down (log axis): metallic, folded spectra
            const float lk = std::log2 ((float) std::max (2, Kw / 2));
            const float fp = std::exp2 (lk * (1.0f - amt * 0.9f));
            for (int k = 1; k <= Kw; ++k)
            {
                if (in[k] == 0.0f) continue;
                const float fk = (float) k;
                splat (out, Kw, fk <= fp ? fk : fp * fp / fk, in[k]);
            }
            break;
        }
        case OctaveStack:
            // the spectrum plus copies one and two octaves up (Amt = level of the copies)
            for (int k = 1; k <= Kw; ++k) out[k] += in[k];
            for (int k = 1; 2 * k <= Kw; ++k) out[2 * k] += in[k] * amt;
            for (int k = 1; 4 * k <= Kw; ++k) out[4 * k] += in[k] * amt * amt * 0.7f;
            break;
        case Gate:
        {
            // only the harmonics louder than the threshold (Amt: -72 .. 0 dB under the loudest) stay
            float mx = 0.0f; for (int k = 1; k <= Kw; ++k) mx = std::max (mx, std::abs (in[k]));
            const float th = mx * std::exp2 (-(1.0f - amt) * 12.0f);
            for (int k = 1; k <= Kw; ++k) out[k] = std::abs (in[k]) >= th ? in[k] : 0.0f;
            break;
        }
        case Spread:
        {
            // pushes the harmonics apart (Amt > 0.5) or squeezes them together (< 0.5) around the fundamental, keeping it
            const float e = std::exp2 ((amt - 0.5f) * 1.2f);
            out[1] = in[1];
            for (int k = 2; k <= Kw; ++k) if (in[k] != 0.0f) splat (out, Kw, 1.0f + std::pow ((float) (k - 1), e), in[k]);
            break;
        }
        default: for (int k = 1; k <= Kw; ++k) out[k] = in[k]; break;
    }
}
} // namespace spwarp

//------------------------------------------------------------------------------
// Per-voice dynamic spectral oscillator: re-synthesizes a band-limited cycle
// whenever the spectrum (or the allowed partial count) changes, with crossfade.
struct DynamicSpectralVoice
{
    std::vector<float> tab[2];
    int size[2] { 0, 0 };
    int cur = 0;
    int xfade = 0, xfadeLen = 64;
    int lastK = -1;
    SpectralShape lastShape;
    float lastMorph = -1.0f;
    const void* lastSrc = nullptr;
    unsigned int lastSourceRevision = 0;
    std::vector<float> amps, phs;
    std::vector<float> wa, wb, wph, wscr;      // spectral warp buffers
    float lastWarp[6] { -1, -1, -1, -1, -1, -1 };
    const void* lastMask = nullptr;
    const void* lastMap = nullptr;
    const void* lastMut = nullptr;          // v66 Custom Mutator table in use
    std::vector<std::complex<float>> mutScr; // v66 oversampled mutator analysis
    std::vector<std::complex<float>> scratch;
    double ph = 0;
    double frameProgress = 0;
    float prevSync = 0;
    int countdown = 0;

    void init (bool withMutator = true)
    {
        for (auto& t : tab) t.assign (16385, 0.0f);
        amps.assign ((size_t) kMaxPartials + 2, 0.0f);
        phs.assign ((size_t) kMaxPartials + 2, 0.0f);
        wa.assign ((size_t) kMaxPartials + 2, 0.0f); wb.assign ((size_t) kMaxPartials + 2, 0.0f);
        wph.assign ((size_t) kMaxPartials + 2, 0.0f); wscr.assign ((size_t) kMaxPartials * 2 + 8, 0.0f);
        scratch.assign (16384, {});
        if (withMutator) mutScr.assign (16384, {}); else { mutScr.clear(); mutScr.shrink_to_fit(); }   // v76: only modules with a Mutator need it
        size[0] = size[1] = 0; lastK = -1; lastSrc = nullptr;
    }

    // build a new table from (already shaped) amps/phs with K partials
    float lastGain = 1.0f;
    void synth (int K, float gain, float peakLimit = 0.0f)
    {
        const int n = std::min (16384, hq::tableSizeFor (K));       // >= 4 samples per partial
        const int nxt = cur ^ 1;
        FFT::get (n).synthHarmonics (amps.data(), phs.data(), K, tab[nxt].data(), scratch.data());
        if (peakLimit > 0.0f)
        {
            float peak = 0.0f;
            for (int i = 0; i < n; ++i) peak = std::max (peak, std::abs (tab[nxt][(size_t) i]));
            if (peak * gain > peakLimit) gain = peakLimit / peak;
        }
        for (int i = 0; i < n; ++i) tab[nxt][(size_t) i] *= gain;
        lastGain = gain;                                             // v29.16: for the per-partial detune engine
        tab[nxt][(size_t) n] = tab[nxt][0];
        size[nxt] = n;
        if (size[cur] == 0) { cur = nxt; xfade = 0; }
        else { cur = nxt; xfade = xfadeLen; }
    }

    inline float readTab (int t, double phase) const noexcept
    {
        const int n = size[t];
        if (n == 0) return 0.0f;
        return hq::readPeriodic (tab[t].data(), n, phase);
    }
    inline float read (double phase) noexcept
    {
        const float a = readTab (cur, phase);
        if (xfade <= 0) return a;
        const float b = readTab (cur ^ 1, phase);
        const float t = (float) xfade / (float) xfadeLen;
        --xfade;
        return a + (b - a) * t;
    }
};

// shared built-in wavetables (built once, read-only afterwards)
const std::vector<std::shared_ptr<WaveBank>>& builtinWaveBanks();
std::vector<std::string> builtinWaveBankNames();

} // namespace sg
