// =============================================================================
//  Spectra Grid - offline engine test & benchmark (no JUCE needed)
//  build: g++ -std=c++20 -O2 -pthread -I../Source/Core ../Source/Core/*.cpp sg_bench.cpp -o sg_bench
// =============================================================================
#include "SGEngine.h"
#include "SGSpectralNodes.h"
#include "SGNodesExt.h"
#include "SGSequencer.h"
#include "SGNodesV5.h"
#include "SGCppNode.h"
#include "SGFaultGuard.h"
#include "SGResonator.h"
#include "SGCodeAssist.h"
#include <chrono>
#include <cstdio>
#include <set>
#ifndef SG_BENCH_CORE_DIR
 #define SG_BENCH_CORE_DIR "Source/Core"
#endif
#if ! defined(_WIN32)
 #include <dlfcn.h>
 #include <fstream>
 #include <unistd.h>
#endif

using namespace sg;
using Clock = std::chrono::steady_clock;

static int failures = 0;
#define CHECK(c, ...) do { if (! (c)) { ++failures; std::printf ("  FAIL: " __VA_ARGS__); std::printf ("\n"); } } while (0)

struct RenderResult { double seconds = 0, realtime = 0, peak = 0, rms = 0; bool finite = true; std::vector<float> L, R; };

static RenderResult render (Engine& e, double secs, double sr, int hostBlock, bool chords, const std::vector<float>* input = nullptr)
{
    RenderResult r;
    const int total = (int) (secs * sr);
    std::vector<float> l ((size_t) hostBlock), rr ((size_t) hostBlock), il ((size_t) hostBlock), ir ((size_t) hostBlock);
    float* out[2] { l.data(), rr.data() };
    const float* in[2] { il.data(), ir.data() };
    const int chord[4] = { 48, 55, 60, 64 };
    const auto t0 = Clock::now();
    double sumsq = 0;
    Rng noise (5);
    for (int pos = 0; pos < total; pos += hostBlock)
    {
        const int n = std::min (hostBlock, total - pos);
        std::vector<MidiEv> ev;
        const int beat = (int) (sr * 0.5);
        if (chords)
        {
            const int k = pos / beat, off = pos % beat;
            if (off < n || pos == 0)
            {
                const int at = pos == 0 ? 0 : beat - (pos % beat == 0 ? beat : pos % beat);
                (void) at;
                for (int j = 0; j < 4; ++j) ev.push_back ({ 0, 0x80, (uint8_t) (chord[j] + ((k + 3) % 4) * 2), 0 });
                for (int j = 0; j < 4; ++j) ev.push_back ({ 0, 0x90, (uint8_t) (chord[j] + (k % 4) * 2), 100 });
            }
        }
        for (int i = 0; i < n; ++i)
        {
            const float x = input ? (*input)[(size_t) ((pos + i) % (int) input->size())] : noise.nextBi() * 0.2f;
            il[(size_t) i] = ir[(size_t) i] = x;
        }
        e.process (out, 2, in, 2, in, 2, n, ev.data(), (int) ev.size());
        for (int i = 0; i < n; ++i)
        {
            for (float v : { l[(size_t) i], rr[(size_t) i] })
            {
                if (! std::isfinite (v)) r.finite = false;
                r.peak = std::max (r.peak, (double) std::abs (v));
                sumsq += (double) v * v;
            }
            r.L.push_back (l[(size_t) i]); r.R.push_back (rr[(size_t) i]);
        }
    }
    r.seconds = std::chrono::duration<double> (Clock::now() - t0).count();
    r.realtime = secs / r.seconds;
    r.rms = std::sqrt (sumsq / (2.0 * total));
    return r;
}

static void writeWav (const char* path, const std::vector<float>& L, const std::vector<float>& R, int sr)
{
    FILE* f = std::fopen (path, "wb"); if (! f) return;
    const uint32_t n = (uint32_t) L.size(), dataBytes = n * 4;
    auto w32 = [&] (uint32_t v) { std::fwrite (&v, 4, 1, f); };
    auto w16 = [&] (uint16_t v) { std::fwrite (&v, 2, 1, f); };
    std::fwrite ("RIFF", 1, 4, f); w32 (36 + dataBytes); std::fwrite ("WAVEfmt ", 1, 8, f);
    w32 (16); w16 (1); w16 (2); w32 ((uint32_t) sr); w32 ((uint32_t) sr * 4); w16 (4); w16 (16);
    std::fwrite ("data", 1, 4, f); w32 (dataBytes);
    for (uint32_t i = 0; i < n; ++i)
        for (float v : { L[i], R[i] }) { const int16_t s = (int16_t) std::lround (clampf (v, -1.0f, 1.0f) * 32767.0f); std::fwrite (&s, 2, 1, f); }
    std::fclose (f);
}

int main()
{
    const double sr = 48000.0;
    auto& R = Registry::get();
    std::printf ("Spectra Grid engine test\n");
    std::printf ("Modules registered: %d\n", (int) R.all().size());
    {
        Engine e;
        const auto& si = e.systemInfo();
        std::printf ("CPU: %s | logical %d physical %d | SSE2 %d AVX %d AVX2 %d AVX512 %d | auto threads %d\n",
                     si.cpuName.c_str(), si.logicalCores, si.physicalCores, si.sse2, si.avx, si.avx2, si.avx512, e.autoThreadCount() + 1);
    }

    // ------------------------------------------------------------------ 1. every module
    std::printf ("\n[1] Per-module smoke test (1 s, 4-note chords, each module -> Audio Out)\n");
    int dcChecked = 0; double dcWorst = 0;
    for (auto& t : R.all())
    {
        const auto& sp = t->spec;
        if (sp.isAudioOut) continue;
        Engine e; e.prepare (sr, 256);
        Patch p; p.settings.voices = 8; p.settings.threads = 1;
        auto* out = p.add ("audio_out", 600, 0);
        auto* nd = p.add (sp.id, 300, 0);
        CHECK (nd != nullptr, "create %s", sp.id.c_str());
        if (! nd) continue;
        // feed audio-ish inputs from a saw so effects get signal
        if (! sp.ins.empty())
        {
            auto* src = p.add ("saw", 0, 0);
            int nAudio = 0; for (auto& pi_ : sp.ins) if (pi_.type == SigType::Audio) ++nAudio;
            src->node->setParam (2, nd->global ? 0.1f : 0.8f / (float) std::max (1, nAudio));
            for (int i = 0; i < (int) sp.ins.size(); ++i)
                if (sp.ins[(size_t) i].type == SigType::Audio) p.connect (src->id, 0, nd->id, i);
        }
        if (! sp.outs.empty())
        {
            auto* vca = p.add ("mul", 450, 0);
            p.connect (nd->id, 0, vca->id, 0);
            vca->node->setParam (0, sp.outs[0].type == SigType::Audio ? (nd->global ? 0.1f : 1.0f) : 0.05f);
            p.connect (vca->id, 0, out->id, 0);
        }
        auto rep = e.rebuild (p);
        auto res = render (e, 1.0, sr, 256, true);
        CHECK (res.finite, "%s produced NaN/Inf", sp.id.c_str());
        if (! sp.outs.empty() && sp.outs[0].type == SigType::Audio && sp.id != "karplus" && sp.id != "comb" && sp.id != "modal")   // resonators fed by 8 saw voices reach the clamp
            CHECK (res.peak < 8.0, "%s peak %.2f", sp.id.c_str(), res.peak);
        double dc = 0;
        // settled window: the last quarter second (chords change every 0.5 s; the DC blocker needs ~0.15 s)
        const size_t w0 = res.L.size() * 3 / 4;
        for (size_t i = w0; i < res.L.size(); ++i) dc += res.L[i];
        dc /= (double) std::max<size_t> (1, res.L.size() - w0);
        if (! sp.outs.empty() && sp.outs[0].type == SigType::Audio && ! sp.keepDC)
        {
            CHECK (std::abs (dc) < 0.06 * std::max (0.25, res.rms), "%s DC offset %.4f", sp.id.c_str(), dc);
            ++dcChecked; dcWorst = std::max (dcWorst, std::abs (dc));
        }
        std::printf ("  %-16s %-14s peak %6.3f rms %6.3f dc %+.4f %7.1fx realtime\n", sp.id.c_str(), categoryName (sp.cat), res.peak, res.rms, dc, res.realtime);
    }

    std::printf ("  DC-free audio outputs: %d modules checked, worst |DC| %.5f\n", dcChecked, dcWorst);

    // ------------------------------------------------------------------ 2. big synth patch
    std::printf ("\n[2] Large poly patch: 4 oscillator engines per voice + filters + FX, 16 voices\n");
    auto buildBig = [] (Patch& p, int threads, bool mt)
    {
        p.clear();
        p.settings.voices = 16; p.settings.threads = threads; p.settings.multiThreaded = mt; p.settings.cpuGuard = false;
        auto* note = p.add ("note_in", 0, 0);
        auto* so  = p.add ("spectral_osc", 200, 0);
        auto* wt  = p.add ("wavetable", 200, 100);
        auto* pd  = p.add ("phase_dist", 200, 200);
        auto* ad  = p.add ("additive", 200, 300);
        auto* gr  = p.add ("granular", 200, 400); gr->global = false;
        auto* mix = p.add ("mixer4", 400, 0);
        auto* lad = p.add ("ladder", 550, 0);
        auto* env = p.add ("adsr", 400, 200);
        auto* vca = p.add ("vca", 700, 0);
        auto* lfo = p.add ("lfo", 0, 300);
        auto* dly = p.add ("delay", 850, 0);
        auto* rev = p.add ("reverb", 1000, 0);
        auto* lim = p.add ("limiter", 1150, 0);
        auto* out = p.add ("audio_out", 1300, 0);
        wt->node->setParam (8, 4);       // 4-voice unison
        so->node->setParam (11, 0.5f);   // comb depth
        p.connect (note->id, 0, so->id, 0); p.connect (note->id, 0, wt->id, 0);
        p.connect (lfo->id, 0, so->id, 5); p.connect (lfo->id, 0, wt->id, 3);
        p.connect (so->id, 0, mix->id, 0); p.connect (wt->id, 0, mix->id, 1); p.connect (pd->id, 0, mix->id, 2); p.connect (ad->id, 0, mix->id, 3);
        p.connect (mix->id, 0, gr->id, 0);
        p.connect (gr->id, 0, lad->id, 0);
        p.connect (lad->id, 0, vca->id, 0); p.connect (env->id, 0, vca->id, 1);
        p.connect (vca->id, 0, dly->id, 0); p.connect (dly->id, 0, rev->id, 0); p.connect (rev->id, 0, lim->id, 0); p.connect (lim->id, 0, out->id, 0);
        p.find (gr->id)->node->setParam (12, 0.5f);
        for (auto& n : p.nodes) if (n.type == "mixer4") for (int k = 0; k < 4; ++k) n.node->setParam (k, -9.0f);
    };
    const int chordNotes[] = { 36, 43, 48, 52, 55, 60, 64, 67, 71, 72, 74, 76, 79, 83, 84, 88 };
    auto renderBig = [&] (Engine& e, double secs, int block)
    {
        RenderResult r;
        std::vector<float> l ((size_t) block), rr ((size_t) block), z ((size_t) block, 0.0f);
        float* o[2] { l.data(), rr.data() }; const float* in[2] { z.data(), z.data() };
        const int total = (int) (secs * sr);
        std::vector<MidiEv> on; for (int k : chordNotes) on.push_back ({ 0, 0x90, (uint8_t) k, 90 });
        const auto t0 = Clock::now();
        for (int pos = 0; pos < total; pos += block)
        {
            const int n = std::min (block, total - pos);
            e.process (o, 2, in, 2, in, 2, n, pos == 0 ? on.data() : nullptr, pos == 0 ? (int) on.size() : 0);
            for (int i = 0; i < n; ++i) { r.L.push_back (l[(size_t) i]); r.R.push_back (rr[(size_t) i]); if (! std::isfinite (l[(size_t) i])) r.finite = false; r.peak = std::max (r.peak, (double) std::abs (l[(size_t) i])); }
        }
        r.seconds = std::chrono::duration<double> (Clock::now() - t0).count();
        r.realtime = secs / r.seconds;
        return r;
    };
    RenderResult serialRes, mtRes;
    {
        Engine e; e.prepare (sr, 512); Patch p; buildBig (p, 1, false);
        auto rep = e.rebuild (p);
        for (auto& l : rep.log) std::printf ("    %s\n", l.c_str());
        for (auto& w : rep.warnings) std::printf ("    warning: %s\n", w.c_str());
        renderBig (e, 0.5, 512);   // warm-up (profiling estimates)
        serialRes = renderBig (e, 4.0, 512);
        std::printf ("  serial      : %.2fx realtime, load %.0f%%, peak %.3f, voices %d\n", serialRes.realtime, e.stats.cpuLoad.load() * 100.0, serialRes.peak, e.stats.activeVoices.load());
        CHECK (serialRes.finite, "big patch NaN");
    }
    {
        Engine e; e.prepare (sr, 512); Patch p; buildBig (p, -1, true);
        e.rebuild (p);
        renderBig (e, 0.5, 512);
        mtRes = renderBig (e, 4.0, 512);
        std::printf ("  multithread : %.2fx realtime, load %.0f%%, threads %d, mode %d\n", mtRes.realtime, e.stats.cpuLoad.load() * 100.0, e.stats.threadsUsed.load(), e.stats.parallelMode.load());
        CHECK (mtRes.finite, "big patch MT NaN");
        writeWav ("big_patch.wav", mtRes.L, mtRes.R, (int) sr);
    }
    {
        // determinism: serial and parallel must be identical (fresh engines, same input)
        Engine a; a.prepare (sr, 512); Patch pa; buildBig (pa, 1, false); a.rebuild (pa);
        Engine b; b.prepare (sr, 512); Patch pb; buildBig (pb, -1, true); b.rebuild (pb);
        auto ra = renderBig (a, 1.5, 512), rb = renderBig (b, 1.5, 512);
        double maxDiff = 0; for (size_t i = 0; i < ra.L.size(); ++i) maxDiff = std::max (maxDiff, (double) std::abs (ra.L[i] - rb.L[i]));
        std::printf ("  serial vs multithreaded max difference: %.3g\n", maxDiff);
        CHECK (maxDiff < 1e-4, "serial/parallel mismatch %.3g", maxDiff);
    }

    // ------------------------------------------------------------------ 3. compiler features
    std::printf ("\n[3] Compiler: cycles, pruning, domains\n");
    {
        Engine e; e.prepare (sr, 256); Patch p;
        auto* a = p.add ("saw", 0, 0); auto* f = p.add ("svf", 100, 0); auto* m = p.add ("add", 200, 0);
        auto* dead = p.add ("lfo", 0, 200); auto* out = p.add ("audio_out", 300, 0);
        (void) dead;
        p.connect (a->id, 0, m->id, 0); p.connect (m->id, 0, f->id, 0); p.connect (f->id, 0, m->id, 1);   // cycle
        p.connect (f->id, 0, out->id, 0);
        auto rep = e.rebuild (p);
        std::printf ("    feedback cables %d, live %d, pruned %d\n", rep.numFeedback, rep.numLive, rep.numPruned);
        CHECK (rep.numFeedback == 1, "cycle detection");
        CHECK (rep.numPruned == 1, "pruning");
        auto res = render (e, 0.5, sr, 256, true);
        CHECK (res.finite, "cycle patch NaN");
    }
    {
        Engine e; e.prepare (sr, 256); Patch p;
        auto* a = p.add ("saw", 0, 0); auto* fb = p.add ("feedback", 100, 0); auto* m = p.add ("mixer4", 200, 0);
        auto* d = p.add ("delay", 300, 0); auto* out = p.add ("audio_out", 400, 0);
        p.connect (a->id, 0, m->id, 0); p.connect (fb->id, 0, m->id, 1); p.connect (m->id, 0, d->id, 0);
        p.connect (d->id, 0, fb->id, 0); p.connect (d->id, 0, out->id, 0);
        auto rep = e.rebuild (p);
        std::printf ("    explicit Feedback module: auto feedback cables %d (expected 0)\n", rep.numFeedback);
        CHECK (rep.numFeedback == 0, "feedback module breaks cycle");
        auto res = render (e, 0.5, sr, 256, true);
        CHECK (res.finite, "feedback patch NaN");
    }
    {
        // voice-invariant hoisting: LFO -> Scale -> Delay time (global) must leave the voice loop
        Engine e; e.prepare (sr, 256); Patch p;
        auto* osc = p.add ("saw", 0, 0); auto* lfo = p.add ("lfo", 0, 100); auto* map = p.add ("map", 100, 100);
        auto* d = p.add ("delay", 200, 0); auto* out = p.add ("audio_out", 300, 0);
        map->node->setParam (0, 50.0f); map->node->setParam (1, 200.0f);
        p.connect (osc->id, 0, d->id, 0); p.connect (lfo->id, 0, map->id, 0); p.connect (map->id, 0, d->id, 1); p.connect (d->id, 0, out->id, 0);
        auto rep = e.rebuild (p);
        const bool ok = rep.domains[lfo->id] == Domain::Pre && rep.domains[map->id] == Domain::Pre && rep.domains[osc->id] == Domain::Voice;
        std::printf ("    hoisting: lfo=%d map=%d osc=%d (0=pre,1=voice,2=post)\n", (int) rep.domains[lfo->id], (int) rep.domains[map->id], (int) rep.domains[osc->id]);
        CHECK (ok, "voice-invariant hoisting");
        auto res = render (e, 0.5, sr, 256, true);
        CHECK (res.finite, "hoist patch NaN");
    }
    {
        // effect patch: audio in -> granular (live) -> reverb -> out
        Engine e; e.prepare (sr, 256); Patch p;
        auto* in = p.add ("audio_in", 0, 0); auto* g = p.add ("granular", 100, 0); auto* rv = p.add ("reverb", 200, 0); auto* out = p.add ("audio_out", 300, 0);
        p.connect (in->id, 0, g->id, 0); p.connect (g->id, 0, rv->id, 0); p.connect (rv->id, 0, out->id, 0);
        std::vector<float> sine (48000); for (int i = 0; i < 48000; ++i) sine[(size_t) i] = 0.5f * std::sin (kTwoPi * 220.0f * i / 48000.0f);
        auto rep = e.rebuild (p);
        auto res = render (e, 1.0, sr, 256, false, &sine);
        std::printf ("    FX patch (granular live): peak %.3f rms %.3f, %.1fx realtime\n", res.peak, res.rms, res.realtime);
        CHECK (res.finite && res.rms > 0.01, "granular FX patch silent or NaN");
    }

    // ------------------------------------------------------------------ 4. spectral checks
    std::printf ("\n[4] Spectral oscillator band-limiting\n");
    {
        Engine e; e.prepare (sr, 256); Patch p;
        auto* so = p.add ("spectral_osc", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        p.connect (so->id, 0, out->id, 0);
        e.rebuild (p);
        // play a very high note: aliasing would create energy far from harmonics
        std::vector<float> l (4096), r (4096), z (4096, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv on { 0, 0x90, 112, 100 };   // ~5.3 kHz: only 4 partials below Nyquist
        e.process (o, 2, in, 2, in, 2, 4096, &on, 1);
        e.process (o, 2, in, 2, in, 2, 4096, nullptr, 0);
        std::vector<std::complex<float>> buf (4096);
        for (int i = 0; i < 4096; ++i) { const float w = 0.5f - 0.5f * std::cos (kTwoPi * i / 4095.0f); buf[(size_t) i] = { l[(size_t) i] * w, 0 }; }
        FFT::get (4096).perform (buf.data(), false);
        const float f0 = pitchToFreq (112);
        double harm = 0, other = 0;
        for (int k = 1; k < 2048; ++k)
        {
            const float hz = (float) k * (float) sr / 4096.0f;
            const float rel = hz / f0; const float d = std::abs (rel - std::round (rel));
            const double pw = std::norm (buf[(size_t) k]);
            if (d * f0 < 60.0f && std::round (rel) >= 1) harm += pw; else other += pw;
        }
        const double ratioDb = 10.0 * std::log10 (other / std::max (harm, 1e-20));
        std::printf ("    non-harmonic (alias) energy relative to harmonics: %.1f dB\n", ratioDb);
        CHECK (ratioDb < -50.0, "aliasing too high");
    }


    // ------------------------------------------------------------------ 5. v2 modules
    std::printf ("\n[5] v2 modules\n");
    auto spectrumOf = [] (const std::vector<float>& x, size_t off) {
        std::vector<std::complex<float>> b (8192);
        for (int i = 0; i < 8192; ++i) { const float w = 0.5f - 0.5f * std::cos (kTwoPi * i / 8191.0f); b[(size_t) i] = { x[off + (size_t) i] * w, 0 }; }
        FFT::get (8192).perform (b.data(), false);
        std::vector<double> p (4096); for (int k = 0; k < 4096; ++k) p[(size_t) k] = std::norm (b[(size_t) k]); return p; };
    auto aliasDb = [&] (const std::vector<float>& x, float f0) {
        auto p = spectrumOf (x, x.size() - 8200);
        double h = 0, o = 0;
        for (int k = 2; k < 4096; ++k) { const float hz = k * 48000.0f / 8192.0f; const float rel = hz / f0; const float d = std::abs (rel - std::round (rel));
            if (d * f0 < 25.0f && std::round (rel) >= 1) h += p[(size_t) k]; else o += p[(size_t) k]; }
        return 10.0 * std::log10 (o / std::max (h, 1e-20)); };
    auto renderNote = [&] (Patch& p, int note, int blocks, std::vector<float>& outL) {
        Engine e; e.prepare (sr, 256); e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv on { 0, 0x90, (uint8_t) note, 100 };
        for (int b = 0; b < blocks; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); outL.insert (outL.end(), l.begin(), l.end()); } };
    {
        double res[2];
        for (int osI = 0; osI < 2; ++osI)
        {
            Patch p; auto* f = p.add ("fm3", 0, 0); auto* out = p.add ("audio_out", 100, 0);
            f->node->setParam (6, osI == 0 ? 0.0f : 2.0f);   // 1x vs 4x
            f->node->setParam (5, 0.0f);
            f->node->setParam (12, 0.35f); f->node->setParam (11, 3.0f); f->node->setParam (15, 2.0f); f->node->setParam (16, 0.25f);
            p.connect (f->id, 0, out->id, 0);
            std::vector<float> y; renderNote (p, 96, 120, y);
            res[osI] = aliasDb (y, pitchToFreq (96));
        }
        std::printf ("    FM3 alias energy  1x: %.1f dB   4x: %.1f dB\n", res[0], res[1]);
        CHECK (res[1] < res[0] - 10.0, "FM3 oversampling does not reduce aliasing");
    }
    {
        // through-zero linear FM on a saw (negative frequencies) must stay finite
        Patch p; auto* m = p.add ("sine", 0, 0); auto* c = p.add ("saw", 100, 0); auto* out = p.add ("audio_out", 200, 0);
        int fmPort = -1; for (int i = 0; i < (int) c->node->spec.ins.size(); ++i) if (c->node->spec.ins[(size_t) i].name == "FM") fmPort = i;
        int amt = -1; for (int i = 0; i < c->node->numParams(); ++i) if (c->node->spec.params[(size_t) i].name == "FM Amt") amt = i;
        c->node->setParam (amt, 3.0f);
        p.connect (m->id, 0, c->id, fmPort); p.connect (c->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 60, 100, y);
        bool fin = true; float pk = 0; for (float v : y) { fin &= std::isfinite (v); pk = std::max (pk, std::abs (v)); }
        std::printf ("    through-zero FM saw: finite %d, peak %.2f\n", (int) fin, pk);
        CHECK (fin && pk < 2.0f, "TZ FM");
    }
    {
        // resynthesis: analyse a 220 Hz saw, check detected root and output level / harmonicity
        std::vector<float> saw (48000 * 2);
        for (size_t i = 0; i < saw.size(); ++i) { float y = 0; for (int h = 1; h <= 60; ++h) y += std::sin (kTwoPi * 220.0f * h * i / 48000.0f) / h; saw[i] = y * 0.3f; }
        Patch p; auto* rs = p.add ("resynth", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        auto* rn = dynamic_cast<ResynthNode*> (rs->node.get());
        rn->loadAudio (saw, 48000.0f, "saw");
        rn->setParam (ResynthNode::pNoise, 0.0f);
        p.connect (rs->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 57, 300, y);
        double rmsIn = 0, rmsOut = 0;
        for (size_t i = 24000; i < 48000; ++i) { rmsIn += saw[i] * saw[i]; rmsOut += y[i] * y[i]; }
        const double lvl = 10.0 * std::log10 (rmsOut / rmsIn);
        const double al = aliasDb (y, 220.0f);
        std::printf ("    resynth: detected root %.2f (expect 57), level %.1f dB vs source, non-harmonic %.1f dB\n", rn->uiData()->rootPitch, lvl, al);
        CHECK (std::abs (rn->uiData()->rootPitch - 57.0f) < 0.6f, "resynth root detection");
        CHECK (std::abs (lvl) < 3.0, "resynth level");
        CHECK (al < -35.0, "resynth harmonicity");
        // noise calibration
        std::vector<float> nz (48000 * 2); Rng rr (3); for (auto& v : nz) v = rr.nextBi() * 0.3f;
        rn->loadAudio (nz, 48000.0f, "noise");
        rn->setParam (ResynthNode::pNoise, 1.0f); rn->setParam (ResynthNode::pTonal, 0.0f);
        std::vector<float> y2; renderNote (p, 60, 300, y2);
        double a = 0, b = 0; for (size_t i = 24000; i < 72000; ++i) { a += nz[i] * nz[i]; b += y2[i] * y2[i]; }
        const double nl = 10.0 * std::log10 (b / a);
        std::printf ("    resynth noise level vs source: %.1f dB\n", nl);
        CHECK (std::abs (nl) < 4.0, "resynth noise calibration");
    }
    {
        // spectral filter low-pass on noise
        Patch p; auto* in = p.add ("noise", 0, 0); auto* sf = p.add ("spectral_filter", 100, 0); auto* out = p.add ("audio_out", 200, 0);
        sf->node->setParam (5, 0.0f); sf->node->setParam (1, freqToPitch (1000.0f)); sf->node->setParam (3, 48.0f);
        p.connect (in->id, 0, sf->id, 0); p.connect (sf->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 60, 200, y);
        auto sp = spectrumOf (y, y.size() - 8200);
        double lo = 0, hi = 0; for (int k = 20; k < 80; ++k) lo += sp[(size_t) k]; for (int k = 800; k < 860; ++k) hi += sp[(size_t) k];
        std::printf ("    spectral LP 1 kHz: 4.7-5 kHz band is %.1f dB below 120-470 Hz band\n", 10.0 * std::log10 (lo / std::max (hi, 1e-20)));
        CHECK (lo / std::max (hi, 1e-20) > 1000.0, "spectral filter attenuation");
    }
    {
        // sampler pitch: 440 Hz sine, root 69, play 81 -> 880 Hz
        std::vector<float> sine (48000); for (int i = 0; i < 48000; ++i) sine[(size_t) i] = 0.5f * std::sin (kTwoPi * 440.0f * i / 48000.0f);
        Patch p; auto* sm = p.add ("sampler", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        dynamic_cast<SamplerNode*> (sm->node.get())->setSample (sine, sine, 48000.0f, "sine");
        sm->node->setParam (SamplerNode::pRoot, 69.0f); sm->node->setParam (SamplerNode::pLoop, 1.0f);
        p.connect (sm->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 81, 120, y);
        int zc = 0; for (size_t i = 10001; i < 30000; ++i) if (y[i - 1] <= 0 && y[i] > 0) ++zc;
        const float hz = zc / (20000.0f / 48000.0f);
        std::printf ("    sampler: measured %.1f Hz (expect 880)\n", hz);
        CHECK (std::abs (hz - 880.0f) < 6.0f, "sampler pitch");
    }
    {
        // MSEG: sustain loop holds while gate is down, End gate after release
        Engine e; e.prepare (sr, 256); Patch p;
        auto* ms = p.add ("mseg", 0, 0); auto* rd = p.add ("readout", 100, 0);
        ms->node->setParam (2, 100.0f); rd->global = true;
        p.connect (ms->id, 0, rd->id, 0);
        e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv on { 0, 0x90, 60, 100 }, off { 0, 0x80, 60, 0 };
        e.process (o, 2, in, 2, in, 2, 256, &on, 1);
        for (int b = 0; b < 100; ++b) e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        const float endHeld = rd->node->displayValue.load();
        e.process (o, 2, in, 2, in, 2, 256, &off, 1);
        for (int b = 0; b < 60; ++b) e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        const float endAfter = rd->node->displayValue.load();
        std::printf ("    MSEG value: sustaining %.3f, after release %.4f\n", endHeld, endAfter);
        CHECK (endHeld > 0.3f && endAfter < 0.01f, "MSEG sustain/release");
    }
    {
        Patch p; auto* m = p.add ("modal", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        p.connect (m->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 60, 400, y);
        double e1 = 0, e2 = 0; for (size_t i = 0; i < 9600; ++i) e1 += y[i] * y[i]; for (size_t i = 90000; i < 99600; ++i) e2 += y[i] * y[i];
        std::printf ("    modal: early %.3g late %.3g (decaying)\n", e1, e2);
        CHECK (e1 > 1e-3 && e2 < e1, "modal excitation/decay");
    }

    // ------------------------------------------------------------------ 6. v3 modules
    std::printf ("\n[6] v3: sequencer, cross mod, AM/RM, filter FM, wavetable resynthesis\n");
    {
        // sequencer (free run) must create notes that play the grid's voices
        Engine e; e.prepare (sr, 256); Patch p;
        auto* sq = p.add ("sequencer", 0, 0); auto* osc = p.add ("saw", 100, 0); auto* env = p.add ("adsr", 100, 100);
        auto* vca = p.add ("vca", 200, 0); auto* out = p.add ("audio_out", 300, 0);
        sq->node->setParam (SequencerNode::pPlay, 1.0f);
        sq->node->setParam (SequencerNode::pOutput, 0.0f);
        p.connect (osc->id, 0, vca->id, 0); p.connect (env->id, 0, vca->id, 1); p.connect (vca->id, 0, out->id, 0);
        e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        double energy = 0; int maxVoices = 0;
        for (int b = 0; b < 400; ++b) { e.process (o, 2, in, 2, in, 2, 256, nullptr, 0); for (float v : l) energy += v * v; maxVoices = std::max (maxVoices, e.stats.activeVoices.load()); }
        std::printf ("    sequencer free-run: energy %.1f, max voices %d\n", energy, maxVoices);
        CHECK (energy > 10.0 && maxVoices >= 1, "sequencer drives voices");
        // arpeggiate mode: holding keys must NOT start voices directly, the arp plays them
        sq->node->setParam (SequencerNode::pPlay, 3.0f);
        Engine e2; e2.prepare (sr, 256); e2.rebuild (p);
        MidiEv chord[3] = { { 0, 0x90, 60, 100 }, { 0, 0x90, 64, 100 }, { 0, 0x90, 67, 100 } };
        e2.process (o, 2, in, 2, in, 2, 256, chord, 3);
        const int vAfterKeys = e2.stats.activeVoices.load();
        std::set<float> pitches;
        for (int b = 0; b < 300; ++b) { e2.process (o, 2, in, 2, in, 2, 256, nullptr, 0); pitches.insert (sq->node->displayValue.load()); }
        std::printf ("    arp: voices right after key press %d (expect <=1), distinct arp pitches %d\n", vAfterKeys, (int) pitches.size());
        CHECK (pitches.size() >= 3, "arp uses held keys");
    }
    {
        Patch p; auto* cm = p.add ("crossmod", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        p.connect (cm->id, 0, out->id, 0);
        for (int mode = 0; mode < 8; ++mode)
        {
            cm->node->setParam (7, (float) mode); cm->node->setParam (8, 0.8f);
            std::vector<float> y; renderNote (p, 60, 60, y);
            bool fin = true; float pk = 0; for (float v : y) { fin &= std::isfinite (v); pk = std::max (pk, std::abs (v)); }
            CHECK (fin && pk > 0.05f && pk < 3.0f, "crossmod mode %d peak %.2f", mode, pk);
        }
        std::printf ("    cross mod: 8 modes finite and audible\n");
    }
    {
        Patch p; auto* osc = p.add ("sine", 0, 0); auto* am = p.add ("am", 100, 0); auto* rm = p.add ("ringmod", 200, 0); auto* out = p.add ("audio_out", 300, 0);
        p.connect (osc->id, 0, am->id, 0); p.connect (am->id, 0, rm->id, 0); p.connect (rm->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 69, 100, y);
        auto sp = spectrumOf (y, y.size() - 8200);
        // ring mod with ratio 1.5 on 440 Hz -> components at 220 and 1100 Hz, carrier mostly gone
        auto band = [&] (float hz) { const int k = (int) std::lround (hz * 8192.0f / 48000.0f); double e = 0; for (int j = k - 3; j <= k + 3; ++j) e += sp[(size_t) j]; return e; };
        const double side = band (1100.0f), carrier = band (440.0f);
        std::printf ("    ring mod sideband vs carrier: %.1f dB\n", 10.0 * std::log10 (side / std::max (carrier, 1e-20)));
        CHECK (side > carrier * 3.0, "ring mod sidebands");
    }
    {
        // audio-rate exponential FM on SVF / ladder cutoff stays finite and changes the sound
        for (const char* t : { "svf", "ladder", "comb", "onepole", "allpass", "formant", "eq_band" })
        {
            Patch p; auto* src = p.add ("saw", 0, 0); auto* mod = p.add ("sine", 0, 100); auto* f = p.add (t, 100, 0); auto* out = p.add ("audio_out", 200, 0);
            FMSlot fs; fs.bind (f->node->spec);
            f->node->setParam (fs.amt, 2.0f);
            p.connect (src->id, 0, f->id, 0); p.connect (mod->id, 0, f->id, fs.port); p.connect (f->id, 0, out->id, 0);
            std::vector<float> y; renderNote (p, 48, 60, y);
            bool fin = true; for (float v : y) fin &= std::isfinite (v);
            CHECK (fin, "%s FM finite", t);
        }
        std::printf ("    filter FM: 7 filters finite under audio-rate FM\n");
    }
    {
        // wavetable from audio: pitch-synchronous import of a 220 Hz saw gives saw-like harmonic spectra
        std::vector<float> saw (48000);
        for (size_t i = 0; i < saw.size(); ++i) { float y = 0; for (int h = 1; h <= 40; ++h) y += std::sin (kTwoPi * 220.0f * h * i / 48000.0f) / h; saw[i] = y * 0.3f; }
        for (auto mode : { wt::Import::PitchSync, wt::Import::Harmonic, wt::Import::Formant })
        {
            auto frames = wt::fromAudio (saw, 48000.0f, mode, 16);
            std::vector<float> m, ph; wt::analyzeFrame (frames[8], m, ph, 8);
            const float r2 = m[2] / std::max (m[1], 1e-9f), r3 = m[3] / std::max (m[1], 1e-9f);
            std::printf ("    wt import mode %d: %d frames, h2/h1 %.2f (0.50) h3/h1 %.2f (0.33)\n", (int) mode, (int) frames.size(), r2, r3);
            if (mode != wt::Import::Formant) CHECK (std::abs (r2 - 0.5f) < 0.08f && std::abs (r3 - 0.333f) < 0.08f, "wavetable import spectrum");
        }
    }

    // ------------------------------------------------------------------ 7. resynth v3 (partials / morph / unison)
    std::printf ("\n[7] Resynth v3\n");
    {
        auto peakAt = [&] (const std::vector<double>& sp, float hz) { const int k = (int) std::lround (hz * 8192.0f / 48000.0f); double m = 0; for (int j = k - 2; j <= k + 2; ++j) if (j > 0 && j < 4096) m = std::max (m, sp[(size_t) j]); return m; };
        // inharmonic bell: 220 Hz x {1, 2.76, 5.40}
        std::vector<float> bell (48000 * 2);
        const float ratios[3] = { 1.0f, 2.76f, 5.40f }, amps[3] = { 0.5f, 0.3f, 0.2f };
        for (size_t i = 0; i < bell.size(); ++i) { float y = 0; for (int k = 0; k < 3; ++k) y += amps[k] * std::sin (kTwoPi * 220.0f * ratios[k] * i / 48000.0f); bell[i] = y; }
        Patch p; auto* rs = p.add ("resynth", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        auto* rn = dynamic_cast<ResynthNode*> (rs->node.get());
        rn->loadAudio (bell, 48000.0f, "bell");
        rn->setParam (ResynthNode::pNoise, 0.0f); rn->setParam (ResynthNode::pMode, 1.0f); rn->setParam (ResynthNode::pRoot, 58.0f); rn->setParam (ResynthNode::pStereo, 0.0f);   // root = MIDI 57 (A3 = 220 Hz)
        p.connect (rs->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 69, 300, y);    // one octave up -> 440 Hz base
        auto sp = spectrumOf (y, y.size() - 8200);
        const double p1 = peakAt (sp, 440.0f), p2 = peakAt (sp, 440.0f * 2.76f), p3 = peakAt (sp, 440.0f * 5.40f), harm2 = peakAt (sp, 880.0f);
        std::printf ("    partials: 2.76x/1x %.1f dB, 5.40x/1x %.1f dB (source -4.4 / -8.0), harmonic 2x leak %.1f dB\n",
                     10 * std::log10 (p2 / p1), 10 * std::log10 (p3 / p1), 10 * std::log10 (harm2 / p1));
        CHECK (std::abs (10 * std::log10 (p2 / p1) + 4.4) < 3.0 && std::abs (10 * std::log10 (p3 / p1) + 8.0) < 3.0 && 10 * std::log10 (harm2 / p1) < -30.0, "partials mode ratios");
        // morph saw (A) -> square (B): even harmonics vanish at morph = 1
        std::vector<float> saw (96000), sq (96000);
        for (size_t i = 0; i < saw.size(); ++i) { float a = 0, b = 0; for (int h = 1; h <= 40; ++h) { const float v = std::sin (kTwoPi * 220.0f * h * i / 48000.0f) / h; a += v; if (h & 1) b += v; } saw[i] = a * 0.3f; sq[i] = b * 0.3f; }
        rn->loadAudio (saw, 48000.0f, "saw"); rn->loadAudioB (sq, 48000.0f, "square");
        rn->setParam (ResynthNode::pMode, 0.0f); rn->setParam (ResynthNode::pRoot, 0.0f);
        double even[2];
        for (int m = 0; m < 2; ++m)
        {
            rn->setParam (ResynthNode::pMorph, (float) m);
            std::vector<float> y2; renderNote (p, 57, 300, y2);
            auto s2 = spectrumOf (y2, y2.size() - 8200);
            even[m] = 10 * std::log10 (peakAt (s2, 440.0f) / peakAt (s2, 220.0f));
        }
        std::printf ("    morph: 2nd harmonic vs fundamental  A(saw) %.1f dB  ->  B(square) %.1f dB\n", even[0], even[1]);
        CHECK (even[0] > -9.0 && even[1] < -25.0, "A/B morph");
        // unison: stereo difference
        rn->setParam (ResynthNode::pMorph, 0.0f); rn->setParam (ResynthNode::pUnison, 5.0f); rn->setParam (ResynthNode::pStereo, 0.6f);
        Engine e; e.prepare (sr, 256); e.rebuild (p);
        std::vector<float> l (256), rr (256), z (256, 0.0f); float* o[2] { l.data(), rr.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv on { 0, 0x90, 57, 100 }; double diff = 0, sum = 0;
        for (int b = 0; b < 200; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); if (b > 50) for (int i = 0; i < 256; ++i) { diff += std::pow (l[(size_t) i] - rr[(size_t) i], 2); sum += std::pow (l[(size_t) i] + rr[(size_t) i], 2); } }
        std::printf ("    unison x5: side/mid energy %.1f dB\n", 10 * std::log10 (diff / sum));
        CHECK (10 * std::log10 (diff / sum) > -20.0, "unison stereo");
    }

    // ------------------------------------------------------------------ 8. v4: complex osc, waveshaper, distortion custom
    std::printf ("\n[8] v4: Complex Osc (Buchla style), Waveshaper, drawn distortion\n");
    {
        auto centroid = [&] (const std::vector<float>& y) { auto sp = spectrumOf (y, y.size() - 8200); double a = 0, b = 0;
            for (int k = 1; k < 4096; ++k) { a += sp[(size_t) k] * k; b += sp[(size_t) k]; } return a / std::max (b, 1e-20) * 48000.0 / 8192.0; };
        double cen[2], ali[2];
        for (int i = 0; i < 2; ++i)
        {
            Patch p; auto* o = p.add ("complex_osc", 0, 0); auto* out = p.add ("audio_out", 100, 0);
            o->node->setParam (4, i == 0 ? 0.0f : 0.8f);   // timbre
            o->node->setParam (11, 0.0f); o->node->setParam (16, 0.0f); o->node->setParam (19, 0.0f);
            p.connect (o->id, 0, out->id, 0);
            std::vector<float> y; renderNote (p, 57, 120, y);
            bool fin = true; for (float v : y) fin &= std::isfinite (v);
            CHECK (fin, "complex osc finite");
            cen[i] = centroid (y); ali[i] = aliasDb (y, pitchToFreq (57));
        }
        std::printf ("    complex osc: spectral centroid timbre 0 -> %.0f Hz, timbre 0.8 -> %.0f Hz; inharmonic energy %.1f dB (folded)\n", cen[0], cen[1], ali[1]);
        CHECK (cen[1] > cen[0] * 3.0, "wavefolder timbre adds harmonics");
        CHECK (ali[1] < -45.0, "complex osc folding aliasing");
        // LPG: decays after the note is released
        {
            Patch p; auto* o = p.add ("complex_osc", 0, 0); auto* out = p.add ("audio_out", 100, 0);
            o->node->setParam (17, 200.0f);
            p.connect (o->id, 0, out->id, 0);
            Engine e; e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f); float* ob[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            MidiEv on { 0, 0x90, 57, 100 }, off { 0, 0x80, 57, 0 };
            double held = 0, after = 0;
            for (int b = 0; b < 160; ++b)
            {
                const MidiEv* ev = b == 0 ? &on : (b == 60 ? &off : nullptr);
                e.process (ob, 2, in, 2, in, 2, 256, ev, ev ? 1 : 0);
                double en = 0; for (float v : l) en += v * v;
                if (b > 30 && b < 60) held += en; if (b > 130) after += en;
            }
            std::printf ("    LPG: release energy %.1f dB below held note\n", 10 * std::log10 (std::max (after, 1e-30) / held));
            CHECK (held > 0 && after < held * 1e-3, "LPG closes after release");
        }
        // waveshaper: identity curve passes a sine unchanged; drawn hard clip squares it
        {
            Patch p; auto* src = p.add ("sine", 0, 0); auto* ws = p.add ("waveshaper", 100, 0); auto* out = p.add ("audio_out", 200, 0);
            p.connect (src->id, 0, ws->id, 0); p.connect (ws->id, 0, out->id, 0);
            auto* h = dynamic_cast<CurveHost*> (ws->node.get());
            ws->node->setParam (0, 0.0f); ws->node->setParam (2, 0.0f); ws->node->setParam (7, 0.0f);
            Curve lin; lin.pts = { { 0, 0, 0 }, { 1, 1, 0 } }; h->setCurve (0, lin);
            std::vector<float> a; renderNote (p, 57, 60, a);
            Curve clip; clip.pts = { { 0, 0.25f, 0 }, { 0.25f, 0.25f, 0 }, { 0.75f, 0.75f, 0 }, { 1, 0.75f, 0 } }; h->setCurve (0, clip);
            std::vector<float> b; renderNote (p, 57, 60, b);
            auto h3 = [&] (const std::vector<float>& y) { auto sp = spectrumOf (y, y.size() - 8200); const int k1 = (int) std::lround (220.0 * 8192 / 48000.0), k3 = 3 * k1;
                double a1 = 0, a3 = 0; for (int k = -2; k <= 2; ++k) { a1 = std::max (a1, sp[(size_t) (k1 + k)]); a3 = std::max (a3, sp[(size_t) (k3 + k)]); } return 10 * std::log10 (a3 / a1); };
            double pa = 0, pb = 0; for (size_t i = a.size() / 2; i < a.size(); ++i) { pa = std::max (pa, (double) std::abs (a[i])); pb = std::max (pb, (double) std::abs (b[i])); }
            std::printf ("    waveshaper: linear curve 3rd harmonic %.1f dB, drawn clip %.1f dB (peak %.2f -> %.2f)\n", h3 (a), h3 (b), pa, pb);
            CHECK (h3 (a) < -60.0 && h3 (b) > -25.0 && pb < pa * 0.66, "waveshaper drawn curve");
            ExtraData d; ws->node->saveExtra (d);
            CHECK (d.arrays.count ("curve0") == 1, "waveshaper curve saved");
        }
        // distortion: drawing a curve switches it to Custom
        {
            Patch p; auto* ds = p.add ("distortion", 0, 0);
            auto* h = dynamic_cast<CurveHost*> (ds->node.get());
            Curve c = h->getCurve (0); c.pts[2].y = 0.9f; h->setCurve (0, c);
            CHECK (ds->node->pi (0) == 7, "distortion custom type");
        }
    }

    // ------------------------------------------------------------------ 9. v5: code node, trance gate, MPE
    std::printf ("\n[9] v5: Code node, Trance Gate, MPE\n");
    {
        // default script plays a note
        Patch p; auto* sc = p.add ("script", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        p.connect (sc->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 57, 100, y);
        double pk = 0; bool fin = true; for (float v : y) { pk = std::max (pk, (double) std::abs (v)); fin &= std::isfinite (v); }
        std::printf ("    default code node: peak %.3f, %zu ins / %zu outs / %zu params\n", pk, sc->node->spec.ins.size(), sc->node->spec.outs.size(), sc->node->spec.params.size());
        CHECK (fin && pk > 0.05 && pk < 4.0, "code node default sound");
        // live replacement keeps cables and parameter values by name
        sc->node->setParam (0, 4.0f);   // Fold
        const std::string src2 = "@name \"Gain\"\nin audio In\nout audio Out\nparam Fold 0 8 1\n@sample\nOut = In * Fold\n";
        auto pr = ScriptNode::replaceInPatch (p, sc->id, src2, 48000.0f);
        CHECK (pr && pr->ok(), "replace ok");
        std::printf ("    replaced: name '%s', Fold kept = %.1f, cables %zu (Out kept)\n", p.find (sc->id)->node->spec.name.c_str(), p.find (sc->id)->node->p (0), p.cables.size());
        CHECK (p.find (sc->id)->node->p (0) == 4.0f && p.cables.size() == 1, "replace carries params / cables");
        auto bad = ScriptNode::replaceInPatch (p, sc->id, "out audio Out\n@sample\nOut = nope\n", 48000.0f);
        CHECK (bad && ! bad->ok() && p.find (sc->id)->node->spec.name == "Gain", "broken code is not swapped in");
        // save / load round trip
        ExtraData ex; p.find (sc->id)->node->saveExtra (ex);
        Patch p2; auto* s2 = p2.add ("script", 0, 0); s2->node->loadExtra (ex);
        CHECK (s2->node->spec.name == "Gain" && s2->node->p (0) == 4.0f, "code node save / load");
        // every module can be forked into code that compiles
        int forked = 0, failed = 0;
        for (auto& t : Registry::get().all())
        {
            if (t->spec.id == "script" || t->spec.isAudioOut) continue;
            auto node = Registry::get().create (t->spec.id);
            const auto src = ScriptNode::templateFor (*node);
            auto q = script::compile (src);
            if (q->ok()) ++forked;
            else { ++failed; if (failed <= 3) std::printf ("      fork %s failed: %d:%d %s\n", t->spec.id.c_str(), q->diags[0].line, q->diags[0].col, q->diags[0].message.c_str()); }
        }
        std::printf ("    fork to code: %d modules compile, %d fail\n", forked, failed);
        CHECK (failed == 0, "fork every module");
        // forked SVF actually filters
        {
            Patch pf; auto* src = pf.add ("noise", 0, 0); auto* f = pf.add ("script", 100, 0); auto* o = pf.add ("audio_out", 200, 0);
            auto svf = Registry::get().create ("svf");
            svf->setParam (0, 60.0f);    // cutoff ~262 Hz
            auto pr2 = ScriptNode::replaceInPatch (pf, f->id, ScriptNode::templateFor (*svf), 48000.0f);
            pf.find (f->id)->node->setParam (0, 60.0f);
            pf.connect (src->id, 0, f->id, 0); pf.connect (f->id, 0, o->id, 0);
            std::vector<float> yy; renderNote (pf, 60, 120, yy);
            auto sp = spectrumOf (yy, yy.size() - 8200);
            double lo = 0, hi = 0; for (int k = 10; k < 40; ++k) lo += sp[(size_t) k]; for (int k = 1500; k < 1530; ++k) hi += sp[(size_t) k];
            std::printf ("    forked SVF (code): 60-230 Hz vs 8.8 kHz  %.1f dB\n", 10 * std::log10 (lo / std::max (hi, 1e-20)));
            CHECK (pr2 && pr2->ok() && lo > hi * 1000.0, "forked svf filters");
        }
    }
    {
        // trance gate: free run 1/16 at 120 bpm, default pattern starts 1 0 1 1
        Patch p; auto* src = p.add ("sine", 0, 0); auto* tg = p.add ("trance_gate", 100, 0); auto* out = p.add ("audio_out", 200, 0);
        p.find (tg->id)->global = false;
        tg->node->setParam (9, 1.0f);     // free run
        tg->node->setParam (2, 0.5f); tg->node->setParam (4, 2.0f);
        p.connect (src->id, 0, tg->id, 0); p.connect (tg->id, 0, out->id, 0);
        std::vector<float> y; renderNote (p, 69, 100, y);   // 4 steps = 24000 samples
        const int stepLen = 6000;   // 1/16 at 120 bpm = 125 ms
        double e[4] {};
        for (int k = 0; k < 4; ++k) for (int i = k * stepLen + 1500; i < k * stepLen + 4000; ++i) e[k] += y[(size_t) i] * y[(size_t) i];
        std::printf ("    trance gate step energy: %.1f %.1f %.1f %.1f (pattern 1 0 1 1)\n", e[0], e[1], e[2], e[3]);
        CHECK (e[0] > e[1] * 100 && e[2] > e[1] * 100 && e[3] > e[1] * 100, "trance gate pattern");
    }
    {
        // MPE: per-note bend on channel 2 only moves that note
        Patch p; auto* m = p.add ("mpe", 0, 0); auto* out = p.add ("audio_out", 100, 0);
        p.settings.mpe = true; p.settings.voices = 4;
        auto* sc = p.add ("mul", 50, 0); sc->node->setParam (0, 0.1f);    // the engine output is clamped at +-8: scale down
        p.connect (m->id, 1, sc->id, 0); p.connect (sc->id, 0, out->id, 0);
        out->node->setParam (0, 0.0f);      // unity gain
        Engine e; e.prepare (sr, 256); e.rebuild (p);
        std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv evs[4] = { { 0, 0x91, 60, 100 }, { 0, 0x92, 64, 100 }, { 0, 0xE2, 0, 0x60 }, { 0, 0xD1, 90, 0 } };   // ch2 bend up, ch1 pressure
        e.process (o, 2, in, 2, in, 2, 256, evs, 4);
        for (int b = 0; b < 20; ++b) e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        // the output sums both voices' bend: only channel 3's voice bends (+0.5 * 48 = 24 st)
        std::printf ("    MPE: summed per-note bend %.2f st (expect 24.0 from one voice)\n", l[255] * 10.0f);
        CHECK (std::abs (l[255] * 10.0f - 24.0f) < 0.5f, "MPE per-note bend");
    }

    // ------------------------------------------------------------------ 10. v8
    std::printf ("\n[10] v8: input amounts, Voice Stack, MIDI Out, macro mappings, Macros (groups)\n");
    {
        auto run = [&] (Patch& p, int note, int blocks, std::vector<float>& outL, Engine* eng = nullptr, int* hostEvents = nullptr, int* firstNote = nullptr)
        {
            Engine local; Engine& e = eng ? *eng : local;
            e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            MidiEv on { 0, 0x90, (uint8_t) note, 100 };
            for (int b = 0; b < blocks; ++b)
            {
                e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0);
                outL.insert (outL.end(), l.begin(), l.end());
                if (hostEvents) for (int k = 0; k < e.numHostMidi(); ++k)
                { ++*hostEvents; if (firstNote && *firstNote < 0 && (e.hostMidi()[k].status & 0xf0) == 0x90) *firstNote = e.hostMidi()[k].d1; }
            }
        };
        auto peakOf = [] (const std::vector<float>& y) { float pk = 0; for (size_t i = y.size() / 2; i < y.size(); ++i) pk = std::max (pk, std::abs (y[i])); return pk; };
        // 1. input amount: a constant into a VCA level input, amount 0.5 halves the output
        float pk[2];
        for (int k = 0; k < 2; ++k)
        {
            Patch p; auto* osc = p.add ("sine", 0, 0); auto* cst = p.add ("constant", 0, 100); auto* vca = p.add ("vca", 100, 0); auto* out = p.add ("audio_out", 200, 0);
            cst->node->setParam (0, 0.8f); vca->node->setParam (0, 0.0f); out->node->setParam (0, 0.0f);
            p.connect (osc->id, 0, vca->id, 0); p.connect (cst->id, 0, vca->id, 1); p.connect (vca->id, 0, out->id, 0);
            if (k == 1) vca->node->setInAmount (1, 0.5f);
            std::vector<float> y; run (p, 60, 40, y); pk[k] = peakOf (y);
        }
        std::printf ("    input amount: level cable x1.0 -> peak %.3f, x0.5 -> %.3f (ratio %.2f)\n", pk[0], pk[1], pk[1] / std::max (1e-6f, pk[0]));
        CHECK (std::abs (pk[1] / std::max (1e-6f, pk[0]) - 0.5f) < 0.03f, "input amount");
        // 2. voice stack: one note -> N voices, spread pitch
        {
            Patch p; p.settings.voices = 8;
            auto* st = p.add ("voice_stack", 0, 0); auto* osc = p.add ("saw", 100, 0); auto* out = p.add ("audio_out", 200, 0);
            st->node->setParam (0, 5);
            p.connect (st->id, 2, osc->id, 0); p.connect (osc->id, 0, out->id, 0);
            Engine e; std::vector<float> y; run (p, 60, 10, y, &e);
            std::printf ("    voice stack: 1 note -> %d voices (expected 5)\n", e.stats.activeVoices.load());
            CHECK (e.stats.activeVoices.load() == 5, "voice stack count");
        }
        // 3. MIDI Out: a note through Transpose +7 comes out as a host note 67
        {
            Patch p; p.settings.gridMode = GridMode::NoteFX;
            auto* mo = p.add ("midi_out", 0, 0); mo->node->setParam (1, 7);
            Engine e; std::vector<float> y; int nEv = 0, first = -1; run (p, 60, 10, y, &e, &nEv, &first);
            std::printf ("    MIDI Out: %d host events, first note %d (expected 67)\n", nEv, first);
            CHECK (nEv >= 1 && first == 67, "MIDI out");
            // with Voice Stack 3 a single key gives a 3-note chord
            Patch q; auto* st = q.add ("voice_stack", 0, 0); auto* mo2 = q.add ("midi_out", 100, 0);
            st->node->setParam (0, 3); st->node->setParam (1, 2.0f);   // detune +-2 st -> 58, 60, 62
            q.connect (st->id, 2, mo2->id, 0);
            int n2 = 0; std::vector<float> y2; Engine e2; run (q, 60, 6, y2, &e2, &n2);
            std::printf ("    MIDI Out + Voice Stack 3: %d note-ons (expected 3)\n", n2);
            CHECK (n2 == 3, "MIDI out chord");
        }
        // 4. macro mapping: macro 3 at 0.5 drives a filter cutoff over [0.2, 0.6]
        {
            Patch p; auto* f = p.add ("svf", 0, 0); auto* out = p.add ("audio_out", 100, 0); p.connect (f->id, 0, out->id, 0);
            p.macroMaps.push_back ({ 2, f->id, 0, 0.2f, 0.6f });
            Engine e; e.macros[2].store (0.5f);
            std::vector<float> y; run (p, 60, 2, y, &e);
            const float got = f->node->spec.params[0].toNorm (f->node->p (0));
            std::printf ("    macro mapping: cutoff norm %.3f (expected 0.400)\n", got);
            CHECK (std::abs (got - 0.4f) < 0.01f, "macro mapping");
        }
        // 5. Macro: osc -> [Macro: In -> SVF -> Out] -> out sounds exactly like the flat patch
        {
            std::vector<float> a, b;
            { Patch p; auto* o = p.add ("saw", 0, 0); auto* f = p.add ("svf", 100, 0); auto* out = p.add ("audio_out", 200, 0);
              f->node->setParam (0, 70.0f); p.connect (o->id, 0, f->id, 0); p.connect (f->id, 0, out->id, 0); run (p, 48, 30, a); }
            { Patch p; auto* o = p.add ("saw", 0, 0); auto* g = p.add ("group", 100, 0); auto* out = p.add ("audio_out", 200, 0);
              auto* gi = p.add ("group_in", 0, 0); auto* f = p.add ("svf", 100, 0); auto* go = p.add ("group_out", 200, 0);
              gi->parent = g->id; f->parent = g->id; go->parent = g->id; f->node->setParam (0, 70.0f);
              p.refreshAllGroups();
              p.connect (o->id, 0, g->id, 0); p.connect (gi->id, 0, f->id, 0); p.connect (f->id, 0, go->id, 0); p.connect (g->id, 0, out->id, 0);
              run (p, 48, 30, b); }
            double diff = 0; for (size_t i = 0; i < std::min (a.size(), b.size()); ++i) diff = std::max (diff, (double) std::abs (a[i] - b[i]));
            std::printf ("    Macro vs flat patch: max difference %.2e, peak %.3f\n", diff, peakOf (b));
            CHECK (diff < 1e-6 && peakOf (b) > 0.05f, "Macro flattening");
        }
    }

    // ------------------------------------------------------------------ 11. v9
    std::printf ("\n[11] v9: sample-accurate events, 1-sample feedback, oversampled Macros, 128 voices\n");
    {
        auto renderEv = [&] (Patch& p, std::vector<MidiEv> evs, int blocks, std::vector<float>& outL, Engine* eng = nullptr)
        {
            Engine local; Engine& e = eng ? *eng : local;
            e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            for (int b = 0; b < blocks; ++b)
            {
                std::vector<MidiEv> now;
                for (auto& ev : evs) if (ev.pos / 256 == b) { MidiEv x = ev; x.pos %= 256; now.push_back (x); }
                e.process (o, 2, in, 2, in, 2, 256, now.data(), (int) now.size());
                outL.insert (outL.end(), l.begin(), l.end());
            }
        };
        auto firstNonZero = [] (const std::vector<float>& y, size_t from = 0) { for (size_t i = from; i < y.size(); ++i) if (std::abs (y[i]) > 1e-6f) return (int) i; return -1; };
        // 1. sample-accurate: a note-on at sample 101 opens the gate at sample 101 (not at the next internal block)
        {
            Patch p; auto* ni = p.add ("note_in", 0, 0); auto* out = p.add ("audio_out", 100, 0); out->node->setParam (0, 0.0f);
            p.connect (ni->id, 1, out->id, 0);
            std::vector<float> y; renderEv (p, { { 101, 0x90, 60, 100 }, { 256 + 77, 0x80, 60, 0 } }, 3, y);
            int off = -1; for (size_t i = 102; i < y.size(); ++i) if (std::abs (y[i]) < 1e-6f) { off = (int) i; break; }
            std::printf ("    sample-accurate events: gate on at %d (expected 101), off at %d (expected 333)\n", firstNonZero (y), off);
            CHECK (firstNonZero (y) == 101 && off == 333, "sample-accurate events");
        }
        // 2. 1-sample feedback: y[n] = gate + 0.5 y[n-1]  ->  1, 1.5, 1.75 ... right after the note
        for (int mode = 0; mode < 2; ++mode)
        {
            Patch p; p.settings.feedbackMode = mode;
            auto* ni = p.add ("note_in", 0, 0); auto* add = p.add ("add", 100, 0); auto* mul = p.add ("mul", 200, 0); auto* out = p.add ("audio_out", 300, 0);
            out->node->setParam (0, 0.0f); mul->node->setParam (0, 0.5f);
            p.connect (ni->id, 1, add->id, 0); p.connect (add->id, 0, mul->id, 0); p.connect (mul->id, 0, add->id, 1); p.connect (add->id, 0, out->id, 0);
            std::vector<float> y; renderEv (p, { { 40, 0x90, 60, 100 } }, 2, y);
            std::printf ("    feedback loop (%s): y[40..43] = %.3f %.3f %.3f %.3f\n", mode == 0 ? "1-sample" : "block   ", y[40], y[41], y[42], y[43]);
            if (mode == 0) CHECK (std::abs (y[41] - 1.5f) < 1e-4f && std::abs (y[43] - 1.875f) < 1e-4f, "1-sample feedback");
            else CHECK (std::abs (y[41] - 1.0f) < 1e-4f, "block feedback");
        }
        // 3. every module inside a 1-sample loop stays finite
        {
            int n = 0, bad = 0;
            for (auto& t : R.all())
            {
                const auto& sp = t->spec;
                if (sp.isAudioOut || sp.ins.empty() || sp.outs.empty() || sp.breaksCycle || sp.id == "group" || sp.id == "group_in" || sp.id == "group_out") continue;
                Patch p; p.settings.voices = 2;
                auto* osc = p.add ("saw", 0, 0); auto* x = p.add (sp.id, 100, 0); auto* g = p.add ("mul", 200, 0); auto* out = p.add ("audio_out", 300, 0);
                g->node->setParam (0, 0.3f);
                int ai = 0; for (int i = 0; i < (int) sp.ins.size(); ++i) if (sp.ins[(size_t) i].type == SigType::Audio) { ai = i; break; }
                p.connect (osc->id, 0, x->id, ai); p.connect (x->id, 0, g->id, 0); p.connect (g->id, 0, x->id, ai); p.connect (x->id, 0, out->id, 0);
                std::vector<float> y; renderEv (p, { { 0, 0x90, 57, 100 } }, 30, y);
                bool fin = true; for (float v : y) fin &= std::isfinite (v);
                if (! fin) { ++bad; std::printf ("      NOT FINITE in a loop: %s\n", sp.id.c_str()); }
                ++n;
            }
            std::printf ("    every module in a 1-sample loop: %d tested, %d not finite\n", n, bad);
            CHECK (bad == 0, "modules in loops");
        }
        // 4. oversampled Macro: a saw at a high note aliases less at 8x; a pass-through Macro keeps the level
        {
            auto build = [&] (Patch& p, int osChoice, const char* inner)
            {
                auto* g = p.add ("group", 100, 0); g->node->setParam (0, (float) osChoice);
                auto* gi = p.add ("group_in", 0, 0); auto* x = p.add (inner, 100, 0); auto* go = p.add ("group_out", 200, 0);
                gi->parent = g->id; x->parent = g->id; go->parent = g->id;
                p.refreshAllGroups();
                p.connect (gi->id, 0, x->id, 0); p.connect (x->id, 0, go->id, 0);
                return g->id;
            };
            double alias[2];
            for (int k = 0; k < 2; ++k)
            {
                // a hard-clipped sine (heavy harmonics) inside the Macro
                Patch p; auto* s = p.add ("sine", 0, 0); auto* out = p.add ("audio_out", 300, 0); out->node->setParam (0, -12.0f);
                const int g = build (p, k == 0 ? 0 : 3, "distortion");
                for (auto& n : p.nodes) if (n.type == "distortion") { n.node->setParam (0, 5.0f); n.node->setParam (1, 40.0f); n.node->setParam (5, 0.0f); }
                p.connect (s->id, 0, g, 0); p.connect (g, 0, out->id, 0);
                std::vector<float> y; renderEv (p, { { 0, 0x90, 96, 100 } }, 120, y);
                alias[k] = aliasDb (y, pitchToFreq (96));
            }
            std::printf ("    oversampled Macro: clipped sine alias energy 1x %.1f dB, 8x %.1f dB\n", alias[0], alias[1]);
            CHECK (alias[1] < alias[0] - 10.0, "oversampling reduces aliasing");
            Patch p; auto* s = p.add ("sine", 0, 0); auto* out = p.add ("audio_out", 300, 0); out->node->setParam (0, 0.0f);
            s->node->setParam (2, 0.5f);
            const int g = build (p, 5, "gain");     // 32x
            p.connect (s->id, 0, g, 0); p.connect (g, 0, out->id, 0);
            std::vector<float> y; renderEv (p, { { 0, 0x90, 69, 100 } }, 60, y);
            float pk = 0; for (size_t i = y.size() / 2; i < y.size(); ++i) pk = std::max (pk, std::abs (y[i]));
            std::printf ("    32x pass-through Macro: 440 Hz sine level %.3f (expected 0.500)\n", pk);
            CHECK (std::abs (pk - 0.5f) < 0.02f, "oversampled pass-through level");
        }
        // 5. every module in a 4x Macro stays finite
        {
            int n = 0, bad = 0;
            for (auto& t : R.all())
            {
                const auto& sp = t->spec;
                if (sp.isAudioOut || sp.outs.empty() || sp.id == "group" || sp.id == "group_in" || sp.id == "group_out") continue;
                Patch p; p.settings.voices = 2;
                auto* osc = p.add ("saw", 0, 0); auto* out = p.add ("audio_out", 300, 0);
                auto* g = p.add ("group", 100, 0); g->node->setParam (0, 2.0f);
                auto* gi = p.add ("group_in", 0, 0); auto* x = p.add (sp.id, 100, 0); auto* go = p.add ("group_out", 200, 0);
                gi->parent = g->id; x->parent = g->id; go->parent = g->id; p.refreshAllGroups();
                int ai = -1; for (int i = 0; i < (int) sp.ins.size(); ++i) if (sp.ins[(size_t) i].type == SigType::Audio) { ai = i; break; }
                if (ai >= 0) p.connect (gi->id, 0, x->id, ai);
                p.connect (osc->id, 0, g->id, 0); p.connect (x->id, 0, go->id, 0); p.connect (g->id, 0, out->id, 0);
                std::vector<float> y; renderEv (p, { { 0, 0x90, 57, 100 } }, 20, y);
                bool fin = true; for (float v : y) fin &= std::isfinite (v);
                if (! fin) { ++bad; std::printf ("      NOT FINITE at 4x: %s\n", sp.id.c_str()); }
                ++n;
            }
            std::printf ("    every module in a 4x Macro: %d tested, %d not finite\n", n, bad);
            CHECK (bad == 0, "modules oversampled");
        }
        // 6. 128 voices
        {
            Patch p; p.settings.voices = 128; auto* o = p.add ("saw", 0, 0); auto* out = p.add ("audio_out", 100, 0); p.connect (o->id, 0, out->id, 0);
            p.settings.cpuGuard = false;
            std::vector<MidiEv> evs; for (int k = 0; k < 100; ++k) evs.push_back ({ 0, (uint8_t) (0x90 | (k % 16)), (uint8_t) (20 + k), 100 });
            Engine e; std::vector<float> y; renderEv (p, evs, 4, y, &e);
            std::printf ("    polyphony: 100 notes -> %d voices (limit 128)\n", e.stats.activeVoices.load());
            CHECK (e.stats.activeVoices.load() == 100, "128-voice polyphony");
        }
    }

    // ------------------------------------------------------------------ 12. fast Code node
    std::printf ("\n[12] v9: Code node register VM (identical output, speed)\n");
    {
        std::vector<std::string> sources { script::defaultSource() };
        for (auto& t : R.all())
        {
            if (t->spec.id == "script" || t->spec.id == "group" || t->spec.id == "group_in" || t->spec.id == "group_out") continue;
            auto nd = t->make (t->spec);
            sources.push_back (ScriptNode::templateFor (*nd));
        }
        int translated = 0, identical = 0, total = 0;
        double tSlow = 0, tFast = 0;
        for (auto& src : sources)
        {
            auto prg = script::compile (src);
            if (! prg->ok()) continue;
            ++total;
            if (! prg->fastSample.ok) continue;
            ++translated;
            std::vector<float> outs[2];
            double times[2];
            for (int mode = 0; mode < 2; ++mode)
            {
                Patch p; p.settings.voices = 4;
                auto* osc = p.add ("saw", 0, 0); auto* code = p.add ("script", 100, 0); auto* out = p.add ("audio_out", 200, 0);
                ScriptNode::replaceInPatch (p, code->id, src, sr);
                auto* sn = dynamic_cast<ScriptNode*> (p.find (code->id)->node.get());
                sn->useFast = mode == 1;
                for (int i = 0; i < (int) sn->spec.ins.size(); ++i) p.connect (osc->id, 0, code->id, i);
                if (! sn->spec.outs.empty()) p.connect (code->id, 0, out->id, 0);
                Engine e; e.prepare (sr, 256); e.rebuild (p);
                std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
                MidiEv on[2] { { 0, 0x90, 57, 100 }, { 0, 0x90, 64, 90 } };
                const auto t0 = Clock::now();
                for (int b = 0; b < 200; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 2 : 0); outs[mode].insert (outs[mode].end(), l.begin(), l.end()); }
                times[mode] = std::chrono::duration<double> (Clock::now() - t0).count();
            }
            bool same = outs[0].size() == outs[1].size();
            for (size_t i = 0; same && i < outs[0].size(); ++i) same = outs[0][i] == outs[1][i] || (std::isnan (outs[0][i]) && std::isnan (outs[1][i]));
            identical += same ? 1 : 0;
            tSlow += times[0]; tFast += times[1];
        }
        std::printf ("    %d scripts (default + every module's code fork): %d translated, %d bit-identical, total time stack VM %.2f s, register VM %.2f s (%.1fx faster)\n",
                     total, translated, identical, tSlow, tFast, tSlow / std::max (1e-9, tFast));
        CHECK (translated == total && identical == translated, "fast VM identical");
    }

#if ! defined(_WIN32)
    std::printf ("\n[13] v9: Code node as native code (system C++ compiler, same as the app does in the background)\n");
    if (std::system ("c++ --version > /dev/null 2>&1") != 0) std::printf ("    no C++ compiler on PATH - skipped\n");
    else
    {
        // compile synchronously here (the app does the same on a background thread)
        const std::string dir = "/tmp/sg_bench_native_" + std::to_string ((long) getpid());
        std::system (("mkdir -p " + dir).c_str());
        int built = 0, buildFail = 0;
        script::nativeHook() = [&] (std::shared_ptr<const script::Program> p)
        {
            const auto cpp = script::generateCpp (p->fastSample);
            const std::string stem = dir + "/n" + std::to_string (std::hash<std::string>() (cpp));
            if (FILE* f = std::fopen ((stem + ".so").c_str(), "rb")) std::fclose (f);
            else
            {
                std::ofstream (stem + ".cpp") << cpp;
                if (std::system (("c++ -std=c++17 -O2 -ffp-contract=off -fPIC -shared -w " + stem + ".cpp -o " + stem + ".so").c_str()) != 0) { ++buildFail; return; }
            }
            void* h = dlopen ((stem + ".so").c_str(), RTLD_NOW);
            auto fn = h ? (script::NativeSampleFn) dlsym (h, "sg_sample") : nullptr;
            if (fn) { p->native.store (fn); p->nativeState.store (2); ++built; } else ++buildFail;
        };
        std::vector<std::pair<std::string, std::string>> sources { { "default", script::defaultSource() } };
        for (auto& t : R.all())
        {
            if (t->spec.id == "script" || t->spec.id == "group" || t->spec.id == "group_in" || t->spec.id == "group_out" || t->spec.id == "oversample") continue;
            auto nd = t->make (t->spec);
            sources.push_back ({ t->spec.id, ScriptNode::templateFor (*nd) });
        }
        int total = 0, identical = 0;
        for (auto& [nm, src] : sources)
        {
            if (! script::compile (src)->ok()) continue;
            ++total;
            std::vector<float> outs[2];
            for (int mode = 0; mode < 2; ++mode)
            {
                script::nativeEnabled().store (mode == 1);
                Patch p; p.settings.voices = 4;
                auto* osc = p.add ("saw", 0, 0); auto* code = p.add ("script", 100, 0); auto* out = p.add ("audio_out", 200, 0);
                ScriptNode::replaceInPatch (p, code->id, src, sr);
                auto* sn = dynamic_cast<ScriptNode*> (p.find (code->id)->node.get());
                for (int i = 0; i < (int) sn->spec.ins.size(); ++i) p.connect (osc->id, 0, code->id, i);
                if (! sn->spec.outs.empty()) p.connect (code->id, 0, out->id, 0);
                Engine e; e.prepare (sr, 256); e.rebuild (p);
                std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
                MidiEv on[2] { { 0, 0x90, 57, 100 }, { 0, 0x90, 64, 90 } };
                for (int b = 0; b < 100; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 2 : 0); outs[mode].insert (outs[mode].end(), l.begin(), l.end()); }
            }
            bool same = outs[0].size() == outs[1].size();
            for (size_t i = 0; same && i < outs[0].size(); ++i) same = outs[0][i] == outs[1][i] || (std::isnan (outs[0][i]) && std::isnan (outs[1][i]));
            identical += same ? 1 : 0;
            if (! same) std::printf ("    differs: %s\n", nm.c_str());
        }
        script::nativeEnabled().store (true);
        // raw speed of the per-sample code: register VM vs native
        double tv = 0, tn = 0;
        for (auto& [nm, src] : sources)
        {
            auto prg = script::compile (src);
            if (! prg->ok() || ! prg->fastSample.ok) continue;
            script::nativeHook() (prg);
            auto fn = prg->native.load();
            if (! fn) continue;
            const auto& F = prg->fastSample;
            script::State a, b; a.reset (*prg); b.reset (*prg);
            a.R.assign ((size_t) F.nRegs, 0.0); b.R.assign ((size_t) F.nRegs, 0.0);
            for (auto* st : { &a, &b })
            {
                std::copy (F.consts.begin(), F.consts.end(), st->R.begin());
                for (size_t i = 0; i < prg->params.size(); ++i) st->R[(size_t) F.parBase + i] = prg->params[i].defV;
                st->R[(size_t) F.biBase] = sr; st->R[(size_t) F.biBase + 5] = 60; st->R[(size_t) F.biBase + 6] = 261.6; st->R[(size_t) F.biBase + 7] = 1;
            }
            const script::NativeCtx ctx { b.bufPtr.data(), b.bufLen.data(), &b.rng, script::nativeCallFn };
            const int N = 48000;
            auto t0 = Clock::now();
            for (int i = 0; i < N; ++i) { for (int k = 0; k < 4; ++k) a.R[(size_t) F.inBase + k] = std::sin (i * 0.013) * 0.8; script::runFast (F, a.R.data(), a); }
            auto t1 = Clock::now();
            for (int i = 0; i < N; ++i) { for (int k = 0; k < 4; ++k) b.R[(size_t) F.inBase + k] = std::sin (i * 0.013) * 0.8; fn (b.R.data(), &ctx); }
            auto t2 = Clock::now();
            const double ta = std::chrono::duration<double> (t1 - t0).count(), tb = std::chrono::duration<double> (t2 - t1).count();
            tv += ta; tn += tb;
            if (nm == "default" || nm == "svf" || nm == "delay")
                std::printf ("    %-8s register VM %6.1f ns/sample, native %6.1f ns/sample (%.1fx)\n", nm.c_str(), ta / N * 1e9, tb / N * 1e9, ta / std::max (1e-12, tb));
        }
        script::nativeHook() = nullptr;
        std::system (("rm -rf " + dir).c_str());
        std::printf ("    %d scripts: %d native loads (%d build failures), %d bit-identical to the register VM in the engine; per-sample code %.1fx faster overall\n",
                     total, built, buildFail, identical, tv / std::max (1e-12, tn));
        CHECK (buildFail == 0 && identical == total, "native code identical");
    }
#endif

#if ! defined(_WIN32)
    std::printf ("\n[14] v10: C++ Code module (real C++ compiled by the system compiler)\n");
    if (std::system ("c++ --version > /dev/null 2>&1") != 0) std::printf ("    no C++ compiler on PATH - skipped\n");
    else
    {
        const std::string dir = "/tmp/sg_bench_cpp_" + std::to_string ((long) getpid());
        std::system (("mkdir -p " + dir).c_str());
        int fails = 0;
        cpp::buildHook() = [&] (std::shared_ptr<cpp::Module> m)
        {
            const auto code = cpp::generate (m->source, m->decl, false);
            const std::string stem = dir + "/c" + std::to_string (cpp::sourceHash (code));
            std::ofstream (stem + ".cpp") << code;
            const auto t0 = Clock::now();
            if (std::system (("c++ -std=c++20 -O2 -fPIC -shared -w " + stem + ".cpp -o " + stem + ".so 2> " + stem + ".log").c_str()) != 0)
            { cpp::Diag d; d.message = "compile failed"; m->setFailed ({ d }, ""); ++fails; std::system (("head -5 " + stem + ".log").c_str()); return; }
            m->buildSeconds = std::chrono::duration<double> (Clock::now() - t0).count();
            void* h = dlopen ((stem + ".so").c_str(), RTLD_NOW);
            auto get = h ? (const cpp::Abi* (*)()) dlsym (h, "sg_cpp_module") : nullptr;
            if (get) m->setAbi (get()); else { ++fails; cpp::Diag d; d.message = "load failed"; m->setFailed ({ d }, ""); }
        };
        // every example: builds, plays (saw / note in), finite
        for (auto& ex : cpp::examples())
        {
            Patch p; p.settings.voices = 4;
            auto* osc = p.add ("saw", 0, 0); auto* code = p.add ("cpp_code", 100, 0); auto* out = p.add ("audio_out", 200, 0);
            auto* cn = dynamic_cast<CppCodeNode*> (code->node.get());
            const auto& d = cn->applySource (ex.source);
            if (! d.ok()) { std::printf ("    %s: declaration errors\n", ex.name.c_str()); ++fails; continue; }
            if (d.global) code->global = true;
            for (int i = 0; i < (int) cn->spec.ins.size(); ++i) if (cn->spec.ins[(size_t) i].type == SigType::Audio) p.connect (osc->id, 0, code->id, i);
            p.connect (code->id, 0, out->id, 0);
            Engine e; e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            MidiEv on[1] { { 0, 0x90, 57, 100 } };
            double energy = 0; bool finite = true;
            for (int b = 0; b < 150; ++b)
            {
                e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 1 : 0);
                for (int i = 0; i < 256; ++i) { finite &= std::isfinite (l[(size_t) i]); energy += (double) l[(size_t) i] * l[(size_t) i]; }
            }
            const auto m = cn->getModule();
            std::printf ("    %-34s %d ins %d outs %d params, built in %.1f s, rms %.3f%s\n", ex.name.c_str(), (int) d.ins.size(), (int) d.outs.size(), (int) d.params.size(),
                         m->buildSeconds, std::sqrt (energy / (150.0 * 256.0)), finite ? "" : "  NOT FINITE");
            CHECK (m->state.load() == 2 && finite && energy > 1e-3, "C++ example plays: %s", ex.name.c_str());
        }
        // same C++ in a Code node and the native C++: a one-pole filter gives the same numbers (float math)
        {
            const char* src = "SG_INPUT (audio, In)\nSG_OUTPUT (audio, Out)\nSG_PARAM (A, 0, 1, 0.1)\nstruct Voice { float y = 0; };\n"
                              "void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params& p, int n)\n"
                              "{ for (int i = 0; i < n; ++i) { v.y += (in.In[i] - v.y) * p.A; out.Out[i] = v.y; } }\n";
            auto peakOf = [&] (bool withCode)
            {
                Patch p; p.settings.voices = 1;
                auto* osc = p.add ("saw", 0, 0); auto* code = p.add ("cpp_code", 100, 0); auto* out = p.add ("audio_out", 200, 0);
                dynamic_cast<CppCodeNode*> (code->node.get())->applySource (src);
                if (withCode) { p.connect (osc->id, 0, code->id, 0); p.connect (code->id, 0, out->id, 0); }
                else p.connect (osc->id, 0, out->id, 0);
                Engine e; e.prepare (sr, 256); e.rebuild (p);
                std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
                MidiEv on[1] { { 0, 0x90, 60, 100 } };
                float pk = 0;
                for (int b = 0; b < 40; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 1 : 0); if (b > 10) for (float x : l) pk = std::max (pk, std::abs (x)); }
                return pk;
            };
            const float raw = peakOf (false), pk = peakOf (true);
            std::printf ("    one-pole lowpass (A = 0.1) on a 262 Hz saw: peak %.3f -> %.3f\n", raw, pk);
            CHECK (pk > 0.05f && pk < raw * 0.95f, "one-pole C++");
        }
        // v16.6: crash isolation - a crashing / hanging C++ module is switched off, the engine (the DAW) keeps running
        {
            struct Case { const char* name; const char* body; int expect; };
            const Case cases[] = {
                { "null pointer write", "if (p.Crash > 0.5f) { volatile float* z = nullptr; *z = 1.0f; }", faultguard::kAccessViolation },
                { "array out of range", "if (p.Crash > 0.5f) { volatile float* z = out.Out + 400000000; z[0] = 1.0f; }", faultguard::kAccessViolation },
                { "divide by zero", "if (p.Crash > 0.5f) { volatile int a = 7, b = 0; out.Out[0] = (float) (a / b); }", faultguard::kDivideByZero },
                { "endless loop", "if (p.Crash > 0.5f) { volatile int k = 1; while (k) {} }", faultguard::kHang },
                { "endless recursion", "if (p.Crash > 0.5f) out.Out[0] = rec (1);", -1 },
                { "uncaught exception", "if (p.Crash > 0.5f) throw 42;", faultguard::kCppException },
            };
            CppCodeNode::hangLimitMs = 400;
            for (auto& cs : cases)
            {
                std::string src = "SG_INPUT (audio, In)\nSG_OUTPUT (audio, Out)\nSG_PARAM (Crash, 0, 1, 0)\nstruct Voice { float y = 0; };\n"
                                  "static int rec (int d) { volatile char pad[2048]; pad[0] = (char) d; return rec (d + 1) + pad[0]; }\n"
                                  "void process (Voice& v, const Context&, const Inputs& in, Outputs& out, const Params& p, int n)\n{\n"
                                  "    for (int i = 0; i < n; ++i) out.Out[i] = in.In[i] * 0.5f;\n    ";
                src += cs.body; src += "\n    (void) v;\n}\n";
                Patch p; p.settings.voices = 2;
                auto* osc = p.add ("saw", 0, 0); auto* code = p.add ("cpp_code", 100, 0); auto* out = p.add ("audio_out", 200, 0);
                auto* cn = dynamic_cast<CppCodeNode*> (code->node.get());
                cn->applySource (src);
                p.connect (osc->id, 0, code->id, 0); p.connect (code->id, 0, out->id, 0);
                p.connect (osc->id, 0, out->id, 0);                      // a healthy path next to the module
                Engine e; e.prepare (sr, 256); e.rebuild (p);
                std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
                MidiEv on[1] { { 0, 0x90, 60, 100 } };
                float pkBefore = 0, pkAfter = 0; bool finite = true;
                const auto t0 = Clock::now();
                for (int b = 0; b < 60; ++b)
                {
                    if (b == 20) cn->setParam (0, 1.0f);                // trigger the bug
                    e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 1 : 0);
                    for (float x : l) { finite &= std::isfinite (x); (b < 20 ? pkBefore : pkAfter) = std::max (b < 20 ? pkBefore : pkAfter, std::abs (x)); }
                }
                const double secs = std::chrono::duration<double> (Clock::now() - t0).count();
                const auto m = cn->getModule();
                const int f = m ? m->fault.load() : 0;
                const bool kindOk = cs.expect < 0 ? (f == faultguard::kStackOverflow || f == faultguard::kAccessViolation) : f == cs.expect;
                std::printf ("    %-20s -> %s | host alive, healthy path peak %.2f -> %.2f, %.2f s\n", cs.name, m ? m->faultText().c_str() : "?", pkBefore, pkAfter, secs);
                CHECK (kindOk && finite && pkAfter > 0.3f && pkAfter < pkBefore, "crash isolated: %s", cs.name);
                // restart: fresh instances of the same code, bug not triggered -> plays again
                cn->setParam (0, 0.0f);
                CHECK (CppCodeNode::restart (p, code->id, sr), "restart after %s", cs.name);
                auto* cn2 = dynamic_cast<CppCodeNode*> (p.find (code->id)->node.get());
                e.rebuild (p);
                float pk2 = 0;
                for (int b = 0; b < 30; ++b) { e.process (o, 2, in, 2, in, 2, 256, b == 0 ? on : nullptr, b == 0 ? 1 : 0); if (b > 5) for (float x : l) pk2 = std::max (pk2, std::abs (x)); }
                CHECK (! cn2->getModule()->crashed() && pk2 > pkAfter * 1.2f, "module plays again after restart (%s, peak %.2f)", cs.name, pk2);
            }
            CppCodeNode::hangLimitMs = 1500;
        }
        // declaration errors are reported on the right line
        {
            const auto d = cpp::parse ("SG_INPUT (audio, In)\nSG_OUTPUT (audoi, Out)\nSG_PARAM (Gain, 1, 0, 0.5)\n");
            int l2 = 0, l3 = 0; for (auto& g : d.diags) { if (g.line == 2) ++l2; if (g.line == 3) ++l3; }
            std::printf ("    declaration errors: %d (line 2: %d, line 3: %d) - '%s'\n", (int) d.diags.size(), l2, l3, d.diags.empty() ? "" : d.diags[0].message.c_str());
            CHECK (l2 == 1 && l3 == 1, "declaration diagnostics");
        }
        // what an exported plugin compiles in: every example as one static translation unit
        {
            std::string tu = "#include \"SGCppAbi.h\"\n#include <cmath>\n#include <cstdint>\n#include <cstring>\n#include <cstdlib>\n#include <algorithm>\n#include <array>\n#include <vector>\n#include <complex>\n#include <limits>\n#include <numeric>\n#include <random>\n#include <utility>\n#include <new>\n";
            std::set<uint64_t> seen;
            for (auto& ex : cpp::examples()) if (seen.insert (cpp::sourceHash (ex.source)).second) tu += cpp::generate (ex.source, cpp::parse (ex.source), true);
            std::ofstream (dir + "/static.cpp") << tu;
            const int rc = std::system (("c++ -std=c++20 -fsyntax-only -w -I " SG_BENCH_CORE_DIR " " + dir + "/static.cpp").c_str());
            std::printf ("    static build of all examples (exported plugins): %s\n", rc == 0 ? "compiles" : "FAILED");
            CHECK (rc == 0, "static C++ modules");
        }
        cpp::buildHook() = nullptr;
        std::system (("rm -rf " + dir).c_str());
        CHECK (fails == 0, "C++ module builds");
    }
#endif

    std::printf ("\n[15] v11: Resonator (modal synthesis, up to 512 modes per body)\n");
    {
        auto renderReso = [&] (std::function<void (Node&)> set, double seconds, int notes, int pitch, double* cpu)
        {
            Patch p; p.settings.voices = 16;
            auto* rs = p.add ("resonator", 0, 0); auto* out = p.add ("audio_out", 200, 0);
            p.connect (rs->id, 0, out->id, 0);
            set (*rs->node);
            Engine e; e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f), all; float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            std::vector<MidiEv> on, off; for (int k = 0; k < notes; ++k) { on.push_back ({ 0, 0x90, (uint8_t) (pitch + 4 * k), 100 }); off.push_back ({ 0, 0x80, (uint8_t) (pitch + 4 * k), 0 }); }
            const int blocks = (int) (sr * seconds / 256);
            auto t0 = Clock::now();
            for (int b = 0; b < blocks; ++b)
            {
                const bool first = b == 0, rel = b == blocks * 3 / 4;
                e.process (o, 2, in, 2, in, 2, 256, first ? on.data() : rel ? off.data() : nullptr, first || rel ? notes : 0);
                all.insert (all.end(), l.begin(), l.end());
            }
            if (cpu) *cpu = 100.0 * std::chrono::duration<double> (Clock::now() - t0).count() / seconds;
            return all;
        };
        auto rmsOf = [&] (const std::vector<float>& x, double a, double b) { double s2 = 0; int n = 0; for (int i = (int) (a * sr); i < (int) (b * sr) && i < (int) x.size(); ++i, ++n) s2 += x[(size_t) i] * x[(size_t) i]; return n ? std::sqrt (s2 / n) : 0.0; };
        int ok = 0, total = 0;
        for (int m = 0; m < reso::kNumModels; ++m)
            for (int st = 0; st < 4; ++st)
            {
                auto y = renderReso ([&] (Node& n) { n.setParam (reso::kA + reso::Model, (float) m); n.setParam (reso::kStructure, (float) st);
                                                    n.setParam (reso::kA + reso::Partials, 256); n.setParam (reso::kB + reso::Partials, 256); }, 2.5, 1, 57, nullptr);
                float pk = 0; bool fin = true; for (float v : y) { fin &= std::isfinite (v); pk = std::max (pk, std::abs (v)); }
                ++total; if (fin && pk > 0.02f && pk < 4.0f && rmsOf (y, 1.0, 1.5) < rmsOf (y, 0, 0.5)) ++ok;
            }
        std::printf ("    %d / %d model x structure combinations play, stay finite and ring out\n", ok, total);
        CHECK (ok == total, "resonator models");
        auto y = renderReso ([&] (Node& n) { n.setParam (reso::kA + reso::Model, 0); n.setParam (reso::kA + reso::Damping, 0); n.setParam (reso::kA + reso::Decay, 2.0f);
                                            n.setParam (reso::kA + reso::Partials, 1); }, 3.0, 1, 57, nullptr);
        const double drop = 20 * std::log10 (rmsOf (y, 0.866, 0.966) / rmsOf (y, 0.2, 0.3));
        std::printf ("    T60 2 s -> %.1f dB over 0.667 s (expected -20.0)\n", drop);
        CHECK (std::abs (drop + 20) < 1.5, "resonator decay");
        y = renderReso ([&] (Node& n) { n.setParam (reso::kStructure, 3); n.setParam (reso::kCoupling, 1.0f); n.setParam (reso::kA + reso::Decay, 30.0f); n.setParam (reso::kB + reso::Decay, 30.0f);
                                       n.setParam (reso::kB + reso::Model, 9); n.setParam (reso::kB + reso::Tune, 0); n.setParam (reso::kA + reso::Damping, 0); n.setParam (reso::kB + reso::Damping, 0); }, 10.0, 1, 57, nullptr);
        bool never = true; double prev = 1e9; for (int s2 = 1; s2 < 7; ++s2) { const double x = rmsOf (y, s2, s2 + 1); if (x > prev * 1.05) never = false; prev = x; }
        std::printf ("    coupled bodies, coupling 1, 30 s decays, all modes aligned: energy never grows %s\n", never ? "yes" : "NO");
        CHECK (never, "resonator coupling stable");
        double cpu8 = 0, cpu1 = 0;
        renderReso ([&] (Node& n) { n.setParam (reso::kA + reso::Partials, 512); n.setParam (reso::kB + reso::Partials, 512); n.setParam (reso::kStructure, 3);
                                   n.setParam (reso::kA + reso::Model, 4); n.setParam (reso::kB + reso::Model, 5); n.setParam (reso::kA + reso::Decay, 8.0f); n.setParam (reso::kB + reso::Decay, 8.0f); }, 2.0, 8, 36, &cpu8);
        renderReso ([&] (Node&) {}, 2.0, 1, 60, &cpu1);
        std::printf ("    CPU: 8 voices x 1024 modes coupled %.1f %% of one core; 1 voice default (64 modes) %.2f %%\n", cpu8, cpu1);
    }
    std::printf ("\n[16] v11: effects sleep when silent\n");
    {
        auto run = [&] (bool sleep)
        {
            Patch p; auto* a = p.add ("audio_in", 0, 0); auto* rv = p.add ("reverb", 100, 0); auto* ch = p.add ("chorus", 200, 0); auto* o = p.add ("audio_out", 300, 0);
            p.connect (a->id, 0, rv->id, 0); p.connect (rv->id, 0, ch->id, 0); p.connect (ch->id, 0, o->id, 0);
            Engine e; e.sleepEnabled = sleep; e.prepare (sr, 256); e.rebuild (p);
            std::vector<float> l (256), r (256), x (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { x.data(), x.data() };
            x[0] = 1.0f; e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0); x[0] = 0.0f;
            for (int b = 0; b < (int) (sr * 12 / 256); ++b) e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0);   // tail dies away
            const int s0 = e.sleepingNow.load();
            auto t0 = Clock::now();
            for (int b = 0; b < 2000; ++b) e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0);
            const double t = std::chrono::duration<double> (Clock::now() - t0).count();
            x[0] = 0.5f; e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0);   // wakes up on input
            float pk = 0; for (int b = 0; b < 20; ++b) { x[0] = 0; e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0); for (float v : l) pk = std::max (pk, std::abs (v)); }
            return std::tuple<double, int, float> (t, e.sleepingNow.load() - s0, pk);
        };
        auto [ta, na, pa] = run (false);
        auto [tb, nb, pb] = run (true);
        std::printf ("    silent reverb + chorus: %.2f ms awake vs %.2f ms asleep for 2000 blocks (%.0fx less), %d node-runs skipped, wakes on input: %s\n",
                     ta * 1000, tb * 1000, ta / std::max (1e-9, tb), nb, pb > 1e-4f ? "yes" : "NO");
        CHECK (tb < ta * 0.5 && pb > 1e-4f, "effects sleep");
    }
    std::printf ("\n[17] v13: live error detector + IntelliSense for code modules\n");
    {
        int findings = 0;
        for (auto& ex : cpp::examples()) findings += (int) assist::lintCpp (ex.source).size();
        std::printf ("    lint of %d built-in C++ examples: %d false findings\n", (int) cpp::examples().size(), findings);
        CHECK (findings == 0, "lint false positives on valid examples");
        // typical mistakes found live, each on the right line
        std::string src = cpp::defaultSource();
        const auto at = src.find ("    for (int i = 0; i < n; ++i)");
        const int ln = 1 + (int) std::count (src.begin(), src.begin() + (long) at, '\n');
        src.insert (at, "    float a = p.Cutof;\n    in.In[0] = 1.0f;\n    float b = 1.0f\n    float c = (a + b;\n");
        auto d = assist::lintCpp (src);
        auto on = [&] (int l, const char* w) { for (auto& x : d) if (x.line == l && x.message.find (w) != std::string::npos) return true; return false; };
        const bool all = on (ln, "p.Cutoff") && on (ln + 1, "read-only") && on (ln + 2, "missing ';'") && on (ln + 3, "never closed");
        std::printf ("    4 planted mistakes: %s (%d findings)\n", all ? "all found on the right lines" : "MISSED", (int) d.size());
        CHECK (all, "lint finds planted mistakes");
        // speed: the linter runs ~150 ms after each keystroke on the message thread
        std::string big; for (int k = 0; k < 12; ++k) big += cpp::examples()[(size_t) k % cpp::examples().size()].source;
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < 20; ++k) { (void) assist::lintCpp (big); (void) assist::completeCpp (big, (int) big.size() / 2, true); }
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count() / 20.0;
        std::printf ("    lint + completion of a %d-line module: %.2f ms\n", (int) std::count (big.begin(), big.end(), '\n'), ms);
        CHECK (ms < 30.0, "lint fast enough for live use");
        auto c = assist::completeCpp (cpp::defaultSource() + "\nvoid f (const Context& ctx) { ctx.", (int) cpp::defaultSource().size() + 35, false);
        std::printf ("    completion after 'ctx.': %d fields\n", (int) c.items.size());
        CHECK (c.items.size() == 16, "ctx completion");
        auto e = assist::explainCpp ("'tanh' was not declared in this scope", cpp::defaultSource());
        CHECK (e.find ("std::tanh") != std::string::npos, "compiler message explained");
        // script runtime checker: line numbers of runtime problems
        auto prog = script::compile ("in audio In\nout audio Out\nparam G 0 1 0\n@sample\nOut = In / G\n");
        auto rep = script::checkRuntime (*prog);
        const bool line5 = ! rep.issues.empty() && rep.issues[0].line == 5;
        std::printf ("    script runtime check: %s\n", line5 ? ("line 5: " + rep.issues[0].message).c_str() : "MISSED");
        CHECK (line5, "runtime division by zero on line 5");
    }
    std::printf ("\n%s (%d failure%s)\n", failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
