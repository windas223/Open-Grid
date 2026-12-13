// =============================================================================
//  Spectra Grid - editable breakpoint curves (MSEG / LFO shapes / spectral curves)
// =============================================================================
#pragma once
#include "SGNode.h"

namespace sg
{
struct CurvePoint
{
    float x = 0, y = 0;   // x 0..1 (time / position), y 0..1 (value)
    float curve = 0;      // tension of the segment that STARTS at this point (-1..1, 0 = linear)
};

struct Curve
{
    std::vector<CurvePoint> pts;

    // Continuous segment curvature
    static inline float bend (float t, float c) noexcept
    {
        if (std::abs (c) < 1.0e-3f) return t;
        const float k = c * 12.0f;
        return (std::exp (k * t) - 1.0f) / (std::exp (k) - 1.0f);
    }

    void sanitize()
    {
        if (pts.size() < 2) pts = { { 0, 0, 0 }, { 1, 1, 0 } };
        std::stable_sort (pts.begin(), pts.end(), [] (const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
        for (auto& p : pts) { p.x = clampf (p.x, 0.0f, 1.0f); p.y = clampf (p.y, 0.0f, 1.0f); p.curve = clampf (p.curve, -1.0f, 1.0f); }
        pts.front().x = 0.0f; pts.back().x = 1.0f;
    }

    float eval (float x) const noexcept
    {
        if (pts.empty()) return 0.0f;
        if (x <= pts.front().x) return pts.front().y;
        if (x >= pts.back().x) return pts.back().y;
        size_t lo = 0, hi = pts.size() - 1;
        while (hi - lo > 1) { const size_t m = (lo + hi) / 2; if (pts[m].x <= x) lo = m; else hi = m; }
        const auto& a = pts[lo]; const auto& b = pts[hi];
        const float w = b.x - a.x;
        if (w <= 1.0e-6f) return b.y;
        return a.y + (b.y - a.y) * bend ((x - a.x) / w, a.curve);
    }

    // serialization: flat [x, y, c, x, y, c, ...]
    std::vector<float> flatten() const
    {
        std::vector<float> f;
        for (auto& p : pts) { f.push_back (p.x); f.push_back (p.y); f.push_back (p.curve); }
        return f;
    }
    static Curve fromFlat (const std::vector<float>& f)
    {
        Curve c;
        for (size_t i = 0; i + 2 < f.size(); i += 3) c.pts.push_back ({ f[i], f[i + 1], f[i + 2] });
        c.sanitize();
        return c;
    }

    // ---- presets
    enum Preset { Sine, Triangle, SawUp, SawDown, Square, Pulse25, Ramp, ADSR, Pluck, Swell, Steps8, RandomSteps, Bounce, Flat, NumPresets };
    static std::vector<std::string> presetNames()
    {
        return { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Pulse 25%", "Ramp", "ADSR", "Pluck", "Swell", "Steps x8", "Random Steps", "Bounce", "Flat" };
    }
    static Curve preset (int p, uint32_t seed = 1)
    {
        Curve c;
        switch (p)
        {
            case Sine:     c.pts = { { 0, 0.5f, -0.35f }, { 0.25f, 1, 0.35f }, { 0.5f, 0.5f, -0.35f }, { 0.75f, 0, 0.35f }, { 1, 0.5f, 0 } };
                           // tension sign flips per segment to approximate sine quarter arcs
                           c.pts[0].curve = -0.28f; c.pts[1].curve = 0.28f; c.pts[2].curve = -0.28f; c.pts[3].curve = 0.28f; break;
            case Triangle: c.pts = { { 0, 0, 0 }, { 0.5f, 1, 0 }, { 1, 0, 0 } }; break;
            case SawUp:    c.pts = { { 0, 0, 0 }, { 1, 1, 0 } }; break;
            case SawDown:  c.pts = { { 0, 1, 0 }, { 1, 0, 0 } }; break;
            case Square:   c.pts = { { 0, 1, 0 }, { 0.4999f, 1, 0 }, { 0.5f, 0, 0 }, { 1, 0, 0 } }; break;
            case Pulse25:  c.pts = { { 0, 1, 0 }, { 0.2499f, 1, 0 }, { 0.25f, 0, 0 }, { 1, 0, 0 } }; break;
            case Ramp:     c.pts = { { 0, 0, 0.5f }, { 1, 1, 0 } }; break;
            case ADSR:     c.pts = { { 0, 0, -0.3f }, { 0.08f, 1, 0.5f }, { 0.35f, 0.6f, 0 }, { 0.7f, 0.6f, 0.5f }, { 1, 0, 0 } }; break;
            case Pluck:    c.pts = { { 0, 1, 0.7f }, { 1, 0, 0 } }; break;
            case Swell:    c.pts = { { 0, 0, 0.6f }, { 0.8f, 1, -0.5f }, { 1, 0, 0 } }; break;
            case Steps8:
                for (int i = 0; i < 8; ++i)
                {
                    const float y = (float) (i % 4) / 3.0f;
                    c.pts.push_back ({ (float) i / 8.0f, y, 0 });
                    c.pts.push_back ({ (float) (i + 1) / 8.0f - 0.0001f, y, 0 });
                }
                c.pts.push_back ({ 1, 0, 0 });
                break;
            case RandomSteps:
            {
                Rng r (seed * 2654435761u + 7u);
                for (int i = 0; i < 16; ++i)
                {
                    const float y = r.next01();
                    c.pts.push_back ({ (float) i / 16.0f, y, 0 });
                    c.pts.push_back ({ (float) (i + 1) / 16.0f - 0.0001f, y, 0 });
                }
                c.pts.push_back ({ 1, c.pts.front().y, 0 });
                break;
            }
            case Bounce:   c.pts = { { 0, 1, 0.6f }, { 0.35f, 0, -0.6f }, { 0.55f, 0.55f, 0.6f }, { 0.75f, 0, -0.6f }, { 0.85f, 0.25f, 0.6f }, { 1, 0, 0 } }; break;
            default:       c.pts = { { 0, 0.5f, 0 }, { 1, 0.5f, 0 } }; break;
        }
        c.sanitize();
        return c;
    }
};

// Baked lookup table shared with the audio thread (published via RTObject)
struct CurveTable
{
    static constexpr int N = 4096;
    float v[N + 1] {};
    std::vector<CurvePoint> points;
    void bake (const Curve& c) { points = c.pts; for (int i = 0; i <= N; ++i) v[i] = c.eval ((float) i / (float) N); }
    inline float read (float x) const noexcept
    {
        x = clampf (x, 0.0f, 1.0f) * (float) N;                      // (clampf maps a NaN to 0)
        const int i = std::clamp ((int) x, 0, N - 1);
        const float f = x - (float) i;
        return v[i] + (v[i + 1] - v[i]) * f;
    }
};

// Four independent point targets. Selectors are one-based; zero disables a slot.
// Published point data is immutable; only stack-local offsets are evaluated in DSP.
struct LivingCurve
{
    struct Offset { int point = -1; double x = 0, y = 0, tension = 0; };
    int selectors[4] {}, ports[4][3] {};
    explicit LivingCurve (const NodeSpec& s)
    {
        for (int k = 0; k < 4; ++k)
        {
            auto prefix = std::string ("Curve ") + std::to_string (k + 1) + " ";
            selectors[k] = -1;
            for (int j = 0; j < (int) s.params.size(); ++j)
                if (s.params[j].name == prefix + "Point") selectors[k] = j;
            int a = 0;
            for (int j = 0; j < (int) s.ins.size() && a < 3; ++j)
                if (s.ins[j].name == prefix + "X" || s.ins[j].name == prefix + "Y" || s.ins[j].name == prefix + "Tension") ports[k][a++] = j;
        }
    }
    struct Frame
    {
        Offset offsets[4];
        bool active = false;
        static double finite (double v) noexcept { return std::isfinite (v) ? std::clamp (v, -1.0, 1.0) : 0.0; }
        CurvePoint point (const CurveTable& t, size_t i) const noexcept
        {
            auto p = t.points[i]; double x = 0, y = 0, c = 0;
            for (const auto& o : offsets) if (o.point == (int) i) { x += o.x; y += o.y; c += o.tension; }
            if (i > 0 && i + 1 < t.points.size())
            {
                const double lo = (t.points[i-1].x + p.x) * 0.5;
                const double hi = (t.points[i+1].x + p.x) * 0.5;
                p.x = (float) std::clamp (p.x + finite(x) * 0.49 * (x < 0 ? p.x - t.points[i-1].x : t.points[i+1].x - p.x), lo, hi);
            }
            p.y = (float) std::clamp (p.y + finite(y), 0.0, 1.0);
            p.curve = (float) std::clamp (p.curve + finite(c), -1.0, 1.0);
            return p;
        }
        float read (const CurveTable& t, float x) const noexcept
        {
            if (!active || t.points.size() < 2) return t.read(x);
            x = clampf(x, 0, 1);
            size_t lo = 0, hi = t.points.size()-1;
            while (hi-lo > 1) { auto m = (lo+hi)/2; if (point(t,m).x <= x) lo=m; else hi=m; }
            const auto a=point(t,lo), b=point(t,hi);
            const double w=(double)b.x-a.x;
            if (w <= 1e-8) return b.y;
            const double u=std::clamp(((double)x-a.x)/w,0.0,1.0), k=12.0*a.curve;
            const double f=std::abs(k)<1e-5 ? u : std::expm1(k*u)/std::expm1(k);
            return (float)(a.y+(b.y-a.y)*f);
        }
    };
    Frame frame (const int* selected, const float* const* in, int sample, int ch) const noexcept
    {
        Frame f;
        for (int k=0;k<4;++k) if (selected[k]>0 && selectors[k]>=0)
        {
            auto& o=f.offsets[k]; o.point=selected[k]-1;
            o.x=Frame::finite(in[ports[k][0]*2+ch][sample]);
            o.y=Frame::finite(in[ports[k][1]*2+ch][sample]);
            o.tension=Frame::finite(in[ports[k][2]*2+ch][sample]);
            f.active |= o.x!=0 || o.y!=0 || o.tension!=0;
        }
        return f;
    }
};

// Implemented by modules that expose editable curves to the UI
class CurveHost
{
public:
    virtual ~CurveHost() = default;
    virtual int numCurves() const = 0;
    virtual std::string curveName (int i) const = 0;
    virtual Curve getCurve (int i) const = 0;                // UI thread
    virtual void setCurve (int i, const Curve& c) = 0;        // UI thread (publishes to audio)
    virtual int loopStartParam (int) const { return -1; }    // optional loop markers (MSEG)
    virtual int loopEndParam (int) const { return -1; }
    virtual float playhead (int) const { return -1.0f; }      // 0..1 or -1
    virtual std::string xAxisLabel (int) const { return "time"; }
    virtual bool bipolarDisplay (int) const { return false; }
};

// Helper storage: N curves, UI copies + published tables
template <int NC>
struct CurveSet
{
    Curve ui[NC];
    RTObject<CurveTable> pub[NC];
    CurveTable* cur[NC] {};
    void publish (int i)
    {
        auto t = std::make_unique<CurveTable>();
        t->bake (ui[i]);
        pub[i].publish (std::move (t));
    }
    void acquireAll() noexcept { for (int i = 0; i < NC; ++i) cur[i] = pub[i].acquire(); }
    void collect() { for (int i = 0; i < NC; ++i) pub[i].collect(); }
    void save (ExtraData& d, const char* prefix) const
    {
        for (int i = 0; i < NC; ++i) d.arrays[std::string (prefix) + std::to_string (i)] = ui[i].flatten();
    }
    void load (const ExtraData& d, const char* prefix)
    {
        for (int i = 0; i < NC; ++i)
        {
            auto it = d.arrays.find (std::string (prefix) + std::to_string (i));
            if (it != d.arrays.end()) { ui[i] = Curve::fromFlat (it->second); publish (i); }
        }
    }
};

// FM input helper: binds by name to the "FM" port and "FM Amt"/"FM Mode" params when present
struct FMSlot
{
    int port = -1, amt = -1, mode = -1;
    void bind (const NodeSpec& s)
    {
        for (int i = 0; i < (int) s.ins.size(); ++i) if (s.ins[(size_t) i].name == "FM") port = i;
        for (int i = 0; i < (int) s.params.size(); ++i)
        {
            if (s.params[(size_t) i].name == "FM Amt") amt = i;
            if (s.params[(size_t) i].name == "FM Mode") mode = i;
        }
    }
    bool active() const noexcept { return port >= 0 && amt >= 0; }
};

// FM frequency: linear through-zero (may go negative) or exponential (octaves)
inline float fmFreq (float f, float fm, float amt, int mode) noexcept
{
    if (amt == 0.0f || fm == 0.0f) return f;
    return mode == 1 ? f * std::exp2 (clampf (fm * amt, -10.0f, 10.0f)) : f * (1.0f + fm * amt);
}

// spec helper: append FM port + params
inline void addFMPort (NodeSpec& s)
{
    s.ins.push_back (pin ("FM", SigType::Audio));
    s.params.push_back (prm ("FM Amt", 0, 8, 0, "", 0.5f));
    s.params.push_back (choice ("FM Mode", { "Linear (TZ)", "Exponential" }));
}

// signed phase advance (through-zero FM safe)
inline void advancePhase (double& ph, double dt) noexcept
{
    ph += dt;
    if (ph >= 1.0) ph -= std::floor (ph);
    else if (ph < 0.0) ph -= std::floor (ph);
}

// Half-band decimator for oversampled oscillators (v16.3: the 159-tap, ~-120 dB stage; was 31 taps, ~-75 dB)
class Decimator2x
{
public:
    void reset() { st.reset(); }
    inline float process (float a, float b) noexcept { return st.down (a, b); }   // two consecutive oversampled samples -> one output
private:
    HalfbandStage<40> st;
};

} // namespace sg
