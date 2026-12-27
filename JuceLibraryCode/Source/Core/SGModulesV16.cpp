// =============================================================================
//  Spectra Grid - v16 modules (see SGModulesV16.h). Original implementations.
// =============================================================================
#include "SGModulesV16.h"
#include "SGSpectral.h"
#include "SGBandLimited.h"

namespace sg
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]

static NodeSpec mk (std::string id, std::string name, Category cat, std::string help = {})
{ NodeSpec s; s.id = std::move (id); s.name = std::move (name); s.cat = cat; s.help = std::move (help); return s; }

static inline float fastSin (float ph01) noexcept { return std::sin (ph01 * kTwoPi); }
static inline float smooth01 (float x) noexcept { x = clampf (x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
// v16.3: saw / square from the band-limited tables (high-precision sinc read, >= 110 dB clean; was PolyBLEP, ~-40 dB)
// dt = frequency / sample rate, so the table level is chosen for that ratio
static inline float blepSaw (double ph, float dt) noexcept
{
    const auto& T = hq::ClassicTables::get();
    return hq::ClassicTables::read (T.levelFor (hq::ClassicTables::Saw, (double) std::abs (dt), 1.0), ph);
}
static inline float blepSquare (double ph, float dt, float pw) noexcept
{
    const auto& T = hq::ClassicTables::get();
    const auto& L = T.levelFor (hq::ClassicTables::Saw, (double) std::abs (dt), 1.0);
    const double w = (double) clampf (pw, 0.01f, 0.99f);
    return hq::ClassicTables::read (L, ph - w) - hq::ClassicTables::read (L, ph) + (float) (2.0 * w - 1.0);
}
static inline void adv (double& ph, double dt) noexcept { ph += dt; ph -= std::floor (ph); }
static inline float fold (float x) noexcept
{
    // triangle wavefolder into -1..1
    x = (x + 1.0f) * 0.25f;
    x -= std::floor (x);
    return 4.0f * std::abs (x - 0.5f) - 1.0f;
}
static inline float rnd01 (uint32_t& s) noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s >> 8) * (1.0f / 16777216.0f); }

// TPT state-variable filter on two floats of state; returns lp, bp, hp
struct SVFOut { float lp, bp, hp; };
static inline SVFOut svf (float x, float& ic1, float& ic2, float fc, float q, float sr) noexcept
{
    const float g = std::tan (kPi * std::min (fc, sr * 0.45f) / sr);
    const float k = 1.0f / std::max (0.05f, q);
    const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
    if (! std::isfinite (ic1) || ! std::isfinite (ic2)) { ic1 = ic2 = 0.0f; }
    return { v2, v1, x - k * v1 - v2 };
}

//==============================================================================
// Vector Synth
VectorSynthNode::VectorSynthNode (const NodeSpec& s) : Node (s) {}
void VectorSynthNode::setDrawnCycle (const std::vector<float>& cycle)
{
    drawn.setCycle (cycle);
    setParam (pBankA, (float) builtinWaveBanks().size());                  // corner A = Drawn
}

void VectorSynthNode::weights (float x, float y, float w[4]) noexcept
{
    // the diamond A (left) B (top) C (right) D (bottom) is a 45-degree square: bilinear in its own coordinates
    const float u = clampf ((x + y + 1.0f) * 0.5f, 0.0f, 1.0f), v = clampf ((x - y + 1.0f) * 0.5f, 0.0f, 1.0f);
    w[0] = (1.0f - u) * (1.0f - v); w[1] = u * (1.0f - v); w[2] = u * v; w[3] = (1.0f - u) * v;
}

void VectorSynthNode::noteOn (int v, const VoiceInfo&)
{
    auto& s = vs[(size_t) v];
    if (pi (pReset)) for (auto& p : s.ph) p = 0.0;
    s.envT = 0.0; s.released = false; s.gate = true;
}

void VectorSynthNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& s = vs[(size_t) c.voice];
    const auto& banks = builtinWaveBanks();
    if (banks.empty()) { for (int ch = 0; ch < 2; ++ch) std::fill (SG_OUT (0, ch), SG_OUT (0, ch) + c.n, 0.0f); return; }
    const float tune = p (pTune) + p (pFine) * 0.01f;
    const WaveBank* bk[4]; float pos[4]; float semi[4]; bool isDrawn[4];
    for (int k = 0; k < 4; ++k)
    {
        isDrawn[k] = pi (pBankA + k * 3) >= (int) banks.size() && drawn.ready();
        bk[k] = banks[(size_t) std::clamp (pi (pBankA + k * 3), 0, (int) banks.size() - 1)].get();
        pos[k] = p (pPosA + k * 3) * (float) std::max (0, bk[k]->numFrames() - 1);
        semi[k] = p (pSemiA + k * 3);
    }
    const int mode = pi (pEnvMode);
    const float segT = std::max (0.005f, p (pEnvRate));
    const float amt = mode == 0 ? 0.0f : p (pEnvAmt);
    float px[5], py[5];
    for (int k = 0; k < 5; ++k) { px[k] = p (pP0x + k * 2); py[k] = p (pP0y + k * 2); }
    const bool gate = c.vi ? c.vi->gate : true;
    if (! gate && s.gate) s.released = true;
    s.gate = gate;
    float lastX = 0, lastY = 0;
    for (int i = 0; i < c.n; ++i)
    {
        // vector envelope: P0 -> P1 -> P2 -> P3 -> P4, then loop P1..P4 (loop modes) or stay at P4
        float ex = px[0], ey = py[0];
        if (mode != 0)
        {
            const double segs = s.envT / segT;
            int seg = (int) segs; float t = (float) (segs - seg);
            if (seg >= 4)
            {
                const bool looping = mode == 2 || (mode == 3 && ! s.released);
                if (looping) seg = (int) (segs - 4.0) % 4;           // loop P1 -> P2 -> P3 -> P4 -> P1
                else { seg = 3; t = 1.0f; }
                if (looping)
                {
                    const int a = 1 + seg, b = 1 + ((seg + 1) % 4);
                    const float e = smooth01 (t);
                    ex = px[a] + (px[b] - px[a]) * e; ey = py[a] + (py[b] - py[a]) * e;
                }
                else { ex = px[4]; ey = py[4]; }
            }
            else
            {
                const float e = smooth01 (t);
                ex = px[seg] + (px[seg + 1] - px[seg]) * e; ey = py[seg] + (py[seg + 1] - py[seg]) * e;
            }
            s.envT += 1.0 / c.sr;
        }
        const float jx = clampf (SG_IN (1, 0)[i], -1.0f, 1.0f), jy = clampf (SG_IN (2, 0)[i], -1.0f, 1.0f);
        const float x = clampf (jx + (ex - jx) * amt, -1.0f, 1.0f), y = clampf (jy + (ey - jy) * amt, -1.0f, 1.0f);
        float w[4]; weights (x, y, w);
        const float pin = SG_IN (0, 0)[i];
        const float f = std::isfinite (pin) ? std::min (pitchToFreq (pin + tune), c.sr * 0.5f) : 0.0f;   // v22: runaway pitch input
        float acc = 0.0f;
        for (int k = 0; k < 4; ++k)
        {
            const float fk = f * std::exp2 (semi[k] / 12.0f);
            if (w[k] > 1.0e-4f && isDrawn[k]) acc += drawn.read (s.ph[k], fk, c.sr) * std::sqrt (w[k]);
            else if (w[k] > 1.0e-4f)
            {
                const int f0 = std::min ((int) pos[k], bk[k]->numFrames() - 1), f1 = std::min (f0 + 1, bk[k]->numFrames() - 1);
                const float ft = pos[k] - (float) f0;
                const auto& A = bk[k]->frames[(size_t) f0]; const auto& B = bk[k]->frames[(size_t) f1];
                float wa = 0.0f, wb = 0.0f;
                const int la = std::min (A.levelForXF (fk, c.sr, wa), A.numLevels() - 1), lb = std::min (B.levelForXF (fk, c.sr, wb), B.numLevels() - 1);
                float a, b;
                if (A.sizeOf (la) == B.sizeOf (lb))
                {
                    const int n = A.sizeOf (la);
                    hq::Coeffs kc; kc.set (s.ph[k] * (double) n);
                    a = kc.apply (A.dataOf (la), n - 1); b = kc.apply (B.dataOf (lb), n - 1);
                }
                else { a = A.read (s.ph[k], la); b = B.read (s.ph[k], lb); }
                if (wa > 0.0f && la > 0) a += (A.read (s.ph[k], la - 1) - a) * wa;     // v65: smooth level crossfade
                if (wb > 0.0f && lb > 0) b += (B.read (s.ph[k], lb - 1) - b) * wb;
                acc += (a + (b - a) * ft) * std::sqrt (w[k]);     // equal-power mix
            }
            adv (s.ph[k], fk / c.sr);
        }
        SG_OUT (0, 0)[i] = acc * 0.7f * p (pLevel);
        SG_OUT (1, 0)[i] = x; SG_OUT (2, 0)[i] = y;
        lastX = x; lastY = y;
    }
    for (int o = 0; o < 3; ++o) copyToRight (out, o, c.n);
    uiX.store (lastX, std::memory_order_relaxed); uiY.store (lastY, std::memory_order_relaxed);
    uiActive.store (1, std::memory_order_relaxed);
}

//==============================================================================
// Macro Osc
const std::vector<std::string>& MacroOscNode::engineNames()
{
    static const std::vector<std::string> n { "Virtual Analog", "Waveshaper", "2-Op FM", "Formant", "Harmonic", "Wavetable", "Chords", "Vowel",
                                              "Swarm", "Filtered Noise", "Particles", "String", "Modal", "Bass Drum", "Snare", "Hi-Hat" };
    return n;
}

MacroOscNode::MacroOscNode (const NodeSpec& s) : Node (s)
{
    for (int v = 0; v < kMaxVoices; ++v) vs[(size_t) v].rng = 0x9E3779B9u * (uint32_t) (v + 1);
}

void MacroOscNode::prepare (float sampleRate)
{
    Node::prepare (sampleRate);
    (void) builtinWaveBanks();
    const size_t n = (size_t) (sampleRate / 18.0f) + 4;
    for (auto& v : vs) if (v.dl.size() != n) { v.dl.assign (n, 0.0f); v.dw = 0; }
}

void MacroOscNode::noteOn (int v, const VoiceInfo&)
{
    auto& s = vs[(size_t) v];
    s.age = 0;
}

float MacroOscNode::renderEngine (V& v, int e, float f, float sampleRate, float H, float T, float M, bool trig, float& aux) noexcept
{
    const float dt = clampf (f / sampleRate, 0.0f, 0.45f);
    float y = 0.0f; aux = 0.0f;
    switch (e)
    {
        case 0: // virtual analog: osc 1 saw -> square (Morph, Timbre = pulse width), osc 2 detuned up to 2 octaves (Harmonics)
        {
            const float pw = 0.5f + 0.45f * (T - 0.5f) * 2.0f * 0.98f;
            const float r2 = std::exp2 (H * H * 24.0f / 12.0f) * (1.0f + 0.003f);
            const float d2 = clampf (dt * r2, 0.0f, 0.45f);
            const double p1 = v.ph[0], p2 = v.ph[1];
            const float o1 = blepSaw (p1, dt) * (1.0f - M) + blepSquare (p1, dt, pw) * M;
            const float o2 = blepSaw (p2, d2) * (1.0f - M) + blepSquare (p2, d2, pw) * M;
            y = 0.5f * (o1 + o2);
            aux = blepSquare (v.ph[2], dt * 0.5f, 0.5f);                       // sub octave
            adv (v.ph[0], dt); adv (v.ph[1], d2); adv (v.ph[2], dt * 0.5f);
            break;
        }
        case 1: // waveshaper: triangle / saw source, folded (Timbre) with asymmetry (Morph)
        {
            const float ph = (float) v.ph[0];
            const float tri = 1.0f - 4.0f * std::abs (ph - 0.5f), saw = blepSaw (ph, dt);
            const float src = tri + (saw - tri) * H;
            const float g = 1.0f + T * T * 7.0f;
            y = fold (src * g + (M - 0.5f) * 1.2f);
            aux = std::tanh (src * g);
            adv (v.ph[0], dt);
            break;
        }
        case 2: // two-operator FM: ratio (Harmonics), index (Timbre), modulator feedback (Morph)
        {
            static const float ratios[] = { 0.5f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f, 5.0f, 6.0f, 7.0f, 9.0f, 11.0f, 13.0f };
            const float r = ratios[std::clamp ((int) std::lround (H * 13.0f), 0, 13)];
            const float mod = std::sin (kTwoPi * (float) v.ph[1] + M * 1.6f * v.z[0]);
            v.z[0] = mod;
            y = std::sin (kTwoPi * (float) v.ph[0] + T * T * 8.0f * mod);
            aux = mod;
            adv (v.ph[0], dt); adv (v.ph[1], clampf (dt * r, 0.0f, 0.45f));
            break;
        }
        case 3: // formant: two windowed sine bursts per cycle (VOSIM-like): formant (Timbre), second formant ratio (Harmonics), width (Morph)
        {
            const float ph = (float) v.ph[0];
            const float ff = std::exp2 (T * 6.0f) * 1.5f;                              // formant / f0 ratio
            const float f2 = ff * (1.0f + H * 3.0f);
            const float win = std::pow (1.0f - ph, 1.0f + M * 6.0f);
            const float s1 = std::sin (kTwoPi * ph * ff) * win, s2 = std::sin (kTwoPi * ph * f2) * win;
            y = 0.7f * s1 + 0.5f * s2;
            aux = s1;
            adv (v.ph[0], dt);
            break;
        }
        case 4: // harmonic: 24 partials with a spectral bump (centre Timbre, width Morph), Harmonics = odd / even balance
        {
            const float th = kTwoPi * (float) v.ph[0];
            const float centre = 1.0f + T * 23.0f, width = 0.6f + M * 8.0f;
            float sum = 0.0f, odd = 0.0f, norm = 0.0f;
            const float s1 = std::sin (th), c1 = std::cos (th);
            float sk = s1, ck = c1;                                                    // sin(k th), cos(k th) by recurrence
            for (int k = 1; k <= 24; ++k)
            {
                if ((float) k * f > sr * 0.45f) break;
                const float d = ((float) k - centre) / width;
                float a = std::exp (-d * d);
                a *= (k & 1) ? 1.0f : (1.0f - H);
                sum += a * sk; norm += a;
                if (k & 1) odd += a * sk;
                const float nsk = sk * c1 + ck * s1, nck = ck * c1 - sk * s1; sk = nsk; ck = nck;
            }
            y = norm > 0 ? sum / std::max (1.0f, norm * 0.6f) : 0.0f;
            aux = norm > 0 ? odd / std::max (1.0f, norm * 0.6f) : 0.0f;
            adv (v.ph[0], dt);
            break;
        }
        case 5: // wavetable: bank (Harmonics), position (Timbre), lo-fi phase quantisation (Morph)
        {
            const auto& banks = builtinWaveBanks();
            if (banks.empty()) break;
            const int bi = std::clamp ((int) std::lround (H * (float) (banks.size() - 1)), 0, (int) banks.size() - 1);
            const auto& b = *banks[(size_t) bi];
            const float pos = T * (float) (b.numFrames() - 1);
            const int f0 = std::min ((int) pos, b.numFrames() - 1), f1 = std::min (f0 + 1, b.numFrames() - 1);
            double ph = v.ph[0];
            if (M > 0.02f) { const double steps = 4.0 + (1.0 - M) * (1.0 - M) * 256.0; ph = std::floor (ph * steps) / steps; }   // deliberate lo-fi
            const auto& A = b.frames[(size_t) f0]; const auto& B = b.frames[(size_t) f1];
            float wx = 0.0f;
            const int l = std::min (A.levelForXF (f * (M > 0.02f ? 4.0f : 1.0f), sr, wx), A.numLevels() - 1);
            const int lB = std::min (l, B.numLevels() - 1);
            const float a = A.readXF (ph, l, wx), c2 = B.readXF (ph, lB, lB == l ? wx : 0.0f);      // v65: smooth level crossfade
            y = a + (c2 - a) * (pos - (float) f0);
            aux = A.read (v.ph[0], l);
            adv (v.ph[0], dt);
            break;
        }
        case 6: // chords: chord type (Harmonics), inversion (Timbre), saw -> square (Morph)
        {
            static const float chords[9][4] = { { 0, 4, 7, 12 }, { 0, 3, 7, 12 }, { 0, 4, 7, 11 }, { 0, 3, 7, 10 }, { 0, 5, 7, 12 },
                                                { 0, 4, 7, 10 }, { 0, 3, 6, 9 }, { 0, 7, 12, 19 }, { 0, 4, 8, 12 } };
            const int ci = std::clamp ((int) std::lround (H * 8.0f), 0, 8);
            const int inv = std::clamp ((int) (T * 4.0f), 0, 3);
            y = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                float semis = chords[ci][k] + (k < inv ? 12.0f : 0.0f);
                const float dk = clampf (dt * std::exp2 (semis / 12.0f), 0.0f, 0.45f);
                const float ph = (float) v.ph[k];
                y += (blepSaw (ph, dk) * (1.0f - M) + blepSquare (ph, dk, 0.5f) * M) * 0.3f;
                if (k == 0) aux = blepSaw (ph, dk);
                adv (v.ph[k], dk);
            }
            break;
        }
        case 7: // vowel: glottal pulse through 3 formant band-passes, vowel (Timbre), formant shift (Harmonics), breath (Morph)
        {
            static const float F[5][3] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 300, 870, 2240 } };
            const float vp = T * 4.0f; const int a = std::min ((int) vp, 3); const float t = vp - (float) a;
            const float sh = std::exp2 ((H - 0.5f) * 1.5f);
            const float ph = (float) v.ph[0];
            const float glottal = (ph < 0.6f ? std::sin (kPi * ph / 0.6f) : 0.0f) * 2.0f - 1.2f + rnd01 (v.rng) * M * 0.8f;
            y = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                const float fc = (F[a][k] + (F[a + 1][k] - F[a][k]) * t) * sh;
                y += svf (glottal, v.z[k * 2], v.z[k * 2 + 1], fc, 6.0f + (float) k * 2.0f, sr).bp * (k == 0 ? 1.0f : 0.6f);
            }
            y *= 0.35f;
            aux = glottal * 0.5f;
            adv (v.ph[0], dt);
            break;
        }
        case 8: // swarm: 8 drifting saws, spread (Harmonics), drift (Timbre), saw -> soft (Morph)
        {
            y = 0.0f; aux = 0.0f;
            for (int k = 0; k < 8; ++k)
            {
                v.z[k] += (rnd01 (v.rng) - 0.5f) * 0.002f * (0.2f + T * 4.0f);
                v.z[k] = clampf (v.z[k] * 0.9995f, -1.0f, 1.0f);
                const float det = ((float) k - 3.5f) / 3.5f * H * H * 0.6f + v.z[k] * H * 0.15f;
                const float dk = clampf (dt * std::exp2 (det / 12.0f * 12.0f / 12.0f), 0.0f, 0.45f);
                const float ph = (float) v.ph[k];
                const float sw = blepSaw (ph, dk), sn = std::sin (kTwoPi * ph);
                y += (sw + (sn - sw) * M) * 0.22f;
                if (k < 4) aux += sn * 0.3f;
                adv (v.ph[k], dk);
            }
            break;
        }
        case 9: // filtered noise: cutoff around the note (Timbre), resonance (Harmonics), LP -> BP -> HP (Morph)
        {
            const float nz = rnd01 (v.rng) * 2.0f - 1.0f;
            const float fc = clampf (f * std::exp2 ((T - 0.5f) * 8.0f), 20.0f, sr * 0.45f);
            const auto o = svf (nz, v.z[0], v.z[1], fc, 0.5f + H * H * 20.0f, sr);
            y = M < 0.5f ? o.lp + (o.bp - o.lp) * M * 2.0f : o.bp + (o.hp - o.bp) * (M - 0.5f) * 2.0f;
            aux = svf (nz, v.z[2], v.z[3], fc * 2.0f, 0.5f + H * H * 20.0f, sr).bp;
            break;
        }
        case 10: // particles: random impulses ringing in resonators near the note, density (Timbre), pitch spread (Harmonics), diffusion (Morph)
        {
            const float dens = T * T * 0.02f + 0.0002f;
            float imp = 0.0f;
            if (rnd01 (v.rng) < dens) { imp = rnd01 (v.rng) * 2.0f - 1.0f; v.hold = f * std::exp2 ((rnd01 (v.rng) - 0.5f) * H * 4.0f); }
            const float fc = clampf (v.hold > 0.0f ? v.hold : f, 20.0f, sr * 0.45f);
            y = svf (imp * 8.0f, v.z[0], v.z[1], fc, 30.0f, sr).bp;
            // a short allpass chain for diffusion
            float d = y;
            for (int k = 0; k < 3; ++k) { const float g = 0.5f * M; const float o = -g * d + v.z[4 + k]; v.z[4 + k] = d + g * o; d = o; }
            aux = imp;
            y = y + (d - y) * M;
            break;
        }
        case 11: // string (Karplus-Strong): pluck position (Harmonics), brightness (Timbre), decay (Morph)
        {
            const int N = (int) v.dl.size();
            if (N < 8) break;
            const float len = clampf (sr / std::max (f, 20.0f), 2.0f, (float) N - 2.0f);
            if (trig)
            {
                const int L = (int) len;
                const int pluck = 1 + (int) (H * (float) (L - 2) * 0.5f);
                float lp = 0.0f;
                for (int i = 0; i < L; ++i)
                {
                    lp += (rnd01 (v.rng) * 2.0f - 1.0f - lp) * (0.1f + T * 0.9f);
                    v.dl[(size_t) ((v.dw - i + N) % N)] = lp - v.dl[(size_t) ((v.dw - i - pluck + 2 * N) % N)] * 0.5f;
                }
            }
            const float rp = (float) v.dw - len;
            const float rpw = rp < 0 ? rp + (float) N : rp;
            const int i0 = (int) rpw; const float fr = rpw - (float) i0;
            const float a = v.dl[(size_t) (i0 % N)], b = v.dl[(size_t) ((i0 + 1) % N)];
            const float s = a + (b - a) * fr;
            const float damp = 0.2f + 0.8f * T;
            v.z[0] += (s - v.z[0]) * damp;
            const float fb = 0.990f + 0.0099f * M;
            v.dl[(size_t) v.dw] = v.z[0] * fb;
            v.dw = (v.dw + 1) % N;
            y = s; aux = v.z[0];
            break;
        }
        case 12: // modal: 8 struck modes; material (Harmonics: harmonic -> bar -> bell), mallet brightness (Timbre), decay (Morph)
        {
            static const float sets[3][8] = { { 1, 2, 3, 4, 5, 6, 7, 8 }, { 1, 2.756f, 5.404f, 8.933f, 13.34f, 18.64f, 24.81f, 31.87f },
                                              { 1, 1.505f, 1.983f, 2.507f, 2.91f, 3.42f, 4.05f, 4.86f } };
            const float hs = H * 2.0f; const int a = std::min ((int) hs, 1); const float t = hs - (float) a;
            const float t60 = 0.05f + M * M * 6.0f;
            y = 0.0f; aux = 0.0f;
            for (int k = 0; k < 8; ++k)
            {
                const float ratio = sets[a][k] + (sets[a + 1][k] - sets[a][k]) * t;
                const float fk = f * ratio;
                float& re = v.z[k * 2]; float& im = v.z[k * 2 + 1];
                if (trig) { const float amp = std::pow ((float) (k + 1), -2.0f + T * 2.2f); re += amp; }
                if (fk >= sr * 0.45f) { re = im = 0.0f; continue; }
                const float R = std::exp (-6.9078f / (t60 / std::sqrt (ratio) * sr));
                const float w = kTwoPi * fk / sr;
                const float cr = R * std::cos (w), ci = R * std::sin (w);
                const float nr = re * cr - im * ci, ni = re * ci + im * cr;
                re = nr; im = ni;
                y += im * 0.5f;
                if (k == 0) aux = im;
            }
            break;
        }
        case 13: // bass drum: punch (Harmonics: pitch envelope), tone (Timbre: click + drive), decay (Morph)
        {
            if (trig) { v.env = 1.0f; v.pitchEnv = 1.0f; v.z[0] = 1.0f; }
            v.pitchEnv *= std::exp (-1.0f / (0.012f * sr));
            v.env *= std::exp (-1.0f / ((0.05f + M * M * 1.5f) * sr));
            const float fk = f * (1.0f + H * 6.0f * v.pitchEnv);
            const float body = std::sin (kTwoPi * (float) v.ph[0]);
            v.z[0] *= std::exp (-1.0f / (0.002f * sr));
            const float click = (rnd01 (v.rng) * 2.0f - 1.0f) * v.z[0] * T;
            y = std::tanh ((body * v.env + click) * (1.0f + T * 3.0f));
            aux = body * v.env;
            adv (v.ph[0], clampf (fk / sr, 0.0f, 0.45f));
            return y;
        }
        case 14: // snare: snappy (Harmonics: noise), tone (Timbre: mode balance), decay (Morph)
        {
            if (trig) { v.env = 1.0f; v.pitchEnv = 1.0f; }
            v.env *= std::exp (-1.0f / ((0.04f + M * M * 0.6f) * sr));
            v.pitchEnv *= std::exp (-1.0f / ((0.015f + M * 0.1f) * sr));
            const float m1 = std::sin (kTwoPi * (float) v.ph[0]), m2 = std::sin (kTwoPi * (float) v.ph[1]);
            const float tone = (m1 * (1.0f - T * 0.6f) + m2 * (0.4f + T * 0.6f)) * v.pitchEnv;
            const float nz = svf (rnd01 (v.rng) * 2.0f - 1.0f, v.z[0], v.z[1], std::min (sr * 0.4f, f * 12.0f + 2000.0f), 0.8f, sr).bp;
            y = tone * 0.8f + nz * H * 1.6f * v.env;
            aux = nz * v.env;
            adv (v.ph[0], clampf (f / sr, 0.0f, 0.45f)); adv (v.ph[1], clampf (f * 1.47f / sr, 0.0f, 0.45f));
            return y;
        }
        case 15: // hi-hat: metal <-> noise (Harmonics), brightness (Timbre), decay (Morph)
        {
            if (trig) v.env = 1.0f;
            v.env *= std::exp (-1.0f / ((0.01f + M * M * 0.8f) * sr));
            static const float r[6] = { 2.0f, 3.0f, 4.16f, 5.43f, 6.79f, 8.21f };
            float metal = 0.0f;
            for (int k = 0; k < 6; ++k) { metal += ((float) v.ph[k] < 0.5f ? 1.0f : -1.0f); adv (v.ph[k], clampf (f * r[k] * 1.7f / sr, 0.0f, 0.45f)); }
            const float src = metal * (1.0f - H) * 0.2f + (rnd01 (v.rng) * 2.0f - 1.0f) * H;
            const float fc = std::min (sr * 0.45f, 3000.0f + T * 9000.0f);
            const float hp = svf (src, v.z[0], v.z[1], fc, 1.2f, sr).hp;
            y = hp * v.env;
            aux = svf (src, v.z[2], v.z[3], fc, 2.0f, sr).bp * v.env;
            return y;
        }
        default: break;
    }
    return y;
}

void MacroOscNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& v = vs[(size_t) c.voice];
    const int e = std::clamp (pi (pModel), 0, 15);
    const float tune = p (pTune) + p (pFine) * 0.01f;
    const bool lpgOn = pi (pLPG) == 1;
    const float decay = p (pDecay), color = p (pColor), auxMix = p (pAuxMix), lvl = p (pLevel);
    const bool perc = e >= 11;
    for (int i = 0; i < c.n; ++i)
    {
        const float g = SG_IN (1, 0)[i];
        const bool trig = (g > 0.0f && v.prevGate <= 0.0f) || (v.age == 0 && i == 0 && g > 0.0f);
        v.prevGate = g;
        const float f = pitchToFreq (SG_IN (0, 0)[i] + tune);
        const float H = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f), T = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f), M = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
        float aux = 0.0f;
        float y = renderEngine (v, e, f, c.sr, H, T, M, trig, aux);
        // low-pass gate: struck by the gate, decays; Color = how much it closes the filter as well as the level
        if (lpgOn && ! perc)
        {
            if (trig) v.lpg = 1.0f;
            v.lpg *= std::exp (-1.0f / ((0.02f + decay * decay * 4.0f) * c.sr));
            const float fc = 30.0f + v.lpg * v.lpg * 18000.0f;
            const float coef = 1.0f - std::exp (-kTwoPi * std::min (fc, c.sr * 0.45f) / c.sr);
            v.z[15] += (y - v.z[15]) * coef;
            y = (y + (v.z[15] - y) * color) * v.lpg;
            aux *= v.lpg;
        }
        if (! std::isfinite (y))
        {
            y = 0.0f;
            for (auto& z : v.z) z = 0.0f;
            std::fill (v.dl.begin(), v.dl.end(), 0.0f);
            v.env = v.lpg = v.pitchEnv = 0.0f;
        }
        if (! std::isfinite (aux)) aux = 0.0f;
        const float o = (y + (aux - y) * auxMix) * lvl;
        SG_OUT (0, 0)[i] = o;
        SG_OUT (1, 0)[i] = aux * lvl;
        if ((i & 3) == 0) { const int w = scopeW.load (std::memory_order_relaxed); scopeBuf[w & 127] = o; scopeW.store (w + 1, std::memory_order_relaxed); }
        ++v.age;
    }
    copyToRight (out, 0, c.n); copyToRight (out, 1, c.n);
    uiEngine.store (e, std::memory_order_relaxed);
    uiEnv.store (lpgOn && ! perc ? v.lpg : (perc ? v.env : 1.0f), std::memory_order_relaxed);
}

//==============================================================================
// Tidal Modulator
TidalModNode::TidalModNode (const NodeSpec& s) : Node (s) {}

float TidalModNode::shapeAt (float ph, float shape, float slope, float smooth) noexcept
{
    const float a = clampf (slope, 0.01f, 0.99f);
    float x = ph < a ? ph / a : 1.0f - (ph - a) / (1.0f - a);
    // shape: exponential (0) .. linear (0.5) .. logarithmic (1)
    if (shape < 0.5f) x = std::pow (x, std::exp2 ((0.5f - shape) * 6.0f));
    else x = 1.0f - std::pow (1.0f - x, std::exp2 ((shape - 0.5f) * 6.0f));
    if (smooth > 0.5f) x = 0.5f + 0.5f * fold ((x * 2.0f - 1.0f) * (1.0f + (smooth - 0.5f) * 8.0f));
    return x;
}

void TidalModNode::noteOn (int v, const VoiceInfo&)
{
    auto& s = vs[(size_t) v];
    for (auto& p : s.ph) p = 0.0;
    s.running = true;
}

void TidalModNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& s = vs[(size_t) c.voice];
    const int mode = pi (pMode);                     // 0 AD, 1 Cycle, 2 AR
    static const float rangeMul[] = { 0.1f, 1.0f, 20.0f };
    const float rm = rangeMul[std::clamp (pi (pRange), 0, 2)];
    const int om = pi (pOutMode);
    const float shift = p (pShift);
    const bool bip = pi (pBipolar) == 1;
    float last[4] {};
    bool eoc = false;
    for (int i = 0; i < c.n; ++i)
    {
        const float trig = SG_IN (0, 0)[i];
        const bool rise = trig > 0.5f && s.prevTrig <= 0.5f;
        s.prevTrig = trig;
        if (rise) { for (auto& p : s.ph) p = 0.0; s.running = true; }
        const float freq = std::max (0.0005f, SG_IN (2, 0)[i]) * rm * std::exp2 ((SG_IN (1, 0)[i] - 60.0f) / 12.0f);
        const float shape = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f), slope = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f), smooth = clampf (SG_IN (5, 0)[i], 0.0f, 1.0f);
        eoc = false;
        for (int k = 0; k < 4; ++k)
        {
            // per-output variation
            float fk = freq, slk = slope, amp = 1.0f, phOff = 0.0f;
            if (om == 0) phOff = (float) k * shift * 0.25f;
            else if (om == 1) amp = 1.0f - shift * (float) k / 3.0f;
            else if (om == 2) fk = freq * std::pow ((float) (k + 1), shift);
            else slk = clampf (slope + ((float) k - 1.5f) * shift * 0.3f, 0.0f, 1.0f);
            double& ph = s.ph[k];
            float pv;
            if (mode == 1) pv = wrap01 ((float) ph + phOff);
            else pv = clampf ((float) ph + phOff, 0.0f, 1.0f);
            // AR: hold at the top while the gate is high
            if (mode == 2 && trig > 0.5f && pv >= slk) pv = clampf (slk, 0.0f, 1.0f);
            float y = shapeAt (pv, shape, slk, smooth);
            if (mode != 1 && ! s.running) y = 0.0f;
            // smoothness below 0.5: low-pass relative to the frequency
            if (smooth < 0.5f)
            {
                const float fc = fk * std::exp2 ((smooth) * 14.0f) * 2.0f;
                const float coef = 1.0f - std::exp (-kTwoPi * std::min (fc, c.sr * 0.45f) / c.sr);
                s.lp[k] += (y - s.lp[k]) * coef;
                y = s.lp[k];
            }
            else s.lp[k] = y;
            y *= amp;
            SG_OUT (k, 0)[i] = bip ? y * 2.0f - 1.0f : y;
            last[k] = y;
            const bool holding = mode == 2 && trig > 0.5f && (float) ph >= slk;
            if (! holding)
            {
                const double before = ph;
                ph += (double) fk / c.sr;
                if (mode == 1) { if (ph >= 1.0) { ph -= std::floor (ph); if (k == 0) eoc = true; } }
                else if (ph >= 1.0) { ph = 1.0; if (k == 0 && before < 1.0) eoc = true; }
            }
        }
        if (eoc) s.eocLeft = std::max (1, (int) (c.sr * 0.002f));
        SG_OUT (4, 0)[i] = s.eocLeft > 0 ? 1.0f : 0.0f;
        if (s.eocLeft > 0) --s.eocLeft;
    }
    for (int o = 0; o < 5; ++o) copyToRight (out, o, c.n);
    for (int k = 0; k < 4; ++k) { uiPhase[k].store ((float) wrap01 ((float) s.ph[k]), std::memory_order_relaxed); uiOut[k].store (last[k], std::memory_order_relaxed); }
}

//==============================================================================
// Random Sampler
const std::vector<std::string>& RandomSamplerNode::scaleNames()
{
    static const std::vector<std::string> n { "Chromatic", "Major", "Minor", "Pentatonic", "Minor Pentatonic", "Dorian", "Whole Tone", "Octaves" };
    return n;
}

static const std::vector<int>& scaleDegrees (int s)
{
    static const std::vector<std::vector<int>> d { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 },
                                                   { 0, 2, 4, 7, 9 }, { 0, 3, 5, 7, 10 }, { 0, 2, 3, 5, 7, 9, 10 }, { 0, 2, 4, 6, 8, 10 }, { 0 } };
    return d[(size_t) std::clamp (s, 0, (int) d.size() - 1)];
}

RandomSamplerNode::RandomSamplerNode (const NodeSpec& s) : Node (s)
{
    for (int v = 0; v < kMaxVoices; ++v) vs[(size_t) v].rng = 0xA5A5A5u + 7919u * (uint32_t) v;
}

float RandomSamplerNode::distribute (float u, float spread, float bias) noexcept
{
    u = clampf (u, 1.0e-4f, 1.0f - 1.0e-4f);
    if (spread <= 0.001f) return bias;
    const float z = std::log (u / (1.0f - u));                     // logistic: a bell around 0
    if (spread <= 0.5f) return clampf (bias + z * spread * 0.12f, 0.0f, 1.0f);
    const float wide = clampf (bias + z * 0.06f + (u - 0.5f) * (spread - 0.5f) * 2.0f, 0.0f, 1.0f);   // towards uniform
    const float t = (spread - 0.85f) / 0.15f;
    if (t <= 0.0f) return wide;
    const float two = u < 1.0f - bias ? 0.0f : 1.0f;               // the two extremes, weighted by bias
    return wide + (two - wide) * clampf (t, 0.0f, 1.0f);
}

void RandomSamplerNode::noteOn (int, const VoiceInfo&) {}

void RandomSamplerNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& s = vs[(size_t) c.voice];
    const float rate = p (pRate);
    const float tBias = p (pTBias), jit = p (pTJitter), deja = clampf (SG_IN (1, 0)[0], 0.0f, 1.0f);
    const int len = std::clamp (pi (pLength), 1, 16);
    const float spread = clampf (SG_IN (2, 0)[0], 0.0f, 1.0f), bias = clampf (SG_IN (3, 0)[0], 0.0f, 1.0f), steps = p (pXSteps);
    const int scale = pi (pScale), xr = pi (pXRange);
    const float semisRange = xr == 0 ? 12.0f : xr == 1 ? 24.0f : 48.0f;
    const auto& deg = scaleDegrees (scale);
    const int gateLen = std::max (1, (int) (c.sr * 0.01f));
    for (int i = 0; i < c.n; ++i)
    {
        bool tick = false;
        const float ck = SG_IN (0, 0)[i];
        if (ck > 0.5f && s.prevClk <= 0.5f) tick = true;
        s.prevClk = ck;
        if (rate > 0.0f)
        {
            s.clk += (double) rate * (double) s.nextJitter / c.sr;
            if (s.clk >= 1.0) { s.clk -= 1.0; tick = true; s.nextJitter = std::exp2 ((rnd01 (s.rng) - 0.5f) * 2.0f * jit); }
        }
        if (tick)
        {
            // deja vu: replay the stored random numbers of this loop step, or roll new ones
            float u[4];
            const int pos = s.loopPos;
            if (s.loopFilled[pos] && rnd01 (s.rng) < deja) for (int k = 0; k < 4; ++k) u[k] = s.loopU[pos][k];
            else { for (int k = 0; k < 4; ++k) { u[k] = rnd01 (s.rng); s.loopU[pos][k] = u[k]; } s.loopFilled[pos] = true; }
            s.loopPos = (pos + 1) % len;
            s.t1On = u[0] >= tBias;  s.t2On = ! s.t1On;
            s.gateLeft = gateLen;
            for (int k = 0; k < 3; ++k)
            {
                float x = distribute (u[k + 1], spread, bias);
                s.x[k] = x;
            }
            const int w = uiHistW.load (std::memory_order_relaxed);
            uiHist[w & 31].store (s.x[0], std::memory_order_relaxed);
            uiHistW.store (w + 1, std::memory_order_relaxed);
            uiLoopPos.store (s.loopPos, std::memory_order_relaxed);
        }
        const bool g = s.gateLeft > 0;
        if (s.gateLeft > 0) --s.gateLeft;
        SG_OUT (0, 0)[i] = g && s.t1On ? 1.0f : 0.0f;
        SG_OUT (1, 0)[i] = g && s.t2On ? 1.0f : 0.0f;
        SG_OUT (2, 0)[i] = g ? 1.0f : 0.0f;
        // Steps: below 0.5 = glide between values, above 0.5 = raw / quantised
        const float slew = steps < 0.5f ? (0.5f - steps) * 2.0f : 0.0f;
        const float coef = slew > 0.0f ? 1.0f - std::exp (-1.0f / (slew * slew * 0.5f * c.sr + 1.0f)) : 1.0f;
        for (int k = 0; k < 3; ++k)
        {
            float& st = s.glide[k];
            st += (s.x[k] - st) * coef;
            const float v = xr == 0 ? st : (st * 2.0f - 1.0f) * (xr == 2 ? 2.0f : 1.0f);
            SG_OUT (3 + k, 0)[i] = v;
        }
        // pitch from X1: semitones around C4, quantised to the scale when Steps is above 0.5
        float semis = (s.glide[0] * 2.0f - 1.0f) * semisRange * 0.5f;
        if (steps > 0.5f)
        {
            const int oct = (int) std::floor (semis / 12.0f);
            const float within = semis - (float) oct * 12.0f;
            int best = deg[0]; float bd = 99.0f;
            const int useN = steps > 0.85f ? std::min<int> (3, (int) deg.size()) : (int) deg.size();
            for (int q = 0; q < useN; ++q) { const float d = std::abs (within - (float) deg[(size_t) q]); if (d < bd) { bd = d; best = deg[(size_t) q]; } }
            if (std::abs (within - 12.0f) < bd) best = 12;
            semis = (float) (oct * 12 + best);
        }
        SG_OUT (6, 0)[i] = 60.0f + semis;
    }
    for (int o = 0; o < 7; ++o) copyToRight (out, o, c.n);
}

//==============================================================================
// Topographic Drums: 9 hand-made patterns on a 3 x 3 map (intensity 0..9 per 16th, 32 steps), interpolated
namespace topo
{
// [node][instrument] : 32 characters '0'..'9'
static const char* kMap[9][3] = {
    // 0 four on the floor
    { "90009000900090009000900090009000", "00009000000090000000900000009000", "05050505050505050505050505050505" },
    // 1 house: off-beat hats, claps on 2 and 4
    { "90009000900090009000900090009000", "00009000000090000000900000009070", "00900090009000900090009000900099" },
    // 2 techno rolling
    { "90009000900090409000900090009030", "00000000900000000000000090000030", "37373737373737373737373737373737" },
    // 3 breakbeat
    { "90000090009000009000009000300000", "00009000000090300000900000009000", "70707070707070707070707070707070" },
    // 4 hip-hop / half time
    { "90000000009000009000000000903000", "00000000900000000000000090000000", "70507050705070507050705070507050" },
    // 5 drum and bass
    { "90000000009000000000900000000000", "00009000000000300000900000000040", "50505050505050505050505050505050" },
    // 6 shuffle / swing
    { "90000090900000909000009090000090", "00009000000090060000900000009006", "90609060906090609060906090609060" },
    // 7 sparse / ambient
    { "90000000000000005000000000000000", "00000000000000009000000000000000", "30000300003000003000030000300000" },
    // 8 busy / electro
    { "90090090009009009009009000900900", "00009000000090900000900000009090", "99799979997999799979997999799979" },
};
}

TopoDrumsNode::TopoDrumsNode (const NodeSpec& s) : Node (s) {}

int TopoDrumsNode::intensity (int inst, int step, float x, float y) noexcept
{
    inst = std::clamp (inst, 0, 2); step = ((step % 32) + 32) % 32;
    const float gx = clampf (x, 0.0f, 1.0f) * 2.0f, gy = clampf (y, 0.0f, 1.0f) * 2.0f;
    const int x0 = std::min ((int) gx, 1), y0 = std::min ((int) gy, 1);
    const float tx = gx - (float) x0, ty = gy - (float) y0;
    auto at = [inst, step] (int cx, int cy) { return (float) (topo::kMap[cy * 3 + cx][inst][step] - '0') * 28.0f; };
    const float a = at (x0, y0), b = at (x0 + 1, y0), c = at (x0, y0 + 1), d = at (x0 + 1, y0 + 1);
    return (int) std::lround ((a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty);
}

void TopoDrumsNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    const int src = pi (pClockSrc);                    // 0 host tempo, 1 internal rate, 2 clock input
    const float swing = p (pSwing);
    const int gateLen = std::max (1, (int) (c.sr * 0.008f));
    for (int i = 0; i < c.n; ++i)
    {
        bool tick = false;
        const float ck = SG_IN (0, 0)[i];
        const float rs = SG_IN (1, 0)[i];
        if (src == 2) { if (ck > 0.5f && prevClk <= 0.5f) tick = true; }
        else
        {
            double pos;    // position in 16ths
            if (src == 0) pos = (c.gi->ppq + c.gi->bpm / 60.0 / (double) c.sr * i) * 4.0;
            else { freePh += (double) p (pRate) / 60.0 * 4.0 / c.sr; pos = freePh; }
            // swing delays every second 16th
            const double base = std::floor (pos);
            const double frac = pos - base;
            const bool odd = ((long long) base & 1) != 0;
            const double edge = odd ? swing * 0.5 : 0.0;
            const double prev = ppqPrev;
            if (prev > -1.0)
            {
                const double pb = std::floor (prev), pf = prev - pb;
                const bool sameStep = pb == base;
                const bool crossed = sameStep ? (pf < edge && frac >= edge) : (frac >= edge);
                if (crossed && (sameStep || pos > prev)) tick = true;
            }
            ppqPrev = pos;
            if (tick) step = (int) ((long long) base % 32);
        }
        prevClk = ck;
        if (rs > 0.5f && prevReset <= 0.5f) { step = 0; freePh = 0.0; }
        prevReset = rs;
        if (tick)
        {
            if (src == 2) step = (step + 1) % 32;
            const float mx = clampf (SG_IN (2, 0)[i], 0.0f, 1.0f), my = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
            const float chaos = clampf (SG_IN (4, 0)[i], 0.0f, 1.0f);
            if (step == 0) for (auto& o : chaosOffset) o = (rnd01 (rng) - 0.5f) * chaos * 120.0f;
            int hits = 0;
            bool accent = false;
            for (int k = 0; k < 3; ++k)
            {
                const float dens = p (pDensBD + k);
                const float inten = (float) intensity (k, step, mx, my) + chaosOffset[k] * (rnd01 (rng) - 0.3f);
                const float thr = (1.0f - dens) * 255.0f;
                if (dens > 0.0f && inten > thr) { gateLeft[k] = gateLen; hits |= 1 << k; if (inten > 215.0f && k < 2) accent = true; }
            }
            if (accent) gateLeft[3] = gateLen;
            uiStep.store (step, std::memory_order_relaxed);
            uiHits.store (hits, std::memory_order_relaxed);
        }
        for (int k = 0; k < 4; ++k) { SG_OUT (k, 0)[i] = gateLeft[k] > 0 ? 1.0f : 0.0f; if (gateLeft[k] > 0) --gateLeft[k]; }
    }
    for (int o = 0; o < 4; ++o) copyToRight (out, o, c.n);
}

//==============================================================================
// Meta Modulator
const std::vector<std::string>& MetaModNode::algoNames()
{
    static const std::vector<std::string> n { "Crossfade", "Cross-fold", "Diode ring", "Ring / AM", "XOR bits", "Comparator", "Vocoder", "Envelope AM" };
    return n;
}

MetaModNode::MetaModNode (const NodeSpec& s) : Node (s) {}

void MetaModNode::prepare (float sampleRate)
{
    Node::prepare (sampleRate);
    for (int b = 0; b < 8; ++b) bandG[b] = 150.0f * std::pow (40.0f, (float) b / 7.0f);
}

static inline float diode (float x) noexcept { x = std::max (0.0f, x - 0.1f); return x * x * 1.5f; }

void MetaModNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& v = vs[(size_t) c.voice];
    const bool intOsc = pi (pIntOsc) == 1;
    const int shape = pi (pIntShape);
    const float l1 = p (pLevel1), l2 = p (pLevel2);
    for (int i = 0; i < c.n; ++i)
    {
        float a = SG_IN (0, 0)[i] * l1;
        const float b = SG_IN (1, 0)[i] * l2;
        if (intOsc)
        {
            const float f = pitchToFreq (SG_IN (4, 0)[i] + p (pIntTune));
            const float dt = clampf (f / c.sr, 0.0f, 0.45f), ph = (float) v.ph;
            const double phd = v.ph;
            a = (shape == 0 ? fastSin (ph)
                 : shape == 1 ? hq::ClassicTables::read (hq::ClassicTables::get().levelFor (hq::ClassicTables::Triangle, (double) dt, 1.0), phd)
                 : shape == 2 ? blepSaw (phd, dt) : blepSquare (phd, dt, 0.5f)) * l1;
            adv (v.ph, dt);
        }
        const float algo = clampf (SG_IN (2, 0)[i], 0.0f, 7.0f), t = clampf (SG_IN (3, 0)[i], 0.0f, 1.0f);
        const int a0 = std::min ((int) algo, 6); const float mix = algo - (float) a0;
        float r[2];
        for (int q = 0; q < 2; ++q)
        {
            const int al = std::min (a0 + q, 7);
            float y = 0.0f;
            switch (al)
            {
                case 0: { const float g = t * kPi * 0.5f; y = a * std::cos (g) + b * std::sin (g); break; }
                case 1: y = fold ((a + b) * (1.0f + t * 4.0f)); break;
                case 2: { const float d = 1.0f + t * 3.0f; y = (diode (d * (a + b)) - diode (d * (a - b)) - diode (-d * (a + b)) + diode (-d * (a - b))) * (0.6f / (d * d)); break; }
                case 3: y = a * (b * (1.0f - t) + (0.5f + 0.5f * b) * t); break;
                case 4:
                {
                    const int bits = 2 + (int) (t * 14.0f);
                    const float sc = (float) ((1 << (bits - 1)) - 1);
                    const int ia = (int) std::lround (clampf (a, -1.0f, 1.0f) * sc), ib = (int) std::lround (clampf (b, -1.0f, 1.0f) * sc);
                    y = (float) (ia ^ ib) / sc;
                    y = clampf (y, -1.0f, 1.0f);
                    break;
                }
                case 5: { const float hi = std::max (a, b), lo = std::min (a, b); y = hi + (lo - hi) * t + (a > b ? 0.0f : t * 0.0f); break; }
                case 6:
                {
                    // 8-band vocoder: the modulator's band envelopes shape the carrier's bands
                    const float rel = std::exp (-1.0f / ((0.005f + t * 0.2f) * c.sr));
                    y = 0.0f;
                    for (int k = 0; k < 8; ++k)
                    {
                        auto& bd = v.bands[k];
                        const float mb = svf (b, bd.ic1, bd.ic2, bandG[k], 4.0f, c.sr).bp;
                        const float cb = svf (a, bd.jc1, bd.jc2, bandG[k], 4.0f, c.sr).bp;
                        const float e = std::abs (mb);
                        bd.env = e > bd.env ? e : bd.env * rel + e * (1.0f - rel);
                        y += cb * bd.env * 0.6f;
                    }
                    break;
                }
                default:
                {
                    // envelope AM: the carrier follows the modulator's level (Timbre = release)
                    const float e = std::abs (b);
                    const float rel = std::exp (-1.0f / ((0.003f + t * 0.3f) * c.sr));
                    v.fold = e > v.fold ? e : v.fold * rel;
                    y = a * clampf (v.fold * 1.5f, 0.0f, 1.5f);
                    break;
                }
            }
            r[q] = y;
        }
        float y = r[0] + (r[1] - r[0]) * mix;
        if (! std::isfinite (y)) y = 0.0f;
        y = std::abs (y) < 1.0f ? y : std::tanh (y);         // soft safety limit for hot inputs
        SG_OUT (0, 0)[i] = y;
        SG_OUT (1, 0)[i] = 0.5f * (a + b);
        if ((i & 15) == 0) { const int w = scopeW.load (std::memory_order_relaxed); scopeA[w & 63] = a; scopeB[w & 63] = b; scopeW.store (w + 1, std::memory_order_relaxed); }
    }
    copyToRight (out, 0, c.n); copyToRight (out, 1, c.n);
}

//==============================================================================
// Segment Generator
SegmentGenNode::SegmentGenNode (const NodeSpec& s) : Node (s) {}

void SegmentGenNode::noteOn (int v, const VoiceInfo&)
{
    auto& s = vs[(size_t) v];
    s.seg = 0; s.t = 0.0; s.from = s.value;
}

void SegmentGenNode::process (const Ctx& c, const float* const* in, float* const* out)
{
    auto& s = vs[(size_t) c.voice];
    const int sus = pi (pSustain) - 1;                 // -1 none
    const int loop = pi (pLoop);                       // 0 off, 1 loop all, 2 loop until release
    const float scale = p (pTimeScale);
    bool eoc = false;
    for (int i = 0; i < c.n; ++i)
    {
        const float g = SG_IN (0, 0)[i];
        if (g > 0.5f && s.prevGate <= 0.5f) { s.seg = 0; s.t = 0.0; s.from = s.value; }
        if (g <= 0.5f && s.prevGate > 0.5f && sus >= 0 && s.seg >= 0 && s.seg <= sus) { s.seg = sus + 1; s.t = 0.0; s.from = s.value; }
        s.prevGate = g;
        eoc = false;
        const float tmul = scale * std::exp2 (SG_IN (1, 0)[i]);
        int guard = 0;
        while (s.seg >= 0 && s.seg < kSeg && guard++ < kSeg + 1)
        {
            const int typeS = pi (typ (s.seg));                 // 0 Ramp, 1 Step (jump + hold), 2 End
            if (typeS == 2)                                      // End: the cycle is over
            {
                eoc = true;
                if (s.seg > 0 && (loop == 1 || (loop == 2 && g > 0.5f))) { s.seg = 0; s.t = 0.0; s.from = s.value; continue; }
                s.seg = -1; break;
            }
            const float target = p (lvl (s.seg));
            const float dur = std::max (0.0005f, p (tim (s.seg)) * 0.001f * tmul);
            if (s.seg == sus && g > 0.5f && s.t >= dur) { s.value = target; break; }      // hold at the sustain segment
            if (s.t < dur)
            {
                const float x = (float) (s.t / dur);
                if (typeS == 1) s.value = target;
                else
                {
                    const float sh = p (shp (s.seg));
                    const float e = sh == 0.0f ? x : (std::exp (sh * 5.0f * x) - 1.0f) / (std::exp (sh * 5.0f) - 1.0f);
                    s.value = s.from + (target - s.from) * e;
                }
                s.t += 1.0 / c.sr;
                break;
            }
            // segment done
            s.value = target;
            if (s.seg == sus && g > 0.5f) break;
            s.from = s.value; s.t = 0.0;
            ++s.seg;
            if (s.seg >= kSeg)
            {
                eoc = true;
                if (loop == 1 || (loop == 2 && g > 0.5f)) s.seg = 0; else { s.seg = -1; break; }
            }
        }
        SG_OUT (0, 0)[i] = s.value;
        if (eoc) s.eocLeft = std::max (1, (int) (c.sr * 0.002f));
        SG_OUT (1, 0)[i] = s.eocLeft > 0 ? 1.0f : 0.0f;
        if (s.eocLeft > 0) --s.eocLeft;
        SG_OUT (2, 0)[i] = s.seg < 0 ? 0.0f : (float) s.seg / (float) (kSeg - 1);
    }
    for (int o = 0; o < 3; ++o) copyToRight (out, o, c.n);
    uiSeg.store (s.seg, std::memory_order_relaxed);
    uiValue.store (s.value, std::memory_order_relaxed);
    if (s.seg >= 0) uiPos.store ((float) s.t, std::memory_order_relaxed);
}

//==============================================================================
void registerV16Modules (Registry& r)
{
    { auto s = mk ("vector_synth", "Vector Synth", Category::Osc,
                   "Vector synthesis: four wavetable sources at the corners of a diamond (A left, B top, C right, "
                   "D bottom) are mixed by the joystick position. A vector envelope moves the position along a path of 5 points (P0 -> P4, "
                   "looping P1..P4). Drag the dot on the module, or the path points in the editor (double-click).");
      auto banks = builtinWaveBankNames();
      banks.push_back ("Drawn");                                     // v27: free draw
      s.params = { prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f), choice ("Note Reset", { "Free", "Reset" }, 1) };
      const int defBank[4] = { 0, 2, 1, 7 }; const float defPos[4] = { 0.4f, 0.3f, 0.6f, 0.5f }; const float defSemi[4] = { 0, 12, 7, -12 };
      const char* nm[4] = { "A", "B", "C", "D" };
      for (int k = 0; k < 4; ++k)
      {
          s.params.push_back (choice (std::string (nm[k]) + " Wave", banks, defBank[k]));
          s.params.push_back (prm (std::string (nm[k]) + " Position", 0, 1, defPos[k]));
          s.params.push_back (prm (std::string (nm[k]) + " Semi", -24, 24, defSemi[k], "st"));
      }
      s.params.push_back (prm ("X", -1, 1, 0)); s.params.push_back (prm ("Y", -1, 1, 0));
      s.params.push_back (choice ("Vector Env", { "Off", "One-shot", "Loop", "Loop until release" }, 2));
      s.params.push_back (prm ("Env Time", 0.02f, 10, 0.8f, "s", 0.4f));
      s.params.push_back (prm ("Env Amount", 0, 1, 1));
      const float defPath[10] = { 0, 0, -0.9f, 0, 0, 0.9f, 0.9f, 0, 0, -0.9f };
      for (int k = 0; k < 5; ++k)
      {
          s.params.push_back (prm ("P" + std::to_string (k) + " X", -1, 1, defPath[k * 2]));
          s.params.push_back (prm ("P" + std::to_string (k) + " Y", -1, 1, defPath[k * 2 + 1]));
      }
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("X", SigType::Mod, VectorSynthNode::pX), pin ("Y", SigType::Mod, VectorSynthNode::pY) };
      s.outs = { pout ("Out", SigType::Audio), pout ("X", SigType::Mod), pout ("Y", SigType::Mod) };
      s.editor = "vector";
      reg<VectorSynthNode> (r, s); }

    { auto s = mk ("macro_osc", "Macro Osc", Category::Osc,
                   "16-engine macro oscillator: Virtual Analog, Waveshaper, 2-Op FM, Formant, Harmonic, Wavetable, Chords, "
                   "Vowel, Swarm, Filtered Noise, Particles, String, Modal, Bass Drum, Snare and Hi-Hat. Three macro controls (Harmonics, "
                   "Timbre, Morph) shape every engine; the Gate strikes the percussive engines and the low-pass gate. Out + Aux outputs.");
      s.params = { choice ("Engine", MacroOscNode::engineNames()), prm ("Tune", -24, 24, 0, "st"), prm ("Fine", -100, 100, 0, "ct"), prm ("Level", 0, 1, 0.7f),
                   prm ("Harmonics", 0, 1, 0.5f), prm ("Timbre", 0, 1, 0.5f), prm ("Morph", 0, 1, 0.5f),
                   choice ("LPG", { "Off", "On" }), prm ("LPG Decay", 0, 1, 0.5f), prm ("LPG Color", 0, 1, 0.5f), prm ("Aux to Out", 0, 1, 0) };
      s.ins = { pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch), pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate),
                pin ("Harmonics", SigType::Mod, MacroOscNode::pHarm), pin ("Timbre", SigType::Mod, MacroOscNode::pTimbre), pin ("Morph", SigType::Mod, MacroOscNode::pMorph) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Aux", SigType::Audio) };
      s.editor = "macro";
      reg<MacroOscNode> (r, s); }

    { auto s = mk ("tidal_mod", "Tidal Modulator", Category::LFO,
                   "Function generator: AD envelope, free cycling LFO / oscillator or AR envelope with Shape (exp - lin - log), "
                   "Slope (attack / decay balance) and Smoothness (low-pass below the middle, wavefolding above). Four related outputs: "
                   "shifted in phase, amplitude, frequency ratio or slope. End-of-cycle gate.");
      s.params = { choice ("Mode", { "AD", "Cycle", "AR" }, 1), choice ("Range", { "Slow", "Control", "Audio" }, 1), prm ("Frequency", 0.01f, 100, 1, "Hz", 0.3f),
                   prm ("Shape", 0, 1, 0.5f), prm ("Slope", 0, 1, 0.5f), prm ("Smoothness", 0, 1, 0.5f),
                   choice ("Outputs", { "Phase shifted", "Amplitude", "Frequency ratios", "Slopes" }), prm ("Shift", 0, 1, 0.5f), choice ("Polarity", { "Unipolar", "Bipolar" }) };
      s.ins = { pin ("Trig", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("V/Oct", SigType::Pitch, -1, InMode::Add, DefSrc::Constant),
                pin ("Freq", SigType::Mod, TidalModNode::pFreq), pin ("Shape", SigType::Mod, TidalModNode::pShape), pin ("Slope", SigType::Mod, TidalModNode::pSlope),
                pin ("Smooth", SigType::Mod, TidalModNode::pSmooth) };
      s.ins[1].defValue = 60.0f;
      s.outs = { pout ("Out 1", SigType::Mod), pout ("Out 2", SigType::Mod), pout ("Out 3", SigType::Mod), pout ("Out 4", SigType::Mod), pout ("EOC", SigType::Gate) };
      s.editor = "tides";
      reg<TidalModNode> (r, s); }

    { auto s = mk ("random_sampler", "Random Sampler", Category::LFO,
                   "Random gates and voltages. T: complementary coin-toss gates (Bias) on an internal clock with jitter or the "
                   "Clock input. X: three random values shaped by Spread (narrow bell -> uniform -> extremes) and Bias, glided or quantised to a "
                   "scale by Steps, plus a Pitch output. Deja Vu replays a loop of 1..16 steps (mutating below 100 %).");
      s.params = { prm ("Rate", 0, 30, 4, "Hz", 0.5f), prm ("T Bias", 0, 1, 0.5f), prm ("T Jitter", 0, 1, 0), prm ("Deja Vu", 0, 1, 0), prmInt ("Loop Length", 1, 16, 8),
                   prm ("X Spread", 0, 1, 0.5f), prm ("X Bias", 0, 1, 0.5f), prm ("X Steps", 0, 1, 0.5f), choice ("Scale", RandomSamplerNode::scaleNames(), 3),
                   choice ("X Range", { "0..1 / 1 oct", "+-1 / 2 oct", "+-2 / 4 oct" }, 1) };
      s.params[0].name = "Rate (0 = clock in)";
      s.ins = { pin ("Clock", SigType::Gate), pin ("Deja Vu", SigType::Mod, RandomSamplerNode::pDejaVu), pin ("Spread", SigType::Mod, RandomSamplerNode::pXSpread),
                pin ("Bias", SigType::Mod, RandomSamplerNode::pXBias) };
      s.outs = { pout ("T1", SigType::Gate), pout ("T2", SigType::Gate), pout ("Clock", SigType::Gate), pout ("X1", SigType::Mod), pout ("X2", SigType::Mod),
                 pout ("X3", SigType::Mod), pout ("Pitch", SigType::Pitch) };
      s.editor = "marbles";
      reg<RandomSamplerNode> (r, s); }

    { auto s = mk ("topo_drums", "Topographic Drums", Category::Logic,
                   "Drum pattern generator: 9 rhythms (four-on-the-floor, house, techno, breakbeat, hip-hop, "
                   "drum & bass, shuffle, sparse, electro) on a 3 x 3 map; the Map X / Y position blends them, Density per instrument picks how "
                   "much of each part plays, Chaos varies it per bar. Host tempo, internal tempo or a clock input. BD / SD / HH / Accent triggers.");
      s.params = { prm ("Map X", 0, 1, 0.2f), prm ("Map Y", 0, 1, 0.2f), prm ("BD Density", 0, 1, 0.6f), prm ("SD Density", 0, 1, 0.6f), prm ("HH Density", 0, 1, 0.6f),
                   prm ("Chaos", 0, 1, 0), prm ("Swing", 0, 0.7f, 0), prm ("Tempo", 40, 240, 120, "bpm"), choice ("Clock", { "Host tempo", "Internal tempo", "Clock input" }) };
      s.ins = { pin ("Clock", SigType::Gate), pin ("Reset", SigType::Gate), pin ("Map X", SigType::Mod, TopoDrumsNode::pMapX), pin ("Map Y", SigType::Mod, TopoDrumsNode::pMapY),
                pin ("Chaos", SigType::Mod, TopoDrumsNode::pChaos) };
      s.outs = { pout ("BD", SigType::Gate), pout ("SD", SigType::Gate), pout ("HH", SigType::Gate), pout ("Accent", SigType::Gate) };
      s.forceGlobal = true;
      s.editor = "grids";
      reg<TopoDrumsNode> (r, s); }

    { auto s = mk ("meta_mod", "Meta Modulator", Category::Mix,
                   "Combines a carrier and a modulator with 8 algorithms you can morph between: Crossfade, Cross-fold, Diode "
                   "ring, Ring / AM, XOR bits, Comparator, 8-band Vocoder and Envelope AM. Timbre changes each algorithm. Optional internal "
                   "carrier oscillator that follows the note.");
      s.params = { prm ("Algorithm", 0, 7, 2), prm ("Timbre", 0, 1, 0.5f), prm ("Level 1", 0, 2, 1), prm ("Level 2", 0, 2, 1),
                   choice ("Internal Osc", { "Off", "On" }), choice ("Osc Shape", { "Sine", "Triangle", "Saw", "Square" }), prm ("Osc Tune", -24, 24, 0, "st") };
      s.ins = { pin ("Carrier", SigType::Audio), pin ("Modulator", SigType::Audio), pin ("Algorithm", SigType::Mod, MetaModNode::pAlgo),
                pin ("Timbre", SigType::Mod, MetaModNode::pTimbre), pin ("Pitch", SigType::Pitch, -1, InMode::Add, DefSrc::NotePitch) };
      s.outs = { pout ("Out", SigType::Audio), pout ("Aux", SigType::Audio) };
      s.editor = "warps";
      reg<MetaModNode> (r, s); }

    { auto s = mk ("segment_gen", "Segment Generator", Category::Envelope,
                   "Six segments, each a Ramp (with its own curve) or a Step, end with an End segment. Pick a sustain segment "
                   "for ADSR-like envelopes, loop for LFOs and rhythmic shapes, or step through levels as a mini sequencer. Drag the points in "
                   "the editor. Out, end-of-cycle gate and the segment index.");
      const float defL[6] = { 1.0f, 0.55f, 0.55f, 0.0f, 0.0f, 0.0f }, defT[6] = { 8.0f, 180.0f, 10.0f, 400.0f, 100.0f, 100.0f };
      const float defS[6] = { -0.3f, 0.4f, 0.0f, 0.5f, 0.0f, 0.0f }; const int defTy[6] = { 0, 0, 0, 0, 2, 2 };
      for (int k = 0; k < SegmentGenNode::kSeg; ++k)
      {
          const std::string n = "S" + std::to_string (k + 1) + " ";
          s.params.push_back (prm (n + "Level", 0, 1, defL[k]));
          s.params.push_back (prm (n + "Time", 0.5f, 600000, defT[k], "ms", 4.0f));          // up to 10 min (v29)
          s.params.push_back (prm (n + "Shape", -1, 1, defS[k]));
          s.params.push_back (choice (n + "Type", { "Ramp", "Step", "End" }, defTy[k]));
      }
      s.params.push_back (choice ("Sustain", { "None", "S1", "S2", "S3", "S4", "S5", "S6" }, 2));
      s.params.push_back (choice ("Loop", { "Off", "Loop", "Loop while held" }));
      s.params.push_back (prm ("Time Scale", 0.01f, 100, 1, "x", 4.0f));
      s.ins = { pin ("Gate", SigType::Gate, -1, InMode::Add, DefSrc::NoteGate), pin ("Time Mod", SigType::Mod) };
      s.outs = { pout ("Out", SigType::Mod), pout ("EOC", SigType::Gate), pout ("Segment", SigType::Mod) };
      s.editor = "stages";
      reg<SegmentGenNode> (r, s); }
}
} // namespace sg
