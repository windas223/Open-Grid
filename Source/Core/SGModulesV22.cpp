// =============================================================================
//  Open Grid - v22 modules (original implementations)
//    Shape Filter : 16-shape morphing waveshaper table + 10-type filter table (pre / post / both),
//                   oversampling Auto / Off / 2x / 4x / 8x (Auto picks the factor from shape and drive)
//    Reverser     : reverse delay in chunks (free or tempo synced), gated rewind, tape backspin
//    AM / RM      : amplitude <-> ring modulation morph and single-sideband frequency shift,
//                   internal carrier (sine / triangle / saw / square, key tracked) or external carrier
//    Stutter      : tempo-synced beat repeat (gate / random / always): pitch, shrink, reverse, decay, gate
//    Mangler      : per-step random glitch engine (stutter, reverse, crush, tape stop, pitch, dropout,
//                   filter sweep, ring mod); seeded = the same pattern at the same song position
// =============================================================================
#include "SGEngine.h"
#include "SGAnalogShapers.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <chrono>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

inline float lerpf (float a, float b, float t) noexcept { return a + (b - a) * t; }
inline uint32_t hash32 (uint32_t a) noexcept { a ^= a >> 16; a *= 0x7feb352dU; a ^= a >> 15; a *= 0x846ca68bU; a ^= a >> 16; return a; }
inline uint32_t mix3 (uint32_t a, uint32_t b, uint32_t c) noexcept { return hash32 (hash32 (a * 0x9E3779B1U + 0x632BE5ABU) ^ hash32 (b * 0x85EBCA77U + c * 0xC2B2AE3DU)); }
inline float u01 (uint32_t h) noexcept { return (float) (h >> 8) * (1.0f / 16777216.0f); }
inline uint32_t timeSalt() noexcept { return (uint32_t) std::chrono::steady_clock::now().time_since_epoch().count(); }

// passes the input through when a voice slot is missing (should not happen: slots are reserved at compile time)
inline void passThrough (const Ctx& c, const float* const* in, float* const* out) noexcept
{
    for (int ch = 0; ch < 2; ++ch) std::copy (SG_IN (0, ch), SG_IN (0, ch) + c.n, SG_OUT (0, ch));
}

//==============================================================================
// Tempo: beat position of sample i (host song position while playing, a free-running clock when stopped)
struct Clock
{
    double freeBeat = 0;
    static double bps (const Ctx& c) noexcept { return std::max (1.0, c.gi ? c.gi->bpm : 120.0) / 60.0; }
    static bool playing (const Ctx& c) noexcept { return c.gi != nullptr && c.gi->playing; }
    double at (const Ctx& c, int i) const noexcept { return playing (c) ? c.gi->ppq + bps (c) * (double) i / c.sr : freeBeat; }
    void tick (const Ctx& c) noexcept { freeBeat += bps (c) / c.sr; }
};

// steps of a fixed number of beats: aligned to the song while playing, counted in samples when stopped
struct StepGrid
{
    int64_t freeStep = 0; double left = 0;
    int64_t index (const Ctx& c, const Clock& clk, int i, double beats) noexcept
    {
        if (Clock::playing (c)) return (int64_t) std::floor (clk.at (c, i) / beats + 1e-9);
        if (left <= 0) { left += beats / Clock::bps (c) * c.sr; ++freeStep; if (left <= 0) left = 1; }
        left -= 1;
        return freeStep;
    }
};

//==============================================================================
// Stereo recorder: power-of-two ring indexed by the absolute sample count; reads never touch unwritten samples
struct Rec
{
    std::vector<float> b[2];
    int64_t w = 0, mask = 0;
    int64_t size() const noexcept { return mask + 1; }
    void allocate (float sr, float seconds)
    {
        int64_t want = 1 << 15;
        const int64_t need = (int64_t) ((double) sr * seconds);
        while (want < need && want < (int64_t (1) << 21)) want <<= 1;
        b[0].assign ((size_t) want, 0.0f); b[1].assign ((size_t) want, 0.0f); mask = want - 1; w = 0;
    }
    void write (float l, float r) noexcept { b[0][(size_t) (w & mask)] = l; b[1][(size_t) (w & mask)] = r; ++w; }
    float at (int ch, int64_t k) const noexcept { return b[ch][(size_t) (k & mask)]; }
    float read (int ch, double pos) const noexcept
    {
        const double last = (double) (w - 1), oldest = (double) (w - size() + 4);
        pos = std::clamp (pos, oldest, last);
        const double fl = std::floor (pos);
        const int64_t i = (int64_t) fl;
        const float f = (float) (pos - fl);
        const float x0 = at (ch, i);
        if (f <= 0.0f) return x0;
        const float x1 = at (ch, i + 1);
        if (i + 2 > w - 1) return x0 + (x1 - x0) * f;
        const float xm = at (ch, i - 1), x2 = at (ch, i + 2);
        const float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
        return ((c3 * f + c2) * f + c1) * f + x0;
    }
};

//==============================================================================
// Oversampling lanes. Lane 0 = 1x, 1 = 2x, 2 = 4x, 3 = 8x (half-band chains 159 / 31 / 23 taps, ~-120 dB).
// The chains delay 78.5 / 85.75 / 88.375 base samples; a few samples of delay at the high rate (kHiPad) make
// that whole numbers, so every lane can be delayed to one exact common latency: Auto changes the factor while
// playing (crossfade, no latency jump) and the dry signal stays sample-aligned with the wet one for Mix.
constexpr float kLaneLat[4] = { 0.0f, 79.0f, 86.0f, 89.0f };        // base-rate samples, up + down + pad
constexpr int   kHiPad[4]   = { 0, 1, 1, 5 };                         // high-rate samples

template <int NIn>
struct OsLane
{
    HalfbandStage<40> u1[NIn]; HalfbandStage<8> u2[NIn]; HalfbandStage<6> u3[NIn];
    HalfbandStage<40> d1; HalfbandStage<8> d2; HalfbandStage<6> d3;
    float dly[128] {}; int dw = 0, extra = 0;
    float hpad[8] {}; int hw = 0;
    void reset() noexcept
    {
        for (int k = 0; k < NIn; ++k) { u1[k].reset(); u2[k].reset(); u3[k].reset(); }
        d1.reset(); d2.reset(); d3.reset();
        std::fill (std::begin (dly), std::end (dly), 0.0f); dw = 0;
        std::fill (std::begin (hpad), std::end (hpad), 0.0f); hw = 0;
    }
    template <class Fn>
    float run (int lane, const float* x, Fn&& fn) noexcept
    {
        float y;
        if (lane == 0) y = fn (x, 0);
        else
        {
            float a[NIn][8];
            for (int k = 0; k < NIn; ++k)
            {
                float s2[2]; u1[k].up (x[k], s2[0], s2[1]);
                if (lane == 1) { a[k][0] = s2[0]; a[k][1] = s2[1]; continue; }
                float s4[4]; u2[k].up (s2[0], s4[0], s4[1]); u2[k].up (s2[1], s4[2], s4[3]);
                if (lane == 2) { for (int j = 0; j < 4; ++j) a[k][j] = s4[j]; continue; }
                for (int j = 0; j < 4; ++j) u3[k].up (s4[j], a[k][2 * j], a[k][2 * j + 1]);
            }
            const int m = 1 << lane;
            float o[8], t[NIn];
            for (int s = 0; s < m; ++s)
            {
                for (int k = 0; k < NIn; ++k) t[k] = a[k][s];
                hpad[hw] = fn (t, s);
                o[s] = hpad[(hw - kHiPad[lane]) & 7];
                hw = (hw + 1) & 7;
            }
            if (lane == 3) for (int j = 0; j < 4; ++j) o[j] = d3.down (o[2 * j], o[2 * j + 1]);
            if (lane >= 2) { o[0] = d2.down (o[0], o[1]); o[1] = d2.down (o[2], o[3]); }
            y = d1.down (o[0], o[1]);
        }
        if (extra <= 0) return y;
        dly[dw] = y;
        const float r = dly[(dw - extra) & 127];
        dw = (dw + 1) & 127;
        return r;
    }
};

// V29.36: the lanes of the Shape Filter. Same latencies; the shapes run with second-order ADAA (one high-rate sample taken from
// the padding) and the last filter undoes the droop of that kernel
struct ShapeLane
{
    shp::FirLane os; float dly[128] {}; int dw = 0, extra = 0;
    void reset() noexcept { os.reset(); std::fill (std::begin (dly), std::end (dly), 0.0f); dw = 0; }
    template <class Fn> float run (int lane, const float* x, Fn&& fn) noexcept
    {
        const float y = lane == 0 ? fn (x, 0) : os.run<true> (lane, *x, [&] (double u, int s) noexcept { const float t = (float) u; return fn (&t, s); });
        if (extra <= 0) return y;
        dly[dw] = y;
        const float r = dly[(dw - extra) & 127];
        dw = (dw + 1) & 127;
        return r;
    }
};

template <int NIn, class Lane = OsLane<NIn>>
struct AutoOs
{
    Lane lane[4];
    int cur = -1, prev = -1, wait = 0, xf = 0, dryD = 0, drw = 0;
    float dryBuf[128] {};
    static constexpr int kWait = 100, kFade = 256;          // kWait > the common latency: a fresh lane is valid by then
    void configure (float alignLat) noexcept
    {
        for (int f = 0; f < 4; ++f) { lane[f].reset(); lane[f].extra = std::max (0, (int) std::lround (alignLat - kLaneLat[f])); }
        dryD = (int) std::lround (alignLat);
        std::fill (std::begin (dryBuf), std::end (dryBuf), 0.0f);
        cur = prev = -1; wait = xf = 0; drw = 0;
    }
    // fn (const float* in, int lane, int subSample) -> float; onSwitch (fromLane, toLane) copies the caller's lane state
    template <class Fn, class Sw>
    float process (const float* x, int want, Fn&& fn, Sw&& onSwitch) noexcept
    {
        if (cur < 0) cur = want;
        else if (want != cur && prev < 0) { prev = cur; cur = want; lane[cur].reset(); onSwitch (prev, cur); wait = kWait; xf = 0; }
        const int c0 = cur;
        float y = lane[c0].run (c0, x, [&] (const float* in, int s) { return fn (in, c0, s); });
        if (prev >= 0)
        {
            const int p0 = prev;
            const float yp = lane[p0].run (p0, x, [&] (const float* in, int s) { return fn (in, p0, s); });
            if (wait > 0) { --wait; y = yp; }
            else
            {
                const float g = (float) ++xf / (float) kFade;
                y = yp + (y - yp) * g;
                if (xf >= kFade) prev = -1;
            }
        }
        return y;
    }
    float dry (float x) noexcept
    {
        dryBuf[drw] = x;
        const float r = dryBuf[(drw - dryD) & 127];
        drw = (drw + 1) & 127;
        return r;
    }
};

// Auto factor with hysteresis: up after 10 ms, down after 300 ms (no flapping while a knob moves)
struct LaneChooser
{
    int lane = 0, pendWant = -1, pend = 0; bool first = true;
    int update (int want, int n, float sr) noexcept
    {
        if (first) { first = false; lane = want; return lane; }
        if (want == lane) { pendWant = -1; pend = 0; return lane; }
        if (want != pendWant) { pendWant = want; pend = 0; }
        pend += n;
        if (pend >= (int) ((want > lane ? 0.01f : 0.3f) * sr)) { lane = want; pendWant = -1; pend = 0; }
        return lane;
    }
};

//==============================================================================
// TPT state-variable filter (Zavalishin / Simper): stable under fast modulation
struct SvfCo { float a1 = 1, a2 = 0, a3 = 0, k = 2; };
inline SvfCo svfCo (float fc, float k, float fs) noexcept
{
    const float g = std::tan (kPi * std::clamp (fc, 10.0f, fs * 0.45f) / fs);
    SvfCo c; c.k = k; c.a1 = 1.0f / (1.0f + g * (g + k)); c.a2 = g * c.a1; c.a3 = g * c.a2;
    return c;
}
inline float svfTick (const SvfCo& c, float* s, float v0, float& bp, float& hp) noexcept
{
    const float v3 = v0 - s[1];
    const float v1 = c.a1 * s[0] + c.a2 * v3;
    const float v2 = s[1] + c.a2 * s[0] + c.a3 * v3;
    s[0] = 2.0f * v1 - s[0]; s[1] = 2.0f * v2 - s[1];
    bp = v1; hp = v0 - c.k * v1 - v2;
    return v2;
}

//==============================================================================
// SHAPE FILTER
// shape table: every entry maps x -> y with f(0) = 0; Character changes each shape (asymmetry, knee, fold width, bits...)
const char* const kShapeNames[16] = { "Soft", "Tube", "Hard Clip", "Diode", "Foldback", "Sine Fold", "Cheby 3", "Cheby 5",
                                      "Full Rectify", "Half Rectify", "Bit Crush", "Wrap", "Tape", "Fuzz", "Stairs", "Chaos" };
// how much aliasing each shape makes (0..1) - drives the Auto oversampling choice
const float kShapeHarsh[16] = { 0.35f, 0.4f, 0.9f, 0.55f, 1.0f, 1.0f, 0.75f, 0.9f, 0.8f, 0.8f, 1.0f, 1.0f, 0.3f, 0.85f, 1.0f, 1.0f };

inline float shape1 (int k, float x, float ch) noexcept
{
    switch (k)
    {
        case 0:  return std::tanh (x);
        case 1:  { const float a = 1.0f + 2.0f * ch; return x >= 0.0f ? std::tanh (x) : std::tanh (x * a) / (1.0f + ch); }
        case 2:  { const float ax = std::abs (x); if (ax > 8.0f) return x > 0.0f ? 1.0f : -1.0f;
                   const float pw = 2.0f + (1.0f - ch) * 18.0f; return x / std::pow (1.0f + std::pow (ax, pw), 1.0f / pw); }
        case 3:  return x >= 0.0f ? 1.0f - std::exp (-std::min (x, 30.0f)) : -(1.0f - std::exp (std::max (x, -30.0f))) * (1.0f - 0.7f * ch);
        case 4:  { const float t = 1.0f - 0.5f * ch; float u = (x / t + 1.0f) * 0.25f; u -= std::floor (u); return t * (1.0f - 4.0f * std::abs (u - 0.5f)); }
        case 5:  return std::sin (x * (1.5707963f + ch * 3.0f));
        case 6:  { const float c = std::tanh (x), t3 = c * (4.0f * c * c - 3.0f); return c + (t3 - c) * (0.5f + 0.5f * ch); }
        case 7:  { const float c = std::tanh (x), c2 = c * c, t5 = c * (16.0f * c2 * c2 - 20.0f * c2 + 5.0f); return c + (t5 - c) * (0.5f + 0.5f * ch); }
        case 8:  return std::tanh (x + (std::abs (x) - x) * (0.5f + 0.5f * ch));
        case 9:  return std::tanh (x > 0.0f ? x : x * 0.5f * (1.0f - ch));
        case 10: { const float lv = std::exp2 (1.0f + (1.0f - ch) * 11.0f); return std::round (std::tanh (x) * lv) / lv; }
        case 11: { const float t = 1.0f - 0.5f * ch; float u = (x + t) / (2.0f * t); u -= std::floor (u); return (2.0f * u - 1.0f) * t; }
        case 12: { const float y = x / std::sqrt (1.0f + x * x); return y + ch * 0.2f * y * y; }
        case 13: { const float y = std::pow (1.0f - std::exp (-3.0f * std::min (std::abs (x), 30.0f)), 1.0f - 0.8f * ch); return x >= 0.0f ? y : -y; }
        case 14: { const float st = 2.0f + std::round (ch * 10.0f), u = std::tanh (x) * st, fl = std::floor (u);
                   return (fl + 0.5f + 0.5f * std::tanh ((u - fl - 0.5f) * 12.0f)) / st; }
        default: return std::sin (x * 2.3f + (1.0f + 4.0f * ch) * std::sin (x * 5.1f)) * std::tanh (std::abs (x) * 4.0f);
    }
}
inline float shapeMorph (float pos, float x, float ch) noexcept
{
    pos = std::clamp (pos, 0.0f, 15.0f);
    const int a = std::min ((int) pos, 15), b = std::min (a + 1, 15);
    const float f = pos - (float) a, ya = shape1 (a, x, ch);
    if (f < 1.0e-4f || a == b) return ya;
    return ya + (shape1 (b, x, ch) - ya) * f;
}

// Antiderivatives of the shapes. Most have a closed form on top of a few shared tables; shapes whose outline depends on Character in
// a complicated way are blended from neighbouring tables (a blend of exact integrals is again exact)
struct ShapeTables
{
    shp::CurveTable2 t1, t3, t5, root, root2, clip[17], fuzz[17], stairs[11];
    static const ShapeTables& get()
    {
        static const ShapeTables s = []
        {
            ShapeTables r;
            r.t1.build ([] (double x) { return std::tanh (x); });
            r.t3.build ([] (double x) { const double c = std::tanh (x); return c * c * c; });
            r.t5.build ([] (double x) { const double c = std::tanh (x); return c * c * c * c * c; });
            r.root.build ([] (double x) { return x / std::sqrt (1.0 + x * x); }, 16.0, 128, true);
            r.root2.build ([] (double x) { return x * x / (1.0 + x * x); }, 16.0, 128, true);
            for (int k = 0; k < 17; ++k)
            {
                const double ch = k / 16.0, pw = 2.0 + (1.0 - ch) * 18.0, e = 1.0 - 0.8 * ch;
                r.clip[k].build ([pw] (double x) { return std::abs (x) > 7.99 ? std::copysign (1.0, x) : x / std::pow (1.0 + std::pow (std::abs (x), pw), 1.0 / pw); }, 8.0);
                r.fuzz[k].build ([e] (double x) { return std::copysign (std::pow (1.0 - std::exp (-3.0 * std::abs (x)), e), x); }, 8.0);
            }
            for (int k = 0; k < 11; ++k)
            {
                const double st = 2.0 + k;
                r.stairs[k].build ([st] (double x) { const double u = std::tanh (x) * st, fl = std::floor (u); return (fl + 0.5 + 0.5 * std::tanh ((u - fl - 0.5) * 12.0)) / st; }, 8.0);
            }
            return r;
        }();
        return s;
    }
};
inline shp::Val sumOf (const shp::Val& a, double ga, const shp::Val& b, double gb) noexcept { return { a.f * ga + b.f * gb, a.F * ga + b.F * gb, a.G * ga + b.G * gb }; }
// g * curve (k x)
inline shp::Val scaled (const shp::Val& v, double g, double k) noexcept { return { v.f * g, v.F * g / k, v.G * g / (k * k) }; }
inline shp::Val tanhOf (const ShapeTables& t, double x, double k) noexcept
{
    if (std::abs (k) < 1.0e-4) return { k * x, 0.5 * k * x * x, k * x * x * x / 6.0 };
    return scaled (t.t1.at (k * x), 1.0, k);
}
inline bool hasIntegral (int k) noexcept { return k != 10 && k < 15; }        // Bit Crush and Chaos are averaged numerically
inline shp::Val shapeIntegral (const ShapeTables& t, int k, double x, double ch) noexcept
{
    auto family = [&] (const shp::CurveTable2* c) noexcept
    {
        const double p = ch * 16.0; const int i = std::clamp ((int) p, 0, 15);
        return sumOf (c[i].at (x), 1.0 - (p - i), c[i + 1].at (x), p - i);
    };
    switch (k)
    {
        case 0:  return t.t1.at (x);
        case 1:  return x >= 0.0 ? t.t1.at (x) : scaled (t.t1.at (x * (1.0 + 2.0 * ch)), 1.0 / (1.0 + ch), 1.0 + 2.0 * ch);
        case 2:  return family (t.clip);
        case 3:
        {
            const double y = std::abs (x), e = std::exp (-y), g = x >= 0.0 ? 1.0 : 1.0 - 0.7 * ch, s = x >= 0.0 ? g : -g;
            return { s * (1.0 - e), g * (y + e - 1.0), s * (0.5 * y * y - y + 1.0 - e) };
        }
        case 4:
        {
            const double w = 1.0 - 0.5 * ch, r = x / w; double y = (r + 1.0) * 0.25; y = 4.0 * (y - std::floor (y)) - 1.0;       // -1 .. 3
            if (y <= 1.0) return { w * y, w * w * (0.5 * y * y - 0.5), w * w * w * (y * y * y / 6.0 - 0.5 * y) };
            y -= 2.0;
            return { -w * y, w * w * (0.5 - 0.5 * y * y), w * w * w * (0.5 * y - y * y * y / 6.0) };
        }
        case 5:  { const double w = 1.5707963 + ch * 3.0, s = std::sin (x * w); return { s, -std::cos (x * w) / w, -s / (w * w) }; }
        case 6:  { const double m = 0.5 + 0.5 * ch; return sumOf (t.t1.at (x), 1.0 - 4.0 * m, t.t3.at (x), 4.0 * m); }
        case 7:  { const double m = 0.5 + 0.5 * ch; return sumOf (sumOf (t.t1.at (x), 1.0 + 4.0 * m, t.t3.at (x), -20.0 * m), 1.0, t.t5.at (x), 16.0 * m); }
        case 8:  return x >= 0.0 ? t.t1.at (x) : tanhOf (t, x, -ch);
        case 9:  return x >= 0.0 ? t.t1.at (x) : tanhOf (t, x, 0.5 * (1.0 - ch));
        case 11: { const double w = 1.0 - 0.5 * ch, y = x - 2.0 * w * std::floor ((x + w) / (2.0 * w)); return { y, 0.5 * y * y - w * w / 6.0, y * (y * y - w * w) / 6.0 }; }
        case 12: return sumOf (t.root.at (x), 1.0, t.root2.at (x), 0.2 * ch);
        case 13: return family (t.fuzz);
        default: return t.stairs[std::clamp ((int) std::lround (ch * 10.0), 0, 10)].at (x);
    }
}
// second-order ADAA of the morphing shape (see shp::Segment2)
struct ShapeSegment
{
    struct End { int k = -1; float ch = 0; shp::Val v; };
    End end[2]; double v = 0, rise = 0;
    double step (const ShapeTables& t, float pos, float ch, double v1) noexcept
    {
        v1 = std::clamp (v1, -2000.0, 2000.0);
        pos = std::clamp (pos, 0.0f, 15.0f);
        const int a = std::min ((int) pos, 15);
        const double f = pos - (float) a;
        double r = 0, d = 0;
        part (t, end[0], a, ch, v1, f < 1.0e-4 ? 1.0 : 1.0 - f, r, d);
        if (f >= 1.0e-4) part (t, end[1], a + 1, ch, v1, f, r, d); else end[1].k = -1;
        const double y = rise + d;
        rise = r; v = v1;
        return y;
    }
private:
    void part (const ShapeTables& t, End& e, int k, float ch, double v1, double g, double& r, double& d) const noexcept
    {
        const double len = v1 - v, mid = 0.5 * (v + v1);
        double ri, fa;
        if (hasIntegral (k))
        {
            const shp::Val p = e.k == k && e.ch == ch ? e.v : shapeIntegral (t, k, v, ch), q = shapeIntegral (t, k, v1, ch);
            if (std::abs (len) > 1.0e-3 + 2.0e-4 * std::abs (v1)) { const double i = 1.0 / len, m = (q.G - p.G) * i; ri = (q.F - m) * i; fa = (m - p.F) * i; }
            else { const double m = shapeIntegral (t, k, mid, ch).f / 3.0; ri = m + q.f / 6.0; fa = m + p.f / 6.0; }
            e.k = k; e.ch = ch; e.v = q;
        }
        else
        {
            e.k = -1; ri = fa = 0.0;
            for (int j = 0; j < 4; ++j) { const double at = (j + 0.5) * 0.25, y = 0.25 * shape1 (k, (float) (v + at * len), ch); ri += at * y; fa += (1.0 - at) * y; }
        }
        r += g * ri; d += g * fa;
    }
};

// filter table: 0 Off, 1 LP12, 2 LP24, 3 HP12, 4 HP24, 5 Band, 6 Notch, 7 Peak (+12 dB), 8 Formant (vowel), 9 Allpass
struct FiltCo { SvfCo s[2]; };
inline FiltCo filtCo (int type, float fc, float res, float fs) noexcept
{
    FiltCo f;
    const float r = std::clamp (res, 0.0f, 1.0f), ir = 1.0f - r;
    switch (type)
    {
        case 1: case 3: f.s[0] = svfCo (fc, 0.03f + 1.38f * ir, fs); break;
        case 2: case 4: f.s[0] = svfCo (fc, 1.848f, fs); f.s[1] = svfCo (fc, 0.03f + 0.735f * ir, fs); break;
        case 5:         f.s[0] = svfCo (fc, 0.05f + 1.95f * ir * ir, fs); break;
        case 6: case 9: f.s[0] = svfCo (fc, 0.1f + 1.9f * ir, fs); break;
        case 7:         f.s[0] = svfCo (fc, 1.0f / (0.5f + 9.5f * r), fs); break;
        case 8:
        {
            static const float F1[5] = { 730, 530, 270, 570, 300 }, F2[5] = { 1090, 1840, 2290, 840, 870 };   // a e i o u
            const float pos = std::clamp (std::log2 (std::max (fc, 1.0f) / 80.0f) / std::log2 (4000.0f / 80.0f), 0.0f, 1.0f) * 4.0f;
            const int a = std::min ((int) pos, 3); const float t = pos - (float) a;
            const float k = 1.0f / (3.0f + 17.0f * r);
            f.s[0] = svfCo (lerpf (F1[a], F1[a + 1], t), k, fs); f.s[1] = svfCo (lerpf (F2[a], F2[a + 1], t), k, fs);
            break;
        }
        default: break;
    }
    return f;
}
// st = 4 floats (two SVF states)
inline float filtRun (int type, const FiltCo& c, float* st, float x) noexcept
{
    float bp, hp;
    switch (type)
    {
        case 1:  return svfTick (c.s[0], st, x, bp, hp);
        case 2:  { const float l = svfTick (c.s[0], st, x, bp, hp); return svfTick (c.s[1], st + 2, l, bp, hp); }
        case 3:  svfTick (c.s[0], st, x, bp, hp); return hp;
        case 4:  { svfTick (c.s[0], st, x, bp, hp); const float h = hp; svfTick (c.s[1], st + 2, h, bp, hp); return hp; }
        case 5:  svfTick (c.s[0], st, x, bp, hp); return c.s[0].k * bp;
        case 6:  { const float l = svfTick (c.s[0], st, x, bp, hp); return l + hp; }
        case 7:  svfTick (c.s[0], st, x, bp, hp); return x + 3.0f * c.s[0].k * bp;
        case 8:  { float b1, h1; svfTick (c.s[0], st, x, bp, hp); svfTick (c.s[1], st + 2, x, b1, h1); return 1.2f * (c.s[0].k * bp + 0.7f * c.s[1].k * b1); }
        case 9:  { const float l = svfTick (c.s[0], st, x, bp, hp); return l + hp - c.s[0].k * bp; }
        default: return x;
    }
}

class ShapeFilterNode : public Node
{
public:
    using Node::Node;
    enum { pDrive, pShape, pChar, pBias, pFType, pRoute, pCut, pRes, pKey, pOS, pMix, pOut, pAutoGain };
    static float alignFor (int m) noexcept { return m == 0 ? kLaneLat[3] : m == 1 ? 0.0f : kLaneLat[m - 1]; }
    float latencySamples() const override { return alignFor (std::clamp (pi (pOS), 0, 4)); }
    void prepare (float s) override { Node::prepare (s); (void) ShapeTables::get(); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }

    // Auto: lane from how hard the shape is pushed (per voice, with hysteresis)
    static int autoLane (float shape, float driveDb, float sr) noexcept
    {
        const float pos = std::clamp (shape, 0.0f, 15.0f);
        const int a = std::min ((int) pos, 15), b = std::min (a + 1, 15);
        const float harsh = lerpf (kShapeHarsh[a], kShapeHarsh[b], pos - (float) a);
        const float score = harsh * std::clamp ((driveDb + 6.0f) / 30.0f, 0.0f, 1.5f);
        int l = score < 0.1f ? 0 : score < 0.3f ? 1 : score < 0.6f ? 2 : 3;
        if (sr >= 88000.0f) --l;
        if (sr >= 176000.0f) --l;
        return std::max (0, l);
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& v = *sp;
        const ShapeTables& tables = ShapeTables::get();
        const int osMode = std::clamp (pi (pOS), 0, 4);
        if (osMode != v.mode)
        {
            v.mode = osMode;
            for (auto& o : v.os) o.configure (alignFor (osMode));
            for (auto& s : v.seg) for (auto& k : s) k = ShapeSegment {};
            v.chooser = LaneChooser {};
        }
        const int ftype = std::clamp (pi (pFType), 0, 9), route = std::clamp (pi (pRoute), 0, 2);
        const float dr0 = smoothStart (pDrive), dr1 = smoothEnd (pDrive), sh0 = smoothStart (pShape), sh1 = smoothEnd (pShape);
        const float ch0 = smoothStart (pChar), ch1 = smoothEnd (pChar), bi0 = smoothStart (pBias), bi1 = smoothEnd (pBias);
        const float mx0 = smoothStart (pMix), mx1 = smoothEnd (pMix), og0 = smoothStart (pOut), og1 = smoothEnd (pOut);
        const bool autoGain = pi (pAutoGain) != 0;

        const int lane = osMode == 0 ? v.chooser.update (autoLane (sh1, dr1, c.sr), c.n, c.sr) : (osMode == 1 ? 0 : osMode - 1);
        const float pitch = SG_IN (1, 0)[0];
        const float fc = smoothEnd (pCut) * std::exp2 ((pitch - 60.0f) / 12.0f * p (pKey));
        FiltCo co[4];
        if (ftype != 0) for (int L = 0; L < 4; ++L) co[L] = filtCo (ftype, fc, p (pRes), c.sr * (float) (1 << L));

        const float inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float drive = dbToGain (lerpf (dr0, dr1, t)), shp = lerpf (sh0, sh1, t), chr = lerpf (ch0, ch1, t), bias = lerpf (bi0, bi1, t);
            const float mix = lerpf (mx0, mx1, t), outG = dbToGain (lerpf (og0, og1, t));
            const float dc = shapeMorph (shp, bias, chr);
            const float comp = autoGain ? 1.0f / std::sqrt (std::max (1.0f, drive)) : 1.0f;
            for (int ch = 0; ch < 2; ++ch)
            {
                const float x = shp::finiteOr0 (SG_IN (0, ch)[i]);
                auto fn = [&] (const float* xi, int L, int) noexcept -> float
                {
                    float s = xi[0];
                    float* fst = v.f[ch][L];
                    if (ftype != 0 && route != 1) s = filtRun (ftype, co[L], fst, s);
                    const float at = s * drive + bias;
                    float y = (L == 0 ? shapeMorph (shp, at, chr) : (float) v.seg[ch][L].step (tables, shp, chr, at)) - dc;
                    if (ftype != 0 && route != 0) y = filtRun (ftype, co[L], fst + 4, y);
                    return y;
                };
                auto sw = [&] (int a, int b) noexcept { std::copy (v.f[ch][a], v.f[ch][a] + 8, v.f[ch][b]); v.seg[ch][b] = ShapeSegment {}; };
                const float wet = v.os[ch].process (&x, lane, fn, sw);
                const float dry = v.os[ch].dry (x);
                float y = (dry + (wet * comp - dry) * mix) * outG;
                if (! std::isfinite (y)) { y = 0.0f; std::fill (&v.f[ch][0][0], &v.f[ch][0][0] + 32, 0.0f); }
                SG_OUT (0, ch)[i] = y;
            }
        }
    }
    int currentLane (int voice) const noexcept { const S* s = st.get (voice); return s && s->os[0].cur >= 0 ? s->os[0].cur : -1; }
private:
    struct S { AutoOs<1, ShapeLane> os[2]; ShapeSegment seg[2][4]; float f[2][4][8] {}; int mode = -1; LaneChooser chooser; };
    VoiceSlots<S> st;
};

//==============================================================================
// REVERSER
const double kSyncBeats[10] = { 0, 0.125, 0.25, 0.5, 0.75, 1, 1.5, 2, 4, 8 };

class ReverserNode : public Node
{
public:
    using Node::Node;
    enum { pMode, pSync, pTime, pFade, pSpeed, pFeedback, pMix };
    float silentTailSeconds() const noexcept override { return 9.0f; }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { const float r = sr; st.ensure (n, [r] (S& v, int) { v.rec.allocate (r, 22.0f); }); }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& s = *sp;
        const int mode = std::clamp (pi (pMode), 0, 2), sync = std::clamp (pi (pSync), 0, 9);
        const double speed = std::clamp ((double) p (pSpeed), 0.25, 4.0);
        double L = sync == 0 ? p (pTime) * 0.001 * c.sr : kSyncBeats[sync] / Clock::bps (c) * c.sr;
        const double maxSpan = (double) s.rec.size() - 64.0;
        double xf = std::clamp ((double) p (pFade) * 0.001 * c.sr, 1.0, std::max (1.0, L * 0.5));
        if ((L + xf) * (1.0 + speed) > maxSpan) L = std::max (16.0, maxSpan / (1.0 + speed) - xf);
        xf = std::min (xf, std::max (1.0, L * 0.5));
        const float fb = mode == 0 ? std::clamp (p (pFeedback), 0.0f, 0.95f) : 0.0f;
        const float mx0 = smoothStart (pMix), mx1 = smoothEnd (pMix), inv = 1.0f / (float) std::max (1, c.n);
        const float envStep = (float) (1.0 / xf);
        for (int i = 0; i < c.n; ++i)
        {
            const float inL = SG_IN (0, 0)[i], inR = SG_IN (0, 1)[i], mix = lerpf (mx0, mx1, (float) (i + 1) * inv);
            s.rec.write (inL + fb * s.fbL, inR + fb * s.fbR);
            const int64_t now = s.rec.w - 1;
            float wl = 0, wr = 0, wetAmt = mix;
            if (mode == 0)
            {
                bool start = false;
                if (sync != 0 && Clock::playing (c))
                {
                    const int64_t idx = (int64_t) std::floor (s.clk.at (c, i) / kSyncBeats[sync] + 1e-9);
                    if (idx != s.chunk) { s.chunk = idx; start = true; }
                }
                else if (--s.left <= 0) { s.left = L; start = true; s.chunk = INT64_MIN; }
                if (start) { s.cur ^= 1; s.g[s.cur] = { now, L, xf, speed, true }; }
                for (auto& g : s.g)
                {
                    if (! g.on) continue;
                    const double k = (double) (now - g.start);
                    if (k >= g.len + g.xf) { g.on = false; continue; }
                    const float w = k < g.xf ? (float) (k / g.xf) : k >= g.len ? (float) (1.0 - (k - g.len) / g.xf) : 1.0f;
                    const double pos = (double) g.start - 1.0 - k * g.speed;
                    wl += w * s.rec.read (0, pos); wr += w * s.rec.read (1, pos);
                }
            }
            else
            {
                const bool gate = SG_IN (1, 0)[i] > 0.5f;
                if (gate && ! s.gate) { s.active = true; s.rpos = (double) now; s.vel = 1.0; }
                s.gate = gate;
                s.env = gate && s.active ? std::min (1.0f, s.env + envStep) : std::max (0.0f, s.env - envStep);
                if (s.active)
                {
                    if (mode == 1) s.rpos -= speed;
                    else
                    {
                        const double spin = std::max (1.0, (double) p (pTime) * 0.001 * c.sr);
                        s.vel = std::max (-speed, s.vel - (1.0 + speed) / spin);
                        s.rpos += s.vel;
                    }
                    if ((double) now - s.rpos > maxSpan) s.rpos = (double) now;     // ran past the buffer: start again
                    wl = s.rec.read (0, s.rpos); wr = s.rec.read (1, s.rpos);
                    if (! gate && s.env <= 0.0f) s.active = false;
                }
                wetAmt = mix * s.env;
            }
            s.fbL = wl; s.fbR = wr;
            SG_OUT (0, 0)[i] = inL + (wl - inL) * wetAmt;
            SG_OUT (0, 1)[i] = inR + (wr - inR) * wetAmt;
            s.clk.tick (c);
        }
    }
private:
    struct G { int64_t start = 0; double len = 0, xf = 1, speed = 1; bool on = false; };
    struct S { Rec rec; Clock clk; G g[2]; int cur = 0; int64_t chunk = INT64_MIN; double left = 0; float fbL = 0, fbR = 0;
               bool gate = false, active = false; double rpos = 0, vel = 1; float env = 0; };
    VoiceSlots<S> st;
};

//==============================================================================
// AM / RM / frequency shifter
// Hilbert pair (Olli Niemitalo's allpass design, 90 degrees +-0.7 over ~20 Hz..20 kHz at 44.1 kHz)
struct Hilbert
{
    float ax[4][2] {}, ay[4][2] {}, bx[4][2] {}, by[4][2] {}, aPrev = 0;
    static float section (float c, float x, float* hx, float* hy) noexcept
    {
        const float y = c * (x + hy[1]) - hx[1];
        hx[1] = hx[0]; hx[0] = x; hy[1] = hy[0]; hy[0] = y;
        return y;
    }
    void process (float x, float& i, float& q) noexcept
    {
        static const float A[4] = { 0.6923878f * 0.6923878f, 0.9360654322959f * 0.9360654322959f, 0.9882295226860f * 0.9882295226860f, 0.9987488452737f * 0.9987488452737f };
        static const float B[4] = { 0.4021921162426f * 0.4021921162426f, 0.8561710882420f * 0.8561710882420f, 0.9722909545651f * 0.9722909545651f, 0.9952884791278f * 0.9952884791278f };
        float a = x, b = x;
        for (int s = 0; s < 4; ++s) { a = section (A[s], a, ax[s], ay[s]); b = section (B[s], b, bx[s], by[s]); }
        i = aPrev; aPrev = a;          // path A one sample late
        q = b;
    }
};

inline float polyBlep (double t, double dt) noexcept
{
    if (t < dt) { t /= dt; return (float) (t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
    return 0.0f;
}

class AmRmNode : public Node
{
public:
    using Node::Node;
    enum { pMode, pWave, pFreq, pTrack, pRatio, pMorph, pDepth, pStereo, pOS, pMix };
    static float alignFor (int m) noexcept { return m == 1 ? 0.0f : kLaneLat[1]; }
    float latencySamples() const override { return alignFor (std::clamp (pi (pOS), 0, 2)); }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override { st.ensure (n, [] (S&, int) {}); }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& s = *sp;
        const int osMode = std::clamp (pi (pOS), 0, 2);
        if (osMode != s.mode) { s.mode = osMode; for (auto& o : s.os) o.configure (alignFor (osMode)); s.chooser = LaneChooser {}; }
        const int mode = std::clamp (pi (pMode), 0, 2), wave = std::clamp (pi (pWave), 0, 4);
        const float pitch = SG_IN (2, 0)[0];
        const double f = pi (pTrack) == 1 ? 440.0 * std::exp2 ((pitch - 69.0) / 12.0) * p (pRatio) : (double) p (pFreq);
        int want = mode != 0 ? 0 : (wave != 0 || f > 0.12 * c.sr) ? 1 : 0;
        if (c.sr >= 88000.0f) want = 0;
        const int lane = mode != 0 ? 0 : osMode == 0 ? s.chooser.update (want, c.n, c.sr) : osMode == 2 ? 1 : 0;
        const double stereo = p (pStereo) / 360.0;
        const float m0 = smoothStart (pMorph), m1 = smoothEnd (pMorph), d0 = smoothStart (pDepth), d1 = smoothEnd (pDepth);
        const float x0 = smoothStart (pMix), x1 = smoothEnd (pMix), inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const float t = (float) (i + 1) * inv, morph = lerpf (m0, m1, t), depth = lerpf (d0, d1, t), mix = lerpf (x0, x1, t);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float xin[2] { SG_IN (0, ch)[i], SG_IN (1, ch)[i] };
                const double off = ch == 1 ? stereo : 0.0;
                auto fn = [&] (const float* xi, int L, int) noexcept -> float
                {
                    double& ph = s.ph[ch][L];
                    const double dt = std::min (0.49, f / ((double) c.sr * (double) (1 << L)));
                    double q = ph + off; q -= std::floor (q);
                    float y;
                    if (mode == 0)
                    {
                        float car;
                        switch (wave)
                        {
                            case 0:  car = (float) std::sin (2.0 * kPiD * q); break;
                            case 1:  car = 1.0f - 4.0f * (float) std::abs (q - 0.5); break;
                            case 2:  car = (float) (2.0 * q - 1.0) - polyBlep (q, dt); break;
                            case 3:  { double q2 = q + 0.5; q2 -= std::floor (q2); car = (q < 0.5 ? 1.0f : -1.0f) + polyBlep (q, dt) - polyBlep (q2, dt); break; }
                            default: car = xi[1]; break;
                        }
                        const float g = (1.0f - morph) * (1.0f + depth * car) / (1.0f + depth) + morph * ((1.0f - depth) + depth * car);
                        y = xi[0] * g;
                    }
                    else
                    {
                        float I, Q; s.hb[ch].process (xi[0], I, Q);
                        const float cs = (float) std::cos (2.0 * kPiD * q), sn = (float) std::sin (2.0 * kPiD * q);
                        y = mode == 1 ? I * cs + Q * sn : I * cs - Q * sn;
                        y = xi[0] + (y - xi[0]) * depth;
                    }
                    ph += dt; ph -= std::floor (ph);
                    return y;
                };
                auto sw = [&] (int a, int b) noexcept { s.ph[ch][b] = s.ph[ch][a]; };
                const float wet = s.os[ch].process (xin, lane, fn, sw);
                const float dry = s.os[ch].dry (xin[0]);
                SG_OUT (0, ch)[i] = dry + (wet - dry) * mix;
            }
        }
    }
private:
    struct S { AutoOs<2> os[2]; double ph[2][4] {}; Hilbert hb[2]; int mode = -1; LaneChooser chooser; };
    VoiceSlots<S> st;
};

//==============================================================================
// STUTTER
const double kSliceBeats[8] = { 1, 0.5, 0.25, 0.125, 0.0625, 1.0 / 3, 1.0 / 6, 1.0 / 12 };
const double kHoldBeats[5] = { 0.5, 1, 2, 4, 8 };

class StutterNode : public Node
{
public:
    using Node::Node;
    enum { pMode, pSlice, pLength, pChance, pDecay, pPitch, pShrink, pReverse, pGate, pSmooth, pMix, pSeed };
    float silentTailSeconds() const noexcept override { return 1.0f; }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override
    {
        const float r = sr;
        st.ensure (n, [r] (S& v, int i) { v.rec.allocate (r, 17.0f); v.salt = timeSalt() + (uint32_t) i * 7919U; });
    }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& s = *sp;
        const int mode = std::clamp (pi (pMode), 0, 2);
        const double bps = Clock::bps (c);
        const double slice = std::min (kSliceBeats[std::clamp (pi (pSlice), 0, 7)] / bps * c.sr, (double) s.rec.size() * 0.2);
        const double holdBeats = kHoldBeats[std::clamp (pi (pLength), 0, 4)];
        const float chance = p (pChance), decay = p (pDecay), pitch = p (pPitch), shrink = p (pShrink), revChance = p (pReverse), gate = p (pGate);
        const uint32_t seed = (uint32_t) std::max (0, pi (pSeed));
        const double fade = std::max (8.0, p (pSmooth) * 0.001 * c.sr);
        const double minLen = std::max (32.0, 0.002 * c.sr);
        const float envStep = (float) (1.0 / fade);
        const float mx0 = smoothStart (pMix), mx1 = smoothEnd (pMix), inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const float inL = SG_IN (0, 0)[i], inR = SG_IN (0, 1)[i], mix = lerpf (mx0, mx1, (float) (i + 1) * inv);
            s.rec.write (inL, inR);
            const int64_t now = s.rec.w - 1;
            bool startEv = false, stopEv = false;
            if (mode == 0)
            {
                const bool g = SG_IN (1, 0)[i] > 0.5f;
                if (g && ! s.gate) { startEv = true; s.evSeed = seed ? mix3 (seed, ++s.evCount, 7) : hash32 (++s.salt); }
                if (! g && s.gate) stopEv = true;
                s.gate = g;
            }
            else
            {
                const int64_t idx = s.grid.index (c, s.clk, i, holdBeats);
                if (idx != s.step)
                {
                    s.step = idx;
                    const uint32_t h = seed ? mix3 (seed, (uint32_t) idx, 1) : hash32 (++s.salt);
                    s.evSeed = h;
                    if (mode == 2 || u01 (h) < chance) startEv = true; else stopEv = true;
                }
            }
            if (startEv) { s.on = true; s.cap = now; s.slice = slice; s.rep = 0; s.repStart = now; s.repLen = slice; s.rate = 1; s.rev = false; s.gain = 1; }
            if (stopEv) s.on = false;
            s.env = s.on ? std::min (1.0f, s.env + envStep) : std::max (0.0f, s.env - envStep);

            float wl = 0, wr = 0;
            if (s.env > 0.0f)
            {
                double t = (double) (now - s.repStart);
                if (s.on && t >= s.repLen)
                {
                    ++s.rep; s.repStart = now; t = 0;
                    s.repLen = std::max (minLen, s.slice * std::pow ((double) shrink, (double) s.rep));
                    s.rate = std::exp2 ((double) pitch * s.rep / 12.0);
                    s.rev = u01 (mix3 (s.evSeed, (uint32_t) s.rep, 3)) < revChance;
                    s.gain *= decay;
                }
                if (s.rep == 0)
                {
                    const double pos = (double) s.cap + t;
                    wl = s.rec.read (0, pos); wr = s.rec.read (1, pos);
                }
                else
                {
                    // the captured content (wraps with a short crossfade when pitched up past its end)
                    const double avail = (double) (now - s.cap);
                    const double C = std::max (16.0, std::min (s.slice, avail - 2.0 - fade));
                    const double u = t * s.rate;
                    double a = u, bpos = -1.0; float wb = 0.0f;
                    if (u >= C)
                    {
                        a = std::fmod (u, C);
                        if (a < fade) { bpos = a + C; wb = 1.0f - (float) (a / fade); }
                    }
                    auto at = [&] (double q) { return s.rev ? (double) s.cap + C - 1.0 - q : (double) s.cap + q; };
                    wl = s.rec.read (0, at (a)); wr = s.rec.read (1, at (a));
                    if (wb > 0.0f)
                    {
                        wl += (s.rec.read (0, at (bpos)) - wl) * wb;
                        wr += (s.rec.read (1, at (bpos)) - wr) * wb;
                    }
                }
                // window: repeats fade in; every repeat fades out before its gate closes
                const double f = std::min (fade, s.repLen * 0.25), open = std::max (2.0 * f, (double) gate * s.repLen);
                float w = 1.0f;
                if (s.rep > 0 && t < f) w = (float) (t / f);
                if (t > open - f) w = std::min (w, (float) std::max (0.0, (open - t) / f));
                wl *= w * s.gain; wr *= w * s.gain;
            }
            const float amt = mix * s.env;
            SG_OUT (0, 0)[i] = inL + (wl - inL) * amt;
            SG_OUT (0, 1)[i] = inR + (wr - inR) * amt;
            s.clk.tick (c);
        }
    }
private:
    struct S { Rec rec; Clock clk; StepGrid grid; int64_t step = INT64_MIN; uint32_t salt = 1, evSeed = 0, evCount = 0; bool gate = false;
               bool on = false; int64_t cap = 0, repStart = 0; double slice = 0, repLen = 0, rate = 1; int rep = 0; bool rev = false; float gain = 1, env = 0; };
    VoiceSlots<S> st;
};

//==============================================================================
// MANGLER
const double kStepBeats[6] = { 1, 0.5, 0.25, 0.125, 1.0 / 3, 1.0 / 6 };

class ManglerNode : public Node
{
public:
    using Node::Node;
    enum { pChaos, pStep, pSeed, pWStutter, pWReverse, pWCrush, pWTape, pWPitch, pWDrop, pWFilter, pWRing, pIntensity, pSmooth, pMix };
    enum Fx { None, Stutter, Reverse, Crush, Tape, Pitch, Drop, Filter, Ring };
    float silentTailSeconds() const noexcept override { return 1.0f; }
    void prepare (float s) override { Node::prepare (s); st.clear(); reserveVoices (voiceReserve); }
    void reserveVoices (int n) override
    {
        const float r = sr;
        st.ensure (n, [r] (S& v, int i) { v.rec.allocate (r, 9.0f); v.salt = timeSalt() + (uint32_t) i * 104729U; });
    }
    // for tests / displays: the effect playing now (0 = none)
    int currentFx (int voice) const noexcept { const S* s = st.get (voice); return s ? s->fx : 0; }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        S* sp = st.get (c.voice);
        if (sp == nullptr) { passThrough (c, in, out); return; }
        S& s = *sp;
        const double bps = Clock::bps (c);
        const double stepBeats = kStepBeats[std::clamp (pi (pStep), 0, 5)];
        const double L = std::min (stepBeats / bps * c.sr, (double) s.rec.size() * 0.3);
        const float chaos = p (pChaos), inten = p (pIntensity);
        const uint32_t seed = (uint32_t) std::max (0, pi (pSeed));
        const double fade = std::max (8.0, p (pSmooth) * 0.001 * c.sr);
        const float envStep = (float) (1.0 / fade), dropK = 1.0f - std::exp (-1.0f / (0.001f * c.sr));
        const float mx0 = smoothStart (pMix), mx1 = smoothEnd (pMix), inv = 1.0f / (float) std::max (1, c.n);
        for (int i = 0; i < c.n; ++i)
        {
            const float inL = SG_IN (0, 0)[i], inR = SG_IN (0, 1)[i], mix = lerpf (mx0, mx1, (float) (i + 1) * inv);
            s.rec.write (inL, inR);
            const int64_t now = s.rec.w - 1;
            const int64_t idx = s.grid.index (c, s.clk, i, stepBeats);
            if (idx != s.step) { s.step = idx; newStep (s, idx, seed, chaos, inten, SG_IN (1, 0)[i] > 0.5f, now, L, c.sr); }
            const double t = (double) (now - s.s0);
            s.env = (s.fx != None && t < s.len - fade) ? std::min (1.0f, s.env + envStep) : std::max (0.0f, s.env - envStep);
            float wl = inL, wr = inR;
            if (s.env > 0.0f)
            {
                switch (s.fx)
                {
                    case Stutter:
                    {
                        const double sub = s.len / s.nRep, k = std::floor (t / sub), tt = t - k * sub;
                        const double f = std::min (fade, sub * 0.25);
                        float w = 1.0f;
                        if (k > 0 && tt < f) w = (float) (tt / f);
                        if (tt > sub - f) w = std::min (w, (float) std::max (0.0, (sub - tt) / f));
                        const double pos = (double) s.s0 + tt;
                        wl = w * s.rec.read (0, pos); wr = w * s.rec.read (1, pos);
                        break;
                    }
                    case Reverse: { const double pos = (double) s.s0 - 1.0 - t; wl = s.rec.read (0, pos); wr = s.rec.read (1, pos); break; }
                    case Crush:
                    {
                        if (--s.holdCnt <= 0) { s.holdCnt = s.hold; s.held[0] = inL; s.held[1] = inR; }
                        const float lv = std::exp2 (s.bits - 1.0f);
                        wl = std::round (std::clamp (s.held[0], -1.0f, 1.0f) * lv) / lv;
                        wr = std::round (std::clamp (s.held[1], -1.0f, 1.0f) * lv) / lv;
                        break;
                    }
                    case Tape:
                    {
                        const double tc = std::min (t, s.len);
                        const double pos = (double) s.s0 + tc - tc * tc / (2.0 * s.len);
                        wl = s.rec.read (0, pos); wr = s.rec.read (1, pos);
                        break;
                    }
                    case Pitch:
                    {
                        const double pos = s.rate < 1.0 ? (double) s.s0 + t * s.rate : (double) s.s0 - s.len * (s.rate - 1.0) + t * s.rate;
                        wl = s.rec.read (0, pos); wr = s.rec.read (1, pos);
                        break;
                    }
                    case Drop:
                    {
                        const int seg = std::clamp ((int) (t / (s.len / s.nPat)), 0, 31);
                        const float target = (s.pattern >> seg) & 1U ? 1.0f : 0.0f;
                        s.dropG += (target - s.dropG) * dropK;
                        wl = inL * s.dropG; wr = inR * s.dropG;
                        break;
                    }
                    case Filter:
                    {
                        const float fc = s.f0 * std::pow (s.f1 / s.f0, (float) std::min (1.0, t / s.len));
                        const SvfCo co = svfCo (fc, 2.0f - 1.9f * s.res, c.sr);
                        const float comp = std::min (1.0f, 1.5f * co.k);               // resonance peak ~1/k: keep the sweep near unity
                        float bp, hp;
                        const float l0 = svfTick (co, s.ic[0], inL, bp, hp); wl = (s.hp ? hp : l0) * comp;
                        const float l1 = svfTick (co, s.ic[1], inR, bp, hp); wr = (s.hp ? hp : l1) * comp;
                        break;
                    }
                    case Ring:
                    {
                        const float m = (float) std::sin (2.0 * kPiD * s.rph);
                        s.rph += s.rfreq / c.sr; s.rph -= std::floor (s.rph);
                        wl = inL * m; wr = inR * m;
                        break;
                    }
                    default: break;
                }
            }
            const float amt = mix * s.env;
            float yl = inL + (wl - inL) * amt, yr = inR + (wr - inR) * amt;
            if (! std::isfinite (yl) || ! std::isfinite (yr)) { yl = yr = 0.0f; s.ic[0][0] = s.ic[0][1] = s.ic[1][0] = s.ic[1][1] = 0.0f; }
            SG_OUT (0, 0)[i] = yl; SG_OUT (0, 1)[i] = yr;
            s.clk.tick (c);
        }
    }
private:
    struct S { Rec rec; Clock clk; StepGrid grid; int64_t step = INT64_MIN, s0 = 0; uint32_t salt = 1; double len = 1; int fx = None; float env = 0;
               double nRep = 2; float bits = 8; int hold = 1, holdCnt = 0; float held[2] {}; double rate = 1;
               uint32_t pattern = 0xffffffffU; int nPat = 8; float dropG = 1;
               bool hp = false; float f0 = 1000, f1 = 1000, res = 0.5f; float ic[2][2] {}; double rph = 0; float rfreq = 100; };
    VoiceSlots<S> st;

    void newStep (S& s, int64_t idx, uint32_t seed, float chaos, float inten, bool enabled, int64_t now, double L, float sampleRate)
    {
        const uint32_t h = seed ? mix3 (seed, (uint32_t) idx, 11) : hash32 (++s.salt);
        s.s0 = now; s.len = L; s.fx = None;
        if (! enabled || u01 (h) >= chaos) return;
        const float w[8] = { p (pWStutter), p (pWReverse), p (pWCrush), p (pWTape), p (pWPitch), p (pWDrop), p (pWFilter), p (pWRing) };
        float total = 0; for (float x : w) total += std::max (0.0f, x);
        if (total <= 0.0f) return;
        float r = u01 (hash32 (h + 1)) * total;
        int pick = 0;
        for (; pick < 7; ++pick) { r -= std::max (0.0f, w[pick]); if (r < 0.0f) break; }
        s.fx = Stutter + pick;
        const float a = u01 (hash32 (h + 2)), b = u01 (hash32 (h + 3)), d = u01 (hash32 (h + 4));
        switch (s.fx)
        {
            case Stutter: { static const double reps[7] = { 2, 3, 4, 6, 8, 12, 16 }; s.nRep = reps[std::min (6, (int) (a * (2.0f + 5.0f * inten)))]; break; }
            case Crush:   s.bits = 8.0f - 6.0f * inten * a; s.hold = 1 + (int) (inten * b * 31.0f); s.holdCnt = 0; break;
            case Pitch:   { static const double rates[4] = { 0.5, 0.75, 1.5, 2.0 }; s.rate = rates[std::min (3, (int) (a * 4.0f))]; break; }
            case Drop:
            {
                s.nPat = a < 0.5f ? 8 : 16;
                const float off = 0.3f + 0.5f * inten;
                uint32_t pat = 0;
                for (int k = 0; k < s.nPat; ++k) if (u01 (mix3 (h, (uint32_t) k, 5)) >= off) pat |= 1U << k;
                if (pat == 0) pat = 1U;                                         // never all off
                if (pat == (s.nPat == 32 ? 0xffffffffU : ((1U << s.nPat) - 1U))) pat &= ~2U;   // never all on
                s.pattern = pat; s.dropG = 1.0f;
                break;
            }
            case Filter:
            {
                s.hp = b < 0.35f;
                auto fr = [] (float u) { return 80.0f * std::pow (150.0f, u); };   // 80 Hz .. 12 kHz
                s.f0 = fr (a); s.f1 = fr (d);
                s.f0 = std::min (s.f0, sampleRate * 0.45f); s.f1 = std::min (s.f1, sampleRate * 0.45f);
                s.res = 0.3f + 0.5f * inten;
                break;
            }
            case Ring: s.rfreq = 40.0f * std::exp2 (a * (2.0f + 6.0f * inten)); s.rph = 0; break;
            default: break;
        }
    }
};
} // namespace

//==============================================================================
int shapeFilterLane (const Node& n, int voice)
{
    if (auto* s = dynamic_cast<const ShapeFilterNode*> (&n)) return s->currentLane (voice);
    return -1;
}
int manglerFx (const Node& n, int voice)
{
    if (auto* m = dynamic_cast<const ManglerNode*> (&n)) return m->currentFx (voice);
    return -1;
}

void registerV22Modules (Registry& r)
{
    { std::string shapes; for (int i = 0; i < 16; ++i) { if (i) shapes += ", "; shapes += std::to_string (i) + " " + kShapeNames[i]; }
      auto s = mk ("shape_filter", "Shape Filter", Category::Shaper,
                   "Waveshaper with a 16-shape table (Shape morphs smoothly between neighbours: " + shapes + ") and a filter table "
                   "(LP / HP 12 and 24 dB, band, notch, +12 dB peak, vowel formant, allpass) before, after or around the shaper. "
                   "Character changes each shape (asymmetry, knee, fold width, bit depth...); Bias adds even harmonics. "
                   "Inside the oversampling the shapes are integrated exactly between the samples (second-order ADAA). Oversampling: Auto picks 1x-8x from the shape and drive (and drops a step at 96 / 192 kHz); Auto keeps a constant "
                   "latency of 89 samples so it can switch while playing. Off / 2x / 4x / 8x fix it (latency 0 / 79 / 86 / 89, reported to the host). "
                   "Mix stays phase-aligned. Key Track moves the cutoff with the note.");
      s.params = { prm ("Drive", -12, 48, 12, "dB"), prm ("Shape", 0, 15, 0), prm ("Character", 0, 1, 0.5f), prm ("Bias", -1, 1, 0),
                   choice ("Filter", { "Off", "LP 12", "LP 24", "HP 12", "HP 24", "Band", "Notch", "Peak", "Formant", "Allpass" }, 0),
                   choice ("Route", { "Pre", "Post", "Pre + Post" }, 1),
                   prm ("Cutoff", 20, 20000, 2000, "Hz", 0.3f), prm ("Resonance", 0, 1, 0.3f), prm ("Key Track", 0, 1, 0),
                   choice ("Oversample", { "Auto", "Off", "2x", "4x", "8x" }, 0),
                   prm ("Mix", 0, 1, 1), prm ("Output", -24, 24, 0, "dB"), choice ("Auto Gain", { "Off", "On" }, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<ShapeFilterNode> (r, s); }

    { auto s = mk ("reverser", "Reverser", Category::FX,
                   "Plays audio backwards. Chunk: a reverse delay - each chunk (Time, or a note value when Sync is set and the host plays) "
                   "is played back reversed, with Fade crossfades, Speed = playback rate (pitch) and Feedback for reversed echoes of echoes. "
                   "Gate Rewind: while Gate is high the audio runs backwards from that moment (Speed). Backspin: a turntable "
                   "spin-back on Gate - Time sets how long the platter takes to reverse.");
      s.params = { choice ("Mode", { "Chunk", "Gate Rewind", "Backspin" }, 0),
                   choice ("Sync", { "Free", "1/32", "1/16", "1/8", "1/8 dot", "1/4", "1/4 dot", "1/2", "1 bar", "2 bars" }, 0),
                   prm ("Time", 20, 4000, 400, "ms", 0.4f), prm ("Fade", 1, 200, 15, "ms", 0.5f), prm ("Speed", 0.25f, 4, 1, "x", 0.5f),
                   prm ("Feedback", 0, 0.95f, 0), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Gate", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<ReverserNode> (r, s); }

    { auto s = mk ("am_rm", "AM / RM", Category::FX,
                   "Amplitude and ring modulation with a morph (0 = AM: the input stays, sidebands added; 1 = RM: carrier and input "
                   "vanish, only sum and difference tones remain), plus single-sideband Shift Up / Shift Down (frequency shifter: "
                   "every partial moves by Freq Hz - inharmonic, barber-pole). Carrier: sine, triangle, saw, square (band-limited) or "
                   "the Carrier input. Track = Key Ratio follows the note (carrier = note x Ratio). Stereo offsets the right carrier "
                   "phase. Oversample Auto runs 2x for bright carriers (constant 79-sample latency).");
      s.params = { choice ("Mode", { "AM-RM", "Shift Up", "Shift Down" }, 0),
                   choice ("Carrier", { "Sine", "Triangle", "Saw", "Square", "Carrier In" }, 0),
                   prm ("Freq", 0.1f, 8000, 220, "Hz", 0.3f), choice ("Track", { "Off", "Key Ratio" }, 0), prm ("Ratio", 0.125f, 16, 1, "x", 0.4f),
                   prm ("AM-RM", 0, 1, 1), prm ("Depth", 0, 1, 1), prm ("Stereo", 0, 180, 0, "deg"),
                   choice ("Oversample", { "Auto", "Off", "2x" }, 0), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Carrier", SigType::Audio), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio) };
      reg<AmRmNode> (r, s); }

    { auto s = mk ("stutter", "Stutter", Category::FX,
                   "Tempo-synced beat repeat. The slice that starts at the trigger plays live once, then repeats. Gate: repeats while "
                   "Gate is high. Random: on every Length step the dice decide (Chance). Always: every step. Each repeat can be "
                   "pitched (Pitch, semitones per repeat), shortened (Shrink = accelerating rolls), reversed (Reverse = chance), "
                   "quieter (Decay) and chopped (Gate = how much of each repeat sounds). Seed > 0 = the same pattern at the same song position.");
      s.params = { choice ("Mode", { "Gate", "Random", "Always" }, 1),
                   choice ("Slice", { "1/4", "1/8", "1/16", "1/32", "1/64", "1/8T", "1/16T", "1/32T" }, 2),
                   choice ("Length", { "1/8", "1/4", "1/2", "1 bar", "2 bars" }, 1),
                   prm ("Chance", 0, 1, 0.4f), prm ("Decay", 0, 1, 1), prm ("Pitch", -12, 12, 0, "st"), prm ("Shrink", 0.5f, 1, 1),
                   prm ("Reverse", 0, 1, 0), prm ("Gate", 0.05f, 1, 1), prm ("Smooth", 0.5f, 20, 3, "ms"), prm ("Mix", 0, 1, 1),
                   prmInt ("Seed", 0, 9999, 0) };
      s.ins = { pin ("In", SigType::Audio), pin ("Gate", SigType::Gate) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<StutterNode> (r, s); }

    { auto s = mk ("mangler", "Mangler", Category::FX,
                   "Crazy signal mangler: on every Step the dice decide (Chaos) whether to mangle it and pick one effect, weighted by "
                   "its knob: Stutter (2-16 repeats), Reverse (the previous step backwards), Crush (bits + sample rate), Tape Stop, "
                   "Pitch (octave / fifth jumps), Dropout (chopped gate pattern), Filter (resonant sweep) or Ring mod. Intensity "
                   "sets how extreme each one gets. Seed > 0 = the same pattern at the same song position; Enable gates it.");
      s.params = { prm ("Chaos", 0, 1, 0.5f), choice ("Step", { "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T" }, 1), prmInt ("Seed", 0, 9999, 0),
                   prm ("Stutter", 0, 1, 1), prm ("Reverse", 0, 1, 1), prm ("Crush", 0, 1, 1), prm ("Tape Stop", 0, 1, 0.6f),
                   prm ("Pitch", 0, 1, 0.6f), prm ("Dropout", 0, 1, 0.5f), prm ("Filter", 0, 1, 0.7f), prm ("Ring", 0, 1, 0.4f),
                   prm ("Intensity", 0, 1, 0.7f), prm ("Smooth", 0.5f, 20, 3, "ms"), prm ("Mix", 0, 1, 1) };
      s.ins = { pin ("In", SigType::Audio), pin ("Enable", SigType::Gate, -1, InMode::Add, DefSrc::Constant, 1.0f) };
      s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      reg<ManglerNode> (r, s); }
}
#undef SG_IN
#undef SG_OUT
} // namespace sg
