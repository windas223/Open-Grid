// =============================================================================
//  Spectra Grid - v19 modules (original implementations)
//    Linear Phase EQ (FFT, zero-phase band curve: low / high cut, 2 shelves, 2 peaks)
//    Swing (delays off-beat gates), Allpass Delay (Schroeder allpass up to 1 s, modulated)
//    Displays: Spectrum, XY / Goniometer, Scope 4 (data rings; the grid draws them)
// =============================================================================
#include "SGAnalogFilters.h"
#include "SGEngine.h"
#include <cmath>
#include <complex>
#include <algorithm>
#include <array>

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

namespace
{
constexpr double sgPi = 3.1415926535897932384626433832795;
NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }
inline int vix (const Ctx& c) noexcept { return std::clamp (c.voice, 0, kMaxVoices - 1); }

// gain of an EQ band at frequency f: 0 peak, 1 low shelf, 2 high shelf. The analog curve itself: no cramping near Nyquist
double bandMag (int type, double f0, double q, double db, double f) noexcept
{ return std::pow (10.0, va::EqCoef::magnitudeDb ((va::EqType) type, std::max (f0, 5.0), q, db, f) / 20.0); }

//==============================================================================
// Linear Phase EQ: the band curve is applied as a real (zero-phase) gain per FFT bin -> constant delay, no phase shift
class LinearPhaseEqNode : public Node
{
public:
    using Node::Node;
    enum { pSize, pLowCut, pLowSlope, pLsF, pLsG, pP1F, pP1G, pP1Q, pP2F, pP2G, pP2Q, pHsF, pHsG, pHighCut, pHighSlope, pOut, pDrive };
    int fftSize() const noexcept { return 1024 << std::clamp (pi (pSize), 0, 3); }
    float latencySamples() const override { return (float) fftSize(); }
    void prepare (float s) override { Node::prepare (s); curN = 0; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int N = fftSize(), hop = N / 4, bins = N / 2 + 1;
        if (N != curN) reset (N);
        double key = c.sr;
        for (int i = 1; i < pDrive; ++i) key = key * 1.000001 + p (i) * (1.0 + i * 0.37);
        if (key != curveKey) { curveKey = key; buildCurve (bins, c.sr); }
        const auto& fft = FFT::get (N);
        const float norm = 0.5f / (float) N;                         // sine windows in and out, 4x overlap: sum of sin^2 = 2
        const va::DriveSet drive (p (pDrive), c.sr);
        for (int i = 0; i < c.n; ++i)
        {
            const va::D2 driven = drive.tick (driveState, va::D2 (SG_IN (0, 0)[i], SG_IN (0, 1)[i]));
            for (int ch = 0; ch < 2; ++ch)
            {
                ring[ch][(size_t) w] = (float) driven[ch];
                SG_OUT (0, ch)[i] = ola[ch][(size_t) w];
                ola[ch][(size_t) w] = 0.0f;
            }
            w = (w + 1) % N;
            if (++hc < hop) continue;
            hc = 0;
            for (int ch = 0; ch < 2; ++ch)
            {
                for (int t = 0; t < N; ++t) work[(size_t) t] = { ring[ch][(size_t) ((w + t) % N)] * win[(size_t) t], 0.0f };
                fft.perform (work.data(), false);
                for (int k = 0; k < bins; ++k) work[(size_t) k] *= curve[(size_t) k];
                work[0] = { work[0].real(), 0.0f }; work[(size_t) N / 2] = { work[(size_t) N / 2].real(), 0.0f };
                for (int k = 1; k < N / 2; ++k) work[(size_t) (N - k)] = std::conj (work[(size_t) k]);
                fft.perform (work.data(), true);
                for (int t = 0; t < N; ++t) ola[ch][(size_t) ((w + t) % N)] += work[(size_t) t].real() * win[(size_t) t] * norm;
            }
        }
    }
    // for a display / tests: the gain curve (linear) at a frequency
    float gainAt (float hz, float sampleRate) const
    {
        if (curve.empty() || curN == 0) return 1.0f;
        const int k = std::clamp ((int) std::lround (hz / sampleRate * (float) curN), 0, curN / 2);
        return curve[(size_t) k];
    }
private:
    void reset (int N)
    {
        curN = N; w = 0; hc = 0; curveKey = -1;
        for (int ch = 0; ch < 2; ++ch) { ring[ch].assign ((size_t) N, 0.0f); ola[ch].assign ((size_t) N, 0.0f); }
        work.assign ((size_t) N, {});
        win.resize ((size_t) N);
        for (int t = 0; t < N; ++t) win[(size_t) t] = std::sin (kPi * ((float) t + 0.5f) / (float) N);
        curve.assign ((size_t) N / 2 + 1, 1.0f);
    }
    void buildCurve (int bins, float sampleRate)
    {
        const double outG = std::pow (10.0, p (pOut) / 20.0);
        const int lowOrder = pi (pLowSlope) * 2, highOrder = pi (pHighSlope) * 2;     // 0 off, 2 / 4 / 8 poles
        for (int k = 0; k < bins; ++k)
        {
            const double f = std::max (1.0, (double) k * sampleRate / (double) curN);
            double g = outG;
            if (lowOrder > 0) g /= std::sqrt (1.0 + std::pow (p (pLowCut) / f, 2.0 * lowOrder));
            if (highOrder > 0) g /= std::sqrt (1.0 + std::pow (f / p (pHighCut), 2.0 * highOrder));
            if (p (pLsG) != 0.0f) g *= bandMag (1, p (pLsF), 0.707, p (pLsG), f);
            if (p (pHsG) != 0.0f) g *= bandMag (2, p (pHsF), 0.707, p (pHsG), f);
            if (p (pP1G) != 0.0f) g *= bandMag (0, p (pP1F), p (pP1Q), p (pP1G), f);
            if (p (pP2G) != 0.0f) g *= bandMag (0, p (pP2F), p (pP2Q), p (pP2G), f);
            curve[(size_t) k] = (float) g;
        }
    }
    int curN = 0, w = 0, hc = 0;
    va::DriveStage driveState;
    double curveKey = -1;
    std::vector<float> ring[2], ola[2], win, curve;
    std::vector<std::complex<float>> work;
};

//==============================================================================
// Swing: gates that start in an off-beat cell of the grid are delayed by Amount of a cell (both edges move together)
class SwingNode : public Node
{
public:
    using Node::Node;
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) v = S {}; }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        static const double grids[] = { 0.5, 0.25, 0.125 };
        const double grid = grids[std::clamp (pi (0), 0, 2)];
        const double amount = std::clamp ((double) p (1), 0.0, 0.75);
        const double bps = (c.gi ? c.gi->bpm : 120.0) / 60.0;
        const double cellSamples = grid / bps * c.sr;
        for (int i = 0; i < c.n; ++i)
        {
            const float g = SG_IN (0, 0)[i];
            const bool rise = g > 0.5f && s.prev <= 0.5f, fall = g <= 0.5f && s.prev > 0.5f;
            s.prev = g;
            const int64_t now = s.t++;
            if (rise)
            {
                const double b = c.gi && c.gi->playing ? c.gi->ppq + bps * (double) i / c.sr : (double) now * bps / c.sr;
                const long long cell = (long long) std::floor (b / grid + 1e-6);
                s.delay = (cell & 1) ? (int64_t) std::llround (amount * cellSamples) : 0;
            }
            if (rise || fall) push (s, now + s.delay, rise ? 1.0f : 0.0f);
            bool retrig = false, fell = false;
            while (s.count > 0 && s.q[s.head].t <= now)
            {
                // a gate that starts while (or the sample) the delayed previous one ends retriggers - one sample low - instead of merging
                const float v = s.q[s.head].v;
                if (v > 0.5f && (s.level > 0.5f || fell)) retrig = true;
                if (v <= 0.5f && s.level > 0.5f) fell = true;
                s.level = v; s.head = (s.head + 1) % kQ; --s.count;
            }
            SG_OUT (0, 0)[i] = SG_OUT (0, 1)[i] = retrig ? 0.0f : s.level;
        }
    }
private:
    static constexpr int kQ = 32;
    struct Ev { int64_t t = 0; float v = 0; };
    struct S { Ev q[kQ]; int head = 0, count = 0; float prev = 0, level = 0; int64_t t = 0, delay = 0; };
    static void push (S& s, int64_t t, float v) noexcept
    {
        if (s.count >= kQ) return;
        s.q[(s.head + s.count) % kQ] = { t, v }; ++s.count;
    }
    std::array<S, kMaxVoices> st {};
};

//==============================================================================
// Allpass Delay: x -> [ v = x + g * d ; y = d - g * v ], d = v delayed by Time (modulated, interpolated)
class AllpassDelayNode : public Node
{
public:
    using Node::Node;
    float silentTailSeconds() const noexcept override { return 1.1f; }
    void prepare (float s) override { Node::prepare (s); for (auto& v : st) { v.buf[0].clear(); v.buf[1].clear(); v.w = 0; v.ph = 0; } }
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        auto& s = st[(size_t) vix (c)];
        const size_t n = (size_t) (c.sr * 1.05f) + 8;
        if (s.buf[0].size() != n) { s.buf[0].assign (n, 0.0f); s.buf[1].assign (n, 0.0f); s.w = 0; }   // first use of this voice
        const float g = std::clamp (p (1), -0.99f, 0.99f), depth = p (2) * 0.001f * c.sr, rate = p (3);
        for (int i = 0; i < c.n; ++i)
        {
            const double d = std::clamp<double> ((double) SG_IN (1, 0)[i] * 0.001 * c.sr + depth * std::sin (2.0 * sgPi * s.ph), 1.0, (double) n - 4.0);
            s.ph += rate / c.sr; if (s.ph >= 1.0) s.ph -= 1.0;
            double rp = (double) s.w - d; if (rp < 0) rp += (double) n;
            const size_t i0 = (size_t) rp, i1 = (i0 + 1) % n; const float f = (float) (rp - (double) i0);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& b = s.buf[ch];
                const float del = b[i0] + (b[i1] - b[i0]) * f;
                const float v = SG_IN (0, ch)[i] + g * del;
                b[s.w] = v;
                SG_OUT (0, ch)[i] = del - g * v;
            }
            s.w = (s.w + 1) % n;
        }
    }
private:
    struct S { std::vector<float> buf[2]; size_t w = 0; double ph = 0; };
    std::array<S, kMaxVoices> st {};
};

//==============================================================================
// Displays: the module fills rings, the grid draws them (Spectrum: FFT on the UI thread; XY; Scope 4)
class SpectrumViewNode : public Node
{
public:
    using Node::Node;
    const FloatRing* displayRing() const override { return &ring; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        float m[64], pk = 0;
        for (int o = 0; o < c.n; o += 64)                          // chunks: n can exceed kMaxBlock inside oversampled Macros
        {
            const int len = std::min (64, c.n - o);
            for (int i = 0; i < len; ++i) { m[i] = 0.5f * (SG_IN (0, 0)[o + i] + SG_IN (0, 1)[o + i]); pk = std::max (pk, std::abs (m[i])); }
            ring.write (m, len);
        }
        displayValue.store (pk, std::memory_order_relaxed);
    }
private:
    FloatRing ring { 1 << 14 };
};

class XyViewNode : public Node
{
public:
    using Node::Node;
    const FloatRing* displayRingN (int i) const override { return i == 0 ? &rx : i == 1 ? &ry : nullptr; }
    const FloatRing* displayRing() const override { return &rx; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        // Goniometer: In left / right; XY: In (left) = X, Y input (left) = Y
        const bool xy = pi (0) == 1;
        rx.write (SG_IN (0, 0), c.n);
        ry.write (xy ? SG_IN (1, 0) : SG_IN (0, 1), c.n);
        // correlation meter for the readout: +1 mono, 0 wide, -1 out of phase
        double lr = 0, ll = 0, r2 = 0;
        for (int i = 0; i < c.n; ++i) { const double a = SG_IN (0, 0)[i], b = xy ? SG_IN (1, 0)[i] : SG_IN (0, 1)[i]; lr += a * b; ll += a * a; r2 += b * b; }
        corr = 0.95 * corr + 0.05 * (ll * r2 > 1e-12 ? lr / std::sqrt (ll * r2) : corr);
        displayValue.store ((float) corr, std::memory_order_relaxed);
    }
private:
    FloatRing rx { 1 << 13 }, ry { 1 << 13 };
    double corr = 1.0;
};

class Scope4Node : public Node
{
public:
    using Node::Node;
    const FloatRing* displayRingN (int i) const override { return i >= 0 && i < 4 ? &rings[(size_t) i] : nullptr; }
    const FloatRing* displayRing() const override { return &rings[0]; }
    void process (const Ctx& c, const float* const* in, float* const*) override
    {
        for (int k = 0; k < 4; ++k) rings[(size_t) k].write (SG_IN (k, 0), c.n);
        displayValue.store (SG_IN (0, 0)[c.n - 1], std::memory_order_relaxed);
    }
private:
    std::array<FloatRing, 4> rings;                     // 32768 samples each
};
} // namespace

//==============================================================================
float linearPhaseEqGain (const Node& n, float hz, float sr)
{
    if (auto* e = dynamic_cast<const LinearPhaseEqNode*> (&n)) return e->gainAt (hz, sr);
    return 1.0f;
}

void registerV19Modules (Registry& r)
{
    { auto s = mk ("lp_eq", "Linear Phase EQ", Category::Filter,
                   "Mastering-style EQ with no phase shift: low / high cut (12 / 24 / 48 dB), low and high shelf and two peak bands, applied as a "
                   "zero-phase curve in the frequency domain. Every frequency is delayed equally (latency = FFT size, reported to the host). "
                   "Bigger FFT = finer low-frequency resolution.");
      s.params = { choice ("FFT", { "1024", "2048", "4096", "8192" }, 2),
                   prm ("Low Cut", 10, 1000, 30, "Hz", 0.4f), choice ("Low Slope", { "Off", "12 dB", "24 dB", "48 dB" }),
                   prm ("Low Shelf", 20, 2000, 120, "Hz", 0.4f), prm ("LS Gain", -18, 18, 0, "dB"),
                   prm ("Peak 1", 20, 20000, 500, "Hz", 0.3f), prm ("P1 Gain", -18, 18, 0, "dB"), prm ("P1 Q", 0.2f, 12, 1),
                   prm ("Peak 2", 20, 20000, 3000, "Hz", 0.3f), prm ("P2 Gain", -18, 18, 0, "dB"), prm ("P2 Q", 0.2f, 12, 1),
                   prm ("High Shelf", 500, 20000, 8000, "Hz", 0.4f), prm ("HS Gain", -18, 18, 0, "dB"),
                   prm ("High Cut", 1000, 22000, 18000, "Hz", 0.4f), choice ("High Slope", { "Off", "12 dB", "24 dB", "48 dB" }),
                   prm ("Output", -24, 24, 0, "dB"), prm ("Drive", 0, 24, 0, "dB") };
      s.ins = { pin ("In", SigType::Audio) }; s.outs = { pout ("Out", SigType::Audio) };
      s.defaultGlobal = true;
      s.forceGlobal = true;   // one shared FFT engine (and a reported latency): it cannot run per voice
      s.hidden = true; // legacy patches retain the original linear-phase engine
      reg<LinearPhaseEqNode> (r, s); }
    { auto s = mk ("swing", "Swing", Category::Logic,
                   "Shuffles gates: a gate that starts on an off-beat 1/8, 1/16 or 1/32 is delayed by Amount of a step (0 = straight, 0.33 = triplet feel, "
                   "0.75 = hard shuffle). Follows the host song position (a free beat clock when stopped).");
      s.params = { choice ("Grid", { "1/8", "1/16", "1/32" }, 1), prm ("Amount", 0, 0.75f, 0.33f) };
      s.ins = { pin ("Gate", SigType::Gate), pin ("Amount", SigType::Mod, 1) }; s.outs = { pout ("Out", SigType::Gate) };
      reg<SwingNode> (r, s); }
    { auto s = mk ("allpass_delay", "Allpass Delay", Category::FX,
                   "Schroeder allpass delay (up to 1 s, modulatable, interpolated): flat magnitude, smeared phase - diffusers, reverb building blocks, "
                   "dispersion and 'boing' resonances with short times and high gain.");
      s.params = { prm ("Time", 0.05f, 1000, 12, "ms", 0.35f), prm ("Gain", -0.99f, 0.99f, 0.6f), prm ("Mod Depth", 0, 20, 0, "ms"), prm ("Mod Rate", 0.01f, 10, 0.5f, "Hz", 0.5f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Time", SigType::Mod, 0) }; s.outs = { pout ("Out", SigType::Audio) };
      s.keepDC = true;
      reg<AllpassDelayNode> (r, s); }

    { auto s = mk ("spectrum_view", "Spectrum", Category::Util, "Spectrum analyzer on the module (log frequency, peak hold). Mono sum of its input.");
      s.params = { prm ("Range", 40, 120, 90, "dB"), prm ("Tilt", 0, 6, 3, "dB/oct"), prm ("Smooth", 0, 0.95f, 0.7f) };
      s.ins = { pin ("In", SigType::Audio) }; s.isSink = true; s.forceGlobal = true; s.defaultGlobal = true; s.editor = "spectrum_view";
      reg<SpectrumViewNode> (r, s); }
    { auto s = mk ("xy_view", "XY / Goniometer", Category::Util,
                   "Goniometer (stereo image: vertical = mono, horizontal = side, plus a correlation readout) or XY / Lissajous (In = X, Y = Y).");
      s.params = { choice ("Mode", { "Goniometer", "XY" }), prm ("Zoom", 0.25f, 8, 1, "x", 0.5f) };
      s.ins = { pin ("In", SigType::Audio), pin ("Y", SigType::Audio) }; s.isSink = true; s.forceGlobal = true; s.defaultGlobal = true; s.editor = "xy_view";
      reg<XyViewNode> (r, s); }
    { auto s = mk ("scope4", "Scope 4", Category::Util, "Four-trace oscilloscope (left channels), triggered on trace 1, with a time base and range.");
      s.params = { prm ("Time", 1, 2000, 20, "ms", 0.4f), prm ("Range", 0.01f, 10, 1, "", 0.4f), choice ("Trigger", { "Rising 1", "Free" }) };
      s.ins = { pin ("1", SigType::Audio), pin ("2", SigType::Audio), pin ("3", SigType::Audio), pin ("4", SigType::Audio) };
      s.isSink = true; s.forceGlobal = true; s.defaultGlobal = true; s.editor = "scope4";
      reg<Scope4Node> (r, s); }
}
} // namespace sg
