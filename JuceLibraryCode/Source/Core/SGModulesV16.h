// =============================================================================
//  Spectra Grid - v16 modules: vector synthesis, modulation and rhythm
//  Module overview:
//    Vector Synth       - joystick mix of four sources + vector envelope
//    Macro Osc          - 16-engine macro oscillator with Harmonics / Timbre / Morph
//    Tidal Modulator    - AD / cycle / AR function generator with 4 related outputs
//    Random Sampler     - random gates + random voltages with deja-vu loops
//    Topographic Drums  - drum patterns from a map, density per instrument
//    Meta Modulator     - 8 morphing ways to combine two signals
//    Segment Generator  - 6 drawable segments: envelope / LFO / sequencer
//  Every module publishes a little live state (atomics) for its animated face.
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGCurve.h"
#include "SGOscTools.h"
#include <array>
#include <atomic>

namespace sg
{
void registerV16Modules (Registry& r);

// ---- Vector Synth -----------------------------------------------------------
class VectorSynthNode : public Node, public DrawnWaveTarget
{
public:
    explicit VectorSynthNode (const NodeSpec& s);
    // v27: "Drawn" as a corner source (the last entry of each corner's wave list); drawing puts it on corner A
    DrawnWave drawn;
    void setDrawnCycle (const std::vector<float>& cycle) override;
    void beginBlock (const GlobalInfo&) override { drawn.begin(); }
    void collectGarbage() override { drawn.collect(); }
    void saveExtra (ExtraData& d) const override { drawn.save (d, "vectorDrawn"); }
    void loadExtra (const ExtraData& d) override { drawn.load (d, "vectorDrawn"); }
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    enum P { pTune, pFine, pLevel, pReset, pBankA, pPosA, pSemiA, pBankB, pPosB, pSemiB, pBankC, pPosC, pSemiC, pBankD, pPosD, pSemiD,
             pX, pY, pEnvMode, pEnvRate, pEnvAmt, pP0x, pP0y, pP1x, pP1y, pP2x, pP2y, pP3x, pP3y, pP4x, pP4y, pNum };
    static void weights (float x, float y, float w[4]) noexcept;            // A left, B top, C right, D bottom
    std::atomic<float> uiX { 0 }, uiY { 0 };                                // newest voice position (-1..1)
    std::atomic<int> uiActive { 0 };
private:
    struct V { double ph[4] {}; double envT = 0; bool released = false, gate = false; float prevGate = 0; };
    std::array<V, kMaxVoices> vs;
};

// ---- Macro Osc --------------------------------------------------------------
class MacroOscNode : public Node
{
public:
    explicit MacroOscNode (const NodeSpec& s);
    void prepare (float sr) override;
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    static const std::vector<std::string>& engineNames();
    enum P { pModel, pTune, pFine, pLevel, pHarm, pTimbre, pMorph, pLPG, pDecay, pColor, pAuxMix, pNum };
    std::atomic<int> uiEngine { 0 };
    std::atomic<float> uiEnv { 0 };
    std::atomic<float> scopeBuf[128] {}; std::atomic<int> scopeW { 0 };      // atomics: several voice threads write, the UI reads                   // last output samples (face scope)
private:
    struct V
    {
        double ph[8] {}; float z[16] {}; float env = 0, lpg = 0, prevGate = 0; float pitchEnv = 0; int age = 0;
        std::vector<float> dl;  int dw = 0;                                  // string engine delay line
        uint32_t rng = 1; float hold = 0;
    };
    std::array<V, kMaxVoices> vs;
    float renderEngine (V& v, int e, float f, float sr, float H, float T, float M, bool trig, float& aux) noexcept;
};

// ---- Tidal Modulator ----------------------------------------------------------
class TidalModNode : public Node
{
public:
    explicit TidalModNode (const NodeSpec& s);
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    enum P { pMode, pRange, pFreq, pShape, pSlope, pSmooth, pOutMode, pShift, pBipolar, pNum };
    // the waveform for a phase 0..1 (shape / slope / smoothness without the smoothing filter)
    static float shapeAt (float ph, float shape, float slope, float smooth) noexcept;
    std::atomic<float> uiPhase[4] {};
    std::atomic<float> uiOut[4] {};
private:
    struct V { double ph[4] {}; bool running = false, gateWas = false, holding = false; float lp[4] {}; float prevTrig = 0; int eocLeft = 0; };
    std::array<V, kMaxVoices> vs;
};

// ---- Random Sampler -----------------------------------------------------------
class RandomSamplerNode : public Node
{
public:
    explicit RandomSamplerNode (const NodeSpec& s);
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    enum P { pRate, pTBias, pTJitter, pDejaVu, pLength, pXSpread, pXBias, pXSteps, pScale, pXRange, pNum };
    static float distribute (float u, float spread, float bias) noexcept;   // uniform 0..1 -> shaped 0..1
    static const std::vector<std::string>& scaleNames();
    std::atomic<float> uiHist[32] {};                                         // recent X1 values
    std::atomic<int> uiHistW { 0 };
    std::atomic<int> uiLoopPos { 0 };
private:
    struct V
    {
        double clk = 0; float prevClk = 0; uint32_t rng = 1;
        float loopU[16][4] {}; int loopPos = 0; bool loopFilled[16] {};
        float x[3] {}, glide[3] {}; int gateLeft = 0; bool t1On = false, t2On = false; float nextJitter = 1.0f;
    };
    std::array<V, kMaxVoices> vs;
};

// ---- Topographic Drums --------------------------------------------------------
class TopoDrumsNode : public Node
{
public:
    explicit TopoDrumsNode (const NodeSpec& s);
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    enum P { pMapX, pMapY, pDensBD, pDensSD, pDensHH, pChaos, pSwing, pRate, pClockSrc, pNum };
    // intensity 0..255 of instrument (0 BD, 1 SD, 2 HH) at step 0..31 for map position x, y (0..1)
    static int intensity (int inst, int step, float x, float y) noexcept;
    std::atomic<int> uiStep { 0 };
    std::atomic<int> uiHits { 0 };                                            // bit 0..2 = instruments that fired on the last step
private:
    double ppqPrev = -1.0; int step = 0; float prevClk = 0, prevReset = 0; int gateLeft[4] {}; uint32_t rng = 777u; double freePh = 0;
    float chaosOffset[3] {};
};

// ---- Meta Modulator -----------------------------------------------------------
class MetaModNode : public Node
{
public:
    explicit MetaModNode (const NodeSpec& s);
    void prepare (float sr) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    enum P { pAlgo, pTimbre, pLevel1, pLevel2, pIntOsc, pIntShape, pIntTune, pNum };
    static const std::vector<std::string>& algoNames();
    std::atomic<float> scopeA[64] {}, scopeB[64] {}; std::atomic<int> scopeW { 0 };   // atomics: voice threads write, UI reads
private:
    struct Band { float ic1 = 0, ic2 = 0, jc1 = 0, jc2 = 0, env = 0; };
    struct V { double ph = 0; Band bands[8]; float fold = 0; };
    std::array<V, kMaxVoices> vs;
    float bandG[8] {}, bandK = 0.2f;
};

// ---- Segment Generator --------------------------------------------------------
class SegmentGenNode : public Node
{
public:
    explicit SegmentGenNode (const NodeSpec& s);
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    static constexpr int kSeg = 6;
    // per segment: Level, Time, Shape, Type  (indices 0..23), then globals
    enum G { pSustain = kSeg * 4, pLoop, pTimeScale, pNum };
    static int lvl (int s) noexcept { return s * 4; }
    static int tim (int s) noexcept { return s * 4 + 1; }
    static int shp (int s) noexcept { return s * 4 + 2; }
    static int typ (int s) noexcept { return s * 4 + 3; }
    std::atomic<int> uiSeg { -1 };
    std::atomic<float> uiPos { 0 }, uiValue { 0 };
private:
    struct V { int seg = -1; double t = 0; float from = 0, value = 0, prevGate = 0; bool gate = false; int eocLeft = 0; };
    std::array<V, kMaxVoices> vs;
};
} // namespace sg
