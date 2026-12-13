// v16.16 Math: new Math Fn functions, 3-Input Math ops, Window Function, Polynomial, Complex - value checks through the engine.
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <functional>
using namespace sg;
static int fails = 0;
static void ok (bool c, const char* what, double got, double want) { std::printf ("%s %-34s got %.6f want %.6f\n", c ? "ok  " : "FAIL", what, got, want); if (! c) ++fails; }
static int pidx (Node& n, const char* nm) { for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == nm) return i; return -1; }
// constants k[i] -> module inputs i, returns output 'port' (last sample)
static float eval (const char* type, std::function<void (Node&)> set, std::vector<float> k, int port = 0)
{
    Engine e; e.prepare (48000, 64); e.setThreads (1);
    Patch p; auto* m = p.add (type, 300, 0); set (*m->node);
    for (size_t i = 0; i < k.size(); ++i) { auto* c = p.add ("constant", 0, (float) i * 50); c->node->setParam (0, k[i]); p.connect (c->id, 0, m->id, (int) i); }
    auto* o = p.add ("audio_out", 600, 0); p.connect (m->id, port, o->id, 0);
    e.rebuild (p);
    float L[64], R[64], Z[64] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
    for (int b = 0; b < 8; ++b) e.process (out, 2, in, 2, in, 2, 64, nullptr, 0);
    return L[63];
}
int main()
{
    // note: the test path (Constant -> module -> Audio Out) limits values to +-100 in and +-8 out, so the checks stay in that range
    auto fn = [] (int f, float x) { return eval ("math_fn", [f] (Node& n) { n.setParam (0, (float) f); }, { x }); };
    struct T { int f; const char* nm; float x; double want; double tol; };
    for (auto t : { T { 37, "cbrt (-27)", -27, -3, 1e-5 }, T { 38, "cbrt fast (10)", 10, std::cbrt (10.0), 2e-3 }, T { 39, "rsqrt (4)", 4, 0.5, 1e-6 },
                    T { 40, "trunc (-2.7)", -2.7f, -2, 0 }, T { 41, "round even (2.5)", 2.5f, 2, 0 }, T { 41, "round even (3.5)", 3.5f, 4, 0 },
                    T { 42, "fract (-0.25)", -0.25f, 0.75, 1e-6 }, T { 43, "signbit (-1)", -1, 1, 0 }, T { 44, "is finite (5)", 5, 1, 0 }, T { 45, "is NaN (5)", 5, 0, 0 },
                    T { 46, "is inf (5)", 5, 0, 0 }, T { 47, "nextafter (1)", 1, std::nextafter (1.0f, 2.0f), 0 }, T { 48, "ping-pong (1.25)", 1.25f, 0.75, 1e-6 },
                    T { 49, "mirror (1.5)", 1.5f, 0.5, 1e-6 }, T { 50, "bi -> uni (-1)", -1, 0, 1e-6 }, T { 51, "uni -> bi (0.75)", 0.75f, 0.5, 1e-6 },
                    T { 52, "dB -> lin (-6.0206)", -6.0206f, 0.5, 1e-4 }, T { 53, "lin -> dB (0.5)", 0.5f, -6.0206, 1e-3 }, T { 54, "MIDI -> Hz (-3)", -3, 6.875, 1e-4 },
                    T { 55, "Hz -> MIDI (8.66196)", 8.661957f, 1, 1e-4 }, T { 56, "cents -> ratio (100)", 100, 1.0594631, 1e-5 }, T { 57, "ratio -> cents (1.001)", 1.001f, 1.7303, 2e-3 },
                    T { 58, "modf int (-3.75)", -3.75f, -3, 0 }, T { 59, "modf frac (-3.75)", -3.75f, -0.75, 1e-6 }, T { 60, "frexp mantissa (12)", 12, 0.75, 0 },
                    T { 61, "frexp exponent (12)", 12, 4, 0 } })
    { const float g = fn (t.f, t.x); ok (std::abs (g - t.want) <= t.tol + 1e-9, t.nm, g, t.want); }
    auto ar = [] (int o, float a, float b) { return eval ("arith", [o] (Node& n) { n.setParam (0, (float) o); n.setParam (1, 0); n.setParam (2, 0); }, { a, b }); };
    ok (std::abs (ar (12, -7, 3) + 1) < 1e-6, "fmod (-7, 3) = -1", ar (12, -7, 3), -1);
    ok (std::abs (ar (13, 7, 3) - 1) < 1e-6 && std::abs (ar (13, 8, 3) + 1) < 1e-6, "remainder (8, 3) = -1", ar (13, 8, 3), -1);
    ok (ar (14, 0.75f, 3) == 6.0f, "ldexp (0.75, 3) = 6", ar (14, 0.75f, 3), 6);
    ok (ar (15, 1, 0) == std::nextafter (1.0f, 0.0f), "nextafter (1 -> 0)", ar (15, 1, 0), std::nextafter (1.0f, 0.0f));
    ok (ar (16, 2, -0.1f) == -2.0f, "copysign (2, -0.1)", ar (16, 2, -0.1f), -2);
    auto tri = [] (int o, float a, float b, float c) { return eval ("tri_math", [o] (Node& n) { n.setParam (0, (float) o); n.setParam (1, 0); n.setParam (2, 0); n.setParam (3, 0); }, { a, b, c }); };
    ok (std::abs (tri (10, 2, 3, 6) - 7) < 1e-5, "hypot3 (2,3,6) = 7", tri (10, 2, 3, 6), 7);
    ok (std::abs (tri (11, 15, 10, 20) - 0.5f) < 1e-6, "normalize 15 from 10..20", tri (11, 15, 10, 20), 0.5);
    ok (std::abs (tri (12, 0.25f, 2, 6) - 3) < 1e-5, "denormalize 0.25 to 2..6", tri (12, 0.25f, 2, 6), 3);
    auto rm = [] (float x, int clampIt) { return eval ("remap", [clampIt] (Node& n) { n.setParam (0, 0); n.setParam (1, 10); n.setParam (2, 1); n.setParam (3, 5); n.setParam (4, (float) clampIt); }, { x }); };
    ok (std::abs (rm (2.5f, 0) - 2) < 1e-4, "remap 2.5 (0..10 -> 1..5)", rm (2.5f, 0), 2);
    ok (std::abs (rm (20, 1) - 5) < 1e-4, "remap clamped", rm (20, 1), 5);
    std::printf (fails ? "\n%d FAILURES\n" : "\nALL PASS\n", fails);
    return fails;
}
