// v16.8: generic knob mod inputs - does a cable on each one move the sound?
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <map>
using namespace sg;
static const float sr = 48000;
static std::vector<float> render (const std::string& type, int modPort, float off)
{
    Engine e; e.prepare (sr, 256); Patch p;
    const int src = p.add ("saw", 0, 0)->id, n = p.add (type, 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
    auto* pn = p.find (n);
    if (! pn->node->spec.ins.empty() && pn->node->spec.ins[0].type == SigType::Audio) p.connect (src, 0, n, 0);
    p.connect (n, 0, out, 0);
    if (modPort >= 0)
    {
        const int k = p.add ("constant", 0, 100)->id;
        p.find (k)->node->setParam (0, off);
        p.connect (k, 0, n, modPort);
    }
    e.rebuild (p);
    std::vector<float> y, l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
    for (int b = 0; b < 120; ++b) { MidiEv on { 0, 0x90, 57, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
    return y;
}
int main()
{
    int ports = 0, moved = 0, modules = 0, fails = 0;
    std::vector<std::string> still;
    for (auto& t : Registry::get().all())
    {
        const auto& sp = t->spec;
        bool any = false;
        for (size_t i = 0; i < sp.ins.size(); ++i)
        {
            if (! sp.ins[i].autoMod) continue;
            any = true; ++ports;
            const auto& ps = sp.params[(size_t) sp.ins[i].param];
            const float range = std::abs (ps.maxV - ps.minV);
            const float off = (ps.defV - ps.minV > (ps.maxV - ps.defV) ? -0.5f : 0.5f) * range;
            auto a = render (sp.id, -1, 0), b = render (sp.id, (int) i, off);
            double d = 0, s = 0; bool fin = true;
            for (size_t k = a.size() / 3; k < a.size(); ++k) { d += (a[k] - b[k]) * (a[k] - b[k]); s += a[k] * a[k] + b[k] * b[k]; fin &= std::isfinite (b[k]); }
            if (! fin) { ++fails; std::printf ("  NOT FINITE: %s.%s\n", sp.id.c_str(), sp.ins[i].name.c_str()); }
            if (d > 1e-10 * (s + 1e-12) && d > 1e-12) ++moved; else still.push_back (sp.id + "." + sp.ins[i].name);
        }
        if (any) ++modules;
    }
    std::printf ("%d modules got %d knob mod inputs; %d change the output when modulated (%.0f %%)\n", modules, ports, moved, 100.0 * moved / std::max (1, ports));
    std::printf ("no audible change in this test (no signal path at the default settings, mode-dependent, or note-on only):\n");
    for (size_t k = 0; k < still.size(); ++k) std::printf ("%s%s", still[k].c_str(), k + 1 < still.size() ? ", " : "\n");
    if (moved < 200) { ++fails; std::printf ("FAIL: too few knob inputs move the sound\n"); }
    // custom mutators on the Phase Distortion oscillator
    {
        auto pd = [] (float type, float depth)
        {
            Engine e; e.prepare (sr, 256); Patch p;
            const int n = p.add ("phase_dist", 0, 0)->id, out = p.add ("audio_out", 200, 0)->id;
            p.connect (n, 0, out, 0);
            auto* nd = p.find (n)->node.get();
            for (int i = 0; i < nd->numParams(); ++i)
            {
                if (nd->spec.params[(size_t) i].name == "M1 Type") nd->setParam (i, type);
                if (nd->spec.params[(size_t) i].name == "M1 Depth") nd->setParam (i, depth);
            }
            e.rebuild (p);
            std::vector<float> y, l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            for (int b = 0; b < 60; ++b) { MidiEv on { 0, 0x90, 48, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0); y.insert (y.end(), l.begin(), l.end()); }
            return y;
        };
        auto off = pd (0, 1), cph = pd (9, 1), csh = pd (10, 1), cph0 = pd (9, 0);
        auto diff = [] (const std::vector<float>& a, const std::vector<float>& b) { double d = 0, s = 0; bool f = true; for (size_t k = a.size() / 2; k < a.size(); ++k) { d += (a[k] - b[k]) * (a[k] - b[k]); s += a[k] * a[k]; f &= std::isfinite (b[k]); } return f ? 10 * std::log10 (d / (s + 1e-20) + 1e-20) : 999.0; };
        std::printf ("custom mutators: Custom Phase vs Off %.1f dB, Custom Shape vs Off %.1f dB, Custom Phase at Depth 0 vs Off %.1f dB\n", diff (off, cph), diff (off, csh), diff (off, cph0));
        if (! (diff (off, cph) > -20 && diff (off, cph) < 100 && diff (off, csh) > -30 && diff (off, csh) < 100 && diff (off, cph0) < -100)) { ++fails; std::printf ("FAIL: custom mutators\n"); }
        else std::printf ("ok: Custom Phase / Custom Shape change the sound, Depth 0 = untouched\n");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails;
}
