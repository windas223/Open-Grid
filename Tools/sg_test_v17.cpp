// v17 tests: microtuning, delay compensation, MIDI CC In / learn / Ctrl Out / Program In, shared tables, MIDI Out channel
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
using namespace sg;
static const float sr = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    " __VA_ARGS__); else { ++fails; std::printf ("  FAIL  " __VA_ARGS__); } std::printf ("\n"); } while (0)

struct Rig
{
    Engine e; Patch p;
    std::vector<float> l = std::vector<float> (256), r = std::vector<float> (256), inL = std::vector<float> (256), inR = std::vector<float> (256);
    Rig() { e.prepare (sr, 256); }
    void run (int blocks, std::vector<MidiEv> ev = {}, std::vector<float>* capture = nullptr, std::vector<float>* input = nullptr, int* t = nullptr)
    {
        float* o[2] { l.data(), r.data() };
        for (int b = 0; b < blocks; ++b)
        {
            if (input) for (int i = 0; i < 256; ++i) inL[(size_t) i] = inR[(size_t) i] = (*input)[(size_t) ((t ? *t : 0) + i) % input->size()];
            if (t) *t += 256;
            const float* in[2] { inL.data(), inR.data() };
            e.process (o, 2, in, 2, in, 2, 256, b == 0 && ! ev.empty() ? ev.data() : nullptr, b == 0 ? (int) ev.size() : 0);
            if (capture) capture->insert (capture->end(), l.begin(), l.end());
        }
    }
};
static MidiEv ev (uint8_t st, uint8_t d1, uint8_t d2) { MidiEv e; e.pos = 0; e.status = st; e.d1 = d1; e.d2 = d2; return e; }

int main()
{
    std::printf ("[tuning]\n");
    {
        Tuning t;
        bool id = true; for (int k = 0; k < 128; ++k) id &= t.pitch (k) == (float) k;
        CHECK (id && t.isDefault(), "default is 12-TET");
        std::string err, scl = "! 12tet.scl\n12-TET\n 12\n!\n100.0\n200.\n300.0\n400.0\n500.0\n600.0\n700.0\n800.0\n900.0\n1000.0\n1100.0\n2/1\n";
        CHECK (t.set (scl, "", err) && t.isDefault(), "a 12-TET .scl (cents + ratio) gives the identity map");
        std::string edo = "19 equal\n19\n"; for (int i = 1; i <= 19; ++i) edo += std::to_string (1200.0 * i / 19.0) + "\n";
        CHECK (t.set (edo, "", err), "19-EDO parses");
        CHECK (std::abs (t.pitch (69) - 69.0f) < 1e-4f, "19-EDO: A4 stays 440 Hz (pitch %.4f)", t.pitch (69));
        CHECK (std::abs (t.pitch (70) - (69.0f + 12.0f / 19.0f)) < 1e-4f, "19-EDO: next key is one 63.2-cent step (pitch %.4f)", t.pitch (70));
        CHECK (std::abs (t.pitch (69 + 19) - 81.0f) < 1e-3f, "19-EDO: 19 keys up = one octave (pitch %.4f)", t.pitch (88));
        std::string ji = "5-limit major\n7\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2/1\n";
        std::string kbm = "! white keys only\n12\n0\n127\n60\n69\n440.0\n7\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6\n";
        CHECK (t.set (ji, kbm, err), "JI scale + .kbm with unmapped keys parse (%s)", err.c_str());
        CHECK (t.pitch (61) <= Tuning::kUnmapped + 1, "C#4 unmapped (x)");
        CHECK (std::abs (t.pitch (69) - 69.0f) < 1e-4f, "reference A4 = 440 Hz");
        const float fifthAboveC = t.pitch (67) - t.pitch (60);
        CHECK (std::abs (fifthAboveC - 12.0f * std::log2 (1.5f)) < 1e-3f, "C-G is a pure 3/2 (%.4f semitones)", fifthAboveC);
        CHECK (std::abs (t.pitch (72) - t.pitch (60) - 12.0f) < 1e-3f, "C5 - C4 = one octave");
        CHECK (! t.set ("x\n3\n100.0\n", "", err), "truncated .scl is rejected (%s)", err.c_str());
    }

    std::printf ("[delay compensation]\n");
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, lim = p.add ("limiter", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.connect (a, 0, lim, 0); p.connect (lim, 0, out, 0);
        g.e.rebuild (p);
        const int limLat = (int) std::lround (p.find (lim)->node->latencySamples());
        CHECK (g.e.pathLatency() == limLat && limLat == 72, "limiter path: %d samples", g.e.pathLatency());
        const int sp = p.add ("spec_pitch", 50, 0)->id;
        p.disconnectInput (lim, 0); p.connect (a, 0, sp, 0); p.connect (sp, 0, lim, 0);
        g.e.rebuild (p);
        const int fft = (int) std::lround (p.find (sp)->node->latencySamples());
        CHECK (g.e.pathLatency() == fft + limLat, "FFT + limiter in series: %d = %d + %d", g.e.pathLatency(), fft, limLat);
        const int dry = p.add ("gain", 50, 100)->id;
        p.connect (a, 0, dry, 0); p.connect (dry, 0, out, 0);
        g.e.rebuild (p);
        CHECK (g.e.pathLatency() == fft + limLat, "parallel dry path: the slowest path counts (%d)", g.e.pathLatency());
        p.find (sp)->node->setParam (p.find (sp)->node->numParams() > 0 ? 0 : 0, p.find (sp)->node->p (0));
    }

    std::printf ("[MIDI CC In / learn / Program In]\n");
    {
        Rig g; auto& p = g.p;
        const int cc = p.add ("midi_cc_in", 0, 0)->id, ro = p.add ("readout", 100, 0)->id;
        p.find (cc)->node->setParam (0, 7); p.find (cc)->node->setParam (2, 0);     // CC 7, no smoothing
        p.connect (cc, 0, ro, 0);
        const int pg = p.add ("midi_program_in", 0, 100)->id, ro2 = p.add ("readout", 100, 100)->id;
        p.connect (pg, 0, ro2, 0);
        const int sv = p.add ("svf", 0, 200)->id, out = p.add ("audio_out", 200, 200)->id;
        p.connect (sv, 0, out, 0);
        g.e.rebuild (p);
        g.run (4, { ev (0xB3, 7, 100), ev (0xC0, 42, 0) });
        CHECK (std::abs (p.find (cc)->node->displayValue.load() - 100.0f / 127.0f) < 1e-4f, "CC 7 = 100 on channel 4 reaches a Channel=Any CC In (%.4f)", p.find (cc)->node->displayValue.load());
        CHECK (p.find (pg)->node->displayValue.load() == 42.0f, "Program In = 42");
        // MIDI learn: arm the SVF cutoff, move CC 21
        g.e.armMidiLearn (sv, 0);
        g.run (1, { ev (0xB0, 21, 5) });
        int n = -1, prm = -1, c = -1, ch = -1;
        CHECK (g.e.takeMidiLearn (n, prm, c, ch) && n == sv && prm == 0 && c == 21 && ch == 0, "learn reports node %d param %d CC %d ch %d", n, prm, c, ch);
        CHECK (! g.e.midiLearnArmed(), "learn disarms itself");
        p.ccMaps.push_back ({ 21, -1, sv, 0, 0.0f, 1.0f });
        g.e.rebuild (p);
        const auto& ps = p.find (sv)->node->spec.params[0];
        g.run (1, { ev (0xB5, 21, 127) });
        CHECK (std::abs (p.find (sv)->node->p (0) - ps.maxV) < 1e-3f, "learned CC 21 = 127 moves %s to its maximum (%.1f)", ps.name.c_str(), p.find (sv)->node->p (0));
        g.run (1, { ev (0xB5, 21, 0) });
        CHECK (std::abs (p.find (sv)->node->p (0) - ps.minV) < 1e-3f, "CC 21 = 0 -> minimum (%.1f)", p.find (sv)->node->p (0));
        p.remove (sv);
        CHECK (p.ccMaps.empty(), "removing the module removes its CC map");
    }

    std::printf ("[MIDI Ctrl Out / MIDI Out channel]\n");
    {
        Rig g; auto& p = g.p;
        p.settings.gridMode = GridMode::NoteFX;
        const int k = p.add ("constant", 0, 0)->id, co = p.add ("midi_ctrl_out", 100, 0)->id;
        p.find (k)->node->setParam (0, 0.5f);
        p.find (co)->node->setParam (1, 74); p.find (co)->node->setParam (2, 2);      // CC 74, channel 3
        p.connect (k, 0, co, 0);
        g.e.rebuild (p);
        bool got = false; int count = 0;
        for (int b = 0; b < 20; ++b)
        {
            g.run (1);
            for (int i = 0; i < g.e.numHostMidi(); ++i) { auto& m = g.e.hostMidi()[i]; ++count; got |= m.status == 0xB2 && m.d1 == 74 && m.d2 == 64; }
        }
        CHECK (got && count == 1, "0.5 -> one CC 74 = 64 on channel 3 (%d message(s))", count);

        Rig h; auto& q = h.p;
        q.settings.gridMode = GridMode::NoteFX;
        const int ni = q.add ("note_in", 0, 0)->id, mo = q.add ("midi_out", 100, 0)->id;
        q.find (mo)->node->setParam (0, 1);                                            // choice "2"
        q.connect (ni, 0, mo, 0); q.connect (ni, 1, mo, 1); q.connect (ni, 2, mo, 2);
        h.e.rebuild (q);
        int status = -1;
        for (int b = 0; b < 4 && status < 0; ++b)
        {
            h.run (1, b == 0 ? std::vector<MidiEv> { ev (0x90, 60, 100) } : std::vector<MidiEv> {});
            for (int i = 0; i < h.e.numHostMidi(); ++i) if ((h.e.hostMidi()[i].status & 0xF0) == 0x90) status = h.e.hostMidi()[i].status;
        }
        CHECK (status == 0x91, "MIDI Out channel '2' sends on channel 2 (status 0x%02X)", status);
    }

    std::printf ("[shared tables]\n");
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, k = p.add ("constant", 0, 100)->id, rec = p.add ("table_rec", 100, 0)->id;
        p.find (k)->node->setParam (0, 1.0f);
        p.find (rec)->node->setParam (0, 3); p.find (rec)->node->setParam (1, 0.5f);     // table 3, 0.5 s, Once
        p.connect (a, 0, rec, 0); p.connect (k, 0, rec, 1);
        const int out = p.add ("audio_out", 300, 0)->id;
        g.e.rebuild (p);
        std::vector<float> sig (48000); for (size_t i = 0; i < sig.size(); ++i) sig[i] = 0.5f * std::sin (0.13f * (float) i) + 0.1f * std::sin (0.37f * (float) i);   // > 1 kHz: the engine's 10 Hz DC blocker on Audio In is negligible
        int t = 0;
        g.run (200, {}, nullptr, &sig, &t);
        auto tab = g.e.table (2);
        CHECK (tab != nullptr && tab->valid.load() == 24000, "Table Rec (Once, 0.5 s) recorded %d frames into table 3", tab ? tab->valid.load() : -1);
        double err = 0; for (int i = 0; i < 24000; ++i) err = std::max (err, (double) std::abs (tab->ch[0][(size_t) i] - sig[(size_t) i]));
        CHECK (err < 0.01, "recording follows the input (max error %.2g)", err);
        // now add a reader (Play mode, restart once): the table survives the recompile and plays back
        const int rd = p.add ("table_read", 200, 0)->id;
        p.find (rd)->node->setParam (0, 3);
        p.find (rd)->global = true;                                                        // post-voice: plays without notes
        p.connect (k, 0, rd, 2); p.connect (rd, 0, out, 0);
        g.e.rebuild (p);
        CHECK (g.e.table (2) == tab, "the recording survives a recompile");
        std::vector<float> y;
        g.run (10, {}, &y, &sig, &t);
        double perr = 0; for (int i = 100; i < 2400; ++i) perr = std::max (perr, (double) std::abs (y[(size_t) i] - sig[(size_t) i]));
        CHECK (perr < 0.02, "Table Read (Play) plays the recording back (max error %.3g)", perr);
        CHECK (g.e.table (5) == nullptr, "unused tables take no memory");
    }

    std::printf ("[looper (Table Rec Overdub)]\n");
    {
        Rig g; auto& p = g.p;
        const int a = p.add ("audio_in", 0, 0)->id, gate = p.add ("constant", 0, 100)->id, rec = p.add ("table_rec", 100, 0)->id, out = p.add ("audio_out", 200, 0)->id;
        p.find (rec)->node->setParam (2, 2); p.find (rec)->node->setParam (3, 1.0f);     // Overdub, feedback 1
        p.find (gate)->node->setParam (0, 1.0f);
        p.connect (a, 0, rec, 0); p.connect (gate, 0, rec, 1); p.connect (rec, 0, out, 0);
        g.e.rebuild (p);
        std::vector<float> sig (48000); for (size_t i = 0; i < sig.size(); ++i) sig[i] = 0.4f * std::sin (0.11f * (float) i);
        int t = 0;
        g.run (20, {}, nullptr, &sig, &t);                       // first take: 20 blocks = 5120 samples
        p.find (gate)->node->setParam (0, 0.0f);
        std::vector<float> y, silence (256, 0.0f);
        g.run (8, {}, nullptr, &silence, nullptr);              // the constant glides to 0 (smoothed): the take ends a little later
        auto tab = g.e.table (0);
        const int loopLen = tab ? tab->valid.load() : 0;
        CHECK (loopLen > 5120 && loopLen < 5120 + 8 * 256, "first take sets the loop length (%d samples)", loopLen);
        g.run (60, {}, &y, &silence, nullptr);
        double e = 0, en = 0;
        for (int i = 0; i < 2000; ++i) { const float a1 = y[(size_t) i], a2 = y[(size_t) (i + loopLen)]; e += (a1 - a2) * (a1 - a2); en += a1 * a1; }
        CHECK (en > 10 && e < 1e-6 * en, "the loop repeats every %d samples (energy %.1f)", loopLen, en);
    }

    std::printf ("[tuning in the engine]\n");
    {
        Rig g; auto& p = g.p;
        std::string edo = "19 equal\n19\n"; for (int i = 1; i <= 19; ++i) edo += std::to_string (1200.0 * i / 19.0) + "\n";
        p.settings.tuningScl = edo;
        const int ni = p.add ("note_in", 0, 0)->id, ro = p.add ("readout", 100, 0)->id, osc = p.add ("sine", 100, 100)->id, out = p.add ("audio_out", 200, 100)->id;
        p.connect (ni, 0, ro, 0); p.connect (osc, 0, out, 0);
        g.e.rebuild (p);
        g.run (3, { ev (0x90, 70, 100) });
        CHECK (std::abs (p.find (ro)->node->displayValue.load() - (69.0f + 12.0f / 19.0f)) < 2e-3f, "note 70 in 19-EDO -> pitch %.4f", p.find (ro)->node->displayValue.load());
        CHECK (g.e.tuningStatus() == "19 equal", "status '%s'", g.e.tuningStatus().c_str());
        p.settings.tuningScl = "bad\n";
        auto rep = g.e.rebuild (p);
        CHECK (! rep.warnings.empty() && g.e.tuningStatus() == "12-TET", "a bad .scl warns and falls back to 12-TET");
    }

    std::printf ("%s (%d failure(s))\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
