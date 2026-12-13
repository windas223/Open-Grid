// v43: wavetable import pitch detection (contour + octave fix + frequency estimation) and the import modes
#include "SGPitchImport.h"
#include <cstdio>
#include <cmath>
using namespace sg;
using namespace sg::pitchimport;
using sg::cycle::kTwoPiD;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const float sr = 48000;

// band-limited saw-like tone with amplitude a_h = w(h)/h, optional pitch curve f(t)
template <typename F, typename W>
static std::vector<float> tone (double secs, F freq, W weight, int maxH = 40)
{
    std::vector<float> x ((size_t) (secs * sr));
    double ph = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / sr, f = freq (t);
        double y = 0;
        for (int h = 1; h <= maxH && h * f < sr * 0.45; ++h) y += weight (h, t) / h * std::sin (kTwoPiD * h * ph);
        x[i] = (float) (0.3 * y);
        ph += f / sr; ph -= std::floor (ph);
    }
    return x;
}
static double harm (const std::vector<float>& c, int h)
{
    double re = 0, im = 0;
    for (size_t i = 0; i < c.size(); ++i) { re += c[i] * std::cos (kTwoPiD * h * i / c.size()); im += c[i] * std::sin (kTwoPiD * h * i / c.size()); }
    return std::sqrt (re * re + im * im);
}

int main()
{
    // 1) frequency estimation: 261.63 Hz, the refined pitch is within 0.1 cent
    {
        auto x = tone (2.0, [] (double) { return 261.6256; }, [] (int, double) { return 1.0; });
        const auto raw = cycle::yin (x, 40000, sr);
        const float ref = refineF0 (x, 42048, raw.f0, sr);
        const double cRaw = 1200.0 * std::log2 (raw.f0 / 261.6256), cRef = 1200.0 * std::log2 (ref / 261.6256);
        std::printf ("   YIN %.4f Hz (%.3f ct) -> refined %.4f Hz (%.4f ct)\n", raw.f0, cRaw, ref, cRef);
        CHECK (std::abs (cRef) < 0.1 && std::abs (cRef) <= std::abs (cRaw) + 1e-3, "frequency estimation: within 0.1 cent");
    }
    // 2) octave errors: the fundamental almost vanishes for a second - the contour must stay at 220 Hz
    {
        auto x = tone (3.0, [] (double) { return 220.0; }, [] (int h, double t) { return (h == 1 && t > 1.0 && t < 2.0) ? 0.02 : 1.0; });
        const auto tr = trackPitch (x, sr);
        double worst = 0; for (float f : tr.f0) worst = std::max (worst, std::abs (std::log2 (f / 220.0)));
        CHECK (std::abs (tr.median - 220.0f) < 1.5f && worst < 0.03, "pitch contour keeps 220 Hz when the fundamental fades (median %.2f, worst %.3f oct)", tr.median, worst);
    }
    // 3) a glide 180 -> 300 Hz with vibrato: Dynamic frames stay clean (saw harmonic ratios), Average does not
    {
        auto f = [] (double t) { return 180.0 * std::pow (300.0 / 180.0, t / 3.0) * (1.0 + 0.01 * std::sin (kTwoPiD * 5.0 * t)); };
        auto x = tone (3.0, f, [] (int, double) { return 1.0; });
        Options o; o.mode = Mode::Dynamic;
        const auto r = importFrames (x, sr, o);
        double err = 0; int cnt = 0;
        for (auto& c : r.frames) { const double h1 = harm (c, 1); for (int h : { 2, 5, 10 }) { err = std::max (err, std::abs (harm (c, h) / h1 - 1.0 / h) * h); } ++cnt; }
        CHECK (r.pitched && cnt > 100 && err < 0.12, "Dynamic pitch on a glide + vibrato: %d clean cycles (worst harmonic error %.1f%%)", cnt, err * 100);
        Options a; a.mode = Mode::Average;
        const auto ra = importFrames (x, sr, a);
        double errA = 0; for (auto& c : ra.frames) { const double h1 = harm (c, 1); errA = std::max (errA, std::abs (harm (c, 10) / h1 - 0.1) * 10); }
        CHECK (errA > err, "Average mode is for steady notes (on a glide it smears: %.0f%% vs %.0f%%)", errA * 100, err * 100);
        CHECK (r.endSec > r.startSec + 2.5, "span %.2f - %.2f s (for Scan Time)", r.startSec, r.endSec);
    }
    // 4) steady note: Average gives identical cycles; Zero Snap starts at a rising zero crossing
    {
        auto x = tone (2.0, [] (double) { return 146.83; }, [] (int h, double) { return h % 2 ? 1.0 : 0.3; });
        Options a; a.mode = Mode::Average;
        const auto ra = importFrames (x, sr, a);
        double diff = 0; for (size_t i = 0; i < 2048; ++i) diff = std::max (diff, (double) std::abs (ra.frames.front()[i] - ra.frames.back()[i]));
        CHECK (ra.frames.size() > 50 && diff < 0.02, "Average: steady note -> %d matching cycles (max diff %.4f)", (int) ra.frames.size(), diff);
        Options z; z.mode = Mode::ZeroSnap;
        const auto rz = importFrames (x, sr, z);
        bool snapped = ! rz.frames.empty();
        for (auto& c : rz.frames) snapped &= std::abs (c[0]) < 0.08f && c[8] > c[0];
        CHECK (snapped, "Zero Snap: %d raw cycles, each starting at a rising zero crossing", (int) rz.frames.size());
        const double h3 = harm (rz.frames[rz.frames.size() / 2], 3) / harm (rz.frames[rz.frames.size() / 2], 1);
        CHECK (std::abs (h3 - 1.0 / 3.0) < 0.03, "Zero Snap keeps the waveform (h3/h1 %.3f, want 0.333)", h3);
        Options v; v.mode = Mode::Vocode;
        const auto rv = importFrames (x, sr, v);
        CHECK (! rv.frames.empty() && std::abs (harm (rv.frames[5], 3) / harm (rv.frames[5], 1) - 1.0 / 3.0) < 0.03, "Vocode keeps the harmonic magnitudes");
    }
    // 5) Phase Plant style root override: telling it 110 Hz for a 220 Hz sound gives two cycles per frame
    {
        auto x = tone (1.5, [] (double) { return 220.0; }, [] (int, double) { return 1.0; });
        Options o; o.rootHz = 110.0f;
        const auto r = importFrames (x, sr, o);
        CHECK (! r.frames.empty() && harm (r.frames[3], 2) > 5.0 * harm (r.frames[3], 1), "root override 110 Hz: frames hold two cycles of the 220 Hz sound");
    }
    // 6) unpitched noise is reported, not forced into a table
    {
        std::vector<float> x ((size_t) sr); uint32_t s = 1;
        for (auto& v : x) { s = s * 1664525u + 1013904223u; v = (float) ((s >> 9) * (1.0 / 8388608.0) - 1.0) * 0.3f; }
        const auto r = importFrames (x, sr);
        CHECK (! r.pitched, "white noise: no pitch (%s)", r.info.c_str());
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
