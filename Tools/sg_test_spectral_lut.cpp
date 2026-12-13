// Spectra X spectral LUT (v29.10): a harmonic tone (partial h at -6 dB * log2 h ... 1/h amplitude) through the maps.
#include "SGEngine.h"
#include "SGResynthX.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <complex>
#include <string>
using namespace sg;
static const float sr = 48000;
struct Rig
{
    Engine e; Patch p; ResynthXNode* node = nullptr;
    Rig() { e.prepare (sr, 256); const int id = p.add ("resynth_x", 0, 0)->id; const int out = p.add ("audio_out", 200, 0)->id; p.connect (id, 0, out, 0);
            node = dynamic_cast<ResynthXNode*> (p.find (id)->node.get()); }
    void set (const std::string& name, float v) { for (int i = 0; i < node->numParams(); ++i) if (node->spec.params[(size_t) i].name == name) { node->setParam (i, v); return; } std::printf ("(no param %s)\n", name.c_str()); }
    std::vector<float> play (int note, float secs)
    {
        e.rebuild (p);
        std::vector<float> y; std::vector<float> l (256), r (256), z (256, 0.0f); float* o[2] { l.data(), r.data() }; const float* in[2] { z.data(), z.data() };
        for (int b = 0; b < (int) (secs * sr / 256) + 1; ++b)
        { MidiEv ev { 0, 0x90, (uint8_t) note, 100 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); for (int i = 0; i < 256; ++i) y.push_back (0.5f * (l[(size_t) i] + r[(size_t) i])); }
        // release the note and let it die away (the next measurement must start from silence)
        for (int b = 0; b < (int) (2.0 * sr / 256); ++b) { MidiEv ev { 0, 0x80, (uint8_t) note, 0 }; e.process (o, 2, in, 2, in, 2, 256, b == 0 ? &ev : nullptr, b == 0 ? 1 : 0); }
        return y;
    }
};
// magnitude (dB) of a frequency in the steady middle (Goertzel over 0.4 s, Hann)
static double magDb (const std::vector<float>& y, double f)
{
    const int n0 = (int) (0.5 * sr), N = (int) (0.4 * sr); std::complex<double> acc;
    for (int i = 0; i < N; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * M_PI * i / N); acc += (double) y[(size_t) (n0 + i)] * w * std::polar (1.0, -2 * M_PI * f * (n0 + i) / sr); }
    return 20 * std::log10 (std::abs (acc) / N + 1e-12);
}
static double bandEnergy (const std::vector<float>& y, double lo, double hi)
{
    double e = 0; for (double f = lo; f < hi; f += 10) { const double m = std::pow (10.0, magDb (y, f) / 10); e += m; } return 10 * std::log10 (e + 1e-20);
}
int main()
{
    int fails = 0; auto check = [&] (bool ok, const char* what) { std::printf ("  %s %s\n", ok ? "ok  " : "FAIL", what); fails += ! ok; };
    Rig r;
    // source: 220 Hz, 24 harmonics, amplitude 1/h (h1 .. h24 spans ~ -28 dB)
    std::vector<float> src ((size_t) (sr * 2));
    for (size_t i = 0; i < src.size(); ++i) { double x = 0; for (int h = 1; h <= 24; ++h) x += std::sin (2 * M_PI * 220 * h * i / sr) / h; src[i] = (float) (0.15 * x); }
    r.node->loadAudio (src, sr, "harmonic");
    if (! r.node->waitReady (120000)) { std::printf ("analysis timed out\n"); return 1; }
    r.set ("Neural", 0); r.set ("Pitch Track", 0);
    auto spread = [&] (const std::vector<float>& y) { return magDb (y, 220) - magDb (y, 220 * 16); };
    r.set ("LUT", 0); const auto off = r.play (57, 1.2); const auto off2 = r.play (57, 1.2);
    std::printf ("repeat: h1 %+.2f dB, h16 %+.2f dB, 1100 Hz %+.2f dB\n", magDb (off2, 220) - magDb (off, 220), magDb (off2, 3520) - magDb (off, 3520), magDb (off2, 1100) - magDb (off, 1100));
    std::printf ("off: h1 %.1f dB, h16 %.1f dB, spread %.1f dB\n", magDb (off, 220), magDb (off, 3520), spread (off));
    r.set ("LUT", 1); const auto comp = r.play (57, 1.2);
    std::printf ("compressor: spread %.1f dB\n", spread (comp));
    check (spread (comp) < spread (off) - 3.0, "Spectral Compressor narrows the level spread between loud and quiet partials");
    r.set ("LUT Amount", 0.0f); const auto comp0 = r.play (57, 1.2);
    check (std::abs (spread (comp0) - spread (off)) < 0.5 && std::abs (magDb (comp0, 220) - magDb (off, 220)) < 0.5, "LUT Amount 0 = no change");
    r.set ("LUT Amount", 1.0f);
    r.set ("LUT", 6); const auto fold = r.play (57, 1.2);
    const double hiOff = bandEnergy (off, 3000, 6000), hiFold = bandEnergy (fold, 3000, 6000), midOff = bandEnergy (off, 1500, 2900), midFold = bandEnergy (fold, 1500, 2900);
    std::printf ("octave fold: 3-6 kHz %.1f -> %.1f dB, 1.5-2.9 kHz %.1f -> %.1f dB\n", hiOff, hiFold, midOff, midFold);
    // the folded partials land on the harmonics an octave below (h14 -> h7): they add with random phase, so the check is
    // that the energy above 3 kHz leaves and the total stays (it moved instead of being removed)
    const double allOff = bandEnergy (off, 100, 8000), allFold = bandEnergy (fold, 100, 8000);
    std::printf ("  total 0.1-8 kHz %.1f -> %.1f dB\n", allOff, allFold);
    check (hiFold < hiOff - 6.0 && std::abs (allFold - allOff) < 1.5, "Octave Fold moves energy above ~2 kHz down an octave (total kept)");
    r.set ("LUT", 7); const auto inh = r.play (57, 1.2);
    // harmonic 8 (1760 Hz) moves up by 2 * log2 (1760 / 200) = 6.3 semitones -> 2532 Hz
    const double fTo = 1760.0 * std::exp2 (2.0 * std::log2 (1760.0 / 200.0) / 12.0);
    std::printf ("inharmonic: 1760 Hz %.1f -> %.1f dB, %.0f Hz %.1f -> %.1f dB\n", magDb (off, 1760), magDb (inh, 1760), fTo, magDb (off, fTo), magDb (inh, fTo));
    check (magDb (inh, fTo) > magDb (off, fTo) + 15 && magDb (inh, 1760) < magDb (off, 1760) - 10, "Inharmonic Stretch moves partial 8 to its stretched frequency");
    r.set ("LUT", 3); const auto gate = r.play (57, 1.2);
    check (std::abs (magDb (gate, 220) - magDb (off, 220)) < 1.0, "Expander / Gate leaves loud partials alone");
    // custom map: +12 dB at all levels around 1 kHz only
    rx::SpectralLut t; for (int rr = 0; rr < rx::SpectralLut::NL; ++rr) for (int c = 0; c < rx::SpectralLut::NF; ++c) t.gainDb[rr * rx::SpectralLut::NF + c] = std::abs (std::log2 (rx::SpectralLut::colHz (c) / 1100.0)) < 0.3 ? 12.0f : 0.0f;
    r.node->setCustomLut (t); r.set ("LUT", 9); const auto cus = r.play (57, 1.2);
    std::printf ("custom: 1100 Hz %+.1f dB, 220 Hz %+.1f dB\n", magDb (cus, 1100) - magDb (off, 1100), magDb (cus, 220) - magDb (off, 220));
    check (magDb (cus, 1100) - magDb (off, 1100) > 8 && std::abs (magDb (cus, 220) - magDb (off, 220)) < 1.0, "Custom map: +12 dB cell around 1.1 kHz");
    ExtraData ex; r.node->saveExtra (ex);
    check (ex.arrays.count ("rxLut") == 1 && ex.arrays["rxLut"].size() == 2 * 32 * 25, "custom map is saved with the patch");
    std::printf (fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
