// v33: Arpeggiator, Chord, Strum, Humanize (note modules, chaining) and Pitch Follower / Tuner
#include "SGEngine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
#include <algorithm>
using namespace sg;
static const float SR = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf ("  ok    "); else { ++fails; std::printf ("  FAIL  "); } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)

struct Out { int64_t t; bool on; int note; int vel; int flags; };
struct Rig
{
    std::unique_ptr<Node> n; GlobalInfo gi; MidiBus bus; std::vector<Out> outs; int64_t t = 0;
    std::vector<std::vector<float>> ib, ob; std::vector<const float*> ip; std::vector<float*> op;
    explicit Rig (const char* id)
    {
        { Engine tmp (1); }
        n = Registry::get().create (id); n->prepare (SR); n->setVoiceReserve (1); gi.sampleRate = SR; gi.midiOut = &bus;
        ib.assign (std::max<size_t> (1, n->spec.ins.size()) * 2, std::vector<float> (64)); ob.assign (n->spec.outs.size() * 2, std::vector<float> (64));
        for (auto& b : ib) ip.push_back (b.data());
        for (auto& b : ob) op.push_back (b.data());
    }
    Rig& set (const char* name, float v) { for (int i = 0; i < n->numParams(); ++i) if (n->spec.params[(size_t) i].name == name) { n->setParam (i, v); n->snapSmoothing(); return *this; } std::printf ("(no param %s)\n", name); return *this; }
    // one 64-sample block; host (or chained) events at its start
    void block (const std::vector<MidiEv>& host, bool chained = false, std::function<float (int64_t)> audio = nullptr)
    {
        gi.sampleCounter = t; gi.blockOffset = 0;
        gi.hostEv = chained ? nullptr : host.data(); gi.numHostEv = chained ? 0 : (int) host.size();
        gi.genEv = chained ? host.data() : nullptr; gi.numGenEv = chained ? (int) host.size() : 0;
        if (audio) for (int i = 0; i < 64; ++i) ib[0][(size_t) i] = ib[1][(size_t) i] = audio (t + i);
        Ctx c; c.n = 64; c.sr = SR; c.voice = 0; c.gi = &gi; c.perVoice = false;
        n->beginBlock (gi); n->process (c, ip.data(), op.data());
        const int got = std::min (bus.count.exchange (0), MidiBus::N);
        for (int k = 0; k < got; ++k) { const auto& e = bus.ev[k]; const int ty = e.status & 0xf0; outs.push_back ({ t + e.pos, ty == 0x90 && e.d2 > 0, e.d1, e.d2, e.flags }); }
        t += 64;
    }
    void run (int samples, std::function<float (int64_t)> audio = nullptr) { for (int s = 0; s < samples; s += 64) block ({}, false, audio); }
    std::vector<Out> ons() const { std::vector<Out> r; for (auto& o : outs) if (o.on) r.push_back (o); return r; }
};
static MidiEv on (int note, int vel = 100) { return { 0, 0x90, (uint8_t) note, (uint8_t) vel, 0 }; }
static MidiEv off (int note) { return { 0, 0x80, (uint8_t) note, 0, 0 }; }

int main()
{
    std::printf ("[chord]\n");
    {
        Rig r ("chord"); r.set ("Type", 0);
        r.block ({ on (60) }); r.run (640); r.block ({ off (60) }); r.run (128);
        auto o = r.ons(); std::vector<int> ns; for (auto& x : o) ns.push_back (x.note);
        int offs = 0; for (auto& x : r.outs) offs += ! x.on;
        CHECK (ns == std::vector<int> ({ 60, 64, 67 }) && offs == 3 && o[0].flags == 3, "C key -> C major (60 64 67) to the voices, released cleanly");
        Rig d ("chord"); d.set ("Type", 22).set ("Scale", 1).set ("Root", 0);
        d.block ({ on (62) }); auto dn = d.ons(); std::vector<int> v; for (auto& x : dn) v.push_back (x.note);
        CHECK (v == std::vector<int> ({ 62, 65, 69 }), "diatonic triad on D in C major = D minor (62 65 69)");
        Rig i ("chord"); i.set ("Type", 9).set ("Inversion", 1).set ("Voicing", 1);
        i.block ({ on (60) }); std::vector<int> iv; for (auto& x : i.ons()) iv.push_back (x.note);
        std::printf ("        Cmaj7, 1st inversion, drop 2: "); for (int x : iv) std::printf ("%d ", x); std::printf ("\n");
        CHECK (iv.size() == 4 && iv.front() < 60, "inversion + drop-2 voicing reshape the chord");
    }
    std::printf ("[arpeggiator]\n");
    {
        Rig r ("arpeggiator"); r.set ("Mode", 0).set ("Rate", 5).set ("Sync", 1).set ("Free BPM", 120).set ("Octaves", 2);
        r.block ({ on (60), on (64), on (67) }); r.run ((int) SR);
        auto o = r.ons();
        std::printf ("        up, 2 octaves, 1/16 at 120 bpm: %d notes in 1 s:", (int) o.size()); for (size_t k = 0; k < std::min<size_t> (8, o.size()); ++k) std::printf (" %d", o[k].note); std::printf ("\n");
        bool order = o.size() >= 7; const int want[] = { 60, 64, 67, 72, 76, 79, 60 }; for (int k = 0; k < 7 && order; ++k) order = o[(size_t) k].note == want[k];
        bool spacing = true; for (size_t k = 1; k < o.size(); ++k) spacing &= std::abs ((int) (o[k].t - o[k - 1].t) - 6000) <= 64;
        CHECK (o.size() >= 8 && o.size() <= 9 && order && spacing, "steps every 1/16 (6000 samples), up over 2 octaves");
        Rig ud ("arpeggiator"); ud.set ("Mode", 2).set ("Sync", 1).set ("Rate", 5);
        ud.block ({ on (60), on (64), on (67) }); ud.run ((int) SR);
        std::vector<int> u; for (auto& x : ud.ons()) u.push_back (x.note);
        CHECK (u.size() >= 6 && u[0] == 60 && u[1] == 64 && u[2] == 67 && u[3] == 64 && u[4] == 60, "up/down: 60 64 67 64 60 ...");
        Rig lt ("arpeggiator"); lt.set ("Latch", 1).set ("Sync", 1);
        lt.block ({ on (60), on (63) }); lt.run (6000); lt.block ({ off (60), off (63) }); lt.run ((int) SR);
        CHECK (lt.ons().size() >= 8, "latch keeps playing after the keys are released (%d notes)", (int) lt.ons().size());
        Rig h ("arpeggiator"); h.set ("Sync", 0).set ("Rate", 3);
        h.gi.playing = true; h.gi.bpm = 140;
        h.block ({ on (48), on (55) });
        for (int s = 0; s < (int) SR; s += 64) { h.gi.ppq = (double) h.t / SR * 140.0 / 60.0; h.block ({}); }
        auto ho = h.ons(); bool grid = true;
        for (auto& x : ho) { const double beat = (double) x.t / SR * 140.0 / 60.0; grid &= std::abs (beat * 2.0 - std::round (beat * 2.0)) < 0.02; }
        CHECK (ho.size() >= 4 && grid, "host sync: 1/8 notes land on the host's eighth-note grid (%d notes)", (int) ho.size());
    }
    std::printf ("[strum]\n");
    {
        Rig r ("strum"); r.set ("Time", 30).set ("Direction", 0);
        r.block ({ on (67), on (60), on (64) }); r.run (8000);
        auto o = r.ons();
        std::printf ("        30 ms up-strum:"); for (auto& x : o) std::printf (" %d@%.1fms", x.note, x.t / SR * 1000.0); std::printf ("\n");
        CHECK (o.size() == 3 && o[0].note == 60 && o[1].note == 64 && o[2].note == 67 && std::abs (o[1].t - 1440) <= 64 && std::abs (o[2].t - 2880) <= 64,
               "low to high, 30 ms apart");
        Rig d ("strum"); d.set ("Time", 20).set ("Direction", 1);
        d.block ({ on (60), on (64), on (67) }); d.run (4000);
        auto od = d.ons();
        CHECK (od.size() == 3 && od[0].note == 67 && od[2].note == 60, "down-strum: high to low");
    }
    std::printf ("[humanize]\n");
    {
        Rig r ("humanize"); r.set ("Timing", 10).set ("Velocity", 0.3f).set ("Seed", 7);
        for (int k = 0; k < 40; ++k) { r.block ({ on (60, 100) }); r.run (2048); r.block ({ off (60) }); r.run (1024); }
        double maxLate = 0; int vmin = 127, vmax = 0; int n = 0;
        int64_t tt = 0; for (auto& x : r.outs) if (x.on) { ++n; vmin = std::min (vmin, x.vel); vmax = std::max (vmax, x.vel); }
        // timing: compare with the input grid (every 3200 samples)
        for (auto& x : r.ons()) { const int64_t base = (x.t / (2048 + 1024 + 128)) * (2048 + 1024 + 128); (void) tt; maxLate = std::max (maxLate, (double) (x.t - base) / SR * 1000.0); }
        std::printf ("        40 notes: velocity %d..%d, latest start %.1f ms after the key\n", vmin, vmax, maxLate);
        CHECK (n == 40 && vmax - vmin > 20 && maxLate <= 11.5, "velocities vary, timing stays within the 10 ms window");
        Rig z ("humanize"); z.set ("Chance", 0.0f);
        for (int k = 0; k < 10; ++k) { z.block ({ on (60) }); z.block ({ off (60) }); }
        CHECK (z.outs.empty(), "Chance 0 plays nothing (and sends no orphan note-offs)");
    }
    std::printf ("[chaining: Chord -> Arpeggiator]\n");
    {
        Rig ch ("chord"); ch.set ("Type", 1).set ("Send To", 1);
        ch.block ({ on (57) });
        std::vector<MidiEv> gen; for (auto& o : ch.outs) gen.push_back ({ 0, (uint8_t) (o.on ? 0x90 : 0x80), (uint8_t) o.note, (uint8_t) o.vel, (uint8_t) o.flags });
        const bool tagged = ! gen.empty() && gen[0].flags == (1 | (1 << 4));
        Rig ar ("arpeggiator"); ar.set ("Chain", 1).set ("Sync", 1).set ("Rate", 5);
        ar.block (gen, true); ar.run ((int) (SR * 0.5f));
        std::vector<int> a; for (auto& x : ar.ons()) a.push_back (x.note);
        CHECK (tagged && a.size() >= 3 && a[0] == 57 && a[1] == 60 && a[2] == 64, "the chord's notes (A minor) feed the arp at chain position 2");
        CHECK (! ar.n->interceptsHostNotes() && ch.n->interceptsHostNotes(), "only chain position 1 takes the host keys away from the voices");
    }
    std::printf ("[pitch follower / tuner]\n");
    {
        Rig r ("pitch_follower");
        r.run ((int) (SR * 0.3f), [] (int64_t t) { return 0.4f * (float) std::sin (2 * M_PI * 220.0 * t / SR); });
        const float pitch = r.ob[0][63], gate = r.ob[2][63];
        std::printf ("        sine 220 Hz -> pitch %.3f (A3 = 57), gate %.0f\n", pitch, gate);
        CHECK (std::abs (pitch - 57.0f) < 0.05f && gate > 0.5f, "tracks a sine within 5 cents");
        Rig v ("pitch_follower");
        { std::mt19937 rng (2); std::normal_distribution<float> nd; double ph = 0; float z1 = 0;
          v.run ((int) (SR * 0.4f), [&] (int64_t t) { ph += 146.83 * (1 + 0.004 * std::sin (2 * M_PI * 5.5 * t / SR)) / SR; ph -= std::floor (ph);
              const float saw = (float) (2 * ph - 1); z1 += 0.2f * (saw - z1); return 0.3f * z1 + 0.01f * nd (rng); }); }
        std::printf ("        filtered saw with vibrato (D3 = 50): pitch %.2f\n", v.ob[0][63]);
        CHECK (std::abs (v.ob[0][63] - 50.0f) < 0.3f, "rich, vibrato source: right note");
        Rig q ("pitch_follower"); q.set ("Quantize", 2).set ("Root", 0).set ("Retune", 0);
        q.run ((int) (SR * 0.3f), [] (int64_t t) { return 0.4f * (float) std::sin (2 * M_PI * 230.0 * t / SR); });
        const float det = 69.0f + 12.0f * std::log2 (230.0f / 440.0f);
        std::printf ("        230 Hz (%.2f st), Quantize C major: pitch %.2f, correction %.2f st\n", det, q.ob[0][63], q.ob[8][63]);
        CHECK (std::abs (q.ob[0][63] - 57.0f) < 0.05f && std::abs (q.ob[8][63] - (57.0f - det)) < 0.08f, "auto-tune: snaps to A3 and reports the correction");
        Rig nz ("pitch_follower");
        { std::mt19937 rng (5); std::normal_distribution<float> nd; nz.run ((int) (SR * 0.3f), [&] (int64_t) { return 0.3f * nd (rng); }); }
        CHECK (nz.ob[2][63] < 0.5f, "noise: gate stays closed");
        Rig tu ("tuner");
        tu.run ((int) (SR * 0.4f), [] (int64_t t) { return 0.4f * (float) std::sin (2 * M_PI * 445.0 * t / SR); });
        const float cents = 1200.0f * std::log2 (445.0f / 440.0f);
        std::printf ("        tuner, 445 Hz: cents out %.3f (= %+.1f ct, true %+.1f ct)\n", tu.ob[4][63], tu.ob[4][63] * 50.0f, cents);
        CHECK (std::abs (tu.ob[4][63] * 50.0f - cents) < 1.0f && std::abs (tu.ob[0][10] - 0.4f * (float) std::sin (2 * M_PI * 445.0 * (tu.t - 64 + 10) / SR)) < 1e-4f,
               "tuner: cents within 1 ct, audio passes through");
    }
    std::printf (fails ? "%d FAILED\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
