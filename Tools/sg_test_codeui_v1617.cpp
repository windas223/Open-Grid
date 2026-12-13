// v16.17: every Panel widget kind as 'ui' in Spectra Script / SG_UI in C++, and drawn wave tables (ui wavedraw) the code plays.
#include "SGEngine.h"
#include "SGNodesV5.h"
#include "SGCppNode.h"
#include <cstdio>
#include <cmath>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const char* kSrc = R"(@name "Draw Osc"
out audio Out
param Level 0 1 0.5
param Cut 0 1 0.5
choice Mode "A" "B"
toggle Hold
var ph, shown;
ui knob Level
ui slider Cut
ui vslider Level
ui toggle Hold
ui button Hold
ui dropdown Mode
ui number Level
ui wheel Cut
ui pad Hold
ui xy Level Cut
ui meter shown
ui led shown
ui value shown
ui lcd shown
ui scope Out
ui spectrum Out
ui display "View"
ui keyboard
ui label "Hello"
ui wavedraw shape "Wave"

@sample
ph = wrap(ph + freq / srate);
shown = ph;
Out = read(shape, ph * 256) * Level;
)";
static std::vector<float> render (ScriptNode* sn, Patch& p, int id)
{
    Engine e; e.prepare (48000, 256); e.setThreads (1);
    auto* o = p.add ("audio_out", 300, 0); p.connect (id, 0, o->id, 0); e.rebuild (p);
    float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
    MidiEv ev { 0, 0x90, 57, 100 }; std::vector<float> y;
    for (int b = 0; b < 40; ++b) { e.process (out, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); if (b >= 8) y.insert (y.end(), L, L + 256); }
    (void) sn; p.remove (o->id); return y;
}
static float harm (const std::vector<float>& y, double f0, int k)
{
    double re = 0, im = 0; const int len = (int) (std::floor (y.size() * f0 / 48000.0) * 48000.0 / f0);
    for (int i = 0; i < len; ++i) { const double ph = 2 * 3.14159265358979 * k * f0 * i / 48000.0; re += y[(size_t) i] * std::cos (ph); im += y[(size_t) i] * std::sin (ph); }
    return (float) (2 * std::sqrt (re * re + im * im) / len);
}
int main()
{
    Patch p; auto* m = p.add ("script", 0, 0);
    auto* sn = dynamic_cast<ScriptNode*> (m->node.get());
    auto pr = sn->applySource (kSrc);
    for (auto& d : pr->diags) std::printf ("   diag line %d: %s\n", d.line, d.message.c_str());
    CHECK (pr->ok(), "a script with every widget kind compiles");
    CHECK (pr->ui.size() == 20, "20 ui elements (%d)", (int) pr->ui.size());
    CHECK (sn->watchNames.size() == 4, "meter / led / value / lcd watch the variable (%d)", (int) sn->watchNames.size());
    CHECK (sn->numWaveDraws() == 1 && sn->waveDrawName (0) == "shape", "ui wavedraw makes a drawn table 'shape'");
    // default table = sine -> pure fundamental
    const double f0 = 220.0;
    auto y = render (sn, p, m->id);
    const float s2 = harm (y, f0, 2) / harm (y, f0, 1), s3 = harm (y, f0, 3) / harm (y, f0, 1);
    std::printf ("   default table: h1 %.3f h2/h1 %.4f h3/h1 %.4f\n", harm (y, f0, 1), s2, s3);
    CHECK (harm (y, f0, 1) > 0.2f && s2 < 0.01f && s3 < 0.01f, "the default drawn table is a sine and the code plays it");
    // draw a square -> odd harmonics, h3 = 1/3
    std::vector<float> sq (64); for (int i = 0; i < 64; ++i) sq[(size_t) i] = i < 32 ? 1.0f : -1.0f;
    sn->setWaveDraw (0, sq);
    auto y2 = render (sn, p, m->id);
    const float q3 = harm (y2, f0, 3) / harm (y2, f0, 1), q2 = harm (y2, f0, 2) / harm (y2, f0, 1);
    std::printf ("   drawn square: h3/h1 %.3f h2/h1 %.4f\n", q3, q2);
    CHECK (std::abs (q3 - 0.333f) < 0.03f && q2 < 0.02f, "drawing a square changes the sound (h3 = 1/3)");
    // save / load keeps the drawing
    ExtraData d; sn->saveExtra (d);
    Patch p2; auto* m2 = p2.add ("script", 0, 0); auto* sn2 = dynamic_cast<ScriptNode*> (m2->node.get()); sn2->loadExtra (d);
    CHECK (sn2->numWaveDraws() == 1 && std::abs (sn2->getWaveDraw (0)[10] - 1.0f) < 1e-4f && std::abs (sn2->getWaveDraw (0)[200] + 1.0f) < 1e-4f, "the drawn table is saved with the patch");
    // editing the code keeps the drawing (same table name)
    auto pr3 = ScriptNode::replaceInPatch (p, m->id, std::string (kSrc) + "// edited\n", 48000.0f);
    auto* sn3 = dynamic_cast<ScriptNode*> (p.find (m->id)->node.get());
    CHECK (pr3 && pr3->ok() && sn3->numWaveDraws() == 1 && std::abs (sn3->getWaveDraw (0)[10] - 1.0f) < 1e-4f, "re-applying the code keeps the drawn table");
    // errors
    { auto bad = script::compile ("out audio Out\nui knob Nope\n@sample\nOut = 0;\n"); CHECK (! bad->ok(), "ui knob on a missing parameter is an error"); }
    { auto bad = script::compile ("out audio Out\nui gizmo X\n@sample\nOut = 0;\n"); CHECK (! bad->ok() && bad->diags[0].message.find ("wavedraw") != std::string::npos, "unknown widget lists every kind"); }
    // C++: SG_UI
    {
        auto dcl = cpp::parse ("SG_OUTPUT (audio, Out)\nSG_PARAM (Gain, 0, 1, 0.5)\nSG_PARAM (Tone, 0, 1, 0.5)\nSG_UI (knob, Gain, \"Volume\")\nSG_UI (xy, Gain, Tone)\nSG_UI (meter, Out)\nSG_UI (label, \"Hi\")\nSG_UI (display)\n");
        bool okd = dcl.ok(); for (auto& dg : dcl.diags) std::printf ("   cpp diag: %s\n", dg.message.c_str());
        CHECK (okd && dcl.ui.size() == 5 && dcl.ui[0].text == "Volume" && dcl.ui[1].b == "Tone" && dcl.ui[3].text == "Hi", "C++ SG_UI declarations parse (%d)", (int) dcl.ui.size());
        auto bad = cpp::parse ("SG_UI (gizmo, X)\n");
        CHECK (! bad.ok(), "C++ SG_UI with an unknown widget is an error");
        auto gen = cpp::generate ("SG_UI (knob, Gain)\n", dcl, true);
        CHECK (gen.find ("#define SG_UI(...)") != std::string::npos, "SG_UI compiles away in the generated C++");
    }
    std::printf (fails ? "\n%d FAILURES\n" : "\nALL PASS\n", fails);
    return fails;
}
