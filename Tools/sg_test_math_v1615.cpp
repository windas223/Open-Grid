// v16.15 Math: new Math Fn functions, 3-Input Math ops, Window Function, Polynomial, Complex - value checks through the engine.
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
    { Patch p; auto* c = p.add ("constant", 0, 0); std::printf ("constant param0 = %s range %.0f..%.0f\n", c->node->spec.params[0].name.c_str(), c->node->spec.params[0].minV, c->node->spec.params[0].maxV); }
    auto fn = [] (int f, float x) { return eval ("math_fn", [f] (Node& n) { n.setParam (0, (float) f); }, { x }); };
    struct T { int f; const char* nm; float x; double want; };
    for (auto t : { T { 28, "expm1 (0.001)", 0.001f, std::expm1 (0.001) }, T { 29, "log1p (0.5)", 0.5f, std::log1p (0.5) }, T { 30, "asinh (2)", 2.0f, std::asinh (2.0) },
                    T { 31, "acosh (3)", 3.0f, std::acosh (3.0) }, T { 32, "atanh (0.5)", 0.5f, std::atanh (0.5) }, T { 33, "softsign (3)", 3.0f, 0.75 },
                    T { 34, "erf (0.5)", 0.5f, std::erf (0.5) }, T { 35, "smoothstep (0.25)", 0.25f, 0.15625 }, T { 36, "smootherstep (0.25)", 0.25f, 0.103515625 } })
    { const float g = fn (t.f, t.x); ok (std::abs (g - t.want) < 1e-4 * std::max (1.0, std::abs (t.want)) + 1e-6, t.nm, g, t.want); }
    auto tri = [] (int o, float a, float b, float c) { return eval ("tri_math", [o] (Node& n) { n.setParam (0, (float) o); n.setParam (1, 0); n.setParam (2, 0); n.setParam (3, 0); }, { a, b, c }); };
    ok (std::abs (tri (1, 2, 3, 0.5f) - 6.5f) < 1e-5, "FMA 2 x 3 + 0.5", tri (1, 2, 3, 0.5f), 6.5);
    ok (std::abs (tri (6, 0.3f, 0.2f, 0) - 0.1f) < 1e-5 && tri (6, 0.1f, 0.2f, 0) == 0.0f, "deadband 0.3 (w 0.2)", tri (6, 0.3f, 0.2f, 0), 0.1);
    ok (std::abs (tri (7, 0.9f, 0.5f, 0.1f) - 0.4f) < 1e-5 && tri (7, 0.2f, 0.5f, 0.1f) == 0.0f, "soft threshold 0.9 (thr 0.5)", tri (7, 0.9f, 0.5f, 0.1f), 0.4);
    ok (tri (8, -3, 0.5f, 2) == -0.5f && tri (8, 3, 0.5f, 2) == 2.0f, "asym clamp -3 -> -0.5, 3 -> 2", tri (8, -3, 0.5f, 2), -0.5);
    ok (std::abs (tri (9, 3, 4, 0) - 5.0f) < 1e-5, "complex abs |3 + 4i|", tri (9, 3, 4, 0), 5.0);
    auto w = [] (int t, float x) { return eval ("window_fn", [t] (Node& n) { n.setParam (0, (float) t); n.setParam (1, 0.5f); }, { x }); };
    ok (std::abs (w (0, 0.5f) - 1) < 1e-5 && std::abs (w (0, 0)) < 1e-5, "Hann: 1 at centre, 0 at edges", w (0, 0.5f), 1.0);
    ok (std::abs (w (1, 0) - 0.08f) < 1e-4, "Hamming edge 0.08", w (1, 0), 0.08);
    ok (std::abs (w (9, 0.5f) - 1) < 1e-4 && w (9, 0.05f) < 0.5f, "Kaiser peak 1, tapered", w (9, 0.5f), 1.0);
    ok (std::abs (w (3, 0.25f) - (0.35875 - 0.48829 * std::cos (M_PI * 0.5) + 0.14128 * std::cos (M_PI) - 0.01168 * std::cos (1.5 * M_PI))) < 1e-4, "Blackman-Harris (0.25)", w (3, 0.25f), 0.21747);
    auto poly = [] (int mode, float x) { return eval ("polynomial", [mode] (Node& n) { n.setParam (0, (float) mode); n.setParam (1, 4);
                     for (int j = 0; j < 8; ++j) n.setParam (2 + j, 0); n.setParam (2, 1); n.setParam (3, -2); n.setParam (5, 0.5f); }, { x }); };
    ok (std::abs (poly (0, 2.0f) - (1 - 4 + 0.5 * 8)) < 1e-4, "power series 1 - 2x + 0.5x^3 at 2", poly (0, 2.0f), 1.0);
    // Chebyshev: 1 T0 - 2 T1 + 0.5 T3 at x = cos(0.3): T_k = cos (k 0.3)
    { const double th = 0.3; const double want = 1 - 2 * std::cos (th) + 0.5 * std::cos (3 * th); ok (std::abs (poly (1, (float) std::cos (th)) - want) < 1e-4, "Chebyshev series", poly (1, (float) std::cos (th)), want); }
    auto cx = [] (int op, int port) { return eval ("complex_math", [op] (Node& n) { n.setParam (0, (float) op); }, { 1, 2, 3, -1 }, port); };
    ok (std::abs (cx (3, 0) - 5) < 1e-5 && std::abs (cx (3, 1) - 5) < 1e-5, "(1+2i)(3-i) = 5 + 5i", cx (3, 0), 5);
    ok (std::abs (cx (4, 0) - 0.1f) < 1e-5 && std::abs (cx (4, 1) - 0.7f) < 1e-5, "(1+2i)/(3-i) = 0.1 + 0.7i", cx (4, 1), 0.7);
    ok (std::abs (cx (0, 2) - std::sqrt (5.0)) < 1e-5, "complex abs |1+2i|", cx (0, 2), std::sqrt (5.0));
    ok (std::abs (cx (0, 3) - std::atan2 (2.0, 1.0)) < 1e-5, "arg (1+2i)", cx (0, 3), std::atan2 (2.0, 1.0));
    std::printf (fails ? "\n%d FAILURES\n" : "\nALL PASS\n", fails);
    return fails;
}
