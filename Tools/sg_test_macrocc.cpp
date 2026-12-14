// v38: host macros + MIDI CCs in code modules (Spectra Script macro1..16 / cc(n), C++ ctx.macro[] / ctx.cc(n))
//      and code-declared controls for macros / other modules (ui knob macro2, ui knob Filter1.Cutoff)
#include "SGEngine.h"
#include "SGNodesV5.h"
#include "SGCppAbi.h"
#include "SGUiTarget.h"
#include <cstdio>
#include <cmath>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)

static const char* kSrc = R"(out audio Out
var ph;
@sample
ph = wrap(ph + 220 / srate);
Out = sin(twopi * ph) * (macro1 * 0.5 + cc(74) * 0.25);
)";

static float renderPeak (float macro, uint8_t cc74)
{
    Patch p; auto* m = p.add ("script", 0, 0);
    auto* sn = dynamic_cast<ScriptNode*> (m->node.get());
    auto pr = sn->applySource (kSrc);
    for (auto& d : pr->diags) std::printf ("   diag line %d: %s\n", d.line, d.message.c_str());
    Engine e; e.prepare (48000, 256); e.setThreads (1);
    auto* o = p.add ("audio_out", 300, 0); p.connect (m->id, 0, o->id, 0); e.rebuild (p);
    e.macros[0].store (macro);
    float L[256], R[256], Z[256] = {}; float* out[2] = { L, R }; const float* in[2] = { Z, Z };
    MidiEv ev[2] { { 0, 0xB0, 74, cc74 }, { 0, 0x90, 57, 100 } };
    float peak = 0;
    for (int b = 0; b < 40; ++b)
    {
        e.process (out, 2, in, 2, in, 2, 256, b == 0 ? ev : nullptr, b == 0 ? 2 : 0);
        if (b >= 10) for (int i = 0; i < 256; ++i) peak = std::max (peak, std::abs (L[i]));
    }
    return peak;
}

int main()
{
    // --- target parsing
    {
        auto t = parseUiTarget ("macro3", kNumMacros);       CHECK (t.isMacro() && t.macro == 2, "macro3 -> host macro index 2");
        t = parseUiTarget ("macro0", kNumMacros);             CHECK (t.isLocal(), "macro0 is not a macro");
        t = parseUiTarget ("macro99999", kNumMacros);         CHECK (t.isLocal(), "macro99999 is out of range");
        t = parseUiTarget ("macroLevel", kNumMacros);         CHECK (t.isLocal(), "a parameter called macroLevel stays local");
        t = parseUiTarget ("Filter1.Cutoff", kNumMacros);     CHECK (t.isExternal() && t.module == "Filter1" && t.param == "Cutoff", "Filter1.Cutoff -> other module");
        CHECK (uiKey ("Filter 1") == uiKey ("filter1") && uiKey ("Cut-off") == "cutoff", "matching ignores case, spaces and punctuation");
        CHECK (! isOutsideUiTarget ("Level", kNumMacros) && isOutsideUiTarget ("Osc.Pitch", kNumMacros), "local vs outside names");
    }
    // --- Spectra Script: ui targets compile
    {
        auto pr = script::compile ("out audio Out\nparam Level 0 1 0.5\nui knob macro2\nui slider Filter1.Cutoff \"Cut\"\nui xy Level Osc.Pitch\nui value Env.Out\n@sample\nOut = Level;\n");
        for (auto& d : pr->diags) std::printf ("   diag line %d: %s\n", d.line, d.message.c_str());
        CHECK (pr->ok() && pr->ui.size() == 4, "ui knob macro2 / Filter1.Cutoff / xy with an outside axis compile");
        CHECK (pr->ui.size() == 4 && pr->ui[1].a == "Filter1.Cutoff" && pr->ui[1].text == "Cut" && pr->ui[2].b == "Osc.Pitch", "dotted names and labels are kept");
        auto bad = script::compile ("out audio Out\nui knob macro0\n@sample\nOut = 0;\n");
        CHECK (! bad->ok(), "ui knob macro0 is an error (no such macro / parameter)");
        auto bad2 = script::compile ("out audio Out\nui knob Filter1.\n@sample\nOut = 0;\n");
        CHECK (! bad2->ok(), "a dangling '.' is an error");
    }
    // --- Spectra Script: macro / cc values
    {
        auto ok = script::compile ("out audio Out\n@sample\nOut = macro16 + cc(0) + cc(127);\n");
        CHECK (ok->ok(), "macro16, cc(0), cc(127) compile");
        auto e1 = script::compile ("out audio Out\n@sample\nOut = cc(128);\n");  CHECK (! e1->ok(), "cc(128) is an error");
        auto e2 = script::compile ("out audio Out\nvar k;\n@sample\nOut = cc(k);\n"); CHECK (! e2->ok(), "cc(variable) is an error (needs a number)");
        auto e3 = script::compile ("out audio Out\n@sample\nmacro1 = 1;\nOut = 0;\n");  CHECK (! e3->ok(), "macros are read-only");
        const float a = renderPeak (0.8f, 0), b = renderPeak (0.8f, 127), z = renderPeak (0.0f, 0);
        std::printf ("   peak: macro .8 -> %.4f, + cc74 127 -> %.4f, nothing -> %.5f\n", a, b, z);
        CHECK (a > 0.05f && z < 1e-4f, "macro1 reaches the code");
        CHECK (std::abs (b / a - 1.625f) < 0.03f, "cc(74) reaches the code (ratio %.3f, want 1.625)", b / a);
    }
    // --- C++ context
    {
        sg_cpp_context x {}; x.ccv[74] = 0.5f; x.macro[3] = 0.25f;
        CHECK (x.cc (74) == 0.5f && x.cc (-1) == 0.0f && x.cc (128) == 0.0f && x.macro[3] == 0.25f, "ctx.cc(n) and ctx.macro[] (out of range = 0)");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
