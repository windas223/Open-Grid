// v20 stress tests: random patches (fuzzing), recompiling while audio runs, sample rates / host block sizes,
// denormal CPU spikes, oversampling latency. Seeded - a failure prints the seed and the patch to reproduce it.
//   sg_test_stress [iterations] [seed]
#include "SGEngine.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <chrono>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

struct R { uint64_t s; explicit R (uint64_t x) : s (x * 0x9E3779B97F4A7C15ull + 1) {} uint32_t u() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t) (s >> 11); }
           float f() { return (float) (u() & 0xffffff) / 16777216.0f; } int i (int n) { return n > 0 ? (int) (u() % (uint32_t) n) : 0; } };

// modules a random patch may use: everything in the catalogue except containers, ports and code modules (they need source)
static std::vector<std::string> fuzzable()
{
    std::vector<std::string> r;
    for (auto& t : Registry::get().all())
    {
        const auto& s = t->spec;
        if (s.hidden || s.id == "group" || s.id == "group_in" || s.id == "group_out" || s.id == "oversample" || s.id == "spectral_macro"
            || s.id == "script" || s.id == "cpp_code" || s.id == "audio_out") continue;
        r.push_back (s.id);
    }
    return r;
}

static std::string describe (const Patch& p)
{
    std::string d;
    for (auto& n : p.nodes) { d += n.type; d += n.global ? "(g) " : " "; }
    return d;
}

// builds a random patch: 4-12 random modules, random cables (mostly forward, some feedback), random settings
static void randomPatch (Patch& p, R& r, const std::vector<std::string>& pool)
{
    p.clear();
    p.settings.voices = 1 + r.i (8);
    p.settings.feedbackMode = r.i (2);
    std::vector<int> ids { p.add ("audio_in", 0, 0)->id, p.add ("note_in", 0, 100)->id };
    const int count = 4 + r.i (9);
    for (int k = 0; k < count; ++k)
    {
        auto* n = p.add (pool[(size_t) r.i ((int) pool.size())], 100.0f * (k + 1), 0);
        if (n == nullptr || n->node == nullptr) continue;
        if (r.i (4) == 0 && ! n->node->spec.forceGlobal) n->global = ! n->global;
        for (int q = 0; q < n->node->numParams(); ++q)
        {
            const auto& ps = n->node->spec.params[(size_t) q];
            if (r.i (3) == 0) n->node->setParam (q, ps.minV + (ps.maxV - ps.minV) * r.f());           // a third of the knobs anywhere in range
        }
        ids.push_back (n->id);
    }
    const int out = p.add ("audio_out", 2000, 0)->id;
    for (size_t k = 2; k < ids.size(); ++k)
    {
        auto* n = p.find (ids[k]);
        const int nin = (int) n->node->spec.ins.size();
        for (int q = 0; q < std::min (nin, 4); ++q)
        {
            if (r.i (3) == 0) continue;
            const bool feedback = r.i (10) == 0 && k + 1 < ids.size();
            const int src = feedback ? ids[k + 1 + (size_t) r.i ((int) (ids.size() - k - 1))] : ids[(size_t) r.i ((int) k)];
            auto* sn = p.find (src);
            if (sn == nullptr || sn->node->spec.outs.empty()) continue;
            p.connect (src, r.i ((int) sn->node->spec.outs.size()), ids[k], q);
        }
    }
    for (int k = 0; k < 2; ++k)
    {
        auto* sn = p.find (ids[(size_t) (2 + r.i ((int) ids.size() - 2))]);
        if (sn && ! sn->node->spec.outs.empty()) p.connect (sn->id, 0, out, 0);
    }
}

static bool runFinite (Engine& e, R& r, int blocks, int maxBlock, float* peak)
{
    std::vector<float> l ((size_t) maxBlock), rr ((size_t) maxBlock), in ((size_t) maxBlock);
    float* o[2] { l.data(), rr.data() };
    bool fin = true;
    for (int b = 0; b < blocks; ++b)
    {
        const int n = 1 + r.i (maxBlock);
        for (int i = 0; i < n; ++i) in[(size_t) i] = 0.5f * std::sin (0.05f * (float) (b * 997 + i)) + (r.f() - 0.5f) * 0.2f;
        const float* ip[2] { in.data(), in.data() };
        MidiEv ev[3]; int ne = 0;
        if (r.i (4) == 0) { ev[ne].pos = r.i (n); ev[ne].status = 0x90; ev[ne].d1 = (uint8_t) (36 + r.i (60)); ev[ne].d2 = (uint8_t) (1 + r.i (127)); ++ne; }
        if (r.i (5) == 0) { ev[ne].pos = r.i (n); ev[ne].status = 0x80; ev[ne].d1 = (uint8_t) (36 + r.i (60)); ev[ne].d2 = 0; ++ne; }
        if (r.i (6) == 0) { ev[ne].pos = r.i (n); ev[ne].status = 0xB0; ev[ne].d1 = (uint8_t) r.i (120); ev[ne].d2 = (uint8_t) r.i (128); ++ne; }
        for (int a = 0; a < ne; ++a) for (int c = a + 1; c < ne; ++c) if (ev[c].pos < ev[a].pos) std::swap (ev[a], ev[c]);
        e.process (o, 2, ip, 2, ip, 2, n, ne ? ev : nullptr, ne);
        for (int i = 0; i < n; ++i)
        {
            fin &= std::isfinite (l[(size_t) i]) && std::isfinite (rr[(size_t) i]);
            *peak = std::max (*peak, std::max (std::abs (l[(size_t) i]), std::abs (rr[(size_t) i])));
        }
    }
    return fin;
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    const int iterations = argc > 1 ? std::max (0, std::atoi (argv[1])) : 300;
    const uint64_t seed0 = argc > 2 ? (uint64_t) std::strtoull (argv[2], nullptr, 10) : 20261125ull;
    const auto pool = fuzzable();
    std::printf ("[fuzz] %d random patches from %zu module types (seed %llu)\n", iterations, pool.size(), (unsigned long long) seed0);
    {
        int bad = 0, huge = 0;
        for (int it = 0; it < iterations; ++it)
        {
            R r (seed0 + (uint64_t) it);
            Engine e (1); e.prepare (r.i (2) ? 48000.0 : 44100.0, 1024);
            Patch p; randomPatch (p, r, pool);
            e.rebuild (p);
            float peak = 0;
            const bool fin = runFinite (e, r, 40, 1024, &peak);
            if (! fin) { ++bad; if (bad <= 10) std::printf ("    non-finite output: seed %llu: %s\n", (unsigned long long) (seed0 + (uint64_t) it), describe (p).c_str()); }
            else if (peak > 1.0e4f) { ++huge; if (huge <= 5) std::printf ("    note: peak %.3g (finite) seed %llu: %s\n", peak, (unsigned long long) (seed0 + (uint64_t) it), describe (p).c_str()); }
        }
        CHECK (bad == 0, "%d random patches: every output sample finite (%d not)", iterations, bad);
        std::printf ("    %d patch(es) reached peaks above 80 dBFS (finite, feedback / gain at random settings)\n", huge);
    }

    std::printf ("[recompile while playing]\n");
    {
        Engine e (2); e.prepare (48000.0, 256);
        std::atomic<bool> stop { false }, nonFinite { false };
        std::atomic<long> blocks { 0 };
        Patch p; R r (seed0 ^ 0xabcdef);
        randomPatch (p, r, pool);
        e.rebuild (p);
        std::thread audio ([&]
        {
            R ar (7);
            std::vector<float> l (256), rr (256), in (256, 0.1f); float* o[2] { l.data(), rr.data() }; const float* ip[2] { in.data(), in.data() };
            while (! stop.load())
            {
                MidiEv ev; ev.pos = 0; ev.status = 0x90; ev.d1 = (uint8_t) (40 + ar.i (40)); ev.d2 = 90;
                const bool note = ar.i (8) == 0;
                e.process (o, 2, ip, 2, ip, 2, 256, note ? &ev : nullptr, note ? 1 : 0);
                for (float v : l) if (! std::isfinite (v)) nonFinite.store (true);
                blocks.fetch_add (1);
            }
        });
        int rebuilds = 0;
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds (8) && rebuilds < 400)
        {
            Patch q; randomPatch (q, r, pool);
            e.rebuild (q);
            e.collectGarbage();
            ++rebuilds;
        }
        stop.store (true); audio.join();
        CHECK (! nonFinite.load() && blocks.load() > 100, "%d recompiles while the audio thread ran %ld blocks: no crash, finite output", rebuilds, blocks.load());
    }

    std::printf ("[sample rates / host block sizes]\n");
    {
        bool ok = true;
        for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
            for (int hb : { 1, 13, 64, 512, 2048 })
            {
                Engine e (1); e.prepare (rate, hb);
                Patch p;
                const int ni = p.add ("note_in", 0, 0)->id, osc = p.add ("supersaw", 100, 0)->id, f = p.add ("ladder", 200, 0)->id,
                          env = p.add ("adsr", 300, 0)->id, rv = p.add ("reverb", 400, 0)->id, out = p.add ("audio_out", 500, 0)->id;
                (void) ni;
                p.connect (osc, 0, f, 0); p.connect (f, 0, env, 0); p.connect (env, 0, rv, 0); p.connect (rv, 0, out, 0);
                e.rebuild (p);
                std::vector<float> l ((size_t) hb), rr ((size_t) hb), z ((size_t) hb, 0.0f); float* o[2] { l.data(), rr.data() }; const float* ip[2] { z.data(), z.data() };
                const int total = (int) (rate * 0.5);
                double en = 0; bool fin = true;
                for (int done = 0; done < total; done += hb)
                {
                    MidiEv ev; ev.pos = 0; ev.status = 0x90; ev.d1 = 57; ev.d2 = 100;
                    e.process (o, 2, ip, 2, ip, 2, hb, done == 0 ? &ev : nullptr, done == 0 ? 1 : 0);
                    for (int i = 0; i < hb; ++i) { fin &= std::isfinite (l[(size_t) i]); en += (double) l[(size_t) i] * l[(size_t) i]; }
                }
                const bool good = fin && en > 1.0;
                if (! good) std::printf ("    FAIL at %.0f Hz, host block %d (finite %d, energy %.3g)\n", rate, hb, (int) fin, en);
                ok &= good;
            }
        CHECK (ok, "synth + reverb at 44.1-192 kHz with host blocks of 1, 13, 64, 512, 2048 samples: finite and audible");
    }

    std::printf ("[denormals]\n");
    {
        Engine e (1); e.prepare (48000.0, 256);
        Patch p;
        const int a = p.add ("audio_in", 0, 0)->id, f1 = p.add ("svf", 100, 0)->id, f2 = p.add ("ladder", 200, 0)->id, rv = p.add ("reverb", 300, 0)->id,
                  dl = p.add ("delay", 400, 0)->id, ph = p.add ("phaser", 500, 0)->id, out = p.add ("audio_out", 600, 0)->id;
        p.connect (a, 0, f1, 0); p.connect (f1, 0, f2, 0); p.connect (f2, 0, rv, 0); p.connect (rv, 0, dl, 0); p.connect (dl, 0, ph, 0); p.connect (ph, 0, out, 0);
        e.sleepEnabled = false;                                // measure the DSP itself, not the idle optimisation
        e.rebuild (p);
        std::vector<float> l (256), rr (256), in (256); float* o[2] { l.data(), rr.data() }; const float* ip[2] { in.data(), in.data() };
        auto timeBlocks = [&] (int blocks, float amp)
        {
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b)
            {
                for (int i = 0; i < 256; ++i) in[(size_t) i] = amp * std::sin (0.07f * (float) (b * 256 + i));
                e.process (o, 2, ip, 2, ip, 2, 256, nullptr, 0);
            }
            return std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - t0).count() / blocks;
        };
        const double busy = timeBlocks (400, 0.5f);
        timeBlocks (1900, 0.0f);                                   // ~10 s of decaying tails
        const double quiet = timeBlocks (400, 0.0f);
        std::printf ("    %.1f us per block with signal, %.1f us after 10 s of silence\n", busy, quiet);
        CHECK (quiet < 3.0 * busy + 5.0, "no denormal slowdown on decaying tails");
    }

    std::printf ("[oversampling latency]\n");
    {
        bool ok = true;
        for (int factorIdx = 1; factorIdx <= 4; ++factorIdx)
        {
            Engine e (1); e.prepare (48000.0, 256);
            Patch p;
            const int a = p.add ("audio_in", 0, 0)->id, out = p.add ("audio_out", 600, 0)->id;
            auto* g = p.add ("group", 200, 0); const int gid = g->id; g->node->setParam (0, (float) factorIdx);
            auto* gi = p.add ("group_in", 0, 0); gi->parent = gid; auto* go = p.add ("group_out", 400, 0); go->parent = gid;
            auto* gn = p.add ("gain", 200, 0); gn->parent = gid; gn->global = true;   // post-voice: no notes needed
            p.refreshGroup (gid);
            p.connect (gi->id, 0, gn->id, 0); p.connect (gn->id, 0, go->id, 0);
            p.connect (a, 0, gid, 0); p.connect (gid, 0, out, 0);
            e.rebuild (p);
            // measure: delay of a band-limited click through the Macro (peak of the cross-correlation)
            const int len = 4096;
            std::vector<float> x ((size_t) len, 0.0f), y;
            for (int k = -40; k <= 40; ++k) { const double t = k; x[(size_t) (1000 + k)] = (float) (k == 0 ? 1.0 : std::sin (M_PI * t * 0.4) / (M_PI * t * 0.4)) * (float) (0.5 + 0.5 * std::cos (M_PI * k / 41.0)); }
            std::vector<float> l (256), rr (256), in (256); float* o[2] { l.data(), rr.data() };
            for (int b = 0; b < len / 256; ++b) { for (int i = 0; i < 256; ++i) in[(size_t) i] = x[(size_t) (b * 256 + i)]; const float* ip[2] { in.data(), in.data() }; e.process (o, 2, ip, 2, ip, 2, 256, nullptr, 0); y.insert (y.end(), l.begin(), l.end()); }
            double best = -1; int lag = 0;
            for (int d = 0; d < 200; ++d) { double c = 0; for (int i = 900; i < 1100; ++i) c += x[(size_t) i] * y[(size_t) (i + d)]; if (c > best) { best = c; lag = d; } }
            const int rep = e.pathLatency();
            std::printf ("    %dx: measured %d samples, reported %d\n", 1 << factorIdx, lag, rep);
            ok &= std::abs (lag - rep) <= 1;
        }
        CHECK (ok, "oversampled Macro delay is reported within 1 sample (2x - 16x)");
    }

    {
        const float inf = std::numeric_limits<float>::infinity();
        const float nan = std::numeric_limits<float>::quiet_NaN();
        CHECK (sg::safeSignal (inf) == 0 && sg::safeSignal (-inf) == 0
            && sg::safeSignal (nan) == 0 && sg::safeSignal (0.25f) == 0.25f
            && sg::safeSignal (2.0f, 1.0f) == 1.0f, "signal protection handles nonfinite and excessive input");
        sg::Patch patch;
        const auto inputId = patch.add ("audio_in", 0, 0)->id;
        const auto outputId = patch.add ("audio_out", 200, 0)->id;
        patch.connect (inputId, 0, outputId, 0);
        sg::Engine engine;
        engine.prepare (48000, 64);
        engine.rebuild (patch);
        std::array<float, 64> left {}, right {}, input {};
        input[0] = nan; input[1] = inf; input[2] = -inf; input[32] = 0.25f;
        const float* inputs[] { input.data() };
        float* outputs[] { left.data(), right.data() };
        engine.process (outputs, 2, inputs, 1, nullptr, 0, 64, nullptr, 0);
        CHECK (std::all_of (left.begin(), left.end(), [](float x) { return std::isfinite (x); })
            && std::abs (left[32]) > 0.01f, "bad host input does not poison later valid audio");
        CHECK (engine.stats.numericalFaults.events.load() > 0
            && engine.stats.numericalFaults.latestOrigin.load() == sg::NumericalFaults::mainInput,
            "numeric fault telemetry identifies the main input");
        engine.patchMemoryBudget = 1;
        const auto rejected = engine.rebuild (patch);
        input.fill (0.25f);
        engine.process (outputs, 2, inputs, 1, nullptr, 0, 64, nullptr, 0);
        CHECK (!rejected.ok && std::abs (left[32]) > 0.01f,
            "rejected memory-budget rebuild keeps the preceding DSP graph audible");
    }
    {
        std::array<float, 8> samples { 1, 1, 1, 1, std::numeric_limits<float>::quiet_NaN(), 1, 1, 1 };
        CHECK (sg::NumericalFaults::scrub (samples.data(), int (samples.size()), 8.0f, true)
            && samples[0] > samples[3] && samples[3] > samples[4] && samples[4] == 0 && samples[7] == 0,
            "fault path tapers valid audio into silence");
    }
    {
        int destroyed = 0;
        struct Tracked { int& count; ~Tracked() { ++count; } };
        {
            sg::RTObject<Tracked> slot;
            for (int iteration = 0; iteration < 512; ++iteration)
            {
                slot.publish (std::unique_ptr<Tracked> (new Tracked { destroyed }));
                slot.acquire();
            }
            slot.collect();
            CHECK (destroyed == 511, "stream replacement reclaims superseded objects during use");
        }
        CHECK (destroyed == 512, "stream teardown reclaims the final object");
    }
    std::printf ("%s (%d failure(s))\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
