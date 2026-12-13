// v41: no clicks when (a) a global effect sits between per-voice modules (Sampler -> Compressor -> ADSR VCA) and
//      (b) a sounding voice is restarted (voice stealing / mono retrigger); plus the warning the app shows for (a)
#include "SGEngine.h"
#include "SGNodesExt.h"
#include <cstdio>
#include <cmath>
#include <thread>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static const float sr = 48000;
struct Res { float worst = 0, peak = 0; int at = 0; CompileReport rep; };
static Res run (bool comp, int voices, int mode = 0)
{
    Engine e; e.prepare (sr, 256); Patch p; p.settings.voices = voices; p.settings.mode = (VoiceMode) mode;
    auto* sm = p.add ("sampler", 0, 0); auto* ad = p.add ("adsr", 200, 0); auto* out = p.add ("audio_out", 400, 0);
    auto* s = dynamic_cast<SamplerNode*> (sm->node.get());
    std::vector<float> l (96000); for (int i = 0; i < 96000; ++i) l[(size_t) i] = 0.5f * (float) std::sin (2 * 3.14159265 * 261.63 * i / sr);
    s->setSample (l, l, sr, "sine");
    int src = sm->id;
    if (comp) { auto* c = p.add ("compressor", 100, 0); p.connect (sm->id, 0, c->id, 0); src = c->id; }
    p.connect (src, 0, ad->id, 5); p.connect (ad->id, 2, out->id, 0);
    for (int k = 0; k < 6; ++k) { s->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (2)); }
    Res r; r.rep = e.rebuild (p);
    const std::vector<std::array<int, 3>> seq { {60,5,40},{64,50,10},{67,55,30},{60,60,8},{60,70,8},{72,72,20},{60,100,60} };
    std::vector<float> y, L (256), R (256), z (256, 0.0f); float* o[2] { L.data(), R.data() }; const float* in[2] { z.data(), z.data() };
    for (int b = 0; b < 220; ++b)
    {
        std::vector<MidiEv> ev;
        for (auto& n : seq) { if (n[1] == b) ev.push_back ({ 37, 0x90, (uint8_t) n[0], 100 }); if (n[1] + n[2] == b) ev.push_back ({ 91, 0x80, (uint8_t) n[0], 0 }); }
        e.process (o, 2, in, 2, in, 2, 256, ev.empty() ? nullptr : ev.data(), (int) ev.size());
        y.insert (y.end(), L.begin(), L.end());
    }
    for (size_t i = 2; i < y.size(); ++i) { const float dd = std::abs (y[i] - 2 * y[i - 1] + y[i - 2]); if (dd > r.worst) { r.worst = dd; r.at = (int) i; } r.peak = std::max (r.peak, std::abs (y[i])); }
    return r;
}
int main()
{
    // a 262 Hz sine at 0.5 has a 2nd difference of ~0.0007 x level; a click is > 0.05
    const auto a = run (false, 8);
    CHECK (a.worst < 0.02f && a.peak > 0.3f, "Sampler -> ADSR VCA, 8 voices: clean (%.4f)", a.worst);
    const auto b = run (true, 8);
    CHECK (b.worst < 0.02f && b.peak > 0.2f, "Sampler -> Compressor -> ADSR VCA: clean, the compressor runs per voice (%.4f)", b.worst);
    bool warned = false; for (auto& w : b.rep.warnings) warned |= w.find ("Compressor") != std::string::npos && w.find ("per voice") != std::string::npos;
    CHECK (warned, "the app gets a warning that explains it");
    CHECK (b.rep.domains.size() >= 3, "domains reported");
    const auto c = run (false, 1);
    CHECK (c.worst < 0.03f, "1 voice, notes steal the voice: no click at the restart (%.4f, was ~0.38)", c.worst);
    const auto d = run (true, 1);
    CHECK (d.worst < 0.03f, "1 voice through the compressor: no click (%.4f)", d.worst);
    const auto m = run (false, 1, 1);
    CHECK (m.worst < 0.03f, "Mono mode retriggers: no click (%.4f at block %d + %d)", m.worst, m.at / 256, m.at % 256);
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
