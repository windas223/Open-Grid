// =============================================================================
//  Open Grid - v44: Neural Voice engine (DDSP-style neural pitch / formant transformation)
//
//  Signal model (Engel et al., "DDSP", 2020): a voice = harmonic oscillator bank + filtered noise, both driven by
//  per-frame controls. A small recurrent network maps (pitch, loudness [, formant]) to those controls, so pitch can
//  move freely while timbre, formants and breath come from what the network learned about the voice.
//
//    features   streaming: f0 + voicing (FFT-based YIN, 2048 window, hop 256) and loudness (dB), every hop
//    controls   NEURAL: an .ognn model (Dense / GRU layers, open format, trained with Tools/neural_voice_train.py)
//               ANALYSIS (no model needed): the controls are measured from the input itself - harmonic amplitudes
//               by exact DFT at every harmonic, noise bands from the non-harmonic spectrum - and the formant
//               envelope is warped, so the module works without a model
//    synthesis  per sample, no frames in the output: H harmonic oscillators with interpolated amplitudes and a
//               phase that follows the interpolated pitch (glides are continuous), plus B band-limited noise bands;
//               nothing above Nyquist is generated
//
//  .ognn format (little-endian): "OGNN" u32 version(1) u32 nLayers u32 nIn u32 nOut u32 nHarm u32 nNoise
//  then per layer: u32 type (0 Dense, 1 GRU, 2 Activation) u32 in u32 out u32 act, followed by float32 weights
//    Dense: W[out][in], b[out]                      (then 'act' applied)
//    GRU  : W_ih[3*out][in], W_hh[3*out][out], b_ih[3*out], b_hh[3*out]  (PyTorch layout, gates r, z, n)
//    Act  : no weights (in == out)
//  act: 0 none, 1 relu, 2 leaky relu (0.01), 3 sigmoid, 4 tanh, 5 exp-sigmoid (DDSP: 2 * sigmoid(x)^log(10) + 1e-7)
//  Inputs: [0] MIDI pitch / 127, [1] (loudness dB + 120) / 120, [2] log2 formant factor (only if nIn >= 3)
//  Outputs: [0] amplitude, [1 .. nHarm] harmonic distribution (normalised here), [nHarm+1 ..] noise band levels
// =============================================================================
#pragma once
#include "SGSingleCycle.h"
#include <vector>
#include <array>
#include <memory>
#include <string>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <atomic>

namespace sg
{
namespace neural
{
using cycle::kTwoPiD;

//------------------------------------------------------------------------------ tiny inference runtime
struct Layer
{
    enum Type : uint32_t { Dense = 0, GRU = 1, Act = 2 };
    uint32_t type = Dense, in = 0, out = 0, act = 0;
    std::vector<float> W, U, b, bh;     // Dense: W, b.  GRU: W = W_ih, U = W_hh, b = b_ih, bh = b_hh
};

struct Weights
{
    std::vector<Layer> layers;
    uint32_t nIn = 0, nOut = 0, nHarm = 0, nNoise = 0;
    size_t maxWidth = 0, stateSize = 0;
    std::string name;
};

inline float activate (uint32_t a, float x) noexcept
{
    switch (a)
    {
        case 1: return x > 0.0f ? x : 0.0f;
        case 2: return x > 0.0f ? x : 0.01f * x;
        case 3: return 1.0f / (1.0f + std::exp (-x));
        case 4: return std::tanh (x);
        case 5: { const float s = 1.0f / (1.0f + std::exp (-x)); return 2.0f * std::pow (s, 2.302585093f) + 1.0e-7f; }
        default: return x;
    }
}

// parse a model; returns nullptr and sets err on failure (never throws, validates every size)
inline std::shared_ptr<const Weights> load (const uint8_t* data, size_t size, std::string& err)
{
    size_t pos = 0;
    auto u32 = [&] (uint32_t& v) { if (pos + 4 > size) return false; std::memcpy (&v, data + pos, 4); pos += 4; return true; };
    auto floats = [&] (std::vector<float>& v, size_t n) { if (n > (1u << 26) || pos + n * 4 > size) return false; v.resize (n); std::memcpy (v.data(), data + pos, n * 4); pos += n * 4; return true; };
    if (size < 8 || std::memcmp (data, "OGNN", 4) != 0) { err = "not an .ognn model"; return nullptr; }
    pos = 4;
    uint32_t version = 0, nl = 0;
    auto w = std::make_shared<Weights>();
    if (! u32 (version) || version != 1 || ! u32 (nl) || ! u32 (w->nIn) || ! u32 (w->nOut) || ! u32 (w->nHarm) || ! u32 (w->nNoise)) { err = "bad header"; return nullptr; }
    if (nl == 0 || nl > 64 || w->nIn < 2 || w->nIn > 64 || w->nOut != 1 + w->nHarm + w->nNoise || w->nHarm > 256 || w->nNoise > 256) { err = "unsupported shape"; return nullptr; }
    uint32_t width = w->nIn;
    for (uint32_t i = 0; i < nl; ++i)
    {
        Layer L;
        if (! u32 (L.type) || ! u32 (L.in) || ! u32 (L.out) || ! u32 (L.act)) { err = "truncated layer header"; return nullptr; }
        if (L.in != width || L.out == 0 || L.out > 4096 || L.act > 5) { err = "layer " + std::to_string (i) + ": size mismatch"; return nullptr; }
        bool ok = true;
        if (L.type == Layer::Dense) ok = floats (L.W, (size_t) L.out * L.in) && floats (L.b, L.out);
        else if (L.type == Layer::GRU) { ok = floats (L.W, (size_t) 3 * L.out * L.in) && floats (L.U, (size_t) 3 * L.out * L.out) && floats (L.b, (size_t) 3 * L.out) && floats (L.bh, (size_t) 3 * L.out); w->stateSize += L.out; }
        else if (L.type == Layer::Act) ok = L.in == L.out;
        else ok = false;
        if (! ok) { err = "layer " + std::to_string (i) + ": truncated weights"; return nullptr; }
        for (auto* v : { &L.W, &L.U, &L.b, &L.bh }) for (float f : *v) if (! std::isfinite (f)) { err = "non-finite weight"; return nullptr; }
        width = L.out;
        w->maxWidth = std::max<size_t> (w->maxWidth, std::max (L.in, L.out) * 3u);
        w->layers.push_back (std::move (L));
    }
    if (width != w->nOut) { err = "last layer must have nOut outputs"; return nullptr; }
    return w;
}

// per-voice runner: GRU states + scratch, allocation-free after bind()
struct Runner
{
    std::shared_ptr<const Weights> w;
    std::vector<float> state, a, b, g;
    void bind (std::shared_ptr<const Weights> weights)
    {
        w = std::move (weights);
        if (! w) return;
        state.assign (w->stateSize, 0.0f);
        a.assign (w->maxWidth + 8, 0.0f); b.assign (w->maxWidth + 8, 0.0f); g.assign (w->maxWidth + 8, 0.0f);
    }
    void reset() { std::fill (state.begin(), state.end(), 0.0f); }
    // x: nIn values -> y: nOut values
    void run (const float* x, float* y) noexcept
    {
        float* cur = a.data(); float* nxt = b.data();
        std::copy (x, x + w->nIn, cur);
        size_t sOff = 0;
        for (const auto& L : w->layers)
        {
            const uint32_t I = L.in, O = L.out;
            if (L.type == Layer::Dense)
            {
                for (uint32_t o = 0; o < O; ++o)
                {
                    const float* row = L.W.data() + (size_t) o * I;
                    float s = L.b[o];
                    for (uint32_t i = 0; i < I; ++i) s += row[i] * cur[i];
                    nxt[o] = activate (L.act, s);
                }
            }
            else if (L.type == Layer::GRU)
            {
                float* h = state.data() + sOff;
                float* gi = g.data();                                    // 3*O: W_ih x + b_ih, then reused
                for (uint32_t r = 0; r < 3 * O; ++r)
                {
                    const float* row = L.W.data() + (size_t) r * I;
                    float s = L.b[r];
                    for (uint32_t i = 0; i < I; ++i) s += row[i] * cur[i];
                    gi[r] = s;
                }
                for (uint32_t o = 0; o < O; ++o)
                {
                    auto hh = [&] (uint32_t r) { const float* row = L.U.data() + (size_t) r * O; float s = L.bh[r]; for (uint32_t j = 0; j < O; ++j) s += row[j] * h[j]; return s; };
                    const float rg = activate (3, gi[o] + hh (o));
                    const float zg = activate (3, gi[O + o] + hh (O + o));
                    const float ng = std::tanh (gi[2 * O + o] + rg * hh (2 * O + o));
                    nxt[o] = (1.0f - zg) * ng + zg * h[o];
                }
                std::copy (nxt, nxt + O, h);                             // new hidden state
                for (uint32_t o = 0; o < O; ++o) nxt[o] = activate (L.act, nxt[o]);
                sOff += O;
            }
            else for (uint32_t o = 0; o < O; ++o) nxt[o] = activate (L.act, cur[o]);
            std::swap (cur, nxt);
        }
        std::copy (cur, cur + w->nOut, y);
    }
};

//------------------------------------------------------------------------------ the voice engine
class Voice
{
public:
    static constexpr int kW = 2048, kHop = 256, kH = 64, kB = 32, kRing = 1 << 13;

    void prepare (float sampleRate)
    {
        sr = sampleRate;
        ring.assign (kRing, 0.0f); dry[0].assign (kRing, 0.0f); dry[1].assign (kRing, 0.0f);
        frame.assign (kW, 0.0f); win.assign (kW, 0.0f);
        for (int i = 0; i < kW; ++i) win[(size_t) i] = 0.5f - 0.5f * (float) std::cos (kTwoPiD * i / kW);
        A.assign (2 * kW, {}); B.assign (2 * kW, {}); pre.assign (kW + 1, 0.0); dif.assign (kW / 2 + 2, 0.0);
        spec.assign (kW, {});
        {   // the FFT's own scaling (Parseval check with an impulse): energy of a unit impulse must read as kW
            std::fill (spec.begin(), spec.end(), std::complex<float> {}); spec[0] = { 1.0f, 0.0f };
            FFT::get (kW).perform (spec.data(), false);
            double e = 0; for (auto& c : spec) e += std::norm (c);
            fftCal = e > 0 ? (double) kW / e : 1.0;
        }
        // noise bands: log-spaced 60 Hz .. 0.45 sr, constant-Q band-pass (RBJ, 0 dB peak)
        const double lo = 60.0, hi = 0.45 * sr;
        for (int k = 0; k < kB; ++k)
        {
            const double fc = lo * std::pow (hi / lo, (k + 0.5) / kB), bw = fc * (std::pow (hi / lo, 1.0 / kB) - 1.0);
            const double Q = fc / bw, w0 = kTwoPiD * fc / sr, al = std::sin (w0) / (2.0 * Q), a0 = 1.0 + al;
            auto& f = band[(size_t) k];
            f.b0 = (float) (al / a0); f.b2 = (float) (-al / a0); f.a1 = (float) (-2.0 * std::cos (w0) / a0); f.a2 = (float) ((1.0 - al) / a0);
            f.lo = fc - 0.5 * bw; f.hi = fc + 0.5 * bw; f.fc = fc;
            const double enbw = 0.5 * kPiD * bw;                          // equivalent noise bandwidth of a 2-pole band-pass
            f.norm = (float) (1.0 / std::sqrt (enbw / (0.5 * sr)));
        }
        reset();
    }
    void reset()
    {
        std::fill (ring.begin(), ring.end(), 0.0f); std::fill (dry[0].begin(), dry[0].end(), 0.0f); std::fill (dry[1].begin(), dry[1].end(), 0.0f);
        n = 0; hop = 0; phase = 0.0; f0Cur = f0Prev = 0.0f;
        std::fill (std::begin (ampCur), std::end (ampCur), 0.0f); std::fill (std::begin (ampPrev), std::end (ampPrev), 0.0f);
        std::fill (std::begin (noiseCur), std::end (noiseCur), 0.0f); std::fill (std::begin (noisePrev), std::end (noisePrev), 0.0f);
        for (auto& f : band) f.z1 = f.z2 = 0.0f;
        runner.reset(); if (ext) ext->reset();
        voicedSmooth = 0.0f; lastF0 = 0.0f; heldF0 = 0.0f; holdHops = 0;
    }
    int latencySamples() const noexcept { return kW / 2 + kHop; }
    void setModel (std::shared_ptr<const Weights> w) { runner.bind (std::move (w)); }       // own runner (tests, offline)
    void setRunner (Runner* r) noexcept { ext = r; }                                         // a host-owned runner (real time)
    bool hasModel() const noexcept { return model() != nullptr; }
    float detectedHz() const noexcept { return lastF0; }

    // ratio: pitch factor, formant: formant factor, harm / noise: level of each part, useModel: NEURAL if loaded
    void process (const float* inL, const float* inR, float* outL, float* outR, int count,
                  float ratio, float formant, float harm, float noise, float mix, bool useModel) noexcept
    {
        const int L = latencySamples();
        for (int i = 0; i < count; ++i)
        {
            const float xl = inL[i], xr = inR ? inR[i] : inL[i];
            const size_t w = (size_t) (n & (kRing - 1));
            ring[w] = 0.5f * (xl + xr); dry[0][w] = xl; dry[1][w] = xr;
            if (++hop >= kHop) { hop = 0; analyse (ratio, formant, useModel); }
            // per-sample synthesis with controls interpolated across the hop
            const float t = (float) hop / (float) kHop;
            const float f0 = f0Prev + (f0Cur - f0Prev) * t;
            float y = 0.0f;
            if (f0 > 0.0f && harm > 0.0f)
            {
                phase += (double) f0 / sr; phase -= std::floor (phase);
                const double th = kTwoPiD * phase;
                const std::complex<double> rot (std::cos (th), std::sin (th));
                std::complex<double> z = rot;
                const int Hmax = std::min (kH, (int) (0.47f * sr / f0));
                for (int h = 0; h < Hmax; ++h)
                {
                    const float a = ampPrev[h] + (ampCur[h] - ampPrev[h]) * t;
                    y += a * (float) z.imag();
                    z *= rot;
                }
                y *= harm;
            }
            if (noise > 0.0f)
            {
                float nsum = 0.0f;
                for (int k = 0; k < kB; ++k)
                {
                    const float g = noisePrev[k] + (noiseCur[k] - noisePrev[k]) * t;
                    if (g <= 1.0e-7f) continue;
                    rng = rng * 1664525u + 1013904223u;
                    const float wn = ((float) (rng >> 8) * (1.0f / 8388608.0f) - 1.0f) * 1.7320508f;   // unit variance
                    auto& f = band[(size_t) k];
                    const float v = f.b0 * wn + f.z1;
                    f.z1 = -f.a1 * v + f.z2; f.z2 = f.b2 * wn - f.a2 * v;
                    nsum += v * f.norm * g;
                }
                y += nsum * noise;
            }
            const size_t d = (size_t) ((n - L) & (kRing - 1));
            outL[i] = dry[0][d] + (y - dry[0][d]) * mix;
            outR[i] = dry[1][d] + (y - dry[1][d]) * mix;
            ++n;
        }
    }

    // last measured / predicted controls (for displays and tests)
    const float* harmonicAmps() const noexcept { return ampCur; }

private:
    struct Band { float b0 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0, norm = 1; double lo = 0, hi = 0, fc = 0; };
    float sr = 48000.0f;
    double fftCal = 1.0;
    int64_t n = 0; int hop = 0;
    double phase = 0.0;
    float f0Cur = 0, f0Prev = 0, lastF0 = 0, voicedSmooth = 0, heldF0 = 0;
    int holdHops = 0;
    float ampCur[kH] {}, ampPrev[kH] {}, noiseCur[kB] {}, noisePrev[kB] {};
    std::array<Band, kB> band {};
    uint32_t rng = 0x1234567u;
    std::vector<float> ring, dry[2], frame, win;
    std::vector<std::complex<float>> A, B, spec;
    std::vector<double> pre, dif;
    Runner runner;
    Runner* ext = nullptr;
    Runner* model() const noexcept { return ext != nullptr && ext->w ? ext : (runner.w ? const_cast<Runner*> (&runner) : nullptr); }
    float measAmp[kH + 2] {}, measNoise[kB] {}, envF[kH + 2] {}, envA[kH + 2] {};

    void analyse (float ratio, float formant, bool useModel) noexcept
    {
        std::copy (std::begin (ampCur), std::end (ampCur), ampPrev);
        std::copy (std::begin (noiseCur), std::end (noiseCur), noisePrev);
        f0Prev = f0Cur;
        if (n < kW) return;
        for (int k = 0; k < kW; ++k) frame[(size_t) k] = ring[(size_t) ((n - kW + k) & (kRing - 1))];
        const auto p = cycle::yinCore (frame.data(), kW, sr, 50.0f, 1500.0f, 0.15f, A.data(), B.data(), pre.data(), dif.data());
        bool voiced = p.f0 > 0.0f && p.clarity > 0.55f && p.rms > 3.0e-5f;
        float f0m = p.f0;
        // continuity: octave slips snap back to the running pitch; short dropouts (breathy voice) hold it
        if (voiced && heldF0 > 0.0f && p.clarity < 0.85f)          // an uncertain frame: take the octave nearest the run
        {
            float best = f0m, bd = 1e9f;
            for (float m : { 0.5f, 1.0f, 2.0f })
            {
                const float c = p.f0 * m, d = std::abs (std::log2 (c / heldF0));
                if (d < bd) { bd = d; best = c; }
            }
            f0m = best;
        }
        if (voiced) { heldF0 = f0m; holdHops = 0; }
        else if (heldF0 > 0.0f && ++holdHops <= 3 && p.rms > 3.0e-5f) { voiced = true; f0m = heldF0; }
        else heldF0 = 0.0f;
        const float loudDb = 20.0f * std::log10 (std::max (1.0e-6f, p.rms));
        lastF0 = voiced ? f0m : 0.0f;

        // windowed spectrum of the frame (for the noise part)
        double wsum2 = 0.0;
        for (int k = 0; k < kW; ++k) { spec[(size_t) k] = { frame[(size_t) k] * win[(size_t) k], 0.0f }; wsum2 += (double) win[(size_t) k] * win[(size_t) k]; }
        FFT::get (kW).perform (spec.data(), false);
        const double binHz = sr / (double) kW;
        // harmonic amplitudes by exact DFT at every harmonic (Hann window, amplitude-corrected)
        int nh = 0;
        if (voiced)
        {
            double wsum = 0.0; for (float v : win) wsum += v;
            nh = std::min (kH, (int) (0.47f * sr / f0m));
            for (int h = 1; h <= nh; ++h)
            {
                const double dw = -kTwoPiD * h * f0m / sr;
                const std::complex<double> rot (std::cos (dw), std::sin (dw));
                std::complex<double> z (1.0, 0.0), acc (0.0, 0.0);
                for (int k = 0; k < kW; ++k) { acc += (double) (frame[(size_t) k] * win[(size_t) k]) * z; z *= rot; }
                measAmp[h] = (float) (2.0 * std::abs (acc) / wsum);
            }
        }
        // noise per band from the non-harmonic bins (all bins when unvoiced): band RMS in the time domain
        for (int b = 0; b < kB; ++b)
        {
            const auto& f = band[(size_t) b];
            const int k0 = std::max (1, (int) (f.lo / binHz)), k1 = std::min (kW / 2 - 1, (int) (f.hi / binHz) + 1);
            double e = 0.0; int used = 0, total = 0;
            for (int k = k0; k <= k1; ++k)
            {
                ++total;
                if (voiced)
                {
                    const double hpos = k * binHz / f0m, frac = std::abs (hpos - std::round (hpos)) * f0m / binHz;
                    if (frac < 2.5) continue;                                     // within 2.5 bins of a harmonic
                }
                e += std::norm (spec[(size_t) k]); ++used;
            }
            if (used > 0) e *= (double) total / used;
            // Parseval with the window: one-sided energy -> time-domain variance of this band
            measNoise[b] = (float) std::sqrt (std::max (0.0, 2.0 * e * fftCal / ((double) kW * wsum2)));
        }

        const float f0out = voiced ? std::clamp (f0m * ratio, 20.0f, 0.45f * sr) : 0.0f;
        f0Cur = f0out;
        if (f0Prev <= 0.0f) { f0Prev = f0Cur; std::fill (std::begin (ampPrev), std::end (ampPrev), 0.0f); }

        if (Runner* R = useModel ? model() : nullptr)
        {
            // NEURAL: the network turns (pitch, loudness, formant) into harmonic + noise controls
            const auto& W = *R->w;
            float x[64] {}, y[1 + 256 + 256] {};
            const float f = voiced ? f0out : (lastF0 > 0 ? lastF0 : 110.0f);
            x[0] = std::clamp ((69.0f + 12.0f * std::log2 (f / 440.0f)) / 127.0f, 0.0f, 1.0f);
            x[1] = std::clamp ((loudDb + 120.0f) / 120.0f, 0.0f, 1.0f);
            if (W.nIn >= 3) x[2] = std::log2 (formant);
            R->run (x, y);
            const float amp = y[0];
            float sum = 1.0e-9f;
            const int H = std::min<int> ((int) W.nHarm, kH);
            for (int h = 0; h < H; ++h) { const bool ok = voiced && (h + 1) * f0out < 0.47f * sr; ampCur[h] = ok ? std::max (0.0f, y[1 + h]) : 0.0f; sum += ampCur[h]; }
            for (int h = 0; h < kH; ++h) ampCur[h] = h < H ? ampCur[h] / sum * amp : 0.0f;
            // model noise bands are mapped onto ours by position
            for (int b = 0; b < kB; ++b)
            {
                const int mb = std::min<int> ((int) W.nNoise - 1, b * (int) W.nNoise / kB);
                measNoise[b] = W.nNoise > 0 ? std::max (0.0f, y[1 + W.nHarm + mb]) : 0.0f;
            }
            // a model without formant conditioning: move its formants here (same envelope warp as the analysis mode)
            if (W.nIn < 3 && std::abs (formant - 1.0f) > 1.0e-3f && voiced && f0out > 0.0f)
            {
                int nhm = 0;
                for (int h = 0; h < kH && (h + 1) * f0out < 0.47f * sr; ++h) { envF[h] = (float) (h + 1) * f0out; envA[h] = std::log (ampCur[h] + 1.0e-7f); nhm = h + 1; }
                for (int h = 0; h < nhm; ++h)
                {
                    const float fe = envF[h] / formant;
                    float la;
                    if (fe <= envF[0]) la = envA[0];
                    else if (fe >= envF[nhm - 1]) la = envA[nhm - 1] - 1.3816f * std::log2 (fe / envF[nhm - 1]);
                    else { const int j = std::min (nhm - 2, (int) (fe / f0out) - 1); const float u = (fe - envF[j]) / (envF[j + 1] - envF[j]); la = envA[j] + (envA[j + 1] - envA[j]) * u; }
                    measAmp[h] = std::exp (la);
                }
                for (int h = 0; h < nhm; ++h) ampCur[h] = measAmp[h];
            }
            warpNoise (W.nIn < 3 ? formant : 1.0f);
            return;
        }

        // ANALYSIS: re-sample the measured formant envelope at the new harmonic frequencies (formant factor applied)
        if (voiced && nh > 0)
        {
            for (int h = 1; h <= nh; ++h) { envF[h - 1] = (float) h * f0m; envA[h - 1] = std::log (measAmp[h] + 1.0e-7f); }
            const float dens = std::sqrt (ratio);                     // fewer / more harmonics per formant: keep loudness
            for (int h = 0; h < kH; ++h)
            {
                const float fo = (float) (h + 1) * f0out;
                if (fo >= 0.47f * sr) { ampCur[h] = 0.0f; continue; }
                const float fe = fo / formant;                         // where this partial reads the envelope
                float la;
                if (fe <= envF[0]) la = envA[0];
                else if (fe >= envF[nh - 1]) la = envA[nh - 1] - 1.3816f * std::log2 (fe / envF[nh - 1]);   // -12 dB / octave beyond
                else
                {
                    const int j = std::min (nh - 2, (int) (fe / f0m) - 1);
                    const float u = (fe - envF[j]) / (envF[j + 1] - envF[j]);
                    la = envA[j] + (envA[j + 1] - envA[j]) * u;
                }
                ampCur[h] = std::exp (la) * dens;
            }
        }
        else std::fill (std::begin (ampCur), std::end (ampCur), 0.0f);
        warpNoise (formant);
    }

    // noise band levels (measNoise) -> noiseCur, with the noise envelope moved by the formant factor
    void warpNoise (float formant) noexcept
    {
        for (int b = 0; b < kB; ++b)
        {
            const double fsrc = band[(size_t) b].fc / formant;
            int j = 0; while (j < kB - 1 && band[(size_t) j + 1].fc < fsrc) ++j;
            const double u = j < kB - 1 ? std::clamp ((fsrc - band[(size_t) j].fc) / (band[(size_t) j + 1].fc - band[(size_t) j].fc), 0.0, 1.0) : 0.0;
            const float a = measNoise[j], c = measNoise[std::min (kB - 1, j + 1)];
            noiseCur[b] = fsrc < band[0].fc * 0.7 ? 0.0f : (float) (a + (c - a) * u);
        }
    }
};
//------------------------------------------------------------------------------ base64 (models inside presets)
inline std::string toBase64 (const std::vector<uint8_t>& d)
{
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s; s.reserve ((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3)
    {
        const uint32_t v = (uint32_t) d[i] << 16 | (i + 1 < d.size() ? (uint32_t) d[i + 1] << 8 : 0u) | (i + 2 < d.size() ? d[i + 2] : 0u);
        s += t[(v >> 18) & 63]; s += t[(v >> 12) & 63];
        s += i + 1 < d.size() ? t[(v >> 6) & 63] : '='; s += i + 2 < d.size() ? t[v & 63] : '=';
    }
    return s;
}
inline std::vector<uint8_t> fromBase64 (const std::string& s)
{
    auto val = [] (char c) -> int { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '+') return 62; if (c == '/') return 63; return -1; };
    std::vector<uint8_t> d; uint32_t acc = 0; int bits = 0;
    for (char c : s) { const int v = val (c); if (v < 0) continue; acc = acc << 6 | (uint32_t) v; bits += 6; if (bits >= 8) { bits -= 8; d.push_back ((uint8_t) (acc >> bits)); } }
    return d;
}

// a loaded model plus one runner per voice, built on the UI thread and handed to the audio thread in one piece
struct Bank
{
    std::shared_ptr<const Weights> w;
    std::vector<Runner> runners;
    Bank (std::shared_ptr<const Weights> weights, int voices) : w (std::move (weights)), runners ((size_t) voices) { for (auto& r : runners) r.bind (w); }
};
} // namespace neural
} // namespace sg
