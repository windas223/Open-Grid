// =============================================================================
//  Open Grid - v45 DSP bench: automatic quality tests for any module (used by the code editors' BENCH tab)
//
//  Effects (modules with audio inputs):  frequency + phase response (cross-spectrum, like Plugin Doctor),
//      latency, THD / THD+N at two levels with the harmonic spectrum, aliasing at 7 kHz / 0 dBFS,
//      self noise, DC offset, denormal slowdown, zipper / click test of every knob, CPU.
//  Generators (no audio input):  pitch accuracy, aliasing at high notes, harmonic spectrum, level / clipping,
//      click at note start, release tail, DC offset, denormal slowdown, zipper test, CPU.
//  Every result has a verdict (pass / warn / fail / info) and, when it is not a pass, a hint how to fix it.
//  Plain C++ (no JUCE): runs on the UI thread and in the tests.
// =============================================================================
#pragma once
#include "SGNode.h"
#include <functional>
#include <memory>
#include <vector>
#include <string>
#include <complex>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <regex>

namespace sg::bench
{
enum Verdict { Pass = 0, Warn = 1, Fail = 2, Info = 3 };
struct Result { std::string group, name, value; Verdict verdict = Info; std::string hint; int line = 0; };   // line: source line (code checks)

struct Report
{
    std::vector<Result> results;
    bool generator = false;
    // graphs
    std::vector<float> respHz, respDb, phaseDeg;     // frequency response (effects)
    std::vector<float> harmDb;                       // H1..H12 relative to H1 (dB)
    std::vector<float> spectrumDb;                   // 0..sr/2 of the THD / note render (2048 bins)
    std::vector<float> wave;                         // a few cycles of output (display)
    float latency = 0.0f, thd = 0.0f, aliasDb = -200.0f, nsPerSample = 0.0f;
    // v50 analyzer ("doctor") graphs - filled by the full bench, empty in quick runs
    std::vector<float> thdFreqHz, thdFreqPct;        // THD vs frequency at -6 dBFS (effects)
    std::vector<float> levelInDb, levelOutDb, thdnLevelPct;   // level sweep at 1 kHz: transfer + THD+N vs level (effects)
    std::vector<float> aliasHz, aliasCurveDb;        // aliasing vs input frequency (effects) / note frequency (generators)
    std::vector<float> imdSpectrumDb;                // CCIF twin-tone spectrum (effects), 2048 bins 0..sr/2
    std::vector<float> pitchNoteHz, pitchCents;      // tuning across the keyboard (generators)
    int codeScore = -1;                              // 0..100 from the code checks, -1 = no source given
    int passes = 0, warns = 0, fails = 0;
    std::string headline;
    void add (const std::string& g, const std::string& n, const std::string& v, Verdict ver, const std::string& h = {})
    {
        results.push_back ({ g, n, v, ver, h, 0 });
        if (ver == Pass) ++passes; else if (ver == Warn) ++warns; else if (ver == Fail) ++fails;
    }
    void addAt (int line, const std::string& g, const std::string& n, const std::string& v, Verdict ver, const std::string& h = {})
    { add (g, n, v, ver, h); results.back().line = line; }
    std::string text() const;                        // plain-text report (copy button, logs)
};

struct Options
{
    float sampleRate = 48000.0f;
    bool qa = false;
    bool quick = false;                              // fewer / shorter renders (live re-test while typing)
    // v50: the source to check (line number, text); empty = no code checks. cppSource: C++ rules, else Script rules
    std::vector<std::pair<int, std::string>> source;
    bool cppSource = false;
};

using Factory = std::function<std::unique_ptr<Node>()>;   // returns a fresh, parameterised, not yet prepared module

//==============================================================================
namespace detail
{
inline std::string fmt (const char* f, double a) { char b[96]; std::snprintf (b, sizeof b, f, a); return b; }
inline std::string fmt2 (const char* f, double a, double c) { char b[128]; std::snprintf (b, sizeof b, f, a, c); return b; }
inline double db (double g) { return 20.0 * std::log10 (std::max (1.0e-12, g)); }
inline double dbp (double p) { return 10.0 * std::log10 (std::max (1.0e-24, p)); }

// a module on a test stand
struct Rig
{
    std::unique_ptr<Node> n;
    float sr;
    int B = 64, nIn = 0, nOut = 0, outPort = 0, voice = 0;
    std::vector<float> inBuf, outBuf;
    std::vector<const float*> ip; std::vector<float*> op;
    VoiceInfo vi; GlobalInfo gi;
    int64_t t = 0;
    bool measure = false;
    std::vector<double> blockUs;
    size_t invalid = 0;
    std::vector<float> L, R;

    Rig (std::unique_ptr<Node> node, float sampleRate, int blockSize = 64) : n (std::move (node)), sr (sampleRate), B (blockSize)
    {
        nIn = (int) n->spec.ins.size(); nOut = (int) n->spec.outs.size();
        for (int o = 0; o < nOut; ++o) if (n->spec.outs[(size_t) o].type == SigType::Audio) { outPort = o; break; }
        inBuf.assign ((size_t) std::max (1, nIn) * 2 * B, 0.0f); outBuf.assign ((size_t) std::max (1, nOut) * 2 * B, 0.0f);
        for (int i = 0; i < std::max (1, nIn) * 2; ++i) ip.push_back (inBuf.data() + (size_t) i * B);
        for (int i = 0; i < std::max (1, nOut) * 2; ++i) op.push_back (outBuf.data() + (size_t) i * B);
        n->prepare (sr);
        n->snapSmoothing();
        gi.sampleRate = sr; gi.bpm = 120.0; gi.playing = true;
        vi.active = true; vi.gate = true; vi.velocity = 0.8f; vi.age = 1;
        setNote (60);
    }
    void setNote (float note) { vi.note = (int) note; vi.pitchStart = vi.pitchEnd = vi.glideFrom = note; }
    void noteOn (float note) { setNote (note); vi.gate = true; ++vi.age; n->noteOn (voice, vi); }
    // x(t) -> audio inputs (both channels); onBlock(t) before every block
    void render (int N, const std::function<float (int64_t)>& x, const std::function<void (int64_t)>& onBlock = {},
                 const std::function<float (int64_t, int)>& modulation = {})
    {
        L.assign ((size_t) N, 0.0f); R.assign ((size_t) N, 0.0f);
        // A host callback can be larger than the fixed-size buffers in a node.
        // Match engine subdivision and report one timing per host callback.
        for (int host = 0; host < N; host += B)
        {
            const int end = host + std::min (B, N - host);
            if (onBlock) onBlock (t);
            double elapsedUs = 0;
            for (int pos = host; pos < end; pos += kMaxBlock)
            {
                const int nb = std::min (kMaxBlock, end - pos);
                for (int i = 0; i < nb; ++i)
                {
                    const float s = x ? x (t + i) : 0.0f;
                    for (int p = 0; p < nIn; ++p)
                    {
                        const auto& ps = n->spec.ins[(size_t) p];
                        float v = 0.0f;
                        if (ps.def == DefSrc::NotePitch) v = vi.pitchEnd;
                        else if (ps.def == DefSrc::NoteGate) v = vi.gate ? 1.0f : 0.0f;
                        else if (ps.def == DefSrc::Velocity) v = vi.velocity;
                        else if (ps.type == SigType::Mod && modulation) v = modulation (t + i, p);
                        else if (ps.autoMod) v = 0.0f;
                        else if (ps.type == SigType::Audio) v = s + (ps.param >= 0 && ps.mode == InMode::Add ? n->p (ps.param) : 0.0f);
                        else if (ps.param >= 0) v = n->p (ps.param);       // unconnected knob-linked input = the knob (as in the engine)
                        else v = ps.defValue;
                        inBuf[(size_t) (p * 2) * B + (size_t) i] = v; inBuf[(size_t) (p * 2 + 1) * B + (size_t) i] = v;
                    }
                }
                gi.ppq = (double) t / sr * 2.0;
                n->blockStart (1.0f - std::exp (-(float) nb / (sr * 0.02f)), gi);   // the engine's 20 ms knob smoothing
                Ctx c; c.n = nb; c.sr = sr; c.voice = voice; c.vi = &vi; c.gi = &gi; c.perVoice = ! n->spec.forceGlobal;
                const auto begin = std::chrono::steady_clock::now();
                n->process (c, ip.data(), op.data());
                if (measure) {
                    elapsedUs += std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - begin).count();
                    for (int p = 0; p < nOut * 2; ++p) for (int i = 0; i < nb; ++i) if (! std::isfinite (op[(size_t)p][i])) ++invalid;
                }
                if (nOut > 0)
                    for (int i = 0; i < nb; ++i) { L[(size_t) (pos + i)] = outBuf[(size_t) (outPort * 2) * B + (size_t) i]; R[(size_t) (pos + i)] = outBuf[(size_t) (outPort * 2 + 1) * B + (size_t) i]; }
                t += nb;
            }
            if (measure) blockUs.push_back (elapsedUs);
        }
    }
};

// 4-term Blackman-Harris (-92 dB side lobes)
inline float bh (int i, int N)
{
    const double a = 6.283185307179586 * i / (N - 1);
    return (float) (0.35875 - 0.48829 * std::cos (a) + 0.14128 * std::cos (2 * a) - 0.01168 * std::cos (3 * a));
}
// power spectrum (bins 0..N/2) of x[off .. off+N), Blackman-Harris, scaled so a full-scale sine peaks at ~1
inline std::vector<double> power (const std::vector<float>& x, size_t off, int N)
{
    std::vector<std::complex<float>> f ((size_t) N);
    double wsum = 0;
    for (int i = 0; i < N; ++i) { const float w = bh (i, N); wsum += w; f[(size_t) i] = { (off + (size_t) i < x.size() ? x[off + (size_t) i] : 0.0f) * w, 0.0f }; }
    FFT fft (N); fft.perform (f.data(), false);
    std::vector<double> p ((size_t) N / 2 + 1);
    const double sc = 2.0 / wsum;
    for (int k = 0; k <= N / 2; ++k) { const double m = std::abs (f[(size_t) k]) * sc; p[(size_t) k] = m * m; }
    return p;
}
// harmonic analysis of a tone at f0: H1..Hn powers (sum of +-4 bins), everything else = noise + aliasing
struct Harm { double h[13] {}; double total = 0, harm = 0, rest = 0; };
inline Harm harmonics (const std::vector<double>& p, double f0, float sr, int N)
{
    Harm H;
    const int half = N / 2;
    std::vector<uint8_t> used ((size_t) half + 1, 0);
    for (int k = 0; k < 6 && k <= half; ++k) used[(size_t) k] = 1;          // DC
    const double binHz = sr / (double) N;
    for (int h = 1; h <= 1000; ++h)
    {
        const double f = f0 * h;
        if (f >= sr * 0.5 - 2 * binHz) break;
        const int c = (int) std::lround (f / binHz);
        double s = 0;
        for (int k = std::max (0, c - 4); k <= std::min (half, c + 4); ++k) { if (! used[(size_t) k]) s += p[(size_t) k]; used[(size_t) k] = 1; }
        if (h <= 12) H.h[h] = s;
        H.harm += s;
    }
    for (int k = 0; k <= half; ++k) { if (k >= 6) H.total += p[(size_t) k]; if (! used[(size_t) k]) H.rest += p[(size_t) k]; }
    return H;
}
inline double meanAbs (const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b && i < x.size(); ++i) s += std::abs (x[i]); return s / std::max<size_t> (1, b - a); }
inline double rms (const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b && i < x.size(); ++i) s += (double) x[i] * x[i]; return std::sqrt (s / std::max<size_t> (1, b - a)); }
inline double mean (const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b && i < x.size(); ++i) s += x[i]; return s / std::max<size_t> (1, b - a); }
inline float peak (const std::vector<float>& x) { float m = 0; for (float v : x) m = std::max (m, std::abs (v)); return m; }
// largest second difference (clicks show up here, smooth signals stay small)
inline double click (const std::vector<float>& x, size_t a, size_t b)
{
    double m = 0;
    for (size_t i = std::max<size_t> (a, 2); i < b && i < x.size(); ++i) m = std::max (m, (double) std::abs (x[i] - 2.0f * x[i - 1] + x[i - 2]));
    return m;
}
inline double timed (const std::function<void()>& f)
{
    const auto t0 = std::chrono::steady_clock::now(); f();
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
}
} // namespace detail

//==============================================================================
// v50 analyzer: Plugin Doctor style sweeps (THD vs frequency and level, transfer curve, SNR, IMD SMPTE + CCIF,
// aliasing sweep; generators: aliasing and tuning across the keyboard). Only in the full bench.
inline void doctor (Report& rep, const Factory& make, float sr, bool generator)
{
    using namespace detail;
    const int N = 16384;
    const std::string G = "Analyzer";
    auto binF = [sr, N] (double f) { return std::max (1.0, std::round (f * N / sr)) * sr / N; };
    auto sine = [sr] (double f, float amp) { return [f, amp, sr] (int64_t t) { return amp * (float) std::sin (6.283185307179586 * f * (double) t / sr); }; };
    auto bandPow = [&] (const std::vector<double>& P, double f) { const int c = (int) std::lround (f * N / sr); double s2 = 0; for (int k = std::max (0, c - 3); k <= std::min (N / 2, c + 3); ++k) s2 += P[(size_t) k]; return s2; };
    if (! generator)
    {
        // THD vs frequency (-6 dBFS)
        double worst = 0, worstF = 0, thd1k = 0;
        for (double f0 : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        {
            Rig r (make(), sr); const double f = binF (f0);
            r.render (N + 8192, sine (f, 0.5f));
            const auto P = power (r.L, 8192, N); const auto H = harmonics (P, f, sr, N);
            if (H.h[1] < 1.0e-14) continue;
            double hs = 0; for (int h = 2; h <= 12; ++h) hs += H.h[h];
            const double thd = std::sqrt (hs / H.h[1]) * 100.0;
            rep.thdFreqHz.push_back ((float) f0); rep.thdFreqPct.push_back ((float) thd);
            if (thd > worst) { worst = thd; worstF = f0; }
            if (f0 == 1000.0) thd1k = thd;
        }
        if (! rep.thdFreqHz.empty())
            rep.add (G, "THD vs frequency", fmt2 ("max %.4f %% at %.0f Hz", worst, worstF), worst > 10.0 * std::max (0.001, thd1k) && worst > 0.1 ? Warn : Info,
                     worst > 10.0 * std::max (0.001, thd1k) && worst > 0.1 ? "Distortion depends strongly on frequency: a non-linearity after a boost/filter, or a saturator whose drive follows a filter. If not intended, place the shaper before the filter or compensate the drive." : "");
        // level sweep at 1 kHz: transfer curve, compression, THD+N vs level, residual noise
        double gainRef = 0; bool haveRef = false; double maxDev = 0, devAt = 0, thdnM60 = -1, thdn0 = -1;
        for (int L = -60; L <= 6; L += 6)
        {
            Rig r (make(), sr); const double f = binF (1000.0);
            const float amp = (float) std::pow (10.0, L / 20.0);
            r.render (N + 8192, sine (f, amp));
            const auto P = power (r.L, 8192, N); const auto H = harmonics (P, f, sr, N);
            const double out = 10.0 * std::log10 (std::max (1.0e-24, H.h[1])) ;
            const double thdn = H.h[1] > 1.0e-24 ? std::sqrt ((H.total - H.h[1]) / H.h[1]) * 100.0 : 0.0;
            rep.levelInDb.push_back ((float) L); rep.levelOutDb.push_back ((float) out); rep.thdnLevelPct.push_back ((float) thdn);
            const double gain = out - L;
            if (L == -24) { gainRef = gain; haveRef = true; }
            if (L == -60) thdnM60 = thdn;
            if (L == 0) thdn0 = thdn;
        }
        if (haveRef)
            for (size_t i = 0; i < rep.levelInDb.size(); ++i)
            {
                const double dev = (rep.levelOutDb[i] - rep.levelInDb[i]) - gainRef;
                if (rep.levelInDb[i] >= -48 && std::abs (dev) > std::abs (maxDev)) { maxDev = dev; devAt = rep.levelInDb[i]; }
            }
        rep.add (G, "Gain linearity", std::abs (maxDev) < 0.05 ? std::string ("linear (< 0.05 dB)") : fmt2 ("%+.2f dB at %.0f dBFS in", maxDev, devAt), Info,
                 std::abs (maxDev) >= 0.5 ? "The gain changes with the level (compression / expansion / saturation). Expected for dynamics and drive; for a clean effect look for clipping or a level-dependent stage." : "");
        if (thdnM60 >= 0)
        {
            const Verdict v = thdnM60 > 10.0 ? Warn : Pass;
            rep.add (G, "THD+N at -60 / 0 dBFS", fmt2 ("%.3f %% / %.3f %%", thdnM60, std::max (0.0, thdn0)), v,
                     v == Pass ? "" : "Quiet signals carry a lot of noise or distortion: a noise source, bit reduction, a dither that is too loud, or a dead-zone non-linearity near zero.");
        }
        // SNR: full-scale output vs the self noise
        {
            Rig s0 (make(), sr); s0.render (N, [] (int64_t) { return 0.0f; });
            const double nz = rms (s0.L, N / 2, (size_t) N);
            Rig s1 (make(), sr); s1.render (N, sine (binF (1000.0), 1.0f));
            const double sig = rms (s1.L, N / 2, (size_t) N);
            if (sig > 1.0e-9)
            {
                const double snr = nz < 1.0e-12 ? 240.0 : db (sig / nz);
                const Verdict v = snr < 60 ? Warn : Pass;
                rep.add (G, "SNR (0 dBFS 1 kHz vs silence)", snr >= 239.0 ? std::string ("> 200 dB (digital silence)") : fmt ("%.1f dB", snr), v,
                         v == Pass ? "" : "Audible noise floor. If it is not intended (a noise/hiss model), look for random values that are always added, or dither on every stage.");
            }
        }
        // IMD SMPTE: 60 Hz + 7 kHz (4:1), -2 dBFS peak
        {
            Rig r (make(), sr); const double fl = binF (60.0), fh = binF (7000.0);
            r.render (N + 8192, [&] (int64_t t) { const double x = 6.283185307179586 * (double) t / sr; return (float) (0.64 * std::sin (fl * x) + 0.16 * std::sin (fh * x)); });
            const auto P = power (r.L, 8192, N);
            const double carrier = bandPow (P, fh);
            double side = 0; for (int k = 1; k <= 4; ++k) side += bandPow (P, fh + k * fl) + bandPow (P, fh - k * fl);
            if (carrier > 1.0e-20)
            {
                const double imd = std::sqrt (side / carrier) * 100.0;
                rep.add (G, "IMD SMPTE (60 Hz + 7 kHz)", fmt ("%.4f %%", imd), imd > 1.0 ? Warn : Info,
                         imd > 1.0 ? "The bass modulates the treble (intermodulation): typical for hard clipping and fast compressors. Use a softer curve or a slower detector." : "");
            }
        }
        // IMD CCIF: 19 + 20 kHz twin tone (difference tone at 1 kHz, 3rd order at 18 / 21 kHz)
        if (sr > 44000.0f)
        {
            Rig r (make(), sr); const double f1 = binF (19000.0), f2 = binF (20000.0);
            r.render (N + 8192, [&] (int64_t t) { const double x = 6.283185307179586 * (double) t / sr; return (float) (0.45 * std::sin (f1 * x) + 0.45 * std::sin (f2 * x)); });
            const auto P = power (r.L, 8192, N);
            const double tones = bandPow (P, f1) + bandPow (P, f2);
            const double d = f2 - f1;
            const double prod = bandPow (P, d) + bandPow (P, 2 * d) + bandPow (P, 2 * f1 - f2) + bandPow (P, 2 * f2 - f1);
            rep.imdSpectrumDb.assign (2048, -160.0f);
            for (int k = 0; k < 2048; ++k) { double m = 0; for (int j = 0; j < N / 4096; ++j) m = std::max (m, P[(size_t) (k * (N / 4096) + j)]); rep.imdSpectrumDb[(size_t) k] = (float) dbp (m); }
            if (tones > 1.0e-20)
            {
                const double imd = 10.0 * std::log10 (std::max (1.0e-30, prod / tones));
                rep.add (G, "IMD CCIF (19 + 20 kHz)", fmt ("%.1f dB below the tones", -imd), imd > -40 ? Warn : Info,
                         imd > -40 ? "High-frequency tones create audible low products (1 kHz difference tone): the non-linearity aliases or intermodulates. Oversample the shaper or band-limit before it." : "");
            }
        }
        // aliasing sweep at 0 dBFS
        double worstA = -200, worstAF = 0;
        for (double f0 : { 1000.0, 2000.0, 3000.0, 4500.0, 6000.0, 8000.0, 10000.0, 12000.0, 14000.0, 16000.0, 18000.0 })
        {
            if (f0 > sr * 0.45) break;
            Rig r (make(), sr); const double f = binF (f0);
            r.render (N + 8192, sine (f, 1.0f));
            const auto P = power (r.L, 8192, N); const auto H = harmonics (P, f, sr, N);
            if (H.h[1] < 1.0e-14) continue;
            const double a = dbp (H.rest / H.h[1]);
            rep.aliasHz.push_back ((float) f0); rep.aliasCurveDb.push_back ((float) a);
            if (a > worstA) { worstA = a; worstAF = f0; }
        }
        if (! rep.aliasHz.empty())
        {
            const Verdict v = worstA > -40 ? Fail : worstA > -70 ? Warn : Pass;
            rep.add (G, "Aliasing sweep (1 - 18 kHz)", fmt2 ("worst %.1f dB below the tone at %.0f Hz", -worstA, worstAF), v,
                     v == Pass ? "" : "Fold-back rises with the input frequency: oversample the non-linear stage 2x - 4x (half-band up, process, half-band down), or use ADAA (antiderivative anti-aliasing) for the shaper.");
        }
        // harmonic signature (from the 0 dBFS harmonic bars)
        if (rep.harmDb.size() >= 6)
        {
            double ev = 0, od = 0;
            for (size_t h = 1; h < rep.harmDb.size(); ++h) (((h + 1) % 2 == 0) ? ev : od) += std::pow (10.0, rep.harmDb[h] / 10.0);
            if (ev + od > 1.0e-12)
                rep.add (G, "Harmonic signature", ev > 3 * od ? "even-dominant (asymmetric, warm / tube-like)" : od > 3 * ev ? "odd-dominant (symmetric, tape / transistor-like)" : "mixed even + odd", Info);
        }
    }
    else
    {
        // aliasing and tuning across the keyboard
        double worstA = -200, worstN = 0, worstC = 0, worstCN = 0;
        for (int note = 24; note <= 108; note += 6)
        {
            Rig r (make(), sr); r.noteOn ((float) note);
            r.render (N + 8192, {});
            const double f0 = 440.0 * std::exp2 ((note - 69) / 12.0);
            const auto P = power (r.L, 8192, N); const auto H = harmonics (P, f0, sr, N);
            if (H.total < 1.0e-12 || H.harm < 0.5 * H.total) continue;
            const double a = dbp (H.rest / std::max (1.0e-30, H.harm));
            rep.aliasHz.push_back ((float) f0); rep.aliasCurveDb.push_back ((float) a);
            if (a > worstA) { worstA = a; worstN = note; }
            // tuning: strongest partial refined, divided by its harmonic number
            int best = 0; double bv = 0;
            for (int k = 4; k < N / 2 - 1; ++k) if (P[(size_t) k] > bv) { bv = P[(size_t) k]; best = k; }
            if (best > 1)
            {
                const double a1 = dbp (P[(size_t) best - 1]), b1 = dbp (P[(size_t) best]), c1 = dbp (P[(size_t) best + 1]);
                const double den = a1 - 2 * b1 + c1;
                const double d = std::abs (den) > 1.0e-9 ? std::clamp (0.5 * (a1 - c1) / den, -0.5, 0.5) : 0.0;
                const double fPk = (best + d) * sr / N, hn = std::max (1.0, std::round (fPk / f0));
                const double cents = 1200.0 * std::log2 (fPk / hn / f0);
                if (std::abs (cents) < 60.0) { rep.pitchNoteHz.push_back ((float) f0); rep.pitchCents.push_back ((float) cents); if (std::abs (cents) > std::abs (worstC)) { worstC = cents; worstCN = note; } }
            }
        }
        if (! rep.aliasHz.empty())
        {
            const Verdict v = worstA > -30 ? Fail : worstA > -60 ? Warn : Pass;
            rep.add (G, "Aliasing across the keyboard", fmt2 ("worst %.1f dB below the tone (note %.0f)", -worstA, worstN), v,
                     v == Pass ? "" : "High notes alias: band-limit the waveform (polyBLEP / polyBLAMP at every jump or corner, wavetables with mip-maps, or 2x-4x oversampling of the oscillator core).");
        }
        if (! rep.pitchCents.empty())
        {
            const Verdict v = std::abs (worstC) > 5 ? Warn : Pass;
            rep.add (G, "Tuning across the keyboard", fmt2 ("worst %+.2f cents (note %.0f)", worstC, worstCN), v,
                     v == Pass ? "" : "Tuning drifts with the note: compute the increment in double precision (phase += freq / sr), avoid integer table steps, and check the pitch-to-frequency formula (440 * 2^((note - 69) / 12)).");
        }
        // harmonic-to-noise at C3
        {
            Rig r (make(), sr); r.noteOn (48); r.render (N + 8192, {});
            const auto P = power (r.L, 8192, N); const auto H = harmonics (P, 440.0 * std::exp2 ((48 - 69) / 12.0), sr, N);
            if (H.harm > 1.0e-12 && H.harm > 0.5 * H.total)
            {
                const double hnr = dbp (H.harm / std::max (1.0e-30, H.rest));
                rep.add (G, "Harmonic-to-noise (C3)", fmt ("%.1f dB", hnr), hnr < 40 ? Warn : Pass,
                         hnr < 40 ? "A lot of inharmonic energy in a pitched tone: aliasing, noise or modulation. Check the band-limiting first." : "");
            }
        }
    }
}

//==============================================================================
// v50 code checks: real-time safety and DSP quality rules with fixes (C++ and Script)
inline void lint (Report& rep, const std::vector<std::pair<int, std::string>>& src, bool cpp)
{
    if (src.empty()) return;
    const std::string G = "Code quality";
    struct Rule { const char* needle; bool cppOnly; Verdict v; const char* name; const char* hint; int weight; };
    static const Rule rules[] = {
        { "new ",            true,  Fail, "heap allocation", "new / malloc on the audio thread can block for milliseconds. Allocate in prepare() (or the constructor) and reuse the memory.", 15 },
        { "malloc",          true,  Fail, "heap allocation", "Allocate in prepare() and reuse the buffer.", 15 },
        { "push_back",       true,  Warn, "vector growth", "push_back can reallocate on the audio thread. reserve() in prepare(), or use a fixed std::array.", 8 },
        { "resize (",        true,  Warn, "vector resize", "resize() can allocate. Size buffers once in prepare().", 8 },
        { ".resize(",        true,  Warn, "vector resize", "resize() can allocate. Size buffers once in prepare().", 8 },
        { "std::string",     true,  Warn, "string on the audio path", "std::string allocates - keep text out of process().", 6 },
        { "std::mutex",      true,  Fail, "lock", "A mutex in the audio path causes priority inversion and dropouts. Use lock-free atomics or a FIFO.", 15 },
        { "lock_guard",      true,  Fail, "lock", "Use std::atomic or a lock-free queue instead of locks in process().", 15 },
        { "ScopedLock",      true,  Fail, "lock", "Use std::atomic or a lock-free queue instead of locks in process().", 15 },
        { "printf",          true,  Fail, "console I/O", "printf / cout block on the audio thread. Remove, or log from a timer on the UI side.", 12 },
        { "std::cout",       true,  Fail, "console I/O", "Remove console output from the DSP code.", 12 },
        { "fopen",           true,  Fail, "file I/O", "File access belongs in prepare() or a background thread.", 12 },
        { "throw ",          true,  Warn, "exception", "Exceptions on the audio thread are slow and unsafe - return a safe value instead.", 6 },
        { "sleep",           false, Fail, "sleep", "Never sleep or wait in DSP code.", 15 },
        { "rand (",          false, Warn, "rand()", "rand() is slow, not thread-safe and low quality. Use an xorshift: s ^= s << 13; s ^= s >> 17; s ^= s << 5;", 5 },
        { "rand()",          false, Warn, "rand()", "rand() is slow, not thread-safe and low quality. Use an xorshift: s ^= s << 13; s ^= s >> 17; s ^= s << 5;", 5 },
        { "static float",    true,  Fail, "static state", "A static variable is shared by every voice and every instance - they overwrite each other. Make it a member (per voice).", 12 },
        { "static double",   true,  Fail, "static state", "A static variable is shared by every voice and every instance. Make it a member (per voice).", 12 },
        { "pow (",           false, Info, "pow per sample?", "pow is ~20x a multiply. If its inputs change per block, compute it once per block; exp2 is cheaper than pow (2, x).", 2 },
        { "pow(",            false, Info, "pow per sample?", "pow is ~20x a multiply. If its inputs change per block, compute it once per block; exp2 is cheaper than pow (2, x).", 2 },
        { "/ sr",            false, Info, "division per sample", "Divisions are ~10x a multiply: precompute 1 / sr once and multiply.", 1 },
        { "/sr",             false, Info, "division per sample", "Precompute 1 / sr once and multiply.", 1 },
        { "/ srate",         false, Info, "division per sample", "Divisions are ~10x a multiply: compute 1 / srate once (@init or a var) and multiply.", 1 },
        { "== 0.0",          false, Warn, "float equality", "Comparing floats with == rarely matches after maths. Use a threshold (std::abs (x) < 1e-9f).", 3 },
        { "hardclip",        false, Info, "hard clipping", "Hard clipping creates strong aliasing. Use a soft curve, ADAA or oversampling (see the Aliasing results).", 2 },
        { "std::thread",     true,  Fail, "thread", "Do not create threads from DSP code.", 15 },
    };
    int score = 100;
    std::vector<std::string> seen;
    bool hasTanh = false, hasOversample = false, hasBlep = false, hasDenorm = false, naiveSaw = false, hasFeedback = false;
    int tanhLine = 0, sawLine = 0, fbLine = 0;
    for (const auto& [line, raw] : src)
    {
        std::string t = raw;
        const auto cm = t.find ("//"); if (cm != std::string::npos) t = t.substr (0, cm);
        if (t.find_first_not_of (" \t") == std::string::npos) continue;
        for (const auto& r : rules)
        {
            if (r.cppOnly && ! cpp) continue;
            if (t.find (r.needle) == std::string::npos) continue;
            if (std::string (r.needle) == "new " && (t.find ("make_unique") != std::string::npos || t.find ("operator new") != std::string::npos)) continue;
            const std::string key = std::string (r.name) + "#" + std::to_string (line);
            if (std::find (seen.begin(), seen.end(), key) != seen.end()) continue;
            seen.push_back (key);
            if (std::count_if (rep.results.begin(), rep.results.end(), [&] (const Result& x) { return x.group == G && x.name == r.name; }) >= 3) { score -= r.weight / 2; continue; }
            rep.addAt (line, G, r.name, "line " + std::to_string (line), r.v, r.hint);
            score -= r.weight;
        }
        auto has = [&t] (const char* w) { return t.find (w) != std::string::npos; };
        if (has ("tanh") || has ("atan (") || has ("softclip")) { hasTanh = true; if (! tanhLine) tanhLine = line; }
        if (has ("oversampl") || has ("halfband") || has ("ADAA") || has ("adaa")) hasOversample = true;
        if (has ("blep") || has ("BLEP") || has ("blamp")) hasBlep = true;
        if (has ("1e-15") || has ("1e-18") || has ("1e-20") || has ("1.0e-20") || has ("denormal") || has ("FTZ") || has ("ScopedNoDenormals")) hasDenorm = true;
        if ((has ("* 2.0f - 1") || has ("* 2 - 1") || has ("2.0f * ph") || has ("2 * ph") || has ("2.0 * ph") || has ("phase * 2")) && ! has ("sin")) { naiveSaw = true; if (! sawLine) sawLine = line; }
        if ((has ("+= ") && (has ("fb") || has ("feedback") || has ("res"))) || has ("z1") || has ("state")) { hasFeedback = true; if (! fbLine) fbLine = line; }
    }
    if (hasTanh && ! hasOversample && rep.aliasDb > -70.0f)
    { rep.addAt (tanhLine, G, "saturation without oversampling", "line " + std::to_string (tanhLine), Warn, "tanh / atan at high drive aliases (see the aliasing results). Run the shaper at 2x - 4x with half-band filters, or use first-order ADAA: y = (F(x) - F(x1)) / (x - x1) with F = log (cosh (x)) for tanh."); score -= 8; }
    if (naiveSaw && ! hasBlep && rep.generator && rep.aliasDb > -60.0f)
    { rep.addAt (sawLine, G, "naive waveform", "line " + std::to_string (sawLine), Warn, "A saw / square made from the phase jumps every cycle and aliases. Subtract a polyBLEP at the jump: t = phase / dt; if (t < 1) y -= t + t - t * t - 1; (and the mirror case before the wrap)."); score -= 8; }
    bool denormSlow = false;
    for (const auto& r : rep.results) if (r.name.rfind ("Denormals", 0) == 0 && r.verdict == Warn) denormSlow = true;
    if (hasFeedback && ! hasDenorm && denormSlow)
    { rep.addAt (fbLine, G, "denormal guard missing", "line " + std::to_string (fbLine), Warn, "Feedback state decays into denormals (the bench measured the slowdown). Add 1e-20f to the state, or flush |x| < 1e-15 to zero."); score -= 6; }
    rep.codeScore = std::clamp (score, 0, 100);
    const Verdict v = rep.codeScore >= 85 ? Pass : rep.codeScore >= 60 ? Warn : Fail;
    rep.add (G, "Code quality score", std::to_string (rep.codeScore) + " / 100", v,
             v == Pass ? "" : "Fix the items above, starting with FAIL (they can cause dropouts); click an item to jump to its line.");
}

//==============================================================================
inline Report run (const Factory& make, const Options& opt = {})
{
    using namespace detail;
    Report rep;
    const float sr = opt.sampleRate;
    auto probe = make();
    if (probe == nullptr) { rep.headline = "nothing to test"; return rep; }
    bool hasAudioIn = false, hasAudioOut = false;
    for (auto& p : probe->spec.ins) if (p.type == SigType::Audio && p.def == DefSrc::Constant) hasAudioIn = true;
    for (auto& p : probe->spec.outs) if (p.type == SigType::Audio) hasAudioOut = true;
    if (probe->spec.outs.empty()) { rep.headline = "the module has no outputs"; return rep; }
    // v59: oscillators have audio inputs too (FM, PM, Sync) - they are generators, not effects (a Saw was benched as an
    // effect: no response to the test tone, and 'aliasing 131 dB above the tone' marked FAIL)
    bool notePitch = false;
    for (auto& p : probe->spec.ins) if (p.def == DefSrc::NotePitch) notePitch = true;
    rep.generator = ! hasAudioIn || probe->spec.cat == Category::Osc || (notePitch && probe->spec.cat != Category::FX && probe->spec.cat != Category::Filter);
    const int N = opt.quick ? 8192 : 16384;
    const std::string G1 = "Health", G2 = rep.generator ? "Tone" : "Response", G3 = "Distortion", G4 = "Performance";

    auto sine = [sr] (double f, float amp) { return [f, amp, sr] (int64_t t) { return amp * (float) std::sin (6.283185307179586 * f * (double) t / sr); }; };
    auto binF = [sr, N] (double f) { return std::round (f * N / sr) * sr / N; };   // bin-centred frequency

    // ---------------------------------------------------------------- main render (stability, DC, CPU)
    double secs = 0; int64_t rendered = 0;
    std::vector<float> mainL, mainR;
    {
        Rig r (make(), sr);
        if (rep.generator) r.noteOn (48);
        const double f = binF (220.0);
        secs = timed ([&] { r.render (N + 32768, rep.generator ? std::function<float (int64_t)> {} : sine (f, 0.5f)); });
        rendered = N + 32768;
        mainL = r.L; mainR = r.R;
    }
    rep.nsPerSample = (float) (secs * 1.0e9 / (double) rendered);
    const float pk = peak (mainL);
    int runaway = 0; for (float v : mainL) if (std::abs (v) >= 63.9f) ++runaway;
    if (runaway > 0) rep.add (G1, "Stability", "output stuck at the +-64 safety limit", Fail, "Something explodes (a filter with feedback >= 1, a division by a tiny number, a missing clamp). Check feedback paths and denominators.");
    else rep.add (G1, "Stability", "no runaway values", Pass);
    {
        double dc = 0, wsum = 0;                                // window-weighted mean: no error from partial cycles
        for (int i = 0; i < N; ++i) { const double w = bh (i, N); dc += w * mainL[mainL.size() - (size_t) N + (size_t) i]; wsum += w; }
        dc /= wsum; if (std::abs (dc) < 5.0e-6) dc = 0.0;
        const double level = rms (mainL, 8192, mainL.size());
        const double rel = std::abs (dc) / std::max (1.0e-9, level);
        const Verdict v = ! hasAudioOut ? Info : std::abs (dc) > 0.01 || (rel > 0.1 && std::abs (dc) > 0.001) ? Fail : std::abs (dc) > 0.001 ? Warn : Pass;
        rep.add (G1, "DC offset", fmt ("%.5f", dc), v, v == Pass || v == Info ? "" : "Audio outputs should sit around zero: remove the offset or keep the native DC blocker on (@dc on / no SG_DC_OFF).");
    }
    {
        const Verdict v = pk > 1.0f ? Warn : pk < 1.0e-5f ? Warn : Pass;
        rep.add (G1, "Level", fmt2 ("peak %.1f dBFS, rms %.1f dBFS", db (pk), db (rms (mainL, 8192, mainL.size()))), v,
                 pk > 1.0f ? "Peaks above 0 dBFS - leave headroom (a 0.5 gain or a soft clip at the end)." : pk < 1.0e-5f ? (rep.generator ? "Silent with a held C3 - is the output connected to the note (pitch / gate inputs)?" : "Silent with a 220 Hz input - is the input used?") : "");
    }
    {
        double corr = 0, a = 0, b = 0;
        for (size_t i = 8192; i < mainL.size(); ++i) { corr += (double) mainL[i] * mainR[i]; a += (double) mainL[i] * mainL[i]; b += (double) mainR[i] * mainR[i]; }
        const double c = corr / std::sqrt (std::max (1.0e-20, a * b));
        rep.add (G1, "Stereo", a + b < 1.0e-12 ? "silent" : fmt ("L/R correlation %.2f", c), c < -0.3 ? Warn : Info,
                 c < -0.3 ? "Left and right are out of phase - the sound cancels in mono." : "");
    }
    // waveform for the display: a few cycles
    rep.wave.assign (mainL.begin() + (long) std::min<size_t> (mainL.size() - 1, 12000), mainL.begin() + (long) std::min<size_t> (mainL.size(), 12000 + 1024));

    // ---------------------------------------------------------------- effects
    if (! rep.generator)
    {
        // frequency + phase response from white noise (cross-spectrum average, H = Sxy / Sxx)
        {
            Rig r (make(), sr);
            const int F = 8192, frames = opt.quick ? 8 : 24;
            uint32_t s = 1234567u;
            std::vector<float> noise ((size_t) (F * (frames + 1)));
            for (auto& v : noise) { s = s * 1664525u + 1013904223u; v = ((float) (s >> 8) * (1.0f / 8388608.0f) - 1.0f) * 0.35f; }
            r.render ((int) noise.size(), [&noise] (int64_t t) { return t < (int64_t) noise.size() ? noise[(size_t) t] : 0.0f; });
            std::vector<std::complex<double>> sxy ((size_t) F / 2 + 1);
            std::vector<double> sxx ((size_t) F / 2 + 1), syy ((size_t) F / 2 + 1);
            FFT fft (F);
            std::vector<std::complex<float>> X ((size_t) F), Y ((size_t) F);
            for (int fr = 1; fr <= frames; ++fr)          // frame 0 = settling
            {
                const size_t off = (size_t) fr * F - F / 2;
                for (int i = 0; i < F; ++i)
                {
                    const float w = 0.5f - 0.5f * (float) std::cos (6.283185307179586 * i / F);
                    X[(size_t) i] = { noise[off + (size_t) i] * w, 0.0f }; Y[(size_t) i] = { r.L[off + (size_t) i] * w, 0.0f };
                }
                fft.perform (X.data(), false); fft.perform (Y.data(), false);
                for (int k = 0; k <= F / 2; ++k)
                {
                    const std::complex<double> x (X[(size_t) k]), y (Y[(size_t) k]);
                    sxy[(size_t) k] += y * std::conj (x); sxx[(size_t) k] += std::norm (x); syy[(size_t) k] += std::norm (y);
                }
            }
            // latency from the impulse response (IFFT of H)
            std::vector<std::complex<float>> h ((size_t) F);
            for (int k = 0; k <= F / 2; ++k)
            {
                const auto H = sxx[(size_t) k] > 0 ? sxy[(size_t) k] / sxx[(size_t) k] : std::complex<double> (0);
                h[(size_t) k] = std::complex<float> (H);
                if (k > 0 && k < F / 2) h[(size_t) (F - k)] = std::conj (std::complex<float> (H));
            }
            fft.perform (h.data(), true);
            int pkI = 0; float pkV = 0;
            for (int i = 0; i < F - F / 8; ++i) if (std::abs (h[(size_t) i].real()) > pkV) { pkV = std::abs (h[(size_t) i].real()); pkI = i; }   // v51: latencies up to 7/8 of the frame (FFT effects)
            rep.latency = (float) pkI;
            const float decl = probe->latencySamples();
            // magnitude / phase at 1/12 octave from 20 Hz (phase with the latency removed)
            double coh = 0; int cohN = 0;
            for (double fHz = 20.0; fHz < sr * 0.49; fHz *= std::exp2 (1.0 / 12.0))
            {
                const int k = std::clamp ((int) std::lround (fHz * F / sr), 1, F / 2);
                std::complex<double> Hs (0); double xs = 0, ys = 0;
                const int w = std::max (0, k / 24);
                for (int j = std::max (1, k - w); j <= std::min (F / 2, k + w); ++j)
                {
                    Hs += sxy[(size_t) j] * std::polar (1.0, 6.283185307179586 * (double) j * pkI / F);   // latency phase removed before averaging
                    xs += sxx[(size_t) j]; ys += syy[(size_t) j];
                }
                const auto H = xs > 0 ? Hs / xs : std::complex<double> (0);
                rep.respHz.push_back ((float) fHz);
                rep.respDb.push_back ((float) db (std::abs (H)));
                const double ph = std::arg (H);
                rep.phaseDeg.push_back ((float) (ph * 57.29577951308232));
                if (fHz > 40 && fHz < 16000 && xs > 0 && ys > 0) { coh += std::norm (Hs) / (xs * ys); ++cohN; }
            }
            auto at = [&rep] (float hz) { size_t b = 0; for (size_t i = 0; i < rep.respHz.size(); ++i) if (std::abs (std::log (rep.respHz[i] / hz)) < std::abs (std::log (rep.respHz[b] / hz))) b = i; return rep.respDb.empty() ? -200.0f : rep.respDb[b]; };
            const float g1k = at (1000.0f);
            float lo = 20.0f, hi = sr * 0.49f;
            for (size_t i = 0; i < rep.respHz.size(); ++i) if (rep.respHz[i] < 1000 && rep.respDb[i] < g1k - 3) lo = rep.respHz[i];
            for (size_t i = rep.respHz.size(); i-- > 0;) if (rep.respHz[i] > 1000 && rep.respDb[i] < g1k - 3) hi = rep.respHz[i];
            rep.add (G2, "Gain at 1 kHz", fmt ("%+.2f dB", g1k), Info);
            rep.add (G2, "Bandwidth (-3 dB)", fmt2 ("%.0f Hz .. %.0f Hz", lo, hi), Info);
            const double cohAvg = cohN ? coh / cohN : 0;
            rep.add (G2, "Linearity (coherence)", fmt ("%.3f", cohAvg), Info,
                     cohAvg < 0.9 ? "Low coherence = the module is non-linear or changes over time (distortion, modulation, dynamics) - the response curve is an average." : "");
            const bool latOk = std::abs ((float) pkI - decl) <= 1.5f || pkV < 1.0e-4f;
            rep.add (G2, "Latency", fmt2 ("%.0f samples (reported %.0f)", pkI, decl), pkI == 0 ? Pass : latOk ? Pass : Warn,
                     latOk ? "" : "The output is delayed but the module does not report it - report it (latencySamples) so the host can compensate.");
        }
        // THD at -12 dBFS and 0 dBFS, 1 kHz (bin centred), harmonic spectrum
        for (int pass = 0; pass < 2; ++pass)
        {
            const float amp = pass == 0 ? 0.25f : 1.0f;
            Rig r (make(), sr);
            const double f = binF (1000.0);
            r.render (N + 8192, sine (f, amp));
            const auto P = power (r.L, 8192, N);
            const auto H = harmonics (P, f, sr, N);
            double hs = 0; for (int h = 2; h <= 12; ++h) hs += H.h[h];
            const double thd = std::sqrt (hs / std::max (1.0e-30, H.h[1])) * 100.0;
            const double thdn = std::sqrt ((H.total - H.h[1]) / std::max (1.0e-30, H.h[1])) * 100.0;
            const std::string lvl = pass == 0 ? "-12 dBFS" : "0 dBFS";
            if (H.h[1] < 1.0e-12) { rep.add (G3, "THD 1 kHz " + lvl, "no output", Info); continue; }
            rep.add (G3, "THD 1 kHz " + lvl, fmt2 ("%.4f %%  (THD+N %.4f %%)", thd, thdn), Info);
            if (pass == 1)
            {
                rep.thd = (float) thd;
                rep.harmDb.clear();
                for (int h = 1; h <= 12; ++h) rep.harmDb.push_back ((float) dbp (H.h[h] / H.h[1]));
                rep.spectrumDb.assign (2048, -160.0f);
                for (int k = 0; k < 2048; ++k) { double m = 0; for (int j = 0; j < N / 4096; ++j) m = std::max (m, P[(size_t) (k * (N / 4096) + j)]); rep.spectrumDb[(size_t) k] = (float) dbp (m); }
            }
        }
        // aliasing: 7 kHz at 0 dBFS - harmonics above Nyquist fold back between the real ones
        {
            Rig r (make(), sr);
            const double f = binF (7000.0);
            r.render (N + 8192, sine (f, 1.0f));
            const auto P = power (r.L, 8192, N);
            const auto H = harmonics (P, f, sr, N);
            if (H.h[1] > 1.0e-12)
            {
                // the input is clean: everything that is not a harmonic (and not DC) is aliasing or noise
                const double a = dbp (H.rest / H.h[1]);
                rep.aliasDb = (float) a;
                const Verdict v = a > -40 ? Fail : a > -70 ? Warn : Pass;
                rep.add (G3, "Aliasing (7 kHz, 0 dBFS)", fmt ("%.1f dB below the tone", -a), v,
                         v == Pass ? "" : "Distortion creates harmonics above Nyquist that fold back as inharmonic tones. Use smoother curves (tanh / softclip instead of hardclip), lower the drive at high frequencies, or oversample the non-linear part (C++: run it at 2x / 4x with a half-band filter).");
            }
        }
        // self noise with silent input
        {
            Rig r (make(), sr);
            r.render (N, [] (int64_t) { return 0.0f; });
            const double nz = rms (r.L, N / 2, (size_t) N);
            rep.add (G1, "Self noise (silent input)", nz < 1.0e-9 ? std::string ("digital silence") : fmt ("%.1f dBFS", db (nz)), nz > 1.0e-3 ? Warn : Pass,
                     nz > 1.0e-3 ? "The module makes sound with no input - intended (noise, oscillator inside)? Otherwise check for a constant or leftover state." : "");
        }
    }
    // ---------------------------------------------------------------- generators
    else
    {
        // pitch accuracy at A4
        {
            Rig r (make(), sr);
            r.noteOn (69);
            r.render (N + 8192, {});
            const auto P = power (r.L, 8192, N);
            int best = 0; double bv = 0;
            for (int k = 8; k < N / 2; ++k) if (P[(size_t) k] > bv) { bv = P[(size_t) k]; best = k; }
            if (bv < 1.0e-12) rep.add (G2, "Pitch (A4)", "no output", Info);
            else
            {
                // the strongest partial / its harmonic number, refined with a parabola
                const double a = dbp (P[(size_t) best - 1]), b = dbp (P[(size_t) best]), c = dbp (P[(size_t) best + 1]);
                const double den = a - 2 * b + c;
                const double d = std::abs (den) > 1.0e-9 ? std::clamp (0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
                const double fPk = (best + d) * sr / N;
                const double hNum = std::max (1.0, std::round (fPk / 440.0));
                const double f0 = fPk / hNum;
                const double cents = 1200.0 * std::log2 (f0 / 440.0);
                if (std::abs (cents) > 50.0)
                    rep.add (G2, "Pitch (A4)", fmt ("strongest partial at %.1f Hz - not tuned to the note", fPk), Info, "Fine for noise / drums. For a pitched sound use the note's frequency (freq in Script, ctx.freq in C++).");
                else
                    rep.add (G2, "Pitch (A4)", fmt2 ("%.2f Hz (%+.2f cents)", f0, cents), std::abs (cents) > 5 ? Warn : Pass,
                             std::abs (cents) > 5 ? "Tuning is off - check the phase increment (freq / sr) and any sample-rate assumptions." : "");
            }
        }
        // aliasing at C7 and the harmonic spectrum of C3
        for (int pass = 0; pass < 2; ++pass)
        {
            const int note = pass == 0 ? 96 : 48;
            Rig r (make(), sr);
            r.noteOn ((float) note);
            r.render (N + 8192, {});
            const double f0 = 440.0 * std::exp2 ((note - 69) / 12.0);
            const auto P = power (r.L, 8192, N);
            const auto H = harmonics (P, f0, sr, N);
            if (H.total < 1.0e-12) continue;
            if (pass == 0)
            {
                if (H.harm < 0.5 * H.total) { rep.add (G3, "Aliasing (C7, 2093 Hz)", "not a harmonic tone - skipped", Info); continue; }
                const double a = dbp (H.rest / std::max (1.0e-30, H.harm));
                rep.aliasDb = (float) a;
                const Verdict v = a > -30 ? Fail : a > -60 ? Warn : Pass;
                rep.add (G3, "Aliasing (C7, 2093 Hz)", fmt ("%.1f dB below the tone", -a), v,
                         v == Pass ? "" : "Naive saw / square waves alias at high notes. Use band-limited waves: subtract a polyBLEP at each jump (dt = freq / srate; near the wrap: t = phase / dt, y -= t + t - t * t - 1), use sin / tri which alias far less, or a wavetable.");
            }
            else
            {
                rep.harmDb.clear();
                for (int h = 1; h <= 12; ++h) rep.harmDb.push_back ((float) dbp (H.h[h] / std::max (1.0e-30, H.h[1])));
                rep.spectrumDb.assign (2048, -160.0f);
                for (int k = 0; k < 2048; ++k) { double m = 0; for (int j = 0; j < N / 4096; ++j) m = std::max (m, P[(size_t) (k * (N / 4096) + j)]); rep.spectrumDb[(size_t) k] = (float) dbp (m); }
                double hs = 0; for (int h = 2; h <= 12; ++h) hs += H.h[h];
                rep.thd = (float) (std::sqrt (hs / std::max (1.0e-30, H.h[1])) * 100.0);
                rep.add (G2, "Harmonics (C3)", fmt ("H2..H12 = %.1f %% of H1", rep.thd), Info);
            }
        }
        // click at note start + release tail
        {
            Rig r (make(), sr);
            r.render (2048, {});                                  // before the note
            r.noteOn (60);
            r.render (24000, {});
            const auto& y = r.L;
            const double startJump = std::max (std::abs ((double) y[0]), click (y, 0, 64));
            const double typical = click (y, 4800, 24000);
            const double lvl = rms (y, 4800, 24000);
            if (lvl > 1.0e-5)
            {
                const bool clicky = startJump > 0.2 && startJump > 4.0 * typical;
                rep.add (G1, "Note start", clicky ? "starts with a click" : "clean start", clicky ? Warn : Pass,
                         clicky ? "The first samples jump - add a short attack (1-5 ms) or start the oscillator at phase 0." : "");
                r.vi.gate = false; r.vi.released = true;
                r.render ((int) (sr * 2.0f), {});
                const double tail = rms (r.L, (size_t) (sr * 1.9f), (size_t) (sr * 2.0f));
                rep.add (G1, "After note-off", tail < 1.0e-4 ? std::string ("decays to silence") : fmt ("still %.1f dBFS after 2 s", db (tail)), tail < 1.0e-4 ? Pass : Info,
                         tail < 1.0e-4 ? "" : "The sound keeps going after the key is released - fine for drones; for notes use the gate (an envelope on the output).");
            }
        }
    }

    // ---------------------------------------------------------------- denormals (both kinds)
    {
        Rig a (make(), sr), b (make(), sr);
        if (rep.generator) { a.noteOn (60); b.noteOn (60); }
        const int M = opt.quick ? 8192 : 24000;
        const double tNormal = timed ([&] { a.render (M, rep.generator ? std::function<float (int64_t)> {} : [sr] (int64_t t) { return 0.3f * (float) std::sin (6.2831853 * 440.0 * (double) t / sr); }); });
        const double tTiny = timed ([&] {
            b.render (M / 4, rep.generator ? std::function<float (int64_t)> {} : [sr] (int64_t t) { return 0.3f * (float) std::sin (6.2831853 * 440.0 * (double) t / sr); });
            if (rep.generator) { b.vi.gate = false; b.vi.released = true; }
            b.render (M, [] (int64_t t) { return (t & 1) ? 1.0e-38f : -1.0e-38f; });
        }) * (double) M / (M + M / 4);
        const double ratio = tTiny / std::max (1.0e-9, tNormal);
        rep.add (G4, "Denormals (decaying tails)", fmt ("%.1fx the normal cost", ratio), ratio > 3.0 ? Warn : Pass,
                 ratio > 3.0 ? "Feedback paths get slow when signals decay to tiny numbers. Add a tiny offset (1e-20) or flush values below 1e-15 to zero." : "");
    }
    // ---------------------------------------------------------------- zipper test: every continuous knob jumps 25 % -> 75 %
    {
        int tested = 0;
        std::string bad;
        for (int pi = 0; pi < probe->numParams() && tested < (opt.quick ? 4 : 10); ++pi)
        {
            const auto& ps = probe->spec.params[(size_t) pi];
            if (ps.isChoice() || ps.isInt || ps.maxV <= ps.minV) continue;
            ++tested;
            Rig r (make(), sr);
            if (rep.generator) r.noteOn (60);
            const auto src = rep.generator ? std::function<float (int64_t)> {} : sine (binF (220.0), 0.5f);
            r.n->setParam (pi, ps.minV + 0.25f * (ps.maxV - ps.minV)); r.n->snapSmoothing();
            const int jumpAt = 9600;
            r.render (19200, src, [&] (int64_t t) { if (t == jumpAt) r.n->setParam (pi, ps.minV + 0.75f * (ps.maxV - ps.minV)); });
            const double base = std::max (click (r.L, 4800, (size_t) jumpAt - 64), 1.0e-6);
            const double at = click (r.L, (size_t) jumpAt, (size_t) jumpAt + 64);
            if (at > 8.0 * base && at > 0.05) bad += (bad.empty() ? "" : ", ") + ps.name;
        }
        if (tested == 0) rep.add (G4, "Knob changes (zipper)", "no continuous knobs", Info);
        else rep.add (G4, "Knob changes (zipper)", bad.empty() ? "smooth" : "clicks: " + bad, bad.empty() ? Pass : Warn,
                      bad.empty() ? "" : "Jumping these knobs clicks. Smooth them per sample with a one-pole: Script  k += (Knob - k) * 0.002;  then use k.  C++: v.k += (p.Knob - v.k) * 0.002f;");
    }
    // ---------------------------------------------------------------- v50 analyzer sweeps + code checks (full bench only)
    if (! opt.quick) doctor (rep, make, sr, rep.generator);
    // ---------------------------------------------------------------- CPU
    {
        const double pct = rep.nsPerSample * sr / 1.0e7;      // stereo, % of one core per voice
        rep.add (G4, "CPU", fmt2 ("%.0f ns / sample = %.2f %% of a core per voice", rep.nsPerSample, pct), pct > 5.0 ? Warn : Pass,
                 pct > 5.0 ? "Heavy - move work out of the sample loop (@block / per block), precompute coefficients, avoid pow / exp per sample." : "");
    }
    if (opt.qa && ! opt.quick)
    {
        for (float rate : {44100.f, 48000.f, 96000.f, 192000.f})
            for (int block : {16, 64, 256, 1024, 2048})
            {
                Rig rig (make(), rate, block);
                if (rep.generator) rig.noteOn (60);
                rig.render (block * 8, {});
                rig.measure = true; rig.blockUs.reserve (256);
                rig.render (block * 256, [rate] (int64_t t) { return 0.5f * (float) std::sin (6.283185307179586 * 997.0 * t / rate); });
                auto& times = rig.blockUs;
                std::sort (times.begin(), times.end());
                const double budget = 1e6 * block / rate;
                const auto misses = std::count_if (times.begin(), times.end(), [budget](double v){return v > budget;});
                const auto label = std::to_string ((int)rate) + " Hz / " + std::to_string (block);
                rep.add ("Silent QA", label, fmt2 ("P99 %.2f us / peak %.2f us", times[253], times.back()) + "; deadline misses " + std::to_string (misses) + "; nonfinite " + std::to_string (rig.invalid), rig.invalid ? Fail : misses ? Warn : Pass);
            }
    }
    lint (rep, opt.source, opt.cppSource);
    char h[160];
    std::snprintf (h, sizeof h, "%d passed, %d warnings, %d failed", rep.passes, rep.warns, rep.fails);
    rep.headline = h;
    return rep;
}

// Conservative source optimization. Never rewrite arbitrary expressions or comments.
inline std::string repairSource (const std::string& source, bool cpp)
{
    if (source.find ("/*") != std::string::npos || source.find ('"') != std::string::npos || source.find ('\'') != std::string::npos) return source;
    const std::regex rule (cpp ? R"(\bstd::pow\s*\(\s*([A-Za-z_][A-Za-z_0-9]*)\s*,\s*2\.0\s*\))" : R"(\bpow\s*\(\s*([A-Za-z_][A-Za-z_0-9]*)\s*,\s*2\s*\))");
    std::string result;
    for (size_t start = 0; start < source.size();)
    {
        auto end = source.find ('\n', start); if (end == std::string::npos) end = source.size();
        auto line = source.substr (start, end - start);
        auto comment = line.find ("//");
        auto code = line.substr (0, comment);
        // Do not touch preprocessor directives or line continuations.
        if (code.find ('#') == std::string::npos && code.find ('\\') == std::string::npos)
            code = std::regex_replace (code, rule, "($1 * $1)");
        result += code;
        if (comment != std::string::npos) result += line.substr (comment);
        if (end < source.size()) result += '\n';
        start = end + 1;
    }
    return result;
}

inline bool repairEquivalent (const Factory& original, const Factory& candidate)
{
    for (float rate : {44100.f, 48000.f, 96000.f, 192000.f})
        for (int block : {16, 64, 256, 1024, 2048})
        {
            auto a = original(), b = candidate();
            if (!a || !b || a->spec.ins.size() != b->spec.ins.size() || a->spec.outs.size() != b->spec.outs.size() || a->numParams() != b->numParams()) return false;
            detail::Rig x (std::move(a), rate, block), y (std::move(b), rate, block);
            x.noteOn (60); y.noteOn (60); x.measure = y.measure = true;
            for (int mode = 0; mode < 3; ++mode)
            {
                auto signal = [rate,mode](int64_t t) { return mode == 0 ? 0.f : mode == 1 ? 0.5f * (float)std::sin (6.283185307179586 * 997 * t / rate) : (t % 127 == 0 ? 0.9f : 0.f); };
                x.render (4096, signal); y.render (4096, signal);
                if (x.invalid || y.invalid) return false;
                for (size_t i = 0; i < x.L.size(); ++i)
                    if (std::abs(x.L[i]-y.L[i]) > 1e-6f || std::abs(x.R[i]-y.R[i]) > 1e-6f) return false;
            }
        }
    return true;
}

inline std::string Report::text() const
{
    std::string s = "BENCH: " + headline + "\n";
    std::string g;
    for (auto& r : results)
    {
        if (r.group != g) { g = r.group; s += "\n[" + g + "]\n"; }
        const char* v = r.verdict == Pass ? "PASS" : r.verdict == Warn ? "WARN" : r.verdict == Fail ? "FAIL" : "info";
        s += std::string ("  ") + v + "  " + r.name + ": " + r.value + (r.line > 0 && r.value.find ("line") == std::string::npos ? "  (line " + std::to_string (r.line) + ")" : "") + "\n";
        if (! r.hint.empty()) s += "        -> " + r.hint + "\n";
    }
    return s;
}
} // namespace sg::bench
