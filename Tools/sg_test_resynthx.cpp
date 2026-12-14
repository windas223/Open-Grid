// v16.9: Resynth X - analysis, resynthesis fidelity, time / pitch, noise, transients, formants, images, neural net, save / load
#include "SGEngine.h"
#include "SGResynthX.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <functional>
#include <complex>
#include <chrono>
using namespace sg;
static const float sr = 48000;
static int fails = 0;
#define CHECK(c, ...) do { if (c) { std::printf ("  ok   "); } else { std::printf ("  FAIL "); ++fails; } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)
using Sig = std::vector<float>;

static void setP (Node& n, const std::string& name, float v)
{
    for (int i = 0; i < n.numParams(); ++i) if (n.spec.params[(size_t) i].name == name) { n.setParam (i, v); return; }
    std::printf ("  (no param %s)\n", name.c_str()); ++fails;
}
struct Rig
{
    Engine e; Patch p; int id = -1; int lastNote = -1;
    ResynthXNode* node = nullptr;
    Rig()
    {
        e.prepare (sr, 256);
        id = p.add ("resynth_x", 0, 0)->id;
        const int out = p.add ("audio_out", 200, 0)->id;
        p.connect (id, 0, out, 0);
        node = dynamic_cast<ResynthXNode*> (p.find (id)->node.get());
        node->setParam (ResynthXNode::pSynthesis, 0.0f);   // v29.32: this suite tests the Tracked / Harmonic engines (new modules default to OG Model)
    }
    // play 'note' for 'secs' (gate held), right channel optional
    Sig play (int note, float secs, Sig* right = nullptr, float release = 0.0f)
    {
        e.rebuild (p);
        Sig y; std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        const int blocks = (int) (secs * sr / 256), relBlocks = (int) (release * sr / 256);
        for (int b = 0; b < blocks + relBlocks; ++b)
        {
            MidiEv ev[2]; int ne = 0;
            if (b == 0 && lastNote >= 0) ev[ne++] = { 0, 0x80, (uint8_t) lastNote, 0 };
            if (b == 0) { ev[ne++] = { 0, 0x90, (uint8_t) note, 100 }; lastNote = note; }
            if (b == blocks && relBlocks > 0) { ev[ne++] = { 0, 0x80, (uint8_t) note, 0 }; lastNote = -1; }
            e.process (o, 2, in, 2, in, 2, 256, ne ? ev : nullptr, ne);
            y.insert (y.end(), l.begin(), l.end());
            if (right) right->insert (right->end(), r.begin(), r.end());
        }
        return y;
    }
};
static double rms (const Sig& s, size_t a, size_t b) { double e = 0; b = std::min (b, s.size()); for (size_t i = a; i < b; ++i) e += (double) s[i] * s[i]; return std::sqrt (e / std::max<size_t> (1, b - a)); }
static double db (double x) { return 20 * std::log10 (std::max (x, 1e-12)); }
static bool finite (const Sig& s) { for (float x : s) if (! std::isfinite (x)) return false; return true; }
static std::vector<float> spectrum (const Sig& s, size_t from, int N = 8192)
{
    FFT f (N); std::vector<std::complex<float>> b ((size_t) N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = { (from + (size_t) i < s.size() ? s[from + (size_t) i] : 0.0f) * (0.5f - 0.5f * std::cos (kTwoPi * (float) i / N)), 0.0f };
    f.perform (b.data(), false);
    std::vector<float> m ((size_t) N / 2); for (int k = 0; k < N / 2; ++k) m[(size_t) k] = std::abs (b[(size_t) k]) * 4.0f / N;
    return m;
}
static float levelAt (const std::vector<float>& m, float hz, int N = 8192) { const int k = (int) std::lround (hz / sr * N); float x = 0; for (int j = k - 3; j <= k + 3; ++j) if (j > 0 && j < (int) m.size()) x = std::max (x, m[(size_t) j]); return x; }
static float peakHz (const Sig& s, size_t from) { auto m = spectrum (s, from); int b = 2; for (int k = 2; k < (int) m.size(); ++k) if (m[(size_t) k] > m[(size_t) b]) b = k; return (float) b * sr / 8192.0f; }
static float centroid (const Sig& s, size_t from) { auto m = spectrum (s, from); double a = 0, w = 0; for (size_t k = 1; k < m.size(); ++k) { a += m[k]; w += m[k] * k; } return a > 0 ? (float) (w / a * sr / 8192.0) : 0.0f; }

// test sounds
static Sig harmonicTone (float hz, float secs, float bright = 1.0f, float decay = 0.0f)
{
    Sig s ((size_t) (secs * sr));
    for (size_t i = 0; i < s.size(); ++i)
    {
        double x = 0; const double t = (double) i / sr;
        for (int h = 1; h <= 20 && h * hz < 16000; ++h) x += std::pow ((double) h, -1.0 - (1.0 - bright) * 1.5) * std::sin (kTwoPi * hz * h * t);
        s[i] = (float) (0.3 * x * std::exp (-decay * t));
    }
    return s;
}

int main()
{
    const auto t0 = std::chrono::steady_clock::now();
    std::printf ("Analysis\n");
    {
        auto tone = harmonicTone (220.0f, 1.5f);
        auto m = rx::analyzeAudio (tone, sr, "tone");
        int live = 0; const int f = m->frames / 2;
        for (int k = 0; k < rx::K; ++k) live += m->am[(size_t) f * rx::K + (size_t) k] > 0.0f;
        float h1 = 0; for (int k = 0; k < rx::K; ++k) if (std::abs (m->fr[(size_t) f * rx::K + (size_t) k] - 220.0f) < 3.0f) h1 = m->am[(size_t) f * rx::K + (size_t) k];
        std::printf ("    220 Hz tone: root %.2f (A3 = 57), f0 %.1f Hz, %d partials in a frame, harmonic 1 amplitude %.3f (true 0.300)\n", m->rootPitch, m->f0[(size_t) f], live, h1);
        CHECK (std::abs (m->rootPitch - 57.0f) < 0.15f, "root detected");
        CHECK (live >= 18 && live <= 40, "partials found (20 harmonics)");
        CHECK (std::abs (h1 - 0.3f) < 0.02f, "partial amplitude estimate within 0.5 dB");
    }
    std::printf ("Resynthesis fidelity / pitch / time\n");
    {
        Rig r;
        auto tone = harmonicTone (220.0f, 2.0f);
        r.node->loadAudio (tone, sr, "tone");
        CHECK (r.node->waitReady (60000), "analysis + training finished");
        setP (*r.node, "Speed", 1.0f); setP (*r.node, "Playback", 1);
        auto y = r.play (57, 1.5f);
        auto mi = spectrum (tone, 24000), mo = spectrum (y, 24000);
        double worst = 0;
        for (int h = 1; h <= 8; ++h) worst = std::max (worst, std::abs (db (levelAt (mo, 220.0f * h)) - db (levelAt (mi, 220.0f * h))));
        std::printf ("    harmonics 1-8 within %.2f dB of the original; level %+.2f dB\n", worst, db (rms (y, 24000, 72000)) - db (rms (tone, 24000, 72000)));
        CHECK (finite (y) && worst < 1.5, "harmonic levels reproduced (< 1.5 dB)");
        setP (*r.node, "Formant", 0);            // (with formant preserve the 1/h source's fundamental is shaped like its 2nd harmonic)
        auto y2 = r.play (69, 1.0f);
        setP (*r.node, "Formant", 1);
        const float pk = peakHz (y2, 12000);
        std::printf ("    note A4 -> loudest partial %.1f Hz\n", pk);
        CHECK (std::abs (pk - 440.0f) < 4.0f, "plays at the note's pitch");
        // a decaying tone at half speed: decays half as fast, same pitch
        Rig r2;
        auto dec = harmonicTone (220.0f, 2.0f, 1.0f, 2.0f);
        r2.node->loadAudio (dec, sr, "decay"); r2.node->waitReady (60000);
        setP (*r2.node, "Playback", 0);
        setP (*r2.node, "Speed", 1.0f); auto a1 = r2.play (57, 1.5f);
        setP (*r2.node, "Speed", 0.5f); auto a2 = r2.play (57, 1.5f);
        const double d1 = db (rms (a1, 4800, 9600)) - db (rms (a1, 28800, 33600)), d2 = db (rms (a2, 4800, 9600)) - db (rms (a2, 28800, 33600));
        std::printf ("    decay over 0.5 s: speed 1 %.1f dB, speed 0.5 %.1f dB (pitch %.1f Hz)\n", d1, d2, peakHz (a2, 24000));
        CHECK (std::abs (d2 * 2.0 - d1) < 1.5 && std::abs (peakHz (a2, 24000) - 220.0f) < 3.0f, "time stretch without pitch change");
    }
    std::printf ("1024 partials\n");
    {
        // a dense cluster: 880 sines, 24 Hz apart (80 Hz .. 21 kHz)
        Sig x ((size_t) (sr * 2));
        std::vector<double> fq; for (int k = 0; k < 880; ++k) fq.push_back (80.0 + 24.0 * k);
        for (size_t i = 0; i < x.size(); ++i) { double v = 0; const double t = (double) i / sr; for (size_t k = 0; k < fq.size(); ++k) v += std::sin (kTwoPi * fq[k] * t + k * 1.7); x[i] = (float) (0.0035 * v); }
        auto m = rx::analyzeAudio (x, sr, "cluster");
        int live = 0; const int f = m->frames / 2;
        for (int k = 0; k < rx::K; ++k) live += m->am[(size_t) f * rx::K + (size_t) k] > 0.0f;
        std::printf ("    880-sine cluster: %d partials tracked in one frame (slots: %d)\n", live, rx::K);
        CHECK (rx::K >= 1024 && live > 700, "far more than 160 partials (capacity 1024)");
        Rig r; r.node->loadAudio (x, sr, "cluster"); r.node->waitReady (120000);
        setP (*r.node, "Formant", 0);
        const float root = r.node->modelA()->rootPitch;
        auto y = r.play ((int) std::lround (root), 1.5f);
        std::printf ("    playing: %d oscillators, level %+.2f dB vs the source\n", r.node->activePartials.load(), db (rms (y, 24000, 72000)) - db (rms (x, 24000, 72000)));
        CHECK (r.node->activePartials.load() > 700 && std::abs (db (rms (y, 24000, 72000)) - db (rms (x, 24000, 72000))) < 2.5, "they all play (level within 2.5 dB)");
        // an image 1024 rows tall -> 1024 partials
        const int W = 128, H = 1024; std::vector<float> lum ((size_t) W * H, 0.6f), pan ((size_t) W * H, 0.0f);
        auto im = rx::fromImage (W, H, lum, pan, "tall");
        int liveI = 0; for (int k = 0; k < rx::K; ++k) liveI += im->am[(size_t) 10 * rx::K + (size_t) k] > 0.0f;
        std::printf ("    1024-row image: %d partials per frame\n", liveI);
        CHECK (liveI == 1024, "a 1024-row image uses all 1024 partials");
        // CPU of one voice with ~700 partials
        r.e.rebuild (r.p);
        std::vector<float> l (256), rr (256), z (256, 0.0f); float* o[2] { l.data(), rr.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv ev { 0, 0x90, (uint8_t) std::lround (root), 100 };
        const auto c0 = std::chrono::steady_clock::now();
        for (int b = 0; b < (int) (sr / 256) * 2; ++b) r.e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - c0).count();
        std::printf ("    one voice, %d partials: %.1f %% of one core\n", r.node->activePartials.load(), secs / 2.0 * 100.0);
    }
    std::printf ("Noise\n");
    {
        Sig nz ((size_t) (sr * 2)); uint32_t s = 7; for (auto& x : nz) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; x = 0.1f * ((float) (s >> 8) / 8388608.0f - 1.0f); }
        Rig r; r.node->loadAudio (nz, sr, "noise"); r.node->waitReady (60000);
        setP (*r.node, "Noisiness", 1.0f);      // v30: noise lives in the partials (bandwidth-enhanced), unity = as analysed
        auto y = r.play (60, 1.5f);
        auto mi = spectrum (nz, 24000), mo = spectrum (y, 24000);
        double fl = 0; int cnt = 0;
        for (float hz : { 200.f, 1000.f, 4000.f, 10000.f })
        {
            double a = 0, b = 0; const int c0 = (int) (hz / sr * 8192);
            for (int j = -std::min (40, c0 - 2); j <= 40; ++j) { a += (double) mi[(size_t) (c0 + j)] * mi[(size_t) (c0 + j)]; b += (double) mo[(size_t) (c0 + j)] * mo[(size_t) (c0 + j)]; }
            std::printf ("      %5.0f Hz: in %.1f dB, out %.1f dB\n", hz, 10 * std::log10 (a + 1e-30), 10 * std::log10 (b + 1e-30));
            fl += std::abs (10 * std::log10 ((b + 1e-30) / (a + 1e-30))); ++cnt;
        }
        std::printf ("    white noise: level %+.2f dB, band levels off by %.1f dB on average\n", db (rms (y, 24000, 72000)) - db (rms (nz, 24000, 72000)), fl / cnt);
        CHECK (std::abs (db (rms (y, 24000, 72000)) - db (rms (nz, 24000, 72000))) < 3.0 && fl / cnt < 3.0, "noise level and colour reproduced (3 dB)");
        auto mm = r.node->modelA(); double live = 0;
        // v30 (bandwidth-enhanced model): noise lives in noisy partials; what must not happen is noise becoming pure sines
        double sines = 0;
        for (int f = 0; f < mm->frames; ++f)
            for (int k = 0; k < rx::K; ++k)
            {
                const size_t q = (size_t) f * rx::K + (size_t) k;
                if (mm->am[q] <= 0.0f) continue;
                live += 1.0;
                if (mm->bw.size() == mm->am.size() && mm->bw[q] < 0.5f) sines += 1.0;
            }
        std::printf ("    white noise: %.1f bandwidth-enhanced partials per frame, %.1f of them sine-like (bw < 0.5)\n", live / mm->frames, sines / mm->frames);
        CHECK (sines / mm->frames < 12.0, "noise does not turn into sines (it is carried by noisy partials)");
    }
    std::printf ("Transients\n");
    {
        Sig x = harmonicTone (330.0f, 2.0f, 0.5f);
        for (int c = 24000; c < (int) x.size(); c += 24000) for (int i = 0; i < 200; ++i) x[(size_t) (c + i)] += 0.8f * std::exp (-i / 30.0f) * ((i * 7919) % 13 < 6 ? 1.f : -1.f);
        Rig r; r.node->loadAudio (x, sr, "clicks"); r.node->waitReady (60000);
        auto m = r.node->modelA();
        std::printf ("    onsets found: %d (clicks at 0.5, 1.0, 1.5 s)\n", (int) m->onsetFrame.size());
        CHECK (m->onsetFrame.size() >= 3 && m->onsetFrame.size() <= 5, "onsets detected");
        setP (*r.node, "Playback", 0);
        setP (*r.node, "Transients", 1); auto withT = r.play (64, 1.2f);
        setP (*r.node, "Transients", 0); auto noT = r.play (64, 1.2f);
        // high-frequency burst energy right after the first click
        auto hf = [] (const Sig& s, size_t a) { double e = 0; for (size_t i = a + 1; i < a + 1200 && i < s.size(); ++i) { const double d = s[i] - s[i - 1]; e += d * d; } return e; };
        // the played note is the root (+7 st away from it is fine: transients are not repitched), compare with the source
        auto hfw = [&] (const Sig& s) { double e = 0; for (size_t a = 24000 - 768; a < 24000 + 1200; a += 64) e = std::max (e, hf (s, a)); return e; };
        std::printf ("    click energy around 0.5 s: original %.3f, with transients %.3f, without %.3f\n", hfw (x), hfw (withT), hfw (noT));
        // v31: analysis-by-synthesis + the air bank's short-window timing let the partials carry most of a click on their own,
        // so the transient layer only has to add the rest (it no longer needs to double the burst)
        CHECK (hfw (withT) > hfw (x) * 0.6 && hfw (withT) >= hfw (noT) && hfw (noT) > hfw (x) * 0.3, "attacks are sharp (transient layer on), and the partials alone carry the click");
    }
    std::printf ("Formants\n");
    {
        Sig buzz ((size_t) (sr * 2)); float ph = 0, y1 = 0, y2 = 0;
        const float fc = 1500, q = 6, w0 = kTwoPi * fc / sr, al = std::sin (w0) / (2 * q);
        for (size_t i = 0; i < buzz.size(); ++i) { ph += 150.0f / sr; ph -= std::floor (ph); const float x = 2 * ph - 1; const float y = (al * x + 2 * std::cos (w0) * y1 - (1 - al) * y2) / (1 + al); y2 = y1; y1 = y; buzz[i] = 0.3f * y; }
        Rig r; r.node->loadAudio (buzz, sr, "buzz"); r.node->waitReady (60000);
        const float root = r.node->modelA()->rootPitch;
        setP (*r.node, "Formant", 1); auto keep = r.play ((int) std::lround (root) + 7, 1.0f);
        setP (*r.node, "Formant", 0); auto move = r.play ((int) std::lround (root) + 7, 1.0f);
        auto band = [] (const Sig& s, float lo, float hi) { auto m = spectrum (s, 12000); double e = 0; for (int k = (int) (lo / sr * 8192); k <= (int) (hi / sr * 8192); ++k) e += m[(size_t) k] * m[(size_t) k]; return 10 * std::log10 (e + 1e-20); };
        const double k1 = band (keep, 1300, 1700) - band (keep, 2050, 2450), m1 = band (move, 1300, 1700) - band (move, 2050, 2450);
        std::printf ("    +7 st, energy 1.5 kHz vs 2.25 kHz: preserve %+.1f dB, follow pitch %+.1f dB\n", k1, m1);
        CHECK (k1 > m1 + 6.0, "Formant preserve keeps the resonance in place");
    }
    std::printf ("Images\n");
    {
        // a rising line (bottom-left to top-right) - the left half red, the right half green
        const int W = 256, H = 128;
        std::vector<float> lum ((size_t) W * H, 0.0f), pan ((size_t) W * H, 0.0f);
        for (int x = 0; x < W; ++x)
        {
            const int y = H - 1 - (x * (H / 2)) / W - H / 4;
            for (int d = -1; d <= 1; ++d) { lum[(size_t) (y + d) * W + x] = 1.0f; pan[(size_t) (y + d) * W + x] = x < W / 2 ? -1.0f : 1.0f; }
        }
        Rig r; r.node->loadImage (W, H, lum, pan, "line"); r.node->waitReady (60000);
        auto m = r.node->modelA();
        setP (*r.node, "Playback", 0); setP (*r.node, "Stereo", 0.0f);
        Sig right;
        auto y = r.play (60, m->duration, &right);
        const float fA = peakHz (y, (size_t) (0.15f * y.size())), fB = peakHz (right, (size_t) (0.75f * right.size()));
        const double lr1 = db (rms (y, (size_t) (0.1 * y.size()), (size_t) (0.4 * y.size()))) - db (rms (right, (size_t) (0.1 * y.size()), (size_t) (0.4 * y.size())));
        const double lr2 = db (rms (y, (size_t) (0.6 * y.size()), (size_t) (0.9 * y.size()))) - db (rms (right, (size_t) (0.6 * y.size()), (size_t) (0.9 * y.size())));
        std::printf ("    image %dx%d -> %d frames, %.1f s; pitch early %.0f Hz -> late %.0f Hz; L-R red half %+.1f dB, green half %+.1f dB\n",
                     m->imgW, m->imgH, m->frames, m->duration, fA, fB, lr1, lr2);
        CHECK (finite (y) && fB > fA * 2.0f, "a rising line rises in pitch");
        CHECK (lr1 > 10.0 && lr2 < -10.0, "red = left, green = right");
    }
    std::printf ("Neural net\n");
    {
        // A: bright tone getting darker (timbre changes over time), B: a dark, hollow tone
        Sig bright = harmonicTone (220.0f, 2.0f, 1.0f), dark = harmonicTone (220.0f, 2.0f, 0.0f), a (bright.size());
        for (size_t i = 0; i < a.size(); ++i) { const float t = (float) i / (float) a.size(); a[i] = bright[i] * (1.0f - t) + dark[i] * t; }
        Sig darkB = harmonicTone (165.0f, 2.0f, 0.0f);
        Rig r; r.node->loadAudio (a, sr, "A");
        r.node->waitReady (60000);
        r.node->loadAudioB (darkB, sr, "B");
        CHECK (r.node->waitReady (60000), "trained on A + B");
        auto net = r.node->net();
        std::printf ("    net: %d weights, %d steps, reconstruction error %.4f (normalised MSE), latent spread %.2f %.2f %.2f %.2f\n",
                     rx::Net::kParams, net ? net->steps : 0, net ? net->loss : -1.0f, net ? net->zStd[0] : 0, net ? net->zStd[1] : 0, net ? net->zStd[2] : 0, net ? net->zStd[3] : 0);
        CHECK (net && net->trained && net->loss < 0.15f, "the autoencoder learned the timbres (error < 0.15)");
        setP (*r.node, "Playback", 3); setP (*r.node, "Position", 0.1f); setP (*r.node, "Neural", 1.0f);
        setP (*r.node, "Latent X", -1); auto xl = r.play (57, 0.8f);
        setP (*r.node, "Latent X", 1);  auto xr = r.play (57, 0.8f);
        setP (*r.node, "Latent X", 0);
        std::printf ("    Latent X -1 / +1: brightness (centroid) %.0f Hz / %.0f Hz\n", centroid (xl, 24000), centroid (xr, 24000));
        CHECK (centroid (xr, 24000) > centroid (xl, 24000) * 1.15f, "Latent X moves the timbre (brighter to the right)");
        setP (*r.node, "Morph A/B", 0); auto m0 = r.play (57, 0.8f);
        setP (*r.node, "Morph A/B", 1); auto m1 = r.play (57, 0.8f);
        setP (*r.node, "Neural", 0.0f); auto c1 = r.play (57, 0.8f);
        std::printf ("    morph A->B (bright -> dark): centroid %.0f Hz -> neural %.0f Hz, classic %.0f Hz\n", centroid (m0, 24000), centroid (m1, 24000), centroid (c1, 24000));
        CHECK (centroid (m1, 24000) < centroid (m0, 24000) * 0.8f && centroid (c1, 24000) < centroid (m0, 24000) * 0.8f, "Morph A/B moves towards B (neural and classic)");
        setP (*r.node, "Neural", 1.0f); setP (*r.node, "Morph A/B", 0); setP (*r.node, "Drift", 1.0f);
        auto dr = r.play (57, 2.0f);
        CHECK (finite (dr) && rms (dr, 0, dr.size()) > 0.01, "drift plays");
        setP (*r.node, "Drift", 0.0f);
        // Neural on with nothing moved = exactly the analysed sound
        setP (*r.node, "Morph A/B", 0); setP (*r.node, "Latent X", 0); setP (*r.node, "Latent Y", 0);
        setP (*r.node, "Neural", 1.0f); auto n1 = r.play (57, 0.8f);
        setP (*r.node, "Neural", 0.0f); auto n0 = r.play (57, 0.8f);
        { auto a1 = spectrum (n1, 24000), a0 = spectrum (n0, 24000); double d = 0; for (int h = 1; h <= 10; ++h) d = std::max (d, std::abs (db (levelAt (a1, 220.0f * h)) - db (levelAt (a0, 220.0f * h))));
          std::printf ("    Neural 1 vs 0 at rest: harmonics differ by %.3f dB\n", d); CHECK (d < 0.3, "the net is transparent until something moves"); }
        setP (*r.node, "Neural", 1.0f);
        // save / load: the net comes back without retraining and sounds the same
        ExtraData d; r.node->saveExtra (d);
        Rig r2; r2.node->loadExtra (d);
        CHECK (r2.node->waitReady (60000), "reloaded");
        auto n2 = r2.node->net();
        CHECK (n2 && n2->trained && std::abs (n2->loss - net->loss) < 1e-6f, "the trained net is restored from the patch (no retraining)");
        for (int i = 0; i < r.node->numParams(); ++i) r2.node->setParam (i, r.node->p (i));
        auto s1 = r.play (57, 0.8f), s2 = r2.play (57, 0.8f);
        // partial phases and the noise are random per note: compare the spectra (harmonic levels)
        auto sp1 = spectrum (s1, 24000), sp2 = spectrum (s2, 24000);
        double diff = 0; for (int h = 1; h <= 10; ++h) diff = std::max (diff, std::abs (db (levelAt (sp1, 220.0f * h)) - db (levelAt (sp2, 220.0f * h))));
        std::printf ("    reloaded patch: harmonics 1-10 differ by at most %.3f dB\n", diff);
        CHECK (diff < 0.5, "same sound after reload");
    }
    std::printf ("Neural net on every aspect\n");
    {
        // A: a tone that bends up a fifth while it gets noisier; the net must learn pitch and noise along with the timbre
        Sig a ((size_t) (sr * 3)); double ph = 0; uint32_t rs = 3;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const double t = (double) i / a.size();
            ph += 196.0 * std::pow (1.5, t) / sr; ph -= std::floor (ph);
            double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin (kTwoPi * ph * h) / h;
            rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
            a[i] = (float) (0.25 * v * (1.0 - 0.6 * t) + 0.15 * t * ((double) (rs >> 8) / 8388608.0 - 1.0));
        }
        Rig r; r.node->loadAudio (a, sr, "bend"); r.node->waitReady (120000);
        setP (*r.node, "Playback", 3); setP (*r.node, "Position", 0.15f); setP (*r.node, "Formant", 0); setP (*r.node, "Neural", 1);
        const int root = (int) std::lround (r.node->modelA()->rootPitch);
        auto pitchOf = [&] (const Sig& y) { return peakHz (y, 24000); };
        auto noiseOf = [&] (const Sig& y) { auto m = spectrum (y, 24000); double e = 0; for (int k = (int) (9000.0 / sr * 8192); k < (int) (15000.0 / sr * 8192); ++k) e += m[(size_t) k] * m[(size_t) k]; return 10 * std::log10 (e + 1e-20); };
        double bestP = 0, bestN = 0;
        for (const char* ax : { "Latent X", "Latent Y" })
        {
            setP (*r.node, "Latent X", 0); setP (*r.node, "Latent Y", 0);
            setP (*r.node, ax, -1); auto lo = r.play (root, 0.8f);
            setP (*r.node, ax, 1);  auto hi = r.play (root, 0.8f);
            const double dp = std::abs (12.0 * std::log2 (pitchOf (hi) / pitchOf (lo))), dn = std::abs (noiseOf (hi) - noiseOf (lo));
            std::printf ("    %s -1 / +1: pitch %.0f / %.0f Hz (%.1f st), noise 9-15 kHz %.1f / %.1f dB\n", ax, pitchOf (lo), pitchOf (hi), dp, noiseOf (lo), noiseOf (hi));
            bestP = std::max (bestP, dp); bestN = std::max (bestN, dn);
        }
        setP (*r.node, "Latent X", 0); setP (*r.node, "Latent Y", 0);
        CHECK (bestP > 1.0, "the latent axes move the pitch (learned from the bend)");
        CHECK (bestN > 3.0, "the latent axes move the noise (learned from the breath)");
    }
    std::printf ("Playback modes, CPU\n");
    {
        Rig r; r.node->loadAudio (harmonicTone (110.0f, 1.0f, 0.7f, 1.0f), sr, "t"); r.node->waitReady (60000);
        for (int mode = 0; mode < 4; ++mode)
        {
            setP (*r.node, "Playback", (float) mode); setP (*r.node, "Speed", mode == 2 ? 2.5f : 1.0f);
            auto y = r.play (45, 2.0f, nullptr, 0.3f);
            const double tail = rms (y, (size_t) (1.6 * sr), (size_t) (1.9 * sr));
            std::printf ("    mode %d: finite %d, level at 1.6-1.9 s %.1f dB\n", mode, finite (y) ? 1 : 0, db (tail));
            if (! finite (y)) ++fails;
            if (mode == 0) CHECK (tail < 1e-4, "one-shot stops at the end");
            if (mode == 1 || mode == 2) CHECK (tail > 1e-3, "loop / ping-pong keep playing");
        }
        // CPU: 8 voices, all partials, unison 2
        setP (*r.node, "Playback", 1); setP (*r.node, "Unison", 2);
        r.e.rebuild (r.p);
        std::vector<float> l (256), rr (256), z (256, 0.0f); float* o[2] { l.data(), rr.data() }; const float* in[2] { z.data(), z.data() };
        MidiEv ev[8]; for (int k = 0; k < 8; ++k) ev[k] = { 0, 0x90, (uint8_t) (40 + k * 5), 100 };
        const auto c0 = std::chrono::steady_clock::now();
        for (int b = 0; b < (int) (sr / 256) * 2; ++b) r.e.process (o, 2, in, 2, in, 2, 256, b == 0 ? ev : nullptr, b == 0 ? 8 : 0);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - c0).count();
        std::printf ("    8 voices x unison 2: %.1f %% of one core (2 s rendered in %.3f s)\n", secs / 2.0 * 100.0, secs);
    }
    {
        auto original = std::make_unique<Rig>();
        auto& r = *original;
        Sig l (24000), right (24000);
        for (size_t i = 0; i < l.size(); ++i)
        {
            l[i] = 0.3f * std::sin (kTwoPi * 375.f * i / sr);
            right[i] = -l[i];
        }
        r.node->loadAudio (l, sr, "anti", right);
        CHECK (r.node->waitReady (60000), "stereo A analysed");
        r.node->loadAudioB (right, sr, "anti B", l);
        CHECK (r.node->waitReady (60000), "stereo B analysed");
        ExtraData data; r.node->saveExtra (data);
        auto clone = std::make_unique<Rig>();
        auto& restored = *clone;
        restored.node->loadExtra (data);
        CHECK (restored.node->waitReady (60000), "stereo patch reload");
        auto a = restored.node->modelA(), b = restored.node->modelB();
        CHECK (a && b && a->left == l && a->right == right && b->left == right && b->right == l,
               "both stereo slots round-trip exactly");
        if (a)
        {
            for (int mode = 0; mode < 3; ++mode)
            {
                auto& node = *restored.node;
                node.setParam (ResynthXNode::pSynthesis, (float) mode);
                node.setParam (ResynthXNode::pNoise, 0);
                node.setParam (ResynthXNode::pTrans, 0);
                node.setParam (ResynthXNode::pStereo, 0);
                Sig y;
                const auto x = restored.play ((int) std::lround (a->rootPitch), 0.38f, &y);
                double e = 0, sum = 0;
                for (size_t i = x.size() / 2; i < x.size(); ++i)
                {
                    e += x[i] * x[i] + y[i] * y[i];
                    sum += (x[i] + y[i]) * (x[i] + y[i]);
                }
                std::printf ("mode %d energy %.6f cancellation %.6f\n", mode, e, sum / (e + 1e-12));
                CHECK (e > 0.01 && sum < 0.01 * e, "opposite polarity survives synthesis");
            }
        }
    }
    std::printf ("total test time %.1f s\n", std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count());
    std::printf (fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails;
}
