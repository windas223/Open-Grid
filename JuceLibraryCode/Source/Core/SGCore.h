// =============================================================================
//  Spectra Grid - core utilities (JUCE-independent, C++20)
// =============================================================================
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
 #define SG_X86 1
 #include <immintrin.h>
#else
 #define SG_X86 0
#endif
// v21: ARM64 (Windows on ARM, Apple silicon, Linux aarch64)
#if (defined(__aarch64__) || defined(_M_ARM64)) && ! SG_X86     // ARM64EC keeps the x86 (emulated SSE) path
 #define SG_ARM64 1
 #if defined(_MSC_VER)
  #include <intrin.h>
 #endif
#else
 #define SG_ARM64 0
#endif

namespace sg
{
constexpr int   kMaxVoices = 128;   // engine polyphony limit (the patch sets how many are used)
constexpr int   kMaxBlock  = 64;     // maximum internal (sub)block size
constexpr int   kNumMacros = 1024;   // host-automatable macros (v17: 64, v19: 1024 - each drives any number of targets; old patches keep theirs)
constexpr float kPi        = 3.14159265358979323846f;
constexpr double kPiD       = 3.14159265358979323846;   // double precision pi (M_PI is not standard C++ / MSVC)
constexpr float kTwoPi     = 6.28318530717958647692f;

//------------------------------------------------------------------------------
// NaN-safe: a NaN comes out as 'lo' (a NaN used to pass through and become a wild table index -> crash)
inline float clampf (float x, float lo, float hi) noexcept { return x > lo ? (x < hi ? x : hi) : lo; }
inline float safeSignal (float value, float limit = 1.0e6f) noexcept
{
    return std::abs (value) <= std::numeric_limits<float>::max() ? clampf (value, -limit, limit) : 0.0f;
}
inline float lerpf (float a, float b, float t) noexcept   { return a + (b - a) * t; }
inline float pitchToFreq (float p) noexcept { return 440.0f * std::exp2 ((clampf (std::isfinite (p) ? p : 69.0f, -300.0f, 300.0f) - 69.0f) * (1.0f / 12.0f)); }
inline float freqToPitch (float f) noexcept { return 69.0f + 12.0f * std::log2 (std::max (f, 1.0e-6f) / 440.0f); }
inline float dbToGain (float db) noexcept   { return db <= -120.0f ? 0.0f : std::pow (10.0f, db * 0.05f); }
inline float gainToDb (float g) noexcept    { return g <= 1.0e-6f ? -120.0f : 20.0f * std::log10 (g); }

inline float fastTanh (float x) noexcept
{
    x = clampf (x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Input drive for filters and EQs. Build once per block to avoid per-sample pow();
// the zero setting is exact pass-through and higher settings add soft saturation.
struct FilterDrive
{
    explicit FilterDrive (float driveDb = 0.0f) noexcept
        : gain (driveDb <= 0.001f ? 1.0f : dbToGain (driveDb)), norm (driveDb <= 0.001f ? 1.0f : fastTanh (gain)) {}
    float apply (float x) const noexcept { return gain == 1.0f ? x : fastTanh (x * gain) / std::max (1.0e-6f, norm); }
    float gain = 1.0f, norm = 1.0f;
};
inline FilterDrive filterDrive (float driveDb) noexcept { return FilterDrive (driveDb); }

// Pade tan approximation, accurate for 0..1.55 rad (used for filter warping)
inline float fastTan (float x) noexcept
{
    const float x2 = x * x;
    return x * (135135.0f - x2 * (17325.0f - x2 * (378.0f - x2)))
           / (135135.0f - x2 * (62370.0f - x2 * (3150.0f - 28.0f * x2)));
}

inline float wrap01 (float x) noexcept { return x - std::floor (x); }

inline float polyBlep (float t, float dt) noexcept
{
    if (t < dt)       { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

//------------------------------------------------------------------------------
struct Rng
{
    uint32_t s = 0x12345678u;
    Rng() = default;
    explicit Rng (uint32_t seed) : s (seed ? seed : 1u) {}
    inline uint32_t nextU() noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    inline float next01() noexcept   { return (nextU() >> 8) * (1.0f / 16777216.0f); }
    inline float nextBi() noexcept   { return next01() * 2.0f - 1.0f; }
};

//------------------------------------------------------------------------------
// Flush-to-zero / denormals-are-zero guard (per thread)
struct DenormalGuard
{
#if SG_X86
    unsigned int old;
    DenormalGuard() noexcept : old (_mm_getcsr()) { _mm_setcsr (old | 0x8040); }
    ~DenormalGuard() noexcept { _mm_setcsr (old); }
#elif SG_ARM64
    // FPCR bit 24 (FZ): flush denormal inputs / results of floating-point maths to zero
    uint64_t old;
    DenormalGuard() noexcept : old (read()) { write (old | (uint64_t (1) << 24)); }
    ~DenormalGuard() noexcept { write (old); }
    static uint64_t read() noexcept
    {
       #if defined(_MSC_VER)
        return (uint64_t) _ReadStatusReg (ARM64_FPCR);
       #else
        uint64_t v; __asm__ __volatile__ ("mrs %0, fpcr" : "=r" (v)); return v;
       #endif
    }
    static void write (uint64_t v) noexcept
    {
       #if defined(_MSC_VER)
        _WriteStatusReg (ARM64_FPCR, (__int64) v);
       #else
        __asm__ __volatile__ ("msr fpcr, %0" : : "r" (v));
       #endif
    }
#else
    DenormalGuard() noexcept {}
#endif
};

inline void cpuPause() noexcept
{
#if SG_X86
    _mm_pause();
#elif SG_ARM64 && defined(_MSC_VER)
    __yield();
#elif SG_ARM64
    __asm__ __volatile__ ("yield");
#else
    std::atomic_signal_fence (std::memory_order_seq_cst);
#endif
}

//------------------------------------------------------------------------------
// Single producer / single consumer bounded queue
template <typename T, size_t N>
class SpscQueue
{
public:
    bool canPush() const noexcept
    {
        return (head.load (std::memory_order_relaxed) + 1) % N != tail.load (std::memory_order_acquire);
    }

    bool push (const T& v) noexcept
    {
        const size_t h = head.load (std::memory_order_relaxed);
        const size_t n = (h + 1) % N;
        if (n == tail.load (std::memory_order_acquire)) return false;
        buf[h] = v;
        head.store (n, std::memory_order_release);
        return true;
    }
    bool pop (T& v) noexcept
    {
        const size_t t = tail.load (std::memory_order_relaxed);
        if (t == head.load (std::memory_order_acquire)) return false;
        v = buf[t];
        tail.store ((t + 1) % N, std::memory_order_release);
        return true;
    }
private:
    std::array<T, N> buf {};
    std::atomic<size_t> head { 0 }, tail { 0 };
};

//------------------------------------------------------------------------------
// Lock-free float ring for scopes (audio thread writes, UI reads)
class FloatRing
{
public:
    explicit FloatRing (size_t sizePow2 = 1 << 15) : data (sizePow2), mask (sizePow2 - 1) { for(auto& x : data) x.store(0.0f, std::memory_order_relaxed); }
    void write (const float* x, int n) noexcept
    {
        size_t w = wpos.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i) data[(w + (size_t) i) & mask].store(x[i], std::memory_order_relaxed);
        wpos.store (w + (size_t) n, std::memory_order_release);
    }
    // copy the latest n samples into dst
    void readLatest (float* dst, int n) const noexcept
    {
        const size_t w = wpos.load (std::memory_order_acquire);
        for (int i = 0; i < n; ++i) dst[i] = data[(w - (size_t) n + (size_t) i) & mask].load(std::memory_order_relaxed);
    }
    size_t size() const noexcept { return data.size(); }
    size_t sequence() const noexcept { return wpos.load(std::memory_order_acquire); }
private:
    std::vector<std::atomic<float>> data;
    size_t mask;
    std::atomic<size_t> wpos { 0 };
};

//------------------------------------------------------------------------------
// Real-time safe object hand-over: UI thread publishes, audio thread acquires.
// Retired objects are freed on the UI thread via collect().
template <typename T>
class RTObject
{
public:
    RTObject() = default;
    ~RTObject() { delete current; delete pending.exchange (nullptr); collect(); }

    // UI thread
    void publish (std::unique_ptr<T> p)
    {
        T* old = pending.exchange (p.release(), std::memory_order_acq_rel);
        delete old;   // never picked up by audio thread -> safe
        collect();
    }
    void collect()
    {
        T* r = nullptr;
        while (retired.pop (r)) delete r;
    }
    // audio thread (single thread only!)
    T* acquire() noexcept
    {
        // Most blocks have no update. Leave an update pending if the UI has
        // fallen behind on reclamation instead of losing ownership of current.
        if (pending.load (std::memory_order_relaxed) == nullptr
            || (current != nullptr && !retired.canPush())) return current;
        if (T* p = pending.exchange (nullptr, std::memory_order_acq_rel))
        {
            if (current != nullptr) retired.push (current);   // only this producer advances head
            current = p;
        }
        return current;
    }
    T* peekAudio() const noexcept { return current; }
private:
    T* current = nullptr;
    std::atomic<T*> pending { nullptr };
    SpscQueue<T*, 128> retired;
};

//------------------------------------------------------------------------------
// Radix-2 complex FFT
class FFT
{
public:
    explicit FFT (int size) : n (size)
    {
        logN = 0; while ((1 << logN) < n) ++logN;
        rev.resize ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < logN; ++b) if (i & (1 << b)) r |= 1 << (logN - 1 - b);
            rev[(size_t) i] = r;
        }
        tw.resize ((size_t) n / 2);
        for (int i = 0; i < n / 2; ++i)
            tw[(size_t) i] = std::polar (1.0f, -kTwoPi * (float) i / (float) n);
    }
    int size() const noexcept { return n; }

    void perform (std::complex<float>* d, bool inverse) const noexcept
    {
        for (int i = 0; i < n; ++i) if (i < rev[(size_t) i]) std::swap (d[i], d[rev[(size_t) i]]);
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len >> 1, step = n / len;
            for (int i = 0; i < n; i += len)
                for (int j = 0; j < half; ++j)
                {
                    std::complex<float> w = tw[(size_t) (j * step)];
                    if (inverse) w = std::conj (w);
                    const std::complex<float> u = d[i + j], v = d[i + j + half] * w;
                    d[i + j] = u + v;
                    d[i + j + half] = u - v;
                }
        }
    }

    // build real time-domain signal (length n) from harmonic amplitudes/phases (sine phase)
    // amps[k], phases[k] for k = 1..numPartials (index 0 unused); numPartials < n/2
    void synthHarmonics (const float* amps, const float* phases, int numPartials,
                         float* out, std::complex<float>* scratch) const noexcept
    {
        std::fill (scratch, scratch + n, std::complex<float> (0.0f, 0.0f));
        const int maxK = std::min (numPartials, n / 2 - 1);
        for (int k = 1; k <= maxK; ++k)
        {
            const float a = amps[k];
            if (a == 0.0f) continue;
            const float ph = (phases != nullptr ? phases[k] : 0.0f) - kPi * 0.5f;
            const std::complex<float> c = std::polar (a * 0.5f, ph);
            scratch[k] = c;
            scratch[n - k] = std::conj (c);
        }
        perform (scratch, true);
        for (int i = 0; i < n; ++i) out[i] = scratch[i].real();
    }

    // shared FFTs of power-of-two sizes (thread-safe after first call; call once from UI thread at startup)
    static const FFT& get (int size)
    {
        static const std::array<std::unique_ptr<FFT>, 15> ffts = []
        {
            std::array<std::unique_ptr<FFT>, 15> a;
            for (int i = 0; i < 15; ++i) a[(size_t) i] = std::make_unique<FFT> (1 << i);
            return a;
        }();
        int l = 0; while ((1 << l) < size) ++l;
        return *ffts[(size_t) std::min (l, 14)];
    }

private:
    int n, logN;
    std::vector<int> rev;
    std::vector<std::complex<float>> tw;
};

//------------------------------------------------------------------------------
// Half-band 2x up / down stage: Kaiser-windowed (beta 12.3, ~-120 dB stopband) polyphase FIR, zero taps skipped,
// ring buffers written twice so every read is contiguous. M = number of non-centre taps per side / 2 (length 4M - 1).
template <int M>
class HalfbandStage
{
public:
    static constexpr int kTaps = 4 * M - 1, kC = 2 * M - 1, kNE = 2 * M;
    HalfbandStage() { reset(); }
    void reset() noexcept { std::fill (std::begin (xh), std::end (xh), 0.0f); std::fill (std::begin (vh), std::end (vh), 0.0f); xp = 0; vp = 0; }
    // one input sample -> two output samples at twice the rate
    inline void up (float x, float& y0, float& y1) noexcept
    {
        xp = (xp == 0 ? kNE : xp) - 1;
        xh[xp] = x; xh[xp + kNE] = x;
        const float* h = xh + xp;          // h[0] = newest
        const auto& c = coeffs();
        float a = 0; for (int j = 0; j < kNE; ++j) a += c.he[j] * h[j];
        y0 = 2.0f * a;
        y1 = 2.0f * c.hc * h[(kC - 1) / 2];
    }
    // two input samples at the high rate (o0 earlier, o1 later) -> one output sample
    inline float down (float o0, float o1) noexcept
    {
        vp = (vp < 2 ? vp + kV : vp) - 2;
        vh[vp + 1] = o0; vh[vp] = o1; vh[vp + 1 + kV] = o0; vh[vp + kV] = o1;
        const float* v = vh + vp;          // v[0] = newest
        const auto& c = coeffs();
        float z = c.hc * v[kC];
        for (int j = 0; j < kNE; ++j) z += c.he[j] * v[2 * j];
        return z;
    }
    static constexpr int latencyHigh() { return kC; }     // per direction, in high-rate samples
private:
    static constexpr int kV = kTaps + 1;
    struct C { float he[kNE] {}; float hc = 0.5f; };
    static const C& coeffs()
    {
        static const C c = []
        {
            C r; double h[kTaps]; double sum = 0;
            const double beta = 12.3;
            auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 300; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-21 * s) break; } return s; };
            for (int i = 0; i < kTaps; ++i)
            {
                const int k = i - kC;
                const double sinc = k == 0 ? 0.5 : std::sin (kPiD * 0.5 * k) / (kPiD * k);
                const double rr = (double) k / (double) kC;
                const double w = i0 (beta * std::sqrt (std::max (0.0, 1.0 - rr * rr))) / i0 (beta);
                h[i] = sinc * w; sum += h[i];
            }
            for (int j = 0; j < kNE; ++j) r.he[j] = (float) (h[2 * j] / sum);
            r.hc = (float) (h[kC] / sum);
            return r;
        }();
        return c;
    }
    float xh[2 * kNE] {}, vh[2 * kV] {};
    int xp = 0, vp = 0;
};

//------------------------------------------------------------------------------
// 2x oversampler (v16.3: 159-tap half-band, ~-120 dB; was a 31-tap Blackman, ~-75 dB). Latency 79 samples.
// fn is called on the 2 oversampled samples, the decimated result is returned. Mix dry/wet inside fn to keep them aligned.
class Oversampler2x
{
public:
    void reset() noexcept { st.reset(); }
    template <typename Fn>
    inline float process (float x, Fn&& fn) noexcept
    {
        float a, b; st.up (x, a, b);
        const float oa = fn (a), ob = fn (b);
        return st.down (oa, ob);
    }
    static constexpr int latency() { return HalfbandStage<40>::latencyHigh(); }
private:
    HalfbandStage<40> st;
};

// 8x oversampler: three half-band stages (159 / 31 / 23 taps). For hard nonlinearities ("Ultra 8x" quality).
class Oversampler8x
{
public:
    void reset() noexcept { s1.reset(); s1d.reset(); s2u.reset(); s2d.reset(); s3u.reset(); s3d.reset(); }
    template <typename Fn>
    inline float process (float x, Fn&& fn) noexcept
    {
        float a[2], b[4], c[8];
        s1.up (x, a[0], a[1]);
        s2u.up (a[0], b[0], b[1]); s2u.up (a[1], b[2], b[3]);
        for (int k = 0; k < 4; ++k) s3u.up (b[k], c[2 * k], c[2 * k + 1]);
        for (int k = 0; k < 8; ++k) c[k] = fn (c[k]);
        for (int k = 0; k < 4; ++k) b[k] = s3d.down (c[2 * k], c[2 * k + 1]);
        a[0] = s2d.down (b[0], b[1]); a[1] = s2d.down (b[2], b[3]);
        return s1d.down (a[0], a[1]);
    }
private:
    // separate up / down instances per stage (each keeps its own history)
    HalfbandStage<40> s1, s1d;
    HalfbandStage<8> s2u, s2d;
    HalfbandStage<6> s3u, s3d;
};

//------------------------------------------------------------------------------
// Simple fractional delay line (power-of-two ring), cubic or linear interpolation.
// v16.3: the read position is computed in double (a float position resolves only ~1/128 sample once the write index
// is large, which jittered the fraction every sample = random delay modulation, -90 dB sidebands in reverbs / combs).
// T = double for recirculating tanks (float state there builds a rounding-noise floor).
template <typename T>
class DelayLineT
{
public:
    void resize (int maxSamples)
    {
        int s = 1; while (s < maxSamples + 4) s <<= 1;
        buf.assign ((size_t) s, T (0)); mask = s - 1; w = 0;
    }
    void clear() { std::fill (buf.begin(), buf.end(), T (0)); }
    inline void push (T x) noexcept { buf[(size_t) w] = x; w = (w + 1) & mask; }
    // delay in samples (>= 1)
    inline T readCubic (double d) const noexcept
    {
        d = std::max (d, 1.0);
        const double dl = std::floor (d);
        const T f = (T) (1.0 - (d - dl));                 // fraction between the two neighbours
        const int i = w - (int) dl - 1;                   // the older neighbour
        const T y0 = buf[(size_t) ((i - 1) & mask)], y1 = buf[(size_t) (i & mask)],
                y2 = buf[(size_t) ((i + 1) & mask)], y3 = buf[(size_t) ((i + 2) & mask)];
        if (f >= T (1)) return y2;
        const T c0 = y1, c1 = T (0.5) * (y2 - y0), c2 = y0 - T (2.5) * y1 + T (2) * y2 - T (0.5) * y3,
                c3 = T (0.5) * (y3 - y0) + T (1.5) * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + c0;
    }
    inline T readLinear (double d) const noexcept
    {
        d = std::max (d, 1.0);
        const double dl = std::floor (d);
        const T f = (T) (1.0 - (d - dl));
        const int i = w - (int) dl - 1;
        return buf[(size_t) (i & mask)] * (T (1) - f) + buf[(size_t) ((i + 1) & mask)] * f;
    }
    inline T readInt (int d) const noexcept { return buf[(size_t) ((w - d) & mask)]; }
    int capacity() const noexcept { return mask + 1; }
private:
    std::vector<T> buf { T (0), T (0), T (0), T (0) };
    int mask = 3, w = 0;
};
using DelayLine = DelayLineT<float>;
using DelayLineD = DelayLineT<double>;

} // namespace sg
