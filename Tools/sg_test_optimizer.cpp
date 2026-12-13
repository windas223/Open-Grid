// v46: live script optimizer - hoisting, strength reduction, DCE, verification; identical sound for every example
#include "SGEngine.h"
#include "SGNodesV5.h"
#include <cstdio>
#include <cmath>
#include <chrono>
#include "testdata_script_examples.inc"

using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

// render a script (optionally with @optimize off) with a note, an input saw and a knob move halfway
static std::vector<float> render (const std::string& src, bool fast = true)
{
    auto n = Registry::get().create ("script");
    auto* sn = dynamic_cast<ScriptNode*> (n.get());
    sn->useFast = fast;
    auto pr = sn->applySource (src);
    if (! pr->ok()) return {};
    sn->prepare (48000.0f); sn->snapSmoothing();
    const int B = 64, nIn = (int) sn->spec.ins.size(), nOut = std::max (1, (int) sn->spec.outs.size());
    std::vector<float> ib ((size_t) std::max (1, nIn) * 2 * B), ob ((size_t) nOut * 2 * B);
    std::vector<const float*> ip; std::vector<float*> op;
    for (int i = 0; i < std::max (1, nIn) * 2; ++i) ip.push_back (ib.data() + i * B);
    for (int i = 0; i < nOut * 2; ++i) op.push_back (ob.data() + i * B);
    VoiceInfo vi; vi.active = vi.gate = true; vi.note = 57; vi.pitchStart = vi.pitchEnd = 57; vi.age = 1;
    GlobalInfo gi; gi.playing = true;
    sn->noteOn (0, vi);
    std::vector<float> y; double ph = 0;
    for (int blk = 0; blk < 150; ++blk)
    {
        if (blk == 75) for (int k = 0; k < sn->numParams(); ++k) { const auto& ps = sn->spec.params[(size_t) k]; sn->setParam (k, ps.minV + 0.7f * (ps.maxV - ps.minV)); }
        if (blk == 110) vi.gate = false;
        for (int i = 0; i < B; ++i)
        {
            ph += 110.0 / 48000.0; const float x = (float) (2.0 * (ph - std::floor (ph)) - 1.0) * 0.5f;
            for (int p = 0; p < nIn; ++p)
            {
                const auto& ps = sn->spec.ins[(size_t) p];
                const float v = ps.def == DefSrc::NotePitch ? 57.0f : ps.def == DefSrc::NoteGate ? (vi.gate ? 1.0f : 0.0f) : ps.type == SigType::Audio ? x : 0.0f;
                ib[(size_t) (p * 2) * B + (size_t) i] = ib[(size_t) (p * 2 + 1) * B + (size_t) i] = v;
            }
        }
        sn->blockStart (1.0f - std::exp (-64.0f / (48000.0f * 0.02f)), gi);
        Ctx c; c.n = B; c.sr = 48000.0f; c.vi = &vi; c.gi = &gi;
        sn->process (c, ip.data(), op.data());
        for (int o = 0; o < nOut; ++o) for (int i = 0; i < B; ++i) y.push_back (ob[(size_t) (o * 2) * B + (size_t) i]);
    }
    return y;
}

int main()
{
    // a typical filter + drive: the coefficient and the gain only depend on knobs -> once per block
    const std::string lp =
        "in audio In\nout audio Out\nparam Cutoff 20 20000 1000\nparam Drive 0 10 2\nparam Res 0 1 0.3\nvar s1, s2;\n@sample\n"
        "g = tan(pi * min(Cutoff, srate * 0.45) / srate);\nk = 2 - 2 * Res;\nx = tanh(In * (1 + Drive)) / (1 + Drive * 0.5);\n"
        "hp = (x - (k + g) * s1 - s2) / (1 + g * (g + k));\nbp = g * hp + s1; s1 = g * hp + bp;\nlpo = g * bp + s2; s2 = g * bp + lpo;\nOut = lpo;\n";
    {
        auto pr = script::compile (lp);
        const auto& o = pr->opt;
        CHECK (pr->ok() && o.applied && o.verified, "filter: optimised and verified (%s)", o.note.c_str());
        CHECK (o.hoisted >= 6 && o.after < o.before, "tan / divisions / gains moved out of the sample loop: %d hoisted, %d -> %d ops", o.hoisted, o.before, o.after);
        CHECK (o.costAfter < o.costBefore * 0.7, "weighted cost %.0f -> %.0f, measured %.0f -> %.0f ns / sample", o.costBefore, o.costAfter, o.nsBefore, o.nsAfter);
        const auto a = render (lp), b = render ("@optimize off\n" + lp), c = render (lp, false);
        double e = 0; for (size_t i = 0; i < a.size(); ++i) e = std::max (e, (double) std::abs (a[i] - b[i]));
        double e2 = 0; for (size_t i = 0; i < a.size(); ++i) e2 = std::max (e2, (double) std::abs (a[i] - c[i]));
        CHECK (! a.empty() && e < 1e-6 && e2 < 1e-6, "same sound as @optimize off (%.2e) and as the stack VM (%.2e), knob moved mid-render", e, e2);
    }
    // chaotic code: tiny rounding differences grow -> the optimizer must refuse
    {
        const std::string chaos = "out audio Out\nparam R 3.9 3.99 3.95\nvar x = 0.5;\n@sample\nx = (x / 3) * 3 * R * (1 - x);\nOut = x - 0.5;\n";
        auto pr = script::compile (chaos);
        CHECK (pr->ok() && ! pr->opt.applied, "chaotic logistic map: not optimised (%s)", pr->opt.note.c_str());
    }
    // noise is never hoisted, per-sample time never hoisted
    {
        auto pr = script::compile ("out audio Out\nparam A 0 1 0.5\n@sample\nOut = noise() * A + sin(time * 100) * A;\n");
        auto a = render ("out audio Out\nparam A 0 1 0.5\n@sample\nOut = noise() * A + sin(time * 100) * A;\n");
        double var = 0; for (size_t i = 1; i < a.size(); ++i) var += std::abs (a[i] - a[i - 1]);
        CHECK (pr->ok() && var > 1.0, "noise() and time stay per sample (optimiser: %s)", pr->opt.note.c_str());
    }
    // every example of the code editor: same output with and without the optimizer
    {
        const int n = (int) (sizeof (kExamples) / sizeof (kExamples[0]));
        int same = 0, opt = 0, total = 0; double worst = 0; std::string worstName;
        for (int i = 0; i < n; ++i)
        {
            if (kExamples[i][1] == nullptr || kExamples[i][0] == nullptr) continue;
            const std::string src = kExamples[i][1];
            auto pr = script::compile (src);
            if (! pr->ok()) continue;
            ++total; if (pr->opt.applied) ++opt;
            const auto a = render (src), b = render ("@optimize off\n" + src);
            double e = 0; for (size_t k = 0; k < std::min (a.size(), b.size()); ++k) e = std::max (e, (double) std::abs (a[k] - b[k]));
            if (e < 1e-5 && a.size() == b.size()) ++same;
            else std::printf ("     differs: %s (%.3g) - %s\n", kExamples[i][0], e, pr->opt.note.c_str());
            if (e > worst) { worst = e; worstName = kExamples[i][0]; }
        }
        CHECK (same == total && total >= 8, "all %d examples sound the same optimised (%d optimised; worst %.2e %s)", total, opt, worst, worstName.c_str());
    }
    {
        const auto program = script::compile ("out audio Out\nvar Fr = 0;\n@sample\nFr = 0;\nwhile (Fr < 1000) { Fr = Fr + 1; }\nOut = 1;\n");
        script::State state;
        state.reset (*program);
        const script::Env env {};
        CHECK (program->ok() && !script::run (program->sampleCode, state, env, script::realtimeLoopBudget),
               "real-time Script aborts loops that exceed its work budget");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
