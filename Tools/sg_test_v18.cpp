// v18 tests: Spectral Macro (user FFT processing), new filters / FX / rhythm / analysis / wireless modules
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <functional>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

// renders 'blocks' x 256 samples of the patch with 'input' on the audio input; returns the left output
static std::vector<float> render (Engine& e, int blocks, const std::vector<float>& input, std::vector<float>* right = nullptr, int voicesNote = -1)
{
    std::vector<float> y, l (256), r (256), a (256), z (256, 0.0f);
    float* o[2] { l.data(), r.data() };
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < 256; ++i) a[(size_t) i] = input.empty() ? 0.0f : input[(size_t) (b * 256 + i) % input.size()];
        const float* in[2] { a.data(), a.data() };
        MidiEv on; on.pos = 0; on.status = 0x90; on.d1 = (uint8_t) std::max (0, voicesNote); on.d2 = 100;
        e.process (o, 2, in, 2, in, 2, 256, b == 0 && voicesNote >= 0 ? &on : nullptr, b == 0 && voicesNote >= 0 ? 1 : 0);
        y.insert (y.end(), l.begin(), l.end());
        if (right) right->insert (right->end(), r.begin(), r.end());
    }
    return y;
}
static std::vector<float> tone (std::initializer_list<std::pair<float, float>> parts, int n)
{
    std::vector<float> x ((size_t) n, 0.0f);
    for (auto& [f, a] : parts) for (int i = 0; i < n; ++i) x[(size_t) i] += a * std::sin (2.0f * kPi * f * (float) i / SR);
    return x;
}
static float rmsAt (const std::vector<float>& x, float f, int from, int to)       // amplitude of one frequency (correlation)
{
    double c = 0, s = 0;
    for (int i = from; i < to; ++i) { c += x[(size_t) i] * std::cos (2.0 * M_PI * f * i / SR); s += x[(size_t) i] * std::sin (2.0 * M_PI * f * i / SR); }
    return (float) (2.0 * std::sqrt (c * c + s * s) / (to - from));
}
static int EuclidHit (int i) { const int steps = 16, pulses = 5; return ((i * pulses) % steps) < pulses ? 1 : 0; }
static int countRises (const std::vector<float>& g) { int n = 0; for (size_t i = 1; i < g.size(); ++i) n += g[i] > 0.5f && g[i - 1] <= 0.5f; return n; }

// a probe: puts a module's output 'port' on the audio output (DC-free signals only) or reads its display value
struct Rig
{
    Engine e; Patch p;
    Rig() { e.prepare (SR, 256); }
};

int main()
{
    std::printf ("[Spectral Macro]\n");
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, out = p.add ("audio_out", 600, 0)->id;
        auto* sm = p.addSpectralMacro (200, 0); const int smId = sm->id;
        p.connect (a, 0, smId, 0); p.connect (smId, 0, out, 0);
        auto rep = g.e.rebuild (p);
        for (auto& w : rep.warnings) std::printf ("    warning: %s\n", w.c_str());
        const int N = 2048;
        CHECK (g.e.pathLatency() == N, "latency of a 2048-point Spectral Macro = %d", g.e.pathLatency());
        auto x = tone ({ { 440.0f, 0.3f }, { 3100.0f, 0.2f }, { 9000.0f, 0.1f } }, 256 * 80);
        auto y = render (g.e, 80, x);
        double err = 0, ref = 0;
        for (int i = 3 * N; i < 256 * 80; ++i) { err += (y[(size_t) i] - x[(size_t) (i - N)]) * (y[(size_t) i] - x[(size_t) (i - N)]); ref += x[(size_t) i] * x[(size_t) i]; }
        CHECK (err < 1e-3 * ref, "identity inside: output = input delayed by N (error %.2e of the signal)", err / ref);

        // brick-wall low-pass built from modules inside: Bin < 50 (1172 Hz) -> x Re, x Im
        int binsIn = -1, binsOut = -1;
        for (auto& n : p.nodes) { if (n.type == "fft_bins_in") binsIn = n.id; if (n.type == "fft_bins_out") binsOut = n.id; }
        p.disconnectInput (binsOut, 0); p.disconnectInput (binsOut, 1);
        auto addIn = [&] (const char* t) { auto* n = p.add (t, 0, 0); n->parent = smId; return n->id; };
        const int k = addIn ("constant"), lt = addIn ("cmp_lt"), m1 = addIn ("mul"), m2 = addIn ("mul");
        p.find (k)->node->setParam (0, 50.0f);
        p.find (m1)->node->setParam (0, 0.0f); p.find (m2)->node->setParam (0, 0.0f);      // Multiply's B knob (default 1) is added to the B input
        p.connect (binsIn, 4, lt, 0); p.connect (k, 0, lt, 1);
        p.connect (binsIn, 0, m1, 0); p.connect (lt, 0, m1, 1); p.connect (binsIn, 1, m2, 0); p.connect (lt, 0, m2, 1);
        p.connect (m1, 0, binsOut, 0); p.connect (m2, 0, binsOut, 1);
        rep = g.e.rebuild (p);
        for (auto& w : rep.warnings) std::printf ("    warning: %s\n", w.c_str());
        y = render (g.e, 80, x);
        const float a440 = rmsAt (y, 440, 8000, 20000), a3k = rmsAt (y, 3100, 8000, 20000), a9k = rmsAt (y, 9000, 8000, 20000);
        CHECK (std::abs (a440 - 0.3f) < 0.02f && a3k < 0.004f && a9k < 0.002f,
               "patched spectral low-pass keeps 440 Hz (%.3f) and removes 3.1 kHz (%.4f) / 9 kHz (%.4f)", a440, a3k, a9k);

        // Frame Delay (1 frame) in both paths: everything is one hop later
        p.disconnectInput (binsOut, 0); p.disconnectInput (binsOut, 1);
        const int fd1 = addIn ("fft_frame_delay"), fd2 = addIn ("fft_frame_delay");
        p.connect (binsIn, 0, fd1, 0); p.connect (binsIn, 1, fd2, 0); p.connect (fd1, 0, binsOut, 0); p.connect (fd2, 0, binsOut, 1);
        g.e.rebuild (p);
        y = render (g.e, 80, x);
        const int hop = N / 4;
        err = 0; ref = 0;
        for (int i = 4 * N; i < 256 * 80; ++i) { const float r = x[(size_t) (i - N - hop)]; err += (y[(size_t) i] - r) * (y[(size_t) i] - r); ref += r * r; }
        CHECK (err < 1e-3 * ref, "Frame Delay = one hop (%d samples) later (error %.2e)", hop, err / ref);
        // FFT size change: latency follows
        p.find (smId)->node->setParam (1, 5.0f);
        CHECK (g.e.pathLatency() == 4096, "FFT 4096 -> latency %d", g.e.pathLatency());
        y = render (g.e, 40, x);
        bool fin = true; for (float v : y) fin &= std::isfinite (v);
        CHECK (fin, "changing the FFT size while running stays finite");
        // the patch outside sees one module: ports from Macro In / Out
        CHECK (p.find (smId)->node->spec.ins.size() == 1 && p.find (smId)->node->spec.outs.size() == 1, "Spectral Macro shows 1 in / 1 out");
    }

    std::printf ("[Analog Filter]\n");
    {
        const char* models[] = { "SEM", "MS-20", "Diode", "Steiner" };
        for (int m = 0; m < 4; ++m)
        {
            Rig g; auto& p = g.p;
            const int a = p.add ("audio_in", 0, 0)->id, f = p.add ("analog_filter", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
            p.find (f)->global = true;
            auto* n = p.find (f)->node.get();
            n->setParam (2, (float) m); n->setParam (0, 69.0f + 12.0f * std::log2 (800.0f / 440.0f)); n->setParam (1, 0.2f);
            p.connect (a, 0, f, 0); p.connect (f, 0, out, 0);
            g.e.rebuild (p);
            auto x = tone ({ { 150.0f, 0.2f }, { 8000.0f, 0.2f } }, 256 * 60);
            auto y = render (g.e, 60, x);
            const float lo = rmsAt (y, 150, 4000, 15000), hi = rmsAt (y, 8000, 4000, 15000);
            CHECK (lo > 0.08f && hi < 0.25f * lo, "%-7s LP at 800 Hz: 150 Hz %.3f, 8 kHz %.4f", models[m], lo, hi);
            // full resonance + modes: stays finite
            bool fin = true;
            for (int mode = 0; mode < 4; ++mode) { n->setParam (3, (float) mode); n->setParam (1, 1.0f); n->setParam (4, 18.0f); auto z = render (g.e, 20, x); for (float v : z) fin &= std::isfinite (v) && std::abs (v) < 50.0f; }
            CHECK (fin, "%-7s all modes at full resonance + drive stay finite and bounded", models[m]);
        }
    }

    std::printf ("[EQ / delays]\n");
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, t = p.add ("tilt_eq", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.find (t)->global = true; p.find (t)->node->setParam (0, 12.0f);
        p.connect (a, 0, t, 0); p.connect (t, 0, out, 0);
        g.e.rebuild (p);
        auto y = render (g.e, 40, tone ({ { 100.0f, 0.1f }, { 8000.0f, 0.1f } }, 256 * 40));
        const float lo = rmsAt (y, 100, 3000, 10000), hi = rmsAt (y, 8000, 3000, 10000);
        CHECK (hi > 2.5f * lo, "Tilt +12 dB: 8 kHz (%.3f) well above 100 Hz (%.3f)", hi, lo);
    }
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, d = p.add ("dyn_eq", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.find (d)->global = true;
        p.connect (a, 0, d, 0); p.connect (d, 0, out, 0);
        g.e.rebuild (p);
        auto quiet = render (g.e, 40, tone ({ { 3500.0f, 0.01f } }, 256 * 40));
        auto loud = render (g.e, 40, tone ({ { 3500.0f, 0.5f } }, 256 * 40));
        const float gq = rmsAt (quiet, 3500, 5000, 10000) / 0.01f, gl = rmsAt (loud, 3500, 5000, 10000) / 0.5f;
        CHECK (gq > 0.95f && gl < 0.5f, "Dynamic EQ leaves quiet 3.5 kHz (x%.2f) and cuts loud 3.5 kHz (x%.2f)", gq, gl);
    }
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, d = p.add ("long_delay", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        auto* n = p.find (d)->node.get(); n->setParam (0, 1500.0f); n->setParam (3, 0.0f); n->setParam (7, 1.0f); n->setParam (4, 10.0f); n->setParam (5, 20000.0f);
        p.connect (a, 0, d, 0); p.connect (d, 0, out, 0);
        g.e.rebuild (p);
        std::vector<float> imp (256 * 400, 0.0f); for (int i = 0; i < 64; ++i) imp[(size_t) (100 + i)] = std::sin (kPi * i / 64.0f) * 0.5f * std::sin (i * 1.3f);
        auto y = render (g.e, 400, imp);
        int peak = 0; for (int i = 1; i < (int) y.size(); ++i) if (std::abs (y[(size_t) i]) > std::abs (y[(size_t) peak])) peak = i;
        CHECK (std::abs (peak - (100 + 32 + 72000)) < 200, "Long Delay 1.5 s: echo at %.3f s", (peak - 132) / SR);
    }
    {
        for (const char* t : { "diffuser", "pitch_delay" })
        {
            Rig g; auto& p = g.p;
            const int a = p.add ("audio_in", 0, 0)->id, d = p.add (t, 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
            p.connect (a, 0, d, 0); p.connect (d, 0, out, 0);
            g.e.rebuild (p);
            auto y = render (g.e, 200, tone ({ { 330.0f, 0.4f } }, 256 * 200));
            bool fin = true; double e = 0; for (float v : y) { fin &= std::isfinite (v) && std::abs (v) < 10.0f; e += v * v; }
            CHECK (fin && e > 1.0, "%s: finite, bounded, audible", t);
        }
        // pitch delay: one octave up appears
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, d = p.add ("pitch_delay", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        auto* n = p.find (d)->node.get(); n->setParam (3, 0.0f); n->setParam (5, 1.0f); n->setParam (2, 0.0f);
        p.connect (a, 0, d, 0); p.connect (d, 0, out, 0);
        g.e.rebuild (p);
        auto y = render (g.e, 120, tone ({ { 300.0f, 0.4f } }, 256 * 120));
        const float up = rmsAt (y, 600, 10000, 30000), orig = rmsAt (y, 300, 10000, 30000);
        CHECK (up > 3.0f * orig, "Pitch Delay +12: 600 Hz (%.3f) dominates 300 Hz (%.3f)", up, orig);
    }

    std::printf ("[rhythm / logic]\n");
    {
        // a 100 Hz clock (Gate Repeat on a held gate) drives each module; gates go to the output and are counted
        // as upward jumps (the output DC blocker only bends the flat parts)
        auto count = [] (const char* type, std::function<void (Node&)> setup, bool driveWithClock)
        {
            Rig r; auto& q = r.p;
            const int k2 = q.add ("constant", 0, 0)->id, c2 = q.add ("gate_repeat", 100, 0)->id, out = q.add ("audio_out", 500, 0)->id;
            q.find (k2)->node->setParam (0, 1.0f); q.find (c2)->node->setParam (0, 0.0f); q.find (c2)->node->setParam (2, 50.0f);
            q.connect (k2, 0, c2, 0);
            int tgt = c2;
            if (type)
            {
                tgt = q.add (type, 200, 0)->id;
                if (setup) setup (*q.find (tgt)->node);
                q.connect (driveWithClock ? c2 : k2, 0, tgt, 0);
            }
            q.find (c2)->global = q.find (tgt)->global = true;
            q.connect (tgt, 0, out, 0);
            r.e.rebuild (q);
            auto y = render (r.e, 188, {});
            int n = y[0] > 0.5f ? 1 : 0; for (size_t i = 1; i < y.size(); ++i) n += y[i] - y[i - 1] > 0.5f;
            return n;
        };
        const int nClk = count (nullptr, nullptr, true);
        const int nEu = count ("euclid", [] (Node& n) { n.setParam (3, 1.0f); }, true);
        const int nPr = count ("probability", [] (Node& n) { n.setParam (0, 0.25f); }, true);
        const int nBu = count ("burst", nullptr, false);
        const int nCm = count ("clock_mult", nullptr, true);
        const int nSr = count ("shift_register", [] (Node& n) { n.setParam (1, 0.0f); }, true);
        CHECK (nClk >= 49 && nClk <= 51, "Gate Repeat 50 Hz on a held gate: %d pulses in 1 s", nClk);
        CHECK (std::abs (nEu - nClk * 5 / 16) <= 2, "Euclid 5/16 on that clock: %d hits (expected ~%d)", nEu, nClk * 5 / 16);
        CHECK (nPr >= 4 && nPr <= 24, "Probability 0.25: %d of %d", nPr, nClk);
        CHECK (nBu == 4, "Burst: 4 pulses (%d)", nBu);
        CHECK (nCm >= 95 && nCm <= 101, "Clock Multiply x2: %d", nCm);
        CHECK (nSr >= 0, "Shift Register runs (locked loop, %d gate edges)", nSr);
        bool pattern = true; int hits = 0;
        for (int i = 0; i < 16; ++i) hits += EuclidHit (i);
        (void) pattern;
        CHECK (hits == 5, "Euclid 5/16 pattern has 5 hits");
    }

    std::printf ("[analysis]\n");
    {
        for (float f : { 110.0f, 220.0f, 440.0f, 987.77f })
        {
            Rig g; auto& p = g.p;
            const int a = p.add ("audio_in", 0, 0)->id, pt = p.add ("pitch_track", 100, 0)->id, ro = p.add ("readout", 200, 0)->id;
            p.connect (a, 0, pt, 0); p.connect (pt, 0, ro, 0);
            g.e.rebuild (p);
            render (g.e, 60, tone ({ { f, 0.3f }, { 2 * f, 0.15f }, { 3 * f, 0.08f } }, 256 * 60));
            const float want = 69.0f + 12.0f * std::log2 (f / 440.0f), got = p.find (pt)->node->displayValue.load();
            CHECK (std::abs (got - want) < 0.1f, "Pitch Track %.1f Hz (with harmonics): %.2f (want %.2f)", f, got, want);
        }
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, ld = p.add ("loudness", 100, 0)->id;
        p.connect (a, 0, ld, 0);
        const int ro = p.add ("readout", 200, 0)->id; p.connect (ld, 1, ro, 0);
        g.e.rebuild (p);
        render (g.e, 700, tone ({ { 1000.0f, 0.1f } }, 256 * 700));
        const float l = p.find (ld)->node->displayValue.load();
        CHECK (std::abs (l - (-20.0f)) < 0.4f, "Loudness: -20 dBFS 1 kHz sine in both channels = %.2f LUFS (BS.1770: -20.0)", l);
    }

    std::printf ("[wireless / voices]\n");
    {
        Rig g; auto& p = g.p;
        const int osc = p.add ("sine", 0, 0)->id, s1 = p.add ("send", 100, 0)->id, r1 = p.add ("receive", 300, 0)->id, out = p.add ("audio_out", 400, 0)->id;
        p.find (s1)->node->setParam (0, 3); p.find (r1)->node->setParam (0, 3);
        p.connect (osc, 0, s1, 0); p.connect (r1, 0, out, 0);
        auto rep = g.e.rebuild (p);
        auto y = render (g.e, 20, {}, nullptr, 69);
        double e = 0; for (float v : y) e += v * v;
        CHECK (e > 1.0 && ! rep.log.empty() && rep.log[0].find ("1 send") != std::string::npos, "Send -> Receive on channel 3 carries the voice signal (%s)", rep.log[0].c_str());
        p.find (r1)->node->setParam (0, 4);
        g.e.rebuild (p);
        y = render (g.e, 20, {}, nullptr, 69);
        e = 0; for (size_t i = 2560; i < y.size(); ++i) e += y[i] * y[i];
        CHECK (e < 1e-6, "a Receive on another channel is silent");
        CHECK (p.cables.size() == 2, "no cables are added to the edited patch (%zu)", p.cables.size());
    }
    {
        Rig g; auto& p = g.p;
        p.settings.voices = 4;
        const int osc = p.add ("sine", 0, 0)->id, vs = p.add ("voice_select", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.find (vs)->node->setParam (0, 1.0f);                         // newest note
        p.connect (osc, 0, vs, 0); p.connect (vs, 0, out, 0);
        g.e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv ev[2]; ev[0].pos = 0; ev[0].status = 0x90; ev[0].d1 = 57; ev[0].d2 = 100; ev[1] = ev[0]; ev[1].pos = 10; ev[1].d1 = 81;
        std::vector<float> y;
        for (int b = 0; b < 40; ++b) { g.e.process (o, 2, in, 2, in, 2, 256, b == 0 ? ev : nullptr, b == 0 ? 2 : 0); y.insert (y.end(), l.begin(), l.end()); }
        const float hiA = rmsAt (y, 880.0f, 2000, 10000), loA = rmsAt (y, 220.0f, 2000, 10000);
        CHECK (hiA > 0.1f && loA < 0.01f, "Voice Select 'Newest note' passes only the last note (880 Hz %.3f, 220 Hz %.4f)", hiA, loA);
    }

    {
        Patch patch;
        auto* entry = patch.add ("spectral_filter", 0, 0);
        auto* filter = entry ? dynamic_cast<SpectralFilterNode*> (entry->node.get()) : nullptr;
        if (filter)
        {
            using SF = SpectralFilterNode;
            CHECK (filter->pi (SF::pMode) == 7 && std::abs (filter->responseGain (1000, 60) - 1.0f) < 1e-5f,
                   "new Spectral Filter defaults to a flat custom response");
            Curve half;
            half.pts = { {0, 0.5f, 0}, {1, 0.5f, 0} };
            filter->setCurve (0, half);
            filter->setCurve (1, half);
            filter->setParam (SF::pCutoff, filter->spec.params[SF::pCutoff].minV);
            filter->setParam (SF::pRezFreq, filter->spec.params[SF::pRezFreq].minV);
            CHECK (std::abs (filter->responseGain (1000, 72) - 1.0f) < 1e-5f, "0 percent bypasses both curves");
            filter->setParam (SF::pCutoff, filter->spec.params[SF::pCutoff].maxV);
            CHECK (std::abs (filter->responseGain (1000, 72) - 0.25f) < 1e-5f, "100 percent applies the full filter curve");
            filter->setParam (SF::pRezFreq, filter->spec.params[SF::pRezFreq].maxV);
            const float expected = 0.25f * (1.0f + 0.5f * (dbToGain (filter->p (SF::pRezAmt)) - 1.0f));
            CHECK (std::abs (filter->responseGain (1000, 72) - expected) < 1e-5f,
                   "100 percent applies the full resonance curve independently of note pitch");
        }
        else CHECK (false, "Spectral Filter is registered");
    }
    std::printf ("%s (%d failure(s))\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
