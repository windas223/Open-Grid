// v29.20 oscillator fixes: Note Reset Free vs Reset (single voice, unison stack, unison copies, wavetable),
// fast unison stack for Spectral Osc / Additive (CPU with 32 voices and several notes)
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <vector>
#include <algorithm>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
// two notes on the same voice, separated by silence; returns the first 2048 samples of each
static void twoNotes (const char* id, int reset, int uni, std::vector<float>& a, std::vector<float>& b)
{
    Engine e (1); e.prepare (48000, 256); Patch p; p.settings.voices = 1;
    auto* n = p.add (id, 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
    Node* nd = n->node.get();
    for (int i = 0; i < nd->numParams(); ++i)
    {
        const auto& nm = nd->spec.params[(size_t) i].name;
        if (nm == "Note Reset") nd->setParam (i, (float) reset);
        if (nm == "Unison Phase") nd->setParam (i, (float) (1 - reset));      // wavetable: 0 Reset, 1 Random
        if (nm == "Uni Voices") nd->setParam (i, (float) uni);
        if (nm == "Uni Detune") nd->setParam (i, 20);
        if (nm == "Unison") nd->setParam (i, 4);
    }
    e.rebuild (p); nd->unisonMaintain();
    std::vector<float> l (256), r (256), z (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
    auto run = [&] (int blocks, const MidiEv* ev, std::vector<float>* dst)
    {
        for (int k = 0; k < blocks; ++k) { e.process (oo, 2, in, 2, in, 2, 256, k == 0 ? ev : nullptr, k == 0 && ev ? 1 : 0); if (dst && dst->size() < 2048) dst->insert (dst->end(), l.begin(), l.end()); }
    };
    MidiEv on { 0, 0x90, 57, 100 }, off { 0, 0x80, 57, 0 };
    a.clear(); b.clear();
    run (20, &on, &a); run (1, &off, nullptr); run (17, nullptr, nullptr);     // 0.1 s later (an odd time: not a whole number of cycles)
    run (20, &on, &b);
    a.resize (2048); b.resize (2048);
}
static double diffDb (const std::vector<float>& a, const std::vector<float>& b)
{
    double d = 0, e = 0; for (size_t i = 1024; i < a.size(); ++i) { d += (a[i] - b[i]) * (a[i] - b[i]); e += a[i] * a[i]; }
    return 10 * std::log10 (d / (e + 1e-20) + 1e-20);
}
int main()
{
    std::printf ("Note Reset: two notes on the same voice\n");
    for (const char* id : { "saw", "sine", "spectral_osc", "additive", "wavetable", "supersaw" })
        for (int uni : { 1, 8 })
        {
            std::vector<float> a, b, c, d;
            twoNotes (id, 1, uni, a, b); const double rs = diffDb (a, b);
            twoNotes (id, 0, uni, c, d); const double fr = diffDb (c, d);
            std::printf ("  %-12s uni %d: Reset note1 vs note2 %.1f dB, Free %.1f dB\n", id, uni, rs, fr);
            char msg[160]; std::snprintf (msg, sizeof msg, "%s uni %d: Reset repeats the attack, Free does not", id, uni);
            check (rs < -30.0 && fr > -10.0, msg);
        }
    std::printf ("Safety: repeated note-ons and envelope-less patches\n");
    for (int uni : { 1, 8 })
    {
        Engine e (1); e.prepare (48000, 256); Patch p;
        auto* n = p.add ("saw", 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
        for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == "Uni Voices") n->node->setParam (i, (float) uni);
        e.rebuild (p); n->node->unisonMaintain();
        std::vector<float> l (256), r (256), z (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        auto rmsOf = [&] (int blocks, const MidiEv* ev, int nev) { double s2 = 0; for (int b = 0; b < blocks; ++b) { e.process (oo, 2, in, 2, in, 2, 256, b == 0 ? ev : nullptr, b == 0 ? nev : 0); for (float v : l) s2 += v * v; } return std::sqrt (s2 / (blocks * 256.0)); };
        MidiEv on { 0, 0x90, 57, 100 }, off { 0, 0x80, 57, 0 };
        const double first = rmsOf (40, &on, 1);
        double last = 0; for (int k = 0; k < 10; ++k) last = rmsOf (40, &on, 1);        // the same key again and again, no note-off
        std::printf ("  uni %d: level after 1 note-on %.3f, after 11 repeated note-ons %.3f\n", uni, first, last);
        check (last < first * 1.1, "a repeated note-on for a sounding key does not stack another voice");
        rmsOf (1, &off, 1); rmsOf (7, nullptr, 0); const double tail = rmsOf (20, nullptr, 0);
        std::printf ("  uni %d: level 43 .. 150 ms after note-off (no envelope in the patch) %.4f\n", uni, tail);
        check (tail < 0.02 * first, "without an envelope a released note fades out (30 ms) instead of ringing forever");
    }
    {   // with an envelope the release belongs to the envelope (unchanged)
        Engine e (1); e.prepare (48000, 256); Patch p;
        auto* n = p.add ("saw", 0, 0); auto* env = p.add ("adsr", 50, 0); auto* vca = p.add ("vca", 100, 0); const int o = p.add ("audio_out", 200, 0)->id;
        if (env && vca)
        {
            p.connect (n->id, 0, vca->id, 0); p.connect (env->id, 0, vca->id, 1); p.connect (vca->id, 0, o, 0);
            e.rebuild (p);
            std::vector<float> l (256), r (256), z (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            MidiEv on { 0, 0x90, 57, 100 }, off { 0, 0x80, 57, 0 };
            for (int b = 0; b < 40; ++b) e.process (oo, 2, in, 2, in, 2, 256, b == 0 ? &on : nullptr, b == 0 ? 1 : 0);
            e.process (oo, 2, in, 2, in, 2, 256, &off, 1);
            double s2 = 0; for (int b = 0; b < 2; ++b) { e.process (oo, 2, in, 2, in, 2, 256, nullptr, 0); for (float v : l) s2 += v * v; }
            std::printf ("  with ADSR: level 5 .. 16 ms after note-off %.4f (the envelope's release, not cut)\n", std::sqrt (s2 / 512));
            check (std::sqrt (s2 / 512) > 0.01, "patches with an envelope keep their own release");
        }
    }
    std::printf ("CPU: 32 unison voices\n");
    for (const char* id : { "spectral_osc", "additive", "saw" })
        for (int notes : { 2, 4 })
        {
            Engine e (-1); e.prepare (48000, 256); Patch p; auto* nn = p.add (id, 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (nn->id, 0, o, 0);
            Node* nd = nn->node.get(); for (int i = 0; i < nd->numParams(); ++i) { if (nd->spec.params[(size_t) i].name == "Uni Voices") nd->setParam (i, 32); if (nd->spec.params[(size_t) i].name == "Uni Detune") nd->setParam (i, 30); }
            e.rebuild (p); nd->unisonMaintain();
            std::vector<float> l (256), r (256), z (256, 0.0f); float* oo[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
            std::vector<double> t;
            for (int b = 0; b < 600; ++b)
            {
                std::vector<MidiEv> ev; if (b == 0) for (int k = 0; k < notes; ++k) ev.push_back ({ 0, 0x90, (uint8_t) (48 + k * 5), 100 });
                auto t0 = std::chrono::steady_clock::now(); e.process (oo, 2, in, 2, in, 2, 256, ev.empty() ? nullptr : ev.data(), (int) ev.size());
                t.push_back (std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count() * 1000);
            }
            std::sort (t.begin() + 10, t.end()); double avg = 0; for (size_t i = 10; i < t.size(); ++i) avg += t[i]; avg /= (double) (t.size() - 10);
            std::printf ("  %-12s %d notes: avg %.2f ms, p99 %.2f ms per 5.33 ms block\n", id, notes, avg, t[t.size() * 99 / 100]);
        }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
