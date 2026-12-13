// v46: Mod Matrix - sources, curve, via, slot -> slot amount, lag, knob-range modulation through the engine
#include "SGModMatrix.h"
#include <cstdio>

using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
using M = ModMatrixNode;

struct Rig
{
    std::unique_ptr<Node> n; int B = 64;
    std::vector<float> ib = std::vector<float> (16 * 64), ob = std::vector<float> (16 * 64);
    VoiceInfo vi; GlobalInfo gi;
    Rig() { n = Registry::get().create ("mod_matrix"); n->prepare (48000.0f); vi.active = vi.gate = true; vi.velocity = 0.5f; vi.pitchEnd = 60; vi.age = 1; }
    void set (int slot, M::Field f, float v) { n->setParam (M::prm (slot, f), v); }
    void in (int k, float v) { std::fill (ib.begin() + k * 2 * B, ib.begin() + (k * 2 + 2) * B, v); }
    float run (int dest, int blocks = 1)
    {
        std::vector<const float*> ip; std::vector<float*> op;
        for (int i = 0; i < 16; ++i) ip.push_back (ib.data() + i * B);
        for (int i = 0; i < 16; ++i) op.push_back (ob.data() + i * B);
        for (int b = 0; b < blocks; ++b) { Ctx c; c.n = B; c.vi = &vi; c.gi = &gi; n->beginBlock (gi); n->process (c, ip.data(), op.data()); }
        return ob[(size_t) (dest * 2) * B + B - 1];
    }
};

int main()
{
    CHECK (Registry::get().find ("mod_matrix") != nullptr && Registry::get().find ("mod_matrix")->spec.normModOut, "Mod Matrix registered, knob-range outputs");
    {
        Rig r;
        r.set (0, M::fSrc, M::sVelocity); r.set (0, M::fDest, 1); r.set (0, M::fAmount, 0.5f);
        r.set (1, M::fSrc, M::sIn1); r.set (1, M::fDest, 1); r.set (1, M::fAmount, -0.25f); r.in (0, 0.8f);
        CHECK (std::abs (r.run (0) - (0.5f * 0.5f - 0.25f * 0.8f)) < 1e-6f, "two slots sum into Dest 1 (%.4f)", r.run (0));
        // via: mod wheel scales slot 0
        r.set (0, M::fVia, M::sWheel); r.gi.modWheel = 0.5f;
        CHECK (std::abs (r.run (0) - (0.125f - 0.2f)) < 1e-6f, "Via mod wheel halves the velocity slot (%.4f)", r.run (0));
        // curve
        r.set (0, M::fVia, 0); r.set (1, M::fSrc, 0); r.set (0, M::fCurve, 1.0f);
        const float bent = r.run (0);
        CHECK (bent > 0.25f && bent < 0.5f, "positive curve lifts 0.5 velocity (%.3f vs 0.25 linear)", bent);
        r.set (0, M::fCurve, 0);
        // slot 3 modulates slot 2's amount (Avenger: depth of another assignment)
        r.set (2, M::fSrc, M::sConst); r.set (2, M::fDest, 2); r.set (2, M::fAmount, 0.2f);
        r.set (3, M::fSrc, M::sIn1 + 1); r.set (3, M::fDest, M::kDest + 3); r.set (3, M::fAmount, 1.0f); r.in (1, 0.3f);
        CHECK (std::abs (r.run (1, 2) - 0.5f) < 1e-5f, "slot 4 adds to slot 3's amount: 0.2 + 0.3 (%.4f)", r.run (1));
        // lag
        Rig l; l.set (0, M::fSrc, M::sConst); l.set (0, M::fDest, 1); l.set (0, M::fAmount, 1.0f); l.set (0, M::fLag, 100.0f);
        const float first = l.run (0);
        const float later = l.run (0, 400);
        CHECK (first < 0.2f && later > 0.99f, "lag glides (%.3f after 1 block, %.3f after 0.53 s)", first, later);
        // random per note differs between notes
        Rig q; q.set (0, M::fSrc, M::sRandom); q.set (0, M::fDest, 1); q.set (0, M::fAmount, 1.0f);
        q.n->noteOn (0, q.vi); const float a = q.run (0); q.n->noteOn (0, q.vi); const float b = q.run (0);
        CHECK (a != b && a >= 0 && a <= 1 && b >= 0 && b <= 1, "random per note: %.3f, %.3f", a, b);
    }
    {
        // engine: Mod Matrix -> Arithmetic A (-10..10, value 0); amount 0.25 = a quarter of the range = +5
        Engine e; e.prepare (48000.0f, 256); Patch p;
        auto* mm = p.add ("mod_matrix", 0, 0); auto* ar = p.add ("arith", 200, 0); auto* ao = p.add ("audio_out", 400, 0);
        for (auto* x : { mm, ar, ao }) x->global = true;
        const int mid = mm->id, aid = ar->id, oid = ao->id;
        mm->node->setParam (M::prm (0, M::fSrc), M::sConst); mm->node->setParam (M::prm (0, M::fDest), 1); mm->node->setParam (M::prm (0, M::fAmount), 0.25f);
        ar->node->setParam (0, 2.0f); ar->node->setParam (2, 0.1f);   // A x 0.1 (the output stays inside the engine's safety range)
        p.connect (mid, 0, aid, 0);          // Dest 1 -> A
        p.connect (aid, 0, oid, 0);
        e.rebuild (p);
        std::vector<float> L (256), R (256), z (256, 0.0f); float* o[2] { L.data(), R.data() }; const float* in[2] { z.data(), z.data() };
        for (int k = 0; k < 20; ++k) e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        CHECK (std::abs (L[255] - 0.5f) < 0.001f, "knob-range modulation: A 0 + 25 %% of -10..10 = 5, x 0.1 = %.3f", L[255]);
        mm->node->setParam (M::prm (0, M::fAmount), -1.0f);
        for (int k = 0; k < 40; ++k) e.process (o, 2, in, 2, in, 2, 256, nullptr, 0);
        CHECK (std::abs (L[255] - (-1.0f)) < 0.001f, "clamped at the bottom of the knob: -10 x 0.1 = %.3f", L[255]);
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
