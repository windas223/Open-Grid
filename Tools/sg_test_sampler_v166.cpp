// Spectra Grid v16.6 - Sampler engines: slices, Fragments, Cycles, vintage repitch, root detection, loop release, bell filter
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
#include <algorithm>
#include <thread>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* what) { std::printf ("  [%s] %s\n", ok ? "ok" : "FAIL", what); if (! ok) ++fails; }
static const float sr = 48000.0f;

struct Rig
{
    Engine e; Patch p; SamplerNode* sm = nullptr; int id = -1;
    Rig()
    {
        e.prepare (sr, 256);
        id = p.add ("sampler", 0, 0)->id;
        const int out = p.add ("audio_out", 200, 0)->id;
        p.connect (id, 0, out, 0);
        sm = dynamic_cast<SamplerNode*> (p.find (id)->node.get());
        sm->setParam (SamplerNode::pVel, 0.0f);
        sm->setParam (SamplerNode::pAttack, 0.1f);
    }
    // runs the module directly (no engine DC blocker): one note, held for holdBlocks
    std::vector<float> direct (int note, int holdBlocks, int blocks)
    {
        for (int k = 0; k < 6; ++k) { sm->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (2)); }
        sm->prepare (sr);
        GlobalInfo gi; gi.sampleRate = sr; gi.bpm = 120.0;
        VoiceInfo vi; vi.active = vi.gate = true; vi.note = note; vi.pitchStart = vi.pitchEnd = (float) note; vi.velocity = 0.8f; vi.age = 1;
        const int nIn = (int) sm->spec.ins.size();
        std::vector<std::vector<float>> ib ((size_t) nIn * 2, std::vector<float> (256, 0.0f));
        std::vector<float> ol (256), orr (256);
        std::vector<const float*> ip ((size_t) nIn * 2); std::vector<float*> op { ol.data(), orr.data() };
        for (size_t k = 0; k < ip.size(); ++k) ip[k] = ib[k].data();
        std::vector<float> y;
        for (int b = 0; b < blocks; ++b)
        {
            sm->beginBlock (gi);
            sm->updateSmoothing (1.0f);
            for (int k = 0; k < nIn; ++k)
            {
                const auto& ps = sm->spec.ins[(size_t) k];
                float v = ps.param >= 0 ? sm->p (ps.param) : 0.0f;
                if (k == 0) v = (float) note;
                if (k == 1) v = b < holdBlocks ? 1.0f : 0.0f;
                for (int ch = 0; ch < 2; ++ch) std::fill (ib[(size_t) k * 2 + ch].begin(), ib[(size_t) k * 2 + ch].end(), v);
            }
            vi.gate = b < holdBlocks;
            Ctx c; c.n = 256; c.sr = sr; c.voice = 0; c.vi = &vi; c.gi = &gi; c.perVoice = true;
            sm->process (c, ip.data(), op.data());
            y.insert (y.end(), ol.begin(), ol.end());
        }
        return y;
    }
    // plays notes (note, start block, length blocks) and returns the left output
    std::vector<float> play (std::vector<std::array<int, 3>> notes, int blocks)
    {
        for (int k = 0; k < 6; ++k) { sm->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (2)); }
        e.rebuild (p);
        sm->snapSmoothing();
        std::vector<float> y, l (256), r (256), z (256, 0.0f);
        float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        for (int b = 0; b < blocks; ++b)
        {
            std::vector<MidiEv> ev;
            for (auto& n : notes) { if (n[1] == b) ev.push_back ({ 0, 0x90, (uint8_t) n[0], 100 }); if (n[1] + n[2] == b) ev.push_back ({ 0, 0x80, (uint8_t) n[0], 0 }); }
            e.process (o, 2, in, 2, in, 2, 256, ev.empty() ? nullptr : ev.data(), (int) ev.size());
            y.insert (y.end(), l.begin(), l.end());
        }
        return y;
    }
};
static double rms (const std::vector<float>& y, int a, int b) { double s = 0; for (int i = a; i < b; ++i) s += (double) y[(size_t) i] * y[(size_t) i]; return std::sqrt (s / std::max (1, b - a)); }
// zero-crossing frequency estimate
static double freqOf (const std::vector<float>& y, int a, int b)
{
    int zc = 0; double first = -1, last = -1;
    for (int i = a + 1; i < b; ++i)
        if (y[(size_t) i - 1] <= 0.0f && y[(size_t) i] > 0.0f)
        {
            const double t = i - 1 + y[(size_t) i - 1] / (y[(size_t) i - 1] - y[(size_t) i]);
            if (first < 0) first = t; last = t; ++zc;
        }
    return zc > 1 ? (zc - 1) * sr / (last - first) : 0.0;
}

// strongest frequency in [lo, hi] (Goertzel scan, Hann window)
static double peakFreq (const std::vector<float>& y, int a, int b, double lo, double hi)
{
    double best = -1, bf = 0;
    for (double f = lo; f <= hi; f += 0.5)
    {
        double re = 0, im = 0; const int n = b - a;
        for (int i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * kPiD * i / n); re += y[(size_t) (a + i)] * w * std::cos (2 * kPiD * f * i / sr); im += y[(size_t) (a + i)] * w * std::sin (2 * kPiD * f * i / sr); }
        if (re * re + im * im > best) { best = re * re + im * im; bf = f; }
    }
    return bf;
}

int main()
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    std::printf ("=== Sampler v16.6 ===\n");
    // ---------------------------------------------------------------- root key detection
    {
        std::printf ("\n[root key detection]\n");
        for (double hz : { 110.0, 220.0, 261.63, 466.16, 1046.5 })
        {
            Rig r;
            std::vector<float> l ((size_t) sr), rr;
            double ph = 0;
            for (size_t i = 0; i < l.size(); ++i) { ph += hz / sr; ph -= std::floor (ph); l[i] = (float) ((2 * ph - 1) * 0.4 * std::exp (-(double) i / sr)); }
            rr = l;
            r.sm->setSample (l, rr, sr, "saw");
            const float m = r.sm->detectedRoot(), want = (float) (69.0 + 12.0 * std::log2 (hz / 440.0));
            std::printf ("  %7.2f Hz saw -> root %.2f (want %.2f)\n", hz, m, want);
            check (std::abs (m - want) < 0.08f, "pitch detected within 8 cents");
            r.sm->applyDetectedRoot();
            check (std::abs (r.sm->p (SamplerNode::pRoot) + r.sm->p (SamplerNode::pFine) * -0.01f - want) < 0.08f, "Root + Fine set from the detection");
        }
    }
    // a drum loop with 8 hits, one bar at 120 BPM (2 s)
    std::vector<float> loopL ((size_t) (2 * sr), 0.0f);
    std::vector<int> hits;
    std::mt19937 rng (5); std::normal_distribution<float> nd (0.0f, 1.0f);
    for (int k = 0; k < 8; ++k)
    {
        const int at = (int) (k * 0.25 * sr) + (k == 3 ? 900 : 0);
        hits.push_back (at);
        const bool kick = k % 2 == 0;
        for (int i = 0; i < (int) (0.2 * sr) && at + i < (int) loopL.size(); ++i)
        {
            const float t = i / sr;
            loopL[(size_t) (at + i)] += kick ? 0.8f * std::sin (kTwoPi * (55.0f + 90.0f * std::exp (-t * 30.0f)) * t) * std::exp (-t * 12.0f)
                                             : 0.5f * nd (rng) * std::exp (-t * 35.0f);
        }
    }
    // ---------------------------------------------------------------- slices
    {
        std::printf ("\n[slices]\n");
        Rig r;
        r.sm->setSample (loopL, loopL, sr, "loop");
        r.sm->setParam (SamplerNode::pSliceMode, 4.0f);      // equal
        r.sm->setParam (SamplerNode::pSlices, 8.0f);
        r.sm->setParam (SamplerNode::pRelease, 2.0f);
        // note 36 + 5 -> slice 5 = 1.25 s .. 1.5 s
        auto y = r.direct (41, 40, 60);
        // compare with the source segment
        double err = 0, ref = 0;
        const int s5 = r.sm->uiSlices() && r.sm->uiSlices()->count > 5 ? (int) r.sm->uiSlices()->starts[5] : 0;
        for (int i = 200; i < (int) (0.2 * sr); ++i) { const double d = y[(size_t) i] - loopL[(size_t) (s5 + i)]; err += d * d; ref += (double) loopL[(size_t) (s5 + i)] * loopL[(size_t) (s5 + i)]; }
        std::printf ("  equal slices: key F1 (slice 6) plays 1.25..1.5 s of the loop, error %.1f dB\n", 10 * std::log10 (err / (ref + 1e-20) + 1e-20));
        check (err < ref * 1e-4, "equal slice plays its part of the sample, at original pitch");
        const double after = rms (y, (int) (0.26 * sr), (int) (0.3 * sr));
        std::printf ("  after the slice: rms %.2e\n", after);
        check (after < 1e-4, "the slice stops at its end (no bleed into the next slice)");
        auto yOut = r.play ({ { 30, 0, 20 } }, 30);
        check (rms (yOut, 0, (int) yOut.size()) < 1e-6, "keys below Slice Key are silent");

        // onsets
        r.sm->setParam (SamplerNode::pSliceMode, 1.0f);
        r.sm->setParam (SamplerNode::pSlices, 16.0f);
        const bool ready = r.sm->waitForAnalysis (20000);
        r.sm->collectGarbage();
        const auto* t = r.sm->uiSlices();
        int matched = 0;
        if (t) for (int h : hits) for (double st : t->starts) if (std::abs (st - h) < 0.004 * sr) { ++matched; break; }
        std::printf ("  onset slices: %d slices, %d of 8 hits matched within 4 ms (analysis %s)\n", t ? t->count : 0, matched, ready ? "ready" : "not ready");
        check (ready && t && matched == 8 && t->count == 8, "onset slicing finds every hit and nothing else (sample-accurate)");
        // grid
        r.sm->setParam (SamplerNode::pSliceMode, 3.0f);     // 1/8
        r.sm->collectGarbage();
        t = r.sm->uiSlices();
        std::printf ("  1/8 grid: %d slices, first %.0f, second %.0f (samples)\n", t ? t->count : 0, t && t->count ? t->starts[0] : -1.0, t && t->count > 1 ? t->starts[1] : -1.0);
        check (t && t->count == 8 && std::abs (t->starts[1] - 0.25 * sr) < 0.003 * sr, "1/8-note grid from the detected tempo (120 BPM: 8 slices of 0.25 s)");
    }
    // a sustained 220 Hz tone
    std::vector<float> tone ((size_t) (2 * sr));
    { double ph = 0; for (auto& v : tone) { ph += 220.0 / sr; ph -= std::floor (ph); v = (float) (0.5 * std::sin (kTwoPi * ph) + 0.2 * std::sin (2 * kTwoPi * ph)); } }
    // ---------------------------------------------------------------- Fragments
    {
        std::printf ("\n[Fragments]\n");
        Rig r;
        r.sm->setSample (tone, tone, sr, "tone");
        r.sm->setParam (SamplerNode::pRoot, 57.0f);
        r.sm->setParam (SamplerNode::pEngine, 1.0f);
        r.sm->setParam (SamplerNode::pSpread, 0.0f); r.sm->setParam (SamplerNode::pSpray, 0.0f);
        r.sm->setParam (SamplerNode::pGrainSize, 60.0f); r.sm->setParam (SamplerNode::pDensity, 40.0f);
        auto y = r.direct (69, 150, 160);                    // an octave up
        const double f = peakFreq (y, (int) (0.3 * sr), (int) (0.6 * sr), 300, 600), lv = rms (y, (int) (0.3 * sr), (int) (0.7 * sr));
        std::printf ("  note +12: %.1f Hz, level %.3f\n", f, lv);
        check (std::abs (f - 440.0) < 2.0 && lv > 0.05, "grains play the pitch of the key (time independent)");
        bool finite = true; for (float v : y) finite &= std::isfinite (v);
        check (finite, "finite output");
    }
    // ---------------------------------------------------------------- Cycles
    {
        std::printf ("\n[Cycles]\n");
        Rig r;
        r.sm->setSample (tone, tone, sr, "tone");
        r.sm->setParam (SamplerNode::pRoot, 57.0f);
        r.sm->setParam (SamplerNode::pEngine, 2.0f);
        auto y = r.play ({ { 76, 0, 100 } }, 110);                    // E5
        const double want = 440.0 * std::exp2 ((76 - 69) / 12.0);
        const double f = freqOf (y, (int) (0.2 * sr), (int) (0.5 * sr));
        float jump = 0; for (int i = (int) (0.2 * sr); i < (int) (0.5 * sr); ++i) jump = std::max (jump, std::abs (y[(size_t) i] - y[(size_t) i - 1]));
        const double maxSlope = 2.0 * kPiD * want / sr * 0.7 * 1.6;     // the waveform's own slope, with margin
        std::printf ("  key E5: %.2f Hz (want %.2f), largest step %.4f (smooth limit %.4f)\n", f, want, jump, maxSlope);
        check (std::abs (f - want) < 1.0, "single cycle plays at the key's pitch");
        check (jump < maxSlope, "seamless cycle loop (no clicks)");
    }
    // ---------------------------------------------------------------- vintage repitch
    {
        std::printf ("\n[Character]\n");
        Rig r;
        r.sm->setSample (tone, tone, sr, "tone");
        r.sm->setParam (SamplerNode::pRoot, 57.0f);
        r.sm->setParam (SamplerNode::pCharacter, 1.0f);
        r.sm->setParam (SamplerNode::pLevel, 1.0f);
        auto y = r.direct (57, 40, 40);
        int onGrid = 0, total = 0;
        for (int i = (int) (0.05 * sr); i < (int) (0.2 * sr); ++i) { const float q = y[(size_t) i] * 2048.0f; onGrid += std::abs (q - std::round (q)) < 1e-3f; ++total; }
        int holds = 0; for (int i = (int) (0.05 * sr); i < (int) (0.2 * sr); ++i) holds += y[(size_t) i] == y[(size_t) i - 1];
        std::printf ("  SP 12-bit: %d%% of samples on the 12-bit grid, %d%% held (26 kHz clock)\n", onGrid * 100 / total, holds * 100 / total);
        check (onGrid * 100 / total > 97 && holds * 100 / total > 35, "12-bit levels, sample-and-hold at the hardware rate");
        r.sm->setParam (SamplerNode::pCharacter, 3.0f);
        auto t = r.play ({ { 57, 0, 80 } }, 80);
        const double f = freqOf (t, (int) (0.1 * sr), (int) (0.4 * sr));
        std::printf ("  Tape: %.2f Hz (wow / flutter around 220)\n", f);
        check (std::abs (f - 220.0) < 1.5 && rms (t, (int) (0.1 * sr), (int) (0.4 * sr)) > 0.1, "tape keeps the pitch (with wow and flutter)");
    }
    // ---------------------------------------------------------------- loop release
    {
        std::printf ("\n[Loop release]\n");
        std::vector<float> one ((size_t) sr);
        { double ph = 0; for (auto& v : one) { ph += 330.0 / sr; ph -= std::floor (ph); v = (float) (0.5 * std::sin (kTwoPi * ph)); } }
        Rig r;
        r.sm->setSample (one, one, sr, "one");
        r.sm->setParam (SamplerNode::pRoot, 60.0f);
        r.sm->setParam (SamplerNode::pLoop, 1.0f); r.sm->setParam (SamplerNode::pLoopStart, 0.2f); r.sm->setParam (SamplerNode::pLoopEnd, 0.4f);
        r.sm->setParam (SamplerNode::pRelease, 8000.0f);
        auto keep = r.play ({ { 60, 0, 40 } }, 400);            // released after 0.21 s, long release tail
        r.sm->setParam (SamplerNode::pLoopRel, 1.0f);
        auto toEnd = r.play ({ { 60, 0, 40 } }, 400);
        const double keepLate = rms (keep, (int) (1.6 * sr), (int) (1.9 * sr)), endLate = rms (toEnd, (int) (1.6 * sr), (int) (1.9 * sr));
        std::printf ("  1.6 s after the start: keep looping %.3f, play to end %.5f\n", keepLate, endLate);
        check (keepLate > 0.05 && endLate < 1e-4, "Play to end leaves the loop on release and stops at the sample end");
    }
    // ---------------------------------------------------------------- bell
    {
        std::printf ("\n[Bell filter]\n");
        std::vector<float> k1 ((size_t) sr);
        { double ph = 0; for (auto& v : k1) { ph += 1000.0 / sr; ph -= std::floor (ph); v = (float) (0.1 * std::sin (kTwoPi * ph)); } }
        Rig r;
        r.sm->setSample (k1, k1, sr, "1k");
        r.sm->setParam (SamplerNode::pRoot, 60.0f);
        auto flat = r.direct (60, 60, 60);
        r.sm->setParam (SamplerNode::pBellGain, 12.0f);
        auto boost = r.direct (60, 60, 60);
        const double g = 20 * std::log10 (rms (boost, (int) (0.1 * sr), (int) (0.3 * sr)) / rms (flat, (int) (0.1 * sr), (int) (0.3 * sr)));
        std::printf ("  +12 dB bell at 1 kHz on a 1 kHz tone: %+.2f dB\n", g);
        check (std::abs (g - 12.0) < 0.3, "bell filter gain");
    }
    // ---------------------------------------------------------------- default path unchanged
    {
        std::printf ("\n[Classic path]\n");
        Rig r;
        r.sm->setSample (tone, tone, sr, "tone");
        r.sm->setParam (SamplerNode::pRoot, 60.0f);
        auto y = r.direct (60, 40, 40);
        double err = 0; for (int i = 100; i < (int) (0.2 * sr); ++i) { const double d = y[(size_t) i] - tone[(size_t) i]; err = std::max (err, std::abs (d)); }
        std::printf ("  note at the root plays the file: max error %.2e\n", err);
        check (err < 1e-5, "Sample engine at defaults = the file (unchanged behaviour)");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails;
}
