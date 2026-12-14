// v29.30 OG Model: cache, freeze, re-pitch with formants, and the modules that play it (Resynth Mode = OG Model,
// Spectra X Synthesis = OG Model)
#include "SGEngine.h"
#include "SGNodesExt.h"
#include "SGResynthX.h"
#include <cstdio>
#include <cmath>
#include <complex>
#include <vector>
#include <thread>
#include <chrono>
#include <functional>
using namespace sg;
static int fails = 0;
static void check (bool ok, const char* w) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", w); fails += ! ok; }
static const float SR = 48000;
static double f0At (const std::vector<float>& y, double t0)
{
    const int N = 16384; std::vector<std::complex<float>> b (N);
    for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) (t0 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
    FFT::get (N).perform (b.data(), false);
    // the spacing of the two strongest partials (adjacent harmonics around the formant)
    int k1 = 10; for (int k = 10; k < N / 2 - 1; ++k) if (std::abs (b[(size_t) k]) > std::abs (b[(size_t) k1])) k1 = k;
    int k2 = 10; for (int k = 10; k < N / 2 - 1; ++k) if (std::abs (k - k1) * SR / N > 60 && std::abs (b[(size_t) k]) > std::abs (b[(size_t) k2])) k2 = k;
    return std::abs (k1 - k2) * SR / N;
}
static double rms (const std::vector<float>& y, double a, double b) { double s = 0; for (size_t i = (size_t) (a * SR); i < (size_t) (b * SR); ++i) s += y[i] * y[i]; return std::sqrt (s / ((b - a) * SR)); }
template <class Setup> static std::vector<float> run (const char* type, int note, double secs, Setup&& setup, std::vector<float>* right = nullptr)
{
    Engine e (1); e.prepare (SR, 256); Patch p;
    auto* n = p.add (type, 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
    setup (n->node.get()); e.rebuild (p);
    std::vector<float> L (256), R (256), Z (256, 0.0f), y; float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() };
    for (int b = 0; b < (int) (secs * SR / 256); ++b)
    { MidiEv on { 0, 0x90, (uint8_t) note, 100 }; const MidiEv* ev = b == 0 ? &on : nullptr; e.process (oo, 2, in, 2, in, 2, 256, ev, ev ? 1 : 0); y.insert (y.end(), L.begin(), L.end()); if (right) right->insert (right->end(), R.begin(), R.end()); n->node->collectGarbage(); }
    return y;
}
int main()
{
    // a 220 Hz vowel-like tone (fixed formant at 800 Hz) - 2 s
    std::vector<float> x ((size_t) (2.0 * SR));
    for (size_t i = 0; i < x.size(); ++i) { double v = 0; for (int k = 1; k < 40; ++k) { const double f = 220.0 * k; v += std::sin (6.283185307 * f * i / SR) * std::exp (-std::pow ((f - 800) / 300.0, 2)) ; } x[i] = (float) (0.3 * v); }
    auto t0 = std::chrono::steady_clock::now();
    auto m1 = ogmodel::get (x.data(), x.data(), (int) x.size(), SR);
    const double ta = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    t0 = std::chrono::steady_clock::now();
    auto m2 = ogmodel::get (x.data(), x.data(), (int) x.size(), SR);
    const double tb = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    std::printf ("analysis %.3f s, cached %.6f s\n", ta, tb);
    check (m1.get() == m2.get() && tb < 0.05 * ta, "second load of the same audio comes from the cache");
    // freeze + formants: +12 st keeps the 800 Hz formant (the loudest partial stays near 800, not 1600)
    auto play = [&] (float rho, float formant, double adv)
    {
        ogmodel::Player p; p.start (*m1, 0.5 * SR, 3); ogmodel::Settings st; st.rho = rho; st.formant = formant; st.transients = 0;
        std::vector<float> y; float l[64], r[64];
        for (int i = 0; i < (int) (1.0 * SR) / 64; ++i) { p.render (*m1, st, l, r, 64, adv, SR); y.insert (y.end(), l, l + 64); }
        return y;
    };
    auto peakHz = [&] (const std::vector<float>& y) { const int N = 16384; std::vector<std::complex<float>> b (N);
        for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) (0.3 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
        FFT::get (N).perform (b.data(), false); int pk = 10; for (int k = 10; k < N / 2; ++k) if (std::abs (b[(size_t) k]) > std::abs (b[(size_t) pk])) pk = k; return pk * SR / N; };
    const double pf = peakHz (play (2.0f, 1.0f, 1.0)), pn = peakHz (play (2.0f, 0.0f, 1.0));
    std::printf ("+12 st: loudest partial with formants kept %.0f Hz, without %.0f Hz\n", pf, pn);
    check (std::abs (pf - 880) < 60 && std::abs (pn - 1760) < 60, "formant keeping holds the 800 Hz resonance in place");
    auto fz = play (1.0f, 1.0f, 0.0);
    double mn = 1e9, mx = 0; for (double t = 0.1; t < 0.9; t += 0.1) { const double r = rms (fz, t, t + 0.1); mn = std::min (mn, r); mx = std::max (mx, r); }
    std::printf ("freeze: level range %.2f dB\n", 20 * std::log10 (mx / mn));
    check (20 * std::log10 (mx / mn) < 1.5, "freeze holds a steady sound");
    for (int mode = 0; mode < 3; ++mode)
    {
        std::vector<float> left (24000), right (24000), rendered;
        for (int i = 0; i < 24000; ++i)
        {
            left[i] = 0.3f * std::sin (kTwoPi * 375 * i / SR);
            right[i] = -left[i];
        }
        auto y = run ("resynth", 66, 0.35, [&] (Node* nd)
        {
            auto* r = dynamic_cast<ResynthNode*> (nd);
            r->loadAudio (left, SR, "stereo", right);
            r->setParam (ResynthNode::pMode, (float) mode);
            r->setParam (ResynthNode::pNoise, 0);
            r->setParam (ResynthNode::pStereo, 0);
        }, &rendered);
        double energy = 0, sum = 0;
        for (size_t i = y.size() / 2; i < y.size(); ++i)
        {
            energy += y[i] * y[i] + rendered[i] * rendered[i];
            sum += (y[i] + rendered[i]) * (y[i] + rendered[i]);
        }
        std::printf ("Resynth %d energy %.6f summed ratio %.8f\n", mode, energy, sum / (energy + 1e-20));
        check (energy > 0.01 && sum < 0.01 * energy, "Resynth preserves opposite polarity");
    }
    // Resynth, Mode = OG Model: plays, re-pitched by the key
    for (int note : { 57, 69 })
    {
        auto y = run ("resynth", note, 1.5, [&] (Node* nd) { auto* r = dynamic_cast<ResynthNode*> (nd); r->loadAudio (x, SR, "tone");
            for (int k = 0; k < 4000 && r->uiData() == nullptr; ++k) { r->collectGarbage(); std::this_thread::sleep_for (std::chrono::milliseconds (5)); }
            r->setParam (ResynthNode::pMode, 2); r->setParam (ResynthNode::pRoot, 58); r->setParam (ResynthNode::pPlay, 1); });
        std::printf ("Resynth OG, note %d: level %.3f, fundamental %.1f Hz\n", note, rms (y, 0.5, 1.2), f0At (y, 0.6));
        check (rms (y, 0.5, 1.2) > 0.02 && std::abs (f0At (y, 0.6) - (note == 57 ? 220.0 : 440.0)) < 6.0, "Resynth OG Model plays at the key's pitch");
    }
    // Spectra X, Synthesis = OG Model
    {
        auto y = run ("resynth_x", 64, 1.5, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->loadAudio (x, SR, "tone"); r->waitReady (120000);
            r->setParam (ResynthXNode::pSynthesis, 2); r->setParam (ResynthXNode::pRoot, 57); r->setParam (ResynthXNode::pNeural, 0); r->setParam (ResynthXNode::pPlay, 1); });
        std::printf ("Spectra X OG, +7 st: level %.3f, fundamental %.1f Hz\n", rms (y, 0.5, 1.2), f0At (y, 0.6));
        check (rms (y, 0.5, 1.2) > 0.02 && std::abs (f0At (y, 0.6) - 329.6) < 8.0, "Spectra X OG Model plays at the key's pitch");
    }
    // automatic setup on drop + Hold macro: a decaying pluck is set to OG Model + Hold and sustains while held
    {
        std::vector<float> pl ((size_t) (1.5 * SR));
        for (size_t i = 0; i < pl.size(); ++i) { const double t = i / (double) SR; double v = 0; for (int k = 1; k <= 10; ++k) v += std::sin (6.283185307 * 220 * k * t) / k * std::exp (-t * 3.0); pl[i] = (float) (0.4 * v); }
        float syn = -1, hold = -1;
        auto y = run ("resynth_x", 57, 4.0, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->autoSetup.store (true); r->loadAudio (pl, SR, "pluck"); r->waitReady (120000);
            syn = r->p (ResynthXNode::pSynthesis); hold = r->p (ResynthXNode::pHoldMode); r->setParam (ResynthXNode::pRoot, 58); r->setParam (ResynthXNode::pNeural, 0); });
        std::printf ("drop: Synthesis %.0f (2 = OG Model), Hold %.0f (1 = Hold); level 0.3 s %.3f, 3.5 s %.3f (source at 3.5 s would be %.4f)\n", syn, hold, rms (y, 0.25, 0.35), rms (y, 3.4, 3.6), 0.4 * std::exp (-3.0 * 3.5) * 0.9);
        check (syn == 2 && hold == 1, "a dropped one-shot is set up automatically (OG Model + Hold)");
        check (rms (y, 3.4, 3.6) > 0.25 * rms (y, 0.25, 0.35), "Hold sustains the one-shot while the key is down");
        auto yn = run ("resynth_x", 57, 1.0, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->autoSetup.store (true); r->loadAudio (pl, SR, "pluck"); r->waitReady (120000);
            r->setParam (ResynthXNode::pRoot, 58); r->setParam (ResynthXNode::pNeural, 0); r->setParam (ResynthXNode::pToneNoise, 1.0f); });
        std::printf ("Tone/Noise +1 (noise only): level %.4f against %.3f\n", rms (yn, 0.25, 0.35), rms (y, 0.25, 0.35));
        check (rms (yn, 0.25, 0.35) < 0.2 * rms (y, 0.25, 0.35), "Tone/Noise +1 removes the partials");
    }
    // painting: erase the band around 880 Hz over the whole sample -> that partial disappears, the rest stays
    {
        ogmodel::PaintMap pm; const int b = ogmodel::bandOf (*m1, 880.0f);
        pm.stroke (0.5f, (b + 0.5f) / ogmodel::kBands, 0.6f, 1.2f / ogmodel::kBands, 0, true);
        auto band = [&] (const std::vector<float>& y, double hz) { const int N = 16384; std::vector<std::complex<float>> bb (N);
            for (int i = 0; i < N; ++i) bb[(size_t) i] = { y[(size_t) (0.3 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
            FFT::get (N).perform (bb.data(), false); const int k = (int) std::lround (hz * N / SR); float mx = 0; for (int d = -3; d <= 3; ++d) mx = std::max (mx, std::abs (bb[(size_t) (k + d)])); return 20 * std::log10 (mx + 1e-9); };
        auto rend = [&] (const ogmodel::PaintMap* pp) { ogmodel::Player p; p.start (*m1, 0.5 * SR, 3); ogmodel::Settings st; st.transients = 0; st.paint = pp;
            std::vector<float> y; float l[64], r[64]; for (int i = 0; i < (int) (1.0 * SR) / 64; ++i) { p.render (*m1, st, l, r, 64, 1.0, SR); y.insert (y.end(), l, l + 64); } return y; };
        const auto a = rend (nullptr), e = rend (&pm);
        std::printf ("paint erase at 880 Hz: 880 Hz %.1f -> %.1f dB, 660 Hz %.1f -> %.1f dB\n", band (a, 880), band (e, 880), band (a, 660), band (e, 660));
        check (band (e, 880) < band (a, 880) - 40 && std::abs (band (e, 660) - band (a, 660)) < 3, "painting erases exactly the painted region");
    }
    // v29.31 multi-zone: a phrase of three notes (A3, E4, A4, 0.5 s each); key E4 starts in the E4 zone at its own pitch
    {
        std::vector<float> ph ((size_t) (1.5 * SR)); const double fs[3] = { 220.0, 329.63, 440.0 };
        for (size_t i = 0; i < ph.size(); ++i) { const int z = std::min (2, (int) (i / (0.5 * SR))); const double t = i / (double) SR - 0.5 * z; double v = 0;
            for (int k = 1; k <= 8; ++k) v += std::sin (6.283185307 * fs[z] * k * t) / k; ph[i] = (float) (0.3 * v * std::min (1.0, t * 200) * std::exp (-t * 1.5)); }
        auto zm = ogmodel::get (ph.data(), ph.data(), (int) ph.size(), SR);
        std::printf ("zones found: %zu (", zm->zones.size()); for (auto& z : zm->zones) std::printf (" %.1f @ %.2f s", z.midi, z.start / SR); std::printf (" )\n");
        check (zm->zones.size() == 3 && std::abs (zm->zones[1].midi - 64.0f) < 0.3f, "a played phrase is split into its notes");
        for (int key : { 64, 66 })
        {
            auto y = run ("resynth_x", key, 0.6, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->loadAudio (ph, SR, "phrase"); r->waitReady (120000);
                r->setParam (ResynthXNode::pSynthesis, 2); r->setParam (ResynthXNode::pZones, 1); r->setParam (ResynthXNode::pNeural, 0); });
            const double expect = 329.63 * std::exp2 ((key - 64) / 12.0);
            std::printf ("Zones on, key %d: fundamental %.1f Hz (expected %.1f)\n", key, f0At (y, 0.1), expect);
            check (std::abs (f0At (y, 0.1) - expect) < 0.03 * expect, "the key plays the nearest zone, pitched from that zone's note");
        }
    }
    // v29.31 unison on the OG engine: 3 voices with Stereo spread make left and right differ
    {
        auto y2 = [&] (int uni) { Engine e (1); e.prepare (SR, 256); Patch p; auto* n = p.add ("resynth_x", 0, 0); const int o = p.add ("audio_out", 200, 0)->id; p.connect (n->id, 0, o, 0);
            auto* r = dynamic_cast<ResynthXNode*> (n->node.get()); r->loadAudio (x, SR, "tone"); r->waitReady (120000);
            r->setParam (ResynthXNode::pSynthesis, 2); r->setParam (ResynthXNode::pNeural, 0); r->setParam (ResynthXNode::pPlay, 1);
            r->setParam (ResynthXNode::pUnison, (float) uni); r->setParam (ResynthXNode::pDetune, 0.6f); r->setParam (ResynthXNode::pStereo, 1.0f); e.rebuild (p);
            std::vector<float> L (256), R (256), Z (256, 0.0f); float* oo[2] { L.data(), R.data() }; const float* in[2] { Z.data(), Z.data() }; double sd = 0, ss = 0;
            for (int b = 0; b < (int) (1.0 * SR / 256); ++b) { MidiEv on { 0, 0x90, 57, 100 }; const MidiEv* ev = b == 0 ? &on : nullptr; e.process (oo, 2, in, 2, in, 2, 256, ev, ev ? 1 : 0);
                if (b > 40) for (int i = 0; i < 256; ++i) { sd += (L[i] - R[i]) * (L[i] - R[i]); ss += (L[i] + R[i]) * (L[i] + R[i]); } }
            return std::sqrt (sd / (ss + 1e-20)); };
        const double w1 = y2 (1), w3 = y2 (3);
        std::printf ("unison side/mid: 1 voice %.3f, 3 voices %.3f\n", w1, w3);
        check (w1 < 0.01 && w3 > 0.2, "Unison + Stereo widen the OG Model sound");
    }
    // v29.31 neural latent and A/B morph act on the OG Model engine (per-band timbre gains)
    {
        std::vector<float> bsig ((size_t) (2.0 * SR));   // B: a dark tone (fundamental-heavy)
        for (size_t i = 0; i < bsig.size(); ++i) { double v = 0; for (int k = 1; k < 6; ++k) v += std::sin (6.283185307 * 220.0 * k * i / SR) / (k * k * k); bsig[i] = (float) (0.4 * v); }
        auto cen = [&] (float latX, float morph, bool withB) {
            auto y = run ("resynth_x", 57, 1.0, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->loadAudio (x, SR, "tone"); r->waitReady (300000); if (withB) { r->loadAudioB (bsig, SR, "dark"); r->waitReady (300000); }
                r->setParam (ResynthXNode::pSynthesis, 2); r->setParam (ResynthXNode::pRoot, 58); r->setParam (ResynthXNode::pPlay, 1); r->setParam (ResynthXNode::pNeural, 1);
                r->setParam (ResynthXNode::pLatX, latX); r->setParam (ResynthXNode::pMorph, morph); });
            const int N = 16384; std::vector<std::complex<float>> b (N);
            for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) (0.4 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
            FFT::get (N).perform (b.data(), false); double a = 0, w = 0; for (int k = 1; k < N / 2; ++k) { const double m = std::norm (b[(size_t) k]); a += m * k * SR / N; w += m; } return a / (w + 1e-20); };
        const double c0 = cen (0, 0, false), cL = cen (1, 0, false), cLm = cen (-1, 0, false);
        std::printf ("OG + neural: centroid Latent X -1 %.0f Hz, 0 %.0f Hz, +1 %.0f Hz\n", cLm, c0, cL);
        check (std::abs (cL - cLm) > 0.05 * c0, "Latent X changes the OG Model timbre");
        const double m0 = cen (0, 0, true), m1 = cen (0, 1, true);
        std::printf ("OG + morph to a dark B: centroid %.0f -> %.0f Hz\n", m0, m1);
        check (m1 < 0.85 * m0, "Morph A/B moves the OG Model timbre towards B");
    }
    // v29.32 LUT, Field, Blur and Harmonic Lock on the OG Model engine
    {
        std::vector<float> st ((size_t) (2.0 * SR));   // stretched (piano-like) partials, B = 0.0008
        for (size_t i = 0; i < st.size(); ++i) { double v = 0; for (int k = 1; k <= 12; ++k) v += std::sin (6.283185307 * 220.0 * k * std::sqrt (1 + 0.0008 * k * k) * i / SR) / k; st[i] = (float) (0.3 * v); }
        auto go = [&] (const std::vector<float>& src, std::function<void (ResynthXNode*)> set) {
            return run ("resynth_x", 57, 1.2, [&] (Node* nd) { auto* r = dynamic_cast<ResynthXNode*> (nd); r->loadAudio (src, SR, "s"); r->waitReady (120000);
                r->setParam (ResynthXNode::pSynthesis, 2); r->setParam (ResynthXNode::pRoot, 57); r->setParam (ResynthXNode::pNeural, 0); r->setParam (ResynthXNode::pPlay, 1); set (r); }); };
        auto peakNear = [&] (const std::vector<float>& y, double hz) { const int N = 16384; std::vector<std::complex<float>> b (N);
            for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) (0.3 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
            FFT::get (N).perform (b.data(), false); const int k0 = (int) (hz * 0.95 * N / SR), k1 = (int) (hz * 1.05 * N / SR); int pk = k0; for (int k = k0; k <= k1; ++k) if (std::abs (b[(size_t) k]) > std::abs (b[(size_t) pk])) pk = k; return pk * SR / N; };
        const double h10 = 220.0 * 10 * std::sqrt (1 + 0.0008 * 100);
        const double fFree = peakNear (go (st, [] (ResynthXNode*) {}), h10), fLock = peakNear (go (st, [] (ResynthXNode* r) { r->setParam (ResynthXNode::pLock, 1.0f); }), h10);
        std::printf ("Harmonic Lock: 10th partial %.0f Hz free, %.0f Hz locked (harmonic 2200)\n", fFree, fLock);
        check (std::abs (fFree - h10) < 8 && std::abs (fLock - 2200) < 8, "Harmonic Lock pulls stretched partials onto the harmonic series");
        auto var = [&] (const std::vector<float>& y) { double mn = 1e9, mx = 0; for (double t = 0.3; t < 1.1; t += 0.02) { const double r = rms (y, t, t + 0.02); mn = std::min (mn, r); mx = std::max (mx, r); } return 20 * std::log10 (mx / mn); };
        const double vf0 = var (go (x, [] (ResynthXNode*) {})), vf1 = var (go (x, [] (ResynthXNode* r) { r->setParam (ResynthXNode::pField0, 1.0f); r->setParam (ResynthXNode::pField0 + 9, 1.0f); r->setParam (ResynthXNode::pField0 + 6, 4.0f); }));
        std::printf ("Field amp LFO: level movement %.2f dB off, %.2f dB on\n", vf0, vf1);
        check (vf1 > vf0 + 3.0, "the partial field modulates the OG Model partials");
        auto partDb = [&] (const std::vector<float>& y, double hz) { const int N = 16384; std::vector<std::complex<float>> b (N);
            for (int i = 0; i < N; ++i) b[(size_t) i] = { y[(size_t) (0.3 * SR) + (size_t) i] * (0.5f - 0.5f * std::cos (6.2831853f * i / N)), 0.0f };
            FFT::get (N).perform (b.data(), false); const int k = (int) std::lround (hz * N / SR); float mx = 0; for (int d = -3; d <= 3; ++d) mx = std::max (mx, std::abs (b[(size_t) (k + d)])); return 20 * std::log10 (mx + 1e-9); };
        double worst = 0;
        for (int lutSel : { 2, 4, 6 })
        {
            const auto yo = go (x, [] (ResynthXNode*) {}), yl = go (x, [lutSel] (ResynthXNode* r) { r->setParam (ResynthXNode::pLut, (float) lutSel); });
            double d = 0; for (double hz : { 440.0, 660.0, 880.0, 1100.0, 1320.0 }) d = std::max (d, std::abs (partDb (yl, hz) - partDb (yo, hz)));
            std::printf ("LUT preset %d: largest partial level change %.1f dB\n", lutSel, d); worst = std::max (worst, d);
        }
        check (worst > 2.0, "the spectral LUT acts on the OG Model partials");
        auto rise = [&] (const std::vector<float>& y) { const double full = rms (y, 0.8, 1.0); for (double t = 0.0; t < 0.8; t += 0.005) if (rms (y, t, t + 0.005) > 0.7 * full) return t; return 0.8; };
        const double r0 = rise (go (x, [] (ResynthXNode* r) { r->setParam (ResynthXNode::pTrans, 0.0f); })), r1 = rise (go (x, [] (ResynthXNode* r) { r->setParam (ResynthXNode::pTrans, 0.0f); r->setParam (ResynthXNode::pBlur, 1.0f); }));
        std::printf ("Blur: onset reaches 70 %% after %.0f ms (off) / %.0f ms (Blur 1)\n", r0 * 1000, r1 * 1000);
        check (r1 > r0 + 0.02, "Blur smears the partial levels in time");
    }
    // v29.33 intelligent noise layer: off for tonal sounds, on for noisy ones; on high notes it follows the partials down
    {
        std::vector<float> pl ((size_t) (1.5 * SR)), wn ((size_t) (1.5 * SR)), sn ((size_t) (1.5 * SR));
        uint32_t rg = 5; auto rnd = [&] { rg = rg * 1664525u + 1013904223u; return (float) (rg >> 8) / 8388608.0f - 1.0f; };
        for (size_t i = 0; i < pl.size(); ++i)
        {
            const double t = i / (double) SR; double v = 0, sw = 0;
            for (int k = 1; k <= 10; ++k) v += std::sin (6.283185307 * 220 * k * t) / k * std::exp (-t * 3.0);
            for (int k = 1; k <= 20; ++k) sw += std::sin (6.283185307 * 110 * k * t) / k;
            pl[i] = (float) (0.4 * v); wn[i] = 0.3f * rnd(); sn[i] = (float) (0.25 * sw) + 0.03f * rnd();
        }
        auto mp = ogmodel::get (pl.data(), pl.data(), (int) pl.size(), SR), mw = ogmodel::get (wn.data(), wn.data(), (int) wn.size(), SR), ms = ogmodel::get (sn.data(), sn.data(), (int) sn.size(), SR);
        std::printf ("noise layer: pluck %s (%.2f %%), white noise %s (%.1f %%), saw + soft noise %s (%.1f %%)\n", mp->noiseless ? "OFF" : "on", 100 * mp->noiseShare,
                     mw->noiseless ? "OFF" : "on", 100 * mw->noiseShare, ms->noiseless ? "OFF" : "on", 100 * ms->noiseShare);
        check (mp->noiseless && ! mw->noiseless && mw->noiseShare > 0.8f, "the noise layer is switched on only for sounds that have noise");
        auto noiseLvl = [&] (float rho) { ogmodel::Player p; p.start (*ms, 0.3 * SR, 9); ogmodel::Settings st; st.rho = rho; st.transients = 0; st.formant = 1;
            std::vector<float> y; float l[64], r[64]; for (int i = 0; i < (int) (0.6 * SR) / 64; ++i) { p.render (*ms, st, l, r, 64, 1.0, SR); y.insert (y.end(), l, l + 64); }
            ogmodel::Player q; q.start (*ms, 0.3 * SR, 9); st.tonal = 1; std::vector<float> yt; for (int i = 0; i < (int) (0.6 * SR) / 64; ++i) { q.render (*ms, st, l, r, 64, 1.0, SR); yt.insert (yt.end(), l, l + 64); }
            st.noise = 0; ogmodel::Player z; z.start (*ms, 0.3 * SR, 9); std::vector<float> yo; for (int i = 0; i < (int) (0.6 * SR) / 64; ++i) { z.render (*ms, st, l, r, 64, 1.0, SR); yo.insert (yo.end(), l, l + 64); }
            const double tot = rms (yt, 0.1, 0.5), ton = rms (yo, 0.1, 0.5);   // noise = total - partials only (uncorrelated)
            return std::make_pair (std::sqrt (std::max (0.0, tot * tot - ton * ton)), tot); };
        const auto a = noiseLvl (1.0f), b = noiseLvl (32.0f);
        std::printf ("saw + soft noise: noise / total at the root %.3f, 5 octaves up %.3f\n", a.first / a.second, b.first / b.second);
        check (b.first / b.second < 2.0 * a.first / a.second, "high notes do not turn a tonal sound into noise");
    }
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
