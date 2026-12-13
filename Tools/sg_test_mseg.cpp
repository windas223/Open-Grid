// Spectra Grid - MSEG (Pigments 7 style Function) DSP checks (v16.4)
#include "SGEngine.h"
#include "SGCurve.h"
#include <cstdio>
#include <functional>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf ("  FAIL: " __VA_ARGS__); std::printf ("\n"); } else { std::printf ("  ok: " __VA_ARGS__); std::printf ("\n"); } } while (0)
static int pidx (Node& n, const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; }

struct Out { std::vector<float> v, end; };
// render MSEG Out (port 0) and End (port 1); notes: list of (onSample, offSample, key)
static Out render (std::function<void (Node&)> setup, int N, std::vector<std::array<int, 3>> notes)
{
    Out r;
    for (int port : { 0, 1 })
    {
        Engine e (1); e.prepare (48000, 64);
        Patch p; p.settings.threads = 1;
        auto* m = p.add ("mseg", 0, 0); setup (*m->node); m->node->snapSmoothing();
        auto* a = p.add ("audio_out", 300, 0); p.connect (m->id, port, a->id, 0);
        auto* k = p.add ("audio_out", 300, 200); k->node->setParam (0, -60.0f); p.connect (m->id, 0, k->id, 0);   // keep the voice alive
        auto* k2 = p.add ("audio_out", 300, 400); k2->node->setParam (0, -60.0f); p.connect (m->id, 2, k2->id, 0);
        e.rebuild (p);
        std::vector<float> L (64), R (64), Z (64, 0.0f); float* o[2] = { L.data(), R.data() }; const float* in[2] = { Z.data(), Z.data() };
        auto& dst = port == 0 ? r.v : r.end;
        for (int b = 0; b < N / 64; ++b)
        {
            std::vector<MidiEv> ev;
            for (auto& n : notes)
            {
                if (n[0] / 64 == b) ev.push_back ({ 0, 0x90, (uint8_t) n[2], 100 });
                if (n[1] / 64 == b) ev.push_back ({ 0, 0x80, (uint8_t) n[2], 0 });
            }
            e.process (o, 2, in, 2, in, 2, 64, ev.empty() ? nullptr : ev.data(), (int) ev.size());
            dst.insert (dst.end(), L.begin(), L.end());
        }
    }
    return r;
}
static int rises (const std::vector<float>& y) { int n = 0; for (size_t i = 1; i < y.size(); ++i) if (y[i] > 0.5f && y[i - 1] <= 0.5f) ++n; return n; }

int main()
{
    // a simple test shape: 0 -> 1 at 0.25 -> 0.5 at 0.5 -> 0.5 at 0.75 -> 0 at 1 (linear)
    Curve shape; shape.pts = { { 0, 0, 0 }, { 0.25f, 1, 0 }, { 0.5f, 0.5f, 0 }, { 0.75f, 0.5f, 0 }, { 1, 0, 0 } };
    auto base = [shape] (Node& n) { dynamic_cast<CurveHost&> (n).setCurve (0, shape); n.setParam (pidx (n, "Length"), 1000.0f); };

    std::printf ("--- Envelope with a sustain point (point 3 = x 0.5, level 0.5)\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Sustain Point"), 3); }, 48000 * 3, { { 0, 48000 * 2, 60 } });
        const float atPeak = r.v[(size_t) (0.25 * 48000)], held = r.v[(size_t) (1.5 * 48000)], after = r.v[(size_t) (2.4 * 48000)];
        std::printf ("  at 0.25 s %.3f, held at 1.5 s %.3f, 0.4 s after release %.3f, End gates %d\n", atPeak, held, after, rises (r.end));
        CHECK (atPeak > 0.95f, "attack reaches the peak");
        CHECK (std::abs (held - 0.5f) < 0.01f, "holds at the sustain point while the key is held");
        CHECK (after < 0.3f && rises (r.end) == 1, "continues to the end after note-off, one End gate");
    }
    std::printf ("--- One-Shot ignores the note-off\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Mode"), 2); }, 48000 * 2, { { 0, 4800, 60 } });
        CHECK (r.v[(size_t) (0.6 * 48000)] > 0.45f && r.v[(size_t) (0.6 * 48000)] < 0.55f && rises (r.end) == 1, "runs the whole shape once after a short note");
    }
    std::printf ("--- Envelope Loop: loops between the markers while held\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Mode"), 3); n.setParam (pidx (n, "Loop Start"), 0.0f); n.setParam (pidx (n, "Loop End"), 0.5f); },
                         48000 * 4, { { 0, 48000 * 3, 60 } });
        int peaks = 0; for (size_t i = 1; i + 1 < (size_t) 48000 * 3; ++i) if (r.v[i] > 0.97f && r.v[i - 1] <= 0.97f) ++peaks;
        std::printf ("  peaks while held for 3 s: %d (loop of 0.5 s)\n", peaks);
        CHECK (peaks >= 5 && peaks <= 7, "loop section repeats while held");
        CHECK (r.v.back() < 0.05f && rises (r.end) == 1, "finishes after release");
    }
    std::printf ("--- Loop mode at 4 Hz\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Mode"), 1); n.setParam (pidx (n, "Sync"), 2); n.setParam (pidx (n, "Rate"), 4.0f); },
                         48000 * 2, { { 0, 48000 * 2 + 64, 60 } });
        std::printf ("  End gates in 2 s: %d\n", rises (r.end));
        CHECK (rises (r.end) >= 7 && rises (r.end) <= 9, "cycles at the Hz rate");
    }
    std::printf ("--- Retrig Mono: a second note restarts the shared function for all voices\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Mode"), 1); n.setParam (pidx (n, "Retrigger"), 2); n.setParam (pidx (n, "Length"), 2000.0f); },
                         48000 * 2, { { 0, 48000 * 2 + 64, 60 }, { 24000, 48000 * 2 + 64, 64 } });
        // two voices summed: right after the second note both are restarted -> the sum is 2 x the shape start
        const float justAfter = r.v[(size_t) 24000 + 256];
        std::printf ("  sum of both voices 5 ms after note 2: %.3f (both restarted -> near 2 x shape(0.0025) = %.3f)\n", justAfter, 2.0f * 0.0026f * 4.0f);
        CHECK (justAfter < 0.1f, "both voices restarted together");
    }
    std::printf ("--- v16.3 compatibility: Mode 1 (was LFO) + Loop Sustain loops the region\n");
    {
        auto r = render ([&] (Node& n) { base (n); n.setParam (pidx (n, "Mode"), 1); n.setParam (pidx (n, "Loop"), 1); n.setParam (pidx (n, "Loop Start"), 0.5f); n.setParam (pidx (n, "Loop End"), 0.75f); },
                         48000 * 2, { { 0, 48000 * 2 + 64, 60 } });
        float mx = 0; for (size_t i = 48000; i < r.v.size(); ++i) mx = std::max (mx, r.v[i]);
        CHECK (mx < 0.55f, "after the first pass it stays in the 0.5..0.75 region (max %.2f)", mx);
    }
    std::printf ("\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails;
}
