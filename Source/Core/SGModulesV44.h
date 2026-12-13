// =============================================================================
//  Open Grid - v44 modules
//
//  NEURAL NET  - a real neural network as a modulation module: 4 inputs -> MLP -> 4 outputs, at control rate
//                (every 8 samples, interpolated) or audio rate. Sizes: Small (1 x 8), Medium (2 x 16), Large (3 x 32).
//     Learn : teach by example - hold Teach (gate or button) while the inputs are where you want and the Target
//             inputs say what the outputs should be; it trains while you play (Adam, mini-batches, a fixed CPU
//             budget per block) and keeps every example and weight in the patch.
//     Chaos : a random network (Seed A) morphing into another (Seed B) - smooth, non-linear, repeatable motion
//             from simple inputs (LFOs in, organic modulation out).
//     Model : an .ognn file (same open format as the Neural Voice engine).
//  XYZH        - a 3D blend space: 8 sources sit on the corners of a cube, a puck at X / Y / Z mixes them, H (halo)
//                sets how wide each source's field is (small = the nearest corner, large = smooth blend). Motion
//                moves the puck by itself (orbit, figure-8, wander). Outputs: the mix, the puck position and every
//                source's weight, so it can blend audio AND drive other modules.
//  Both are header-only classes (UI faces and tests use them); registration is in SGModulesV44.cpp.
// =============================================================================
#pragma once
#include "SGEngine.h"
#include "SGNeuralVoice.h"
#include <array>
#include <atomic>
#include <cmath>
#include <algorithm>

#include "SGMlp.h"

namespace sg
{
#ifndef SG_IN
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#endif
#ifndef SG_OUT
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
#endif

//==============================================================================
//==============================================================================
class NeuralNetNode : public Node
{
public:
    enum P { pSize, pMode, pTrain, pRate, pSeedA, pSeedB, pMorph, pDrive, pSmooth, pRange, pTeach, pClear, pNum };
    enum In { iIn1, iIn2, iIn3, iIn4, iT1, iT2, iT3, iT4, iTeach, iClear, iMorph };
    static constexpr int kMaxEx = 512;

    explicit NeuralNetNode (const NodeSpec& s) : Node (s) { rebuildNets(); }

    // live state for the face (UI thread reads)
    std::atomic<float> uiOut[4] {}, uiIn[4] {}, uiLoss { 0.0f };
    std::atomic<int> uiExamples { 0 }, uiTeaching { 0 }, uiVersion { 0 };
    float uiActs[Mlp::kMaxL + 2][Mlp::kMaxH] {};          // copied with uiVersion bumps (display only)
    struct Snapshot { int layers = 1, hidden = 8; std::array<std::array<float, Mlp::kMaxW + Mlp::kMaxH>, Mlp::kMaxL + 1> W {}; };
    Snapshot uiNet;                                        // weight snapshot for the display (copied every ~30 ms)

    int sizeLayers() const noexcept { const int s = pi (pSize); return s == 0 ? 1 : s == 1 ? 2 : 3; }
    int sizeHidden() const noexcept { const int s = pi (pSize); return s == 0 ? 8 : s == 1 ? 16 : 32; }
    int outAct() const noexcept { return pi (pRange) == 1 ? 1 : 0; }

    void prepare (float s) override { Node::prepare (s); rebuildNets(); }
    void beginBlock (const GlobalInfo&) override
    {
        bank = bankPub.acquire();
        const int key = pi (pSize) * 1000003 + (int) p (pSeedA) * 131 + (int) p (pSeedB);
        if (key != netKey) rebuildNets();
        // clear (button or gate)
        if (const int cl = pi (pClear); cl != lastClear) { if (lastClear >= 0) clearExamples(); lastClear = cl; }   // any change = clear
    }
    void collectGarbage() override { bankPub.collect(); }

    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int mode = pi (pMode);
        const bool audioRate = pi (pRate) == 1;
        const int step = audioRate ? 1 : 8;
        const float drive = p (pDrive);
        const float smoothCoef = 1.0f - std::exp (-1.0f / std::max (1.0f, p (pSmooth) * 0.001f * c.sr));
        const bool teachBtn = pi (pTeach) == 1;
        for (int i = 0; i < c.n; ++i)
        {
            const bool teach = teachBtn || SG_IN (iTeach, 0)[i] > 0.5f;
            const float clr = SG_IN (iClear, 0)[i];
            if (clr > 0.5f && prevClear <= 0.5f) clearExamples();
            prevClear = clr;
            if (--untilEval <= 0)
            {
                untilEval = step;
                float x[4];
                for (int k = 0; k < 4; ++k) x[k] = std::tanh (SG_IN (iIn1 + k, 0)[i] * drive);
                if (mode == 0 && teach && ++untilRecord >= (int) (0.02f * c.sr / step))   // ~50 examples per second
                {
                    untilRecord = 0;
                    float y[4]; for (int k = 0; k < 4; ++k) y[k] = SG_IN (iT1 + k, 0)[i];
                    addExample (x, y);
                }
                float acts[Mlp::kMaxL + 2][Mlp::kMaxH];
                const int L = net.layers + 1;
                if (mode == 1) netA.forwardMorph (netB, std::clamp (SG_IN (iMorph, 0)[i], 0.0f, 1.0f), x, acts, outAct());
                else if (mode == 2 && bank != nullptr && bank->w) runModel (x, acts);
                else net.forward (x, acts, outAct());
                for (int k = 0; k < 4; ++k) { target[k] = (mode == 1 ? acts[netA.layers + 1][k] : acts[L][k]); }
                if (mode == 1 || mode == 0) lastActs (acts, mode == 1 ? netA.layers : net.layers);
                for (int k = 0; k < 4; ++k) uiIn[k].store (x[k], std::memory_order_relaxed);
                uiTeaching.store (teach ? 1 : 0, std::memory_order_relaxed);
            }
            for (int k = 0; k < 4; ++k)
            {
                cur[k] += (target[k] - cur[k]) * (audioRate ? 1.0f : smoothCoef);
                SG_OUT (k, 0)[i] = cur[k];
            }
            SG_OUT (4, 0)[i] = lossSmoothed;
        }
        for (int o = 0; o < 5; ++o) std::copy (SG_OUT (o, 0), SG_OUT (o, 0) + c.n, SG_OUT (o, 1));
        // training budget per block (Learn mode, Train on): a few mini-batches
        if (mode == 0 && pi (pTrain) == 1 && exCount > 0)
        {
            const int steps = 4, batch = std::min (16, exCount);
            float loss = 0;
            for (int s = 0; s < steps; ++s)
            {
                int idx[16];
                for (int b = 0; b < batch; ++b) { rng = rng * 1664525u + 1013904223u; idx[b] = (int) ((rng >> 8) % (uint32_t) exCount); }
                loss = net.trainStep (exX, exY, idx, batch, lrFor (exCount), outAct());
            }
            lossSmoothed += (loss - lossSmoothed) * 0.1f;
            uiLoss.store (lossSmoothed, std::memory_order_relaxed);
        }
        for (int k = 0; k < 4; ++k) uiOut[k].store (cur[k], std::memory_order_relaxed);
        if (++uiTick >= 6) { uiTick = 0; const Mlp& src = pi (pMode) == 1 ? netA : net; uiNet.layers = src.layers; uiNet.hidden = src.hidden; uiNet.W = src.W; uiVersion.fetch_add (1, std::memory_order_release); }
    }

    // UI / tests
    int examples() const noexcept { return exCount; }
    bool hasModel() const noexcept { return ! modelBytes.empty(); }
    float loss() const noexcept { return lossSmoothed; }
    void clearExamples() noexcept { exCount = 0; exWrite = 0; uiExamples.store (0); lossSmoothed = 0.0f; }
    void addExample (const float* x, const float* y) noexcept
    {
        for (int k = 0; k < 4; ++k) { exX[exWrite][k] = x[k]; exY[exWrite][k] = y[k]; }
        exWrite = (exWrite + 1) % kMaxEx; exCount = std::min (kMaxEx, exCount + 1);
        uiExamples.store (exCount, std::memory_order_relaxed);
    }
    // evaluate the current network (tests, display)
    void evaluate (const float* x, float* y) const noexcept
    {
        float acts[Mlp::kMaxL + 2][Mlp::kMaxH];
        float xx[4]; for (int k = 0; k < 4; ++k) xx[k] = std::tanh (x[k] * p (pDrive));
        if (pi (pMode) == 1) netA.forwardMorph (netB, p (pMorph), xx, acts, outAct()); else net.forward (xx, acts, outAct());
        const int L = (pi (pMode) == 1 ? netA.layers : net.layers) + 1;
        for (int k = 0; k < 4; ++k) y[k] = acts[L][k];
    }
    // the model for Model mode (UI thread)
    bool loadModel (const std::vector<uint8_t>& bytes, std::string& err)
    {
        auto w = neural::load (bytes.data(), bytes.size(), err);
        if (! w) return false;
        modelBytes = bytes;
        bankPub.publish (std::make_unique<neural::Bank> (w, 1));
        return true;
    }

    void saveExtra (ExtraData& d) const override
    {
        auto& w = d.arrays["nnWeights"];
        w.clear();
        w.push_back ((float) net.layers); w.push_back ((float) net.hidden);
        for (int l = 0; l <= net.layers; ++l) for (int i = 0, n = net.nW (l) + net.width (l + 1); i < n; ++i) w.push_back (net.W[(size_t) l][(size_t) i]);
        auto& ex = d.arrays["nnExamples"];
        ex.clear();
        for (int e = 0; e < exCount; ++e) { for (int k = 0; k < 4; ++k) ex.push_back (exX[e][k]); for (int k = 0; k < 4; ++k) ex.push_back (exY[e][k]); }
        if (! modelBytes.empty()) d.strings["nnModel"] = neural::toBase64 (modelBytes);
    }
    void loadExtra (const ExtraData& d) override
    {
        if (auto it = d.arrays.find ("nnExamples"); it != d.arrays.end())
        {
            clearExamples();
            for (size_t i = 0; i + 8 <= it->second.size(); i += 8) addExample (&it->second[i], &it->second[i + 4]);
        }
        if (auto it = d.arrays.find ("nnWeights"); it != d.arrays.end() && it->second.size() >= 2)
        {
            const auto& w = it->second;
            Mlp t; t.configure ((int) w[0], (int) w[1], 1);
            size_t pos = 2; bool ok = t.layers == (int) w[0] && t.hidden == (int) w[1];
            for (int l = 0; l <= t.layers && ok; ++l)
                for (int i = 0, n = t.nW (l) + t.width (l + 1); i < n; ++i) { if (pos >= w.size()) { ok = false; break; } t.W[(size_t) l][(size_t) i] = w[pos++]; }
            if (ok && t.layers == sizeLayers() && t.hidden == sizeHidden()) { net = t; restoredWeights = true; }
        }
        if (auto it = d.strings.find ("nnModel"); it != d.strings.end()) { std::string err; loadModel (neural::fromBase64 (it->second), err); }
    }

private:
    Mlp net, netA, netB;
    int netKey = -1;
    bool restoredWeights = false;
    int lastClear = -1;
    float exX[kMaxEx][4] {}, exY[kMaxEx][4] {};
    int exCount = 0, exWrite = 0, untilEval = 0, untilRecord = 0, uiTick = 0;
    float target[4] {}, cur[4] {}, prevClear = 0.0f, lossSmoothed = 0.0f;
    uint32_t rng = 99;
    RTObject<neural::Bank> bankPub;
    neural::Bank* bank = nullptr;
    std::vector<uint8_t> modelBytes;

    float lrFor (int n) const noexcept { return n < 8 ? 0.02f : 0.01f; }
    void rebuildNets()
    {
        netKey = pi (pSize) * 1000003 + (int) p (pSeedA) * 131 + (int) p (pSeedB);
        const int L = sizeLayers(), H = sizeHidden();
        if (! restoredWeights || net.layers != L || net.hidden != H) net.configure (L, H, 7u);
        restoredWeights = false;
        netA.configure (L, H, (uint32_t) p (pSeedA) + 101u);
        netB.configure (L, H, (uint32_t) p (pSeedB) + 202u);
        // chaos nets: larger weights give richer, still smooth, mappings
        for (auto* n : { &netA, &netB }) for (int l = 0; l <= n->layers; ++l) for (int i = 0; i < n->nW (l); ++i) n->W[(size_t) l][(size_t) i] *= 1.6f;
    }
    void lastActs (float acts[Mlp::kMaxL + 2][Mlp::kMaxH], int layers) noexcept
    {
        for (int l = 0; l <= layers + 1; ++l) for (int k = 0; k < Mlp::kMaxH; ++k) uiActs[l][k] = acts[l][k];
    }
    void runModel (const float* x, float acts[Mlp::kMaxL + 2][Mlp::kMaxH]) noexcept
    {
        auto& r = bank->runners[0];
        float xin[64] {}, y[600] {};
        for (int k = 0; k < (int) std::min<uint32_t> (4, bank->w->nIn); ++k) xin[k] = x[k];
        r.run (xin, y);
        const int L = net.layers + 1;
        for (int k = 0; k < 4; ++k) acts[L][k] = k < (int) bank->w->nOut ? y[k] : 0.0f;
    }
};

//==============================================================================
class XyzhNode : public Node
{
    static constexpr double kTwoPiD = 6.283185307179586476925;
public:
    enum P { pX, pY, pZ, pH, pSources, pMotion, pSpeed, pDepth, pLevel, pNum };
    static constexpr int kSrc = 8;
    explicit XyzhNode (const NodeSpec& s) : Node (s) {}

    // corner k of the unit cube: bit 0 = X, bit 1 = Y, bit 2 = Z
    static void corner (int k, float& x, float& y, float& z) noexcept { x = (float) (k & 1); y = (float) ((k >> 1) & 1); z = (float) ((k >> 2) & 1); }
    // weights of the sources for a puck position and halo (sum = 1); n = active sources (the first n corners)
    static void weights (float x, float y, float z, float h, int n, float* w) noexcept
    {
        n = std::clamp (n, 1, kSrc);
        const float sig = 0.08f + 0.9f * std::clamp (h, 0.0f, 1.0f);
        const float inv = 1.0f / (2.0f * sig * sig);
        float sum = 0.0f;
        for (int k = 0; k < kSrc; ++k)
        {
            if (k >= n) { w[k] = 0.0f; continue; }
            float cx, cy, cz; corner (k, cx, cy, cz);
            const float d2 = (x - cx) * (x - cx) + (y - cy) * (y - cy) + (z - cz) * (z - cz);
            w[k] = std::exp (-d2 * inv); sum += w[k];
        }
        for (int k = 0; k < kSrc; ++k) w[k] /= std::max (1.0e-12f, sum);
    }

    std::atomic<float> uiX { 0.5f }, uiY { 0.5f }, uiZ { 0.5f }, uiW[kSrc] {}, uiLevel[kSrc] {};
    static constexpr int kTrail = 48;
    std::atomic<float> trail[kTrail][3] {};
    std::atomic<int> trailW { 0 };

    void noteOn (int, const VoiceInfo&) override {}
    void process (const Ctx& c, const float* const* in, float* const* out) override
    {
        const int n = std::clamp (pi (pSources), 2, kSrc);
        const int motion = pi (pMotion);
        const float speed = p (pSpeed), depth = p (pDepth), lvl = p (pLevel);
        auto& V = vs[(size_t) std::clamp (c.voice, 0, kMaxVoices - 1)];
        float w[kSrc], wPrev[kSrc];
        std::copy (std::begin (V.wNow), std::end (V.wNow), wPrev);
        // the puck: knob + modulation inputs + its own motion, evaluated at the block end and interpolated
        const int last = c.n - 1;
        float x = SG_IN (kSrc + 0, 0)[last], y = SG_IN (kSrc + 1, 0)[last], z = SG_IN (kSrc + 2, 0)[last], h = SG_IN (kSrc + 3, 0)[last];
        V.phase += (double) speed * c.n / c.sr; V.phase -= std::floor (V.phase);
        const double t = kTwoPiD * V.phase;
        if (motion == 1) { x += depth * 0.5f * (float) std::cos (t); y += depth * 0.5f * (float) std::sin (t); }
        else if (motion == 2) { x += depth * 0.5f * (float) std::sin (t); y += depth * 0.35f * (float) std::sin (2.0 * t); z += depth * 0.3f * (float) std::cos (t); }
        else if (motion == 3)
        {
            for (int k = 0; k < 3; ++k)
            {
                if (V.wanderLeft[k]-- <= 0)
                {
                    V.rng = V.rng * 1664525u + 1013904223u;
                    V.wanderTo[k] = ((float) (V.rng >> 8) * (1.0f / 8388608.0f) - 1.0f) * depth * 0.5f;
                    V.wanderLeft[k] = (int) (c.sr / std::max (0.01f, speed) / (float) std::max (1, c.n) * (0.5f + (float) ((V.rng >> 4) & 255) / 255.0f));
                }
                V.wander[k] += (V.wanderTo[k] - V.wander[k]) * std::min (1.0f, speed * (float) c.n / c.sr * 3.0f);
            }
            x += V.wander[0]; y += V.wander[1]; z += V.wander[2];
        }
        x = clampf (x, 0.0f, 1.0f); y = clampf (y, 0.0f, 1.0f); z = clampf (z, 0.0f, 1.0f); h = clampf (h, 0.0f, 1.0f);
        weights (x, y, z, h, n, w);
        if (! V.started) { std::copy (w, w + kSrc, wPrev); V.started = true; V.lastX = x; V.lastY = y; V.lastZ = z; }
        std::copy (w, w + kSrc, V.wNow);
        const float inv = 1.0f / (float) std::max (1, c.n);
        float lvlAcc[kSrc] {};
        for (int i = 0; i < c.n; ++i)
        {
            const float u = (float) (i + 1) * inv;
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < n; ++k)
            {
                const float wk = wPrev[k] + (w[k] - wPrev[k]) * u;
                const float a = SG_IN (k, 0)[i], b = SG_IN (k, 1)[i];
                l += wk * a; r += wk * b;
                lvlAcc[k] = std::max (lvlAcc[k], std::abs (a) + std::abs (b));
            }
            SG_OUT (0, 0)[i] = l * lvl; SG_OUT (0, 1)[i] = r * lvl;
            SG_OUT (1, 0)[i] = SG_OUT (1, 1)[i] = V.lastX + (x - V.lastX) * u;
            SG_OUT (2, 0)[i] = SG_OUT (2, 1)[i] = V.lastY + (y - V.lastY) * u;
            SG_OUT (3, 0)[i] = SG_OUT (3, 1)[i] = V.lastZ + (z - V.lastZ) * u;
            for (int k = 0; k < kSrc; ++k) SG_OUT (4 + k, 0)[i] = SG_OUT (4 + k, 1)[i] = wPrev[k] + (w[k] - wPrev[k]) * u;
        }
        V.lastX = x; V.lastY = y; V.lastZ = z;
        if (c.voice == 0 || ! c.perVoice)
        {
            uiX.store (x, std::memory_order_relaxed); uiY.store (y, std::memory_order_relaxed); uiZ.store (z, std::memory_order_relaxed);
            for (int k = 0; k < kSrc; ++k) { uiW[k].store (w[k], std::memory_order_relaxed); uiLevel[k].store (lvlAcc[k] * 0.5f, std::memory_order_relaxed); }
            if (++trailTick >= 4)
            {
                trailTick = 0;
                const int tw = trailW.load (std::memory_order_relaxed);
                trail[tw][0].store (x); trail[tw][1].store (y); trail[tw][2].store (z);
                trailW.store ((tw + 1) % kTrail, std::memory_order_release);
            }
        }
    }

private:
    struct Voice { float wNow[kSrc] {}, wander[3] {}, wanderTo[3] {}, lastX = 0.5f, lastY = 0.5f, lastZ = 0.5f; int wanderLeft[3] {}; double phase = 0.0; bool started = false; uint32_t rng = 4242; };
    std::array<Voice, kMaxVoices> vs {};
    int trailTick = 0;
};
} // namespace sg
