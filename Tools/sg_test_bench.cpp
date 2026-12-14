// v45: DSP bench (code editor BENCH tab) + native DC blocking of the code modules
#include "SGBench.h"
#include "SGEngine.h"
#include "SGNodesV5.h"
#include <cstdio>

using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static bench::Factory makeScript (const std::string& src)
{
    return [src] () -> std::unique_ptr<Node>
    {
        auto n = Registry::get().create ("script");
        auto* sn = dynamic_cast<ScriptNode*> (n.get());
        auto pr = sn->applySource (src);
        if (! pr->ok()) { std::printf ("script error: %s\n", pr->diags.empty() ? "?" : pr->diags[0].message.c_str()); return nullptr; }
        return n;
    };
}
static const bench::Result* find (const bench::Report& r, const std::string& name)
{
    for (auto& x : r.results) if (x.name.rfind (name, 0) == 0) return &x;
    return nullptr;
}
static void show (const bench::Report& r) { std::printf ("%s", r.text().c_str()); }

int main()
{
    // Keep host timing and callback boundaries when the internal DSP block is smaller.
    {
        const auto make = makeScript ("@dc off\nin audio In\nout audio Out\n@sample\nOut = In;\n");
        bench::detail::Rig rig (make(), 48000, 2048);
        rig.measure = true;
        std::vector<int64_t> callbacks;
        auto input = [] (int64_t i) { return float (i % 251) / 512.f; };
        rig.render (4113, input, [&] (int64_t i) { callbacks.push_back (i); });
        const std::vector<int64_t> expected { 0, 2048, 4096 };
        CHECK (callbacks == expected && rig.blockUs.size() == expected.size(), "one timing per host callback");
        bool exact = true;
        for (size_t i = 0; i < rig.L.size(); ++i)
            exact = exact && rig.L[i] == input (i) && rig.R[i] == input (i);
        CHECK (exact, "large host buffers and partial tail preserve all samples");
    }
    // a clean gain: linear, no aliasing, flat response, no DC
    {
        auto r = bench::run (makeScript ("in audio In\nout audio Out\nparam Gain 0 2 1\n@sample\nOut = In * Gain;\n"));
        show (r);
        CHECK (! r.generator && r.fails == 0, "clean gain: no failures (%s)", r.headline.c_str());
        CHECK (r.thd < 0.01f && r.aliasDb < -100.0f, "clean gain: THD %.5f %%, aliasing %.1f dB", r.thd, r.aliasDb);
        float maxDev = 0; for (size_t i = 0; i < r.respHz.size(); ++i) if (r.respHz[i] > 40) maxDev = std::max (maxDev, std::abs (r.respDb[i]));
        CHECK (maxDev < 0.2f && r.latency == 0.0f, "clean gain: flat response above 40 Hz (max %.3f dB), latency %.0f", maxDev, r.latency);
        auto* z = find (r, "Knob changes");
        CHECK (z && z->verdict == bench::Warn, "an unsmoothed Gain knob is flagged as zipper noise (%s)", z ? z->value.c_str() : "-");
    }
    // a smoothed gain passes the zipper test
    {
        auto r = bench::run (makeScript ("in audio In\nout audio Out\nparam Gain 0 2 1\nvar g;\n@init\ng = Gain;\n@sample\ng += (Gain - g) * 0.002;\nOut = In * g;\n"));
        auto* z = find (r, "Knob changes");
        CHECK (z && z->verdict == bench::Pass, "a smoothed knob passes the zipper test");
    }
    // hard clipping: harmonics + aliasing
    {
        auto r = bench::run (makeScript ("in audio In\nout audio Out\n@sample\nOut = hardclip(In * 8) * 0.5;\n"));
        auto* a = find (r, "Aliasing");
        CHECK (r.thd > 5.0f && a && a->verdict != bench::Pass, "hard clipper: THD %.1f %%, aliasing flagged (%.1f dB)", r.thd, r.aliasDb);
        CHECK (r.harmDb.size() == 12 && r.harmDb[2] > -20.0f && r.harmDb[1] < -60.0f, "odd harmonics dominate (H3 %.1f dB, H2 %.1f dB)", r.harmDb[2], r.harmDb[1]);
    }
    // a one-pole low-pass: response falls, -3 dB near the cutoff
    {
        auto r = bench::run (makeScript ("in audio In\nout audio Out\nvar lp;\n@sample\nlp += (In - lp) * 0.1;\nOut = lp;\n"));
        auto* bw = find (r, "Bandwidth");
        // one-pole with a = 0.1 at 48 kHz: fc ~ 800 Hz
        float at10k = 0; for (size_t i = 0; i < r.respHz.size(); ++i) if (r.respHz[i] < 10000) at10k = r.respDb[i];
        CHECK (at10k < -15.0f && bw != nullptr, "low-pass response: %.1f dB at 10 kHz (%s)", at10k, bw ? bw->value.c_str() : "-");
    }
    // a delay: latency detected
    {
        auto r = bench::run (makeScript ("in audio In\nout audio Out\nbuf d[64];\nvar w;\n@sample\nOut = d[w];\nd[w] = In;\nw = (w + 1) % 32;\n"));
        CHECK (std::abs (r.latency - 32.0f) < 1.0f, "a 32-sample delay is measured (%.0f samples) and flagged as unreported", r.latency);
        auto* l = find (r, "Latency");
        CHECK (l && l->verdict == bench::Warn, "unreported latency is a warning");
    }
    // DC: on by default, "@dc off" keeps the offset
    {
        auto on = bench::run (makeScript ("in audio In\nout audio Out\n@sample\nOut = In * 0.5 + 0.3;\n"));
        auto off = bench::run (makeScript ("@dc off\nin audio In\nout audio Out\n@sample\nOut = In * 0.5 + 0.3;\n"));
        auto* a = find (on, "DC offset"); auto* b = find (off, "DC offset");
        CHECK (a && a->verdict == bench::Pass, "native DC blocking removes a 0.3 offset (%s)", a ? a->value.c_str() : "-");
        CHECK (b && b->verdict == bench::Fail, "@dc off keeps it and the bench fails it (%s)", b ? b->value.c_str() : "-");
        // mod outputs are never DC-blocked
        auto m = makeScript ("in audio In\nout mod Env\n@sample\nEnv = 0.7;\n") ();

        m->prepare (48000.0f);
        std::vector<float> ib (512, 0.0f), ob (512, 0.0f); const float* ip[2] { ib.data(), ib.data() + 256 }; float* op[2] { ob.data(), ob.data() + 256 };
        VoiceInfo vi; vi.active = vi.gate = true; GlobalInfo gi; Ctx c; c.n = 256; c.vi = &vi; c.gi = &gi;
        for (int k = 0; k < 400; ++k) { m->beginBlock (gi); m->process (c, ip, op); }
        CHECK (std::abs (ob[255] - 0.7f) < 1e-6f, "mod outputs keep their DC (%.3f)", ob[255]);
    }
    // generators: naive saw aliases, sine does not; pitch accuracy
    {
        auto saw = bench::run (makeScript ("in pitch Pitch\nin gate Gate\nout audio Out\nvar ph;\n@sample\nph = wrap(ph + mtof(Pitch) / srate);\nOut = (ph * 2 - 1) * 0.5 * (Gate > 0);\n"));
        show (saw);
        auto* a = find (saw, "Aliasing"); auto* p = find (saw, "Pitch");
        CHECK (saw.generator && a && a->verdict != bench::Pass, "naive saw: aliasing flagged at C7 (%.1f dB)", saw.aliasDb);
        CHECK (p && p->verdict == bench::Pass, "naive saw: pitch %s", p ? p->value.c_str() : "-");
        auto* st = find (saw, "Note start");
        auto sine = bench::run (makeScript ("in pitch Pitch\nin gate Gate\nout audio Out\nvar ph, env;\n@sample\nph = wrap(ph + mtof(Pitch) / srate);\nenv += ((Gate > 0) - env) * 0.003;\nOut = sin(twopi * ph) * 0.5 * env;\n"));
        auto* b = find (sine, "Aliasing"); auto* t = find (sine, "After note-off"); auto* s2 = find (sine, "Note start");
        CHECK (b && b->verdict == bench::Pass && sine.aliasDb < -80.0f, "sine: clean at C7 (%.1f dB)", sine.aliasDb);
        CHECK (t && t->verdict == bench::Pass && s2 && s2->verdict == bench::Pass, "sine with envelope: clean start and release");
        CHECK (st != nullptr, "note start is checked (%s)", st ? st->value.c_str() : "-");
    }
    // built-in modules work on the bench too
    {
        auto r = bench::run ([] { return Registry::get().create ("pitch_shifter"); }, { 48000.0f, true });
        CHECK (! r.results.empty() && r.latency > 0.0f, "built-in Pitch Shifter: %s, latency %.0f", r.headline.c_str(), r.latency);
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
