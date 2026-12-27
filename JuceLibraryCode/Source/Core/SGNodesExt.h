// =============================================================================
//  Spectra Grid - v2 modules exposed to the UI: Sampler, Resynth, Spectral Filter
// =============================================================================
#pragma once
#include "SGStereoSource.h"
#include "SGHoldModel.h"
#include "SGModel.h"
#include "SGStretch.h"
#include "SGKeyDetect.h"
#include <thread>
#include "SGCurve.h"
#include "SGGranular.h"
#include "SGSpectral.h"
#include "SGGroove.h"

namespace sg
{
//------------------------------------------------------------------------------
class SamplerNode : public Node
{
public:
    explicit SamplerNode (const NodeSpec& s);
    ~SamplerNode() override;
    void prepare (float sr) override;
    void beginBlock (const GlobalInfo& g) override { sample = pub.acquire(); warp = wpub.acquire(); slices = spub.acquire(); markers = markerPub.acquire(); hostBpm = g.bpm; blockStart = g.sampleCounter; }
    // v29.20 editor metronome sync: the previewed sampler reports when its playback starts or its loop wraps (absolute
    // sample time); the processor restarts the click there, so the click follows the sample (not a free clock)
    static std::atomic<uint32_t> previewSync;
    static std::atomic<int64_t> previewSyncAt;
    // v29.25: the click follows the AUDIO: every beat of the sample's own beat grid that the previewed playhead
    // crosses (also through loops and warp markers) is reported with its absolute sample time
    static constexpr int kBeatRing = 16;
    static std::atomic<uint32_t> previewBeatCount;
    static std::atomic<int64_t> previewBeatAt[kBeatRing];
    static std::atomic<int> previewBeatBar[kBeatRing];
    void markPreviewBeat (double at, long beatIndex, int beatsPerBar) noexcept
    {
        if (GranularNode::previewSolo.load (std::memory_order_relaxed) != this) return;
        const uint32_t k = previewBeatCount.load (std::memory_order_relaxed);
        const int64_t t = blockStart + (int64_t) std::llround (at);
        if (k > 0 && std::llabs (t - previewBeatAt[(k - 1) % kBeatRing].load (std::memory_order_relaxed)) < 256) return;   // one report per beat
        previewBeatAt[k % kBeatRing].store (blockStart + (int64_t) std::llround (at), std::memory_order_relaxed);
        const int bpb = std::max (1, beatsPerBar);
        previewBeatBar[k % kBeatRing].store (((beatIndex % bpb) + bpb) % bpb == 0 ? 1 : 0, std::memory_order_relaxed);
        previewBeatCount.store (k + 1, std::memory_order_release);
    }
    // the beats crossed by the playhead moving from source position p0 to p1 over output samples [i0, i1)
    void trackBeats (const stretch::BeatInfo& b, double p0, double p1, double i0, double i1) noexcept
    {
        if (GranularNode::previewSolo.load (std::memory_order_relaxed) != this || b.period <= 0.0 || p1 <= p0) return;
        const auto g = groove::gridOf (b);
        const double b0 = (p0 - g.first) / g.period, b1 = (p1 - g.first) / g.period;
        for (long k = (long) std::floor (b0) + 1; (double) k <= b1; ++k)
            if ((double) k > b0) markPreviewBeat (i0 + (i1 - i0) * ((double) k - b0) / (b1 - b0), k, b.beatsPerBar);
        if (b0 == std::floor (b0) && b0 >= 0.0) markPreviewBeat (i0, (long) b0, b.beatsPerBar);   // starts exactly on a beat
    }
    int64_t blockStart = 0;
    void markPreviewSync (int i) noexcept
    {
        if (GranularNode::previewSolo.load (std::memory_order_relaxed) != this) return;
        previewSyncAt.store (blockStart + i, std::memory_order_relaxed);
        previewSync.fetch_add (1, std::memory_order_release);
    }
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override;             // UI thread: frees old data, starts / finishes the warp analysis
    // warp (time stretch) analysis status for the UI
    enum class WarpState { None, Analysing, Ready };
    WarpState warpState() const noexcept { return (WarpState) wstate.load(); }
    struct WarpInfo { stretch::BeatInfo beat; std::vector<double> onsets; std::vector<float> onsetStrength; float sineShare = 0; int tracks = 0; double analysedSeconds = 0; size_t bytes = 0; uint64_t sampleId = 0;
                      keydetect::Result keys;
                      groove::Result groove; };          // v29.21 swing / groove of the loop          // global key, tuning and one note / key per transient
    const WarpInfo* uiWarp() const { return uiWarpInfo.get(); }
    double detectedBpm() const { return uiWarpInfo ? uiWarpInfo->beat.bpm : 0.0; }
    void requestAnalysis() { wantAnalysis.store (true); }      // analyse now even when Warp is off (BPM display)
    bool waitForAnalysis (int timeoutMs);                      // tests / offline: block until the analysis is published
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    // UI thread
    void setSample (std::vector<float> l, std::vector<float> r, float sampleRate, const std::string& name);
    const SampleData* uiSample() const { return uiData.get(); }
    std::shared_ptr<const SampleData> transcriptionSource() const { return uiData; }
    size_t safetyMemoryBytes (int, float) const noexcept override
    {
        const auto sampleBytes = uiData ? (uiData->ch[0].capacity() + uiData->ch[1].capacity()) * sizeof (float) : 0;
        return sampleBytes * 2 + (uiWarpInfo ? uiWarpInfo->bytes : 0);   // editable and published sample copies
    }
    void setMetaTempo (double bpm) { if (uiData) uiData->metaTempo = bpm; }   // v60: call right after setSample
    static std::string& analysisCacheDir() { static std::string d; return d; }   // v60: set once by the app (empty = no cache)
    float uiPlayhead() const
    {
        const int focus = uiFocusVoice.load (std::memory_order_relaxed);
        if (focus >= 0 && focus < kMaxVoices)
        {
            const float p = vhead[focus].load (std::memory_order_relaxed);
            if (p >= 0.0f) return p;
        }
        for (const auto& h : vhead) { const float p = h.load (std::memory_order_relaxed); if (p >= 0.0f) return p; }
        return -1.0f;
    }
    float uiVoiceHead (int v) const { return v >= 0 && v < kMaxVoices ? vhead[v].load (std::memory_order_relaxed) : -1.0f; }   // -1 = voice idle
    static constexpr int kGrainView = 16;
    float uiGrain (int k) const { return grainView[k].load (std::memory_order_relaxed); }                                // -1 = none
    enum P { pTune, pFine, pLevel, pRoot, pStart, pEnd, pLoop, pLoopStart, pLoopEnd, pXfade, pReverse, pKeyTrack, pInterp, pVel, pAttack, pRelease,
             pFmAmt, pFmMode,                                     // (added by addFMPort)
             pWarp, pSpeed, pSync, pBpm, pFormants, pTransients,
             // v16.6: playback engines, slicing, vintage repitch, release loop, bell filter
             pEngine, pCharacter, pSliceMode, pSlices, pSliceKey, pLoopRel,
             pGrainSize, pDensity, pSpray, pScan, pSpread, pCycles,
             pBellFreq, pBellGain, pBellQ,
             pFormantShift, pFormantAmt,                           // v48: formant engine (appended: indices stay)
             pGrainPitchRand, pGrainQuant, pGrainFreeze,
             pHoldResynth, pHoldMotion,
             pHoldPoint, pHoldPartials, pHoldTilt, pHoldOddEven, pHoldStretch };   // v29.28 hold point + Loom-style shaping                         // v29.27 One Shot hybrid hold         // v58: Granular playback mode (Warp = Granular)
    // slices (source sample positions); rebuilt on the UI thread when the slicing or the analysis changes
    struct SliceTable { uint64_t sampleId = 0; int mode = 0, count = 0; std::vector<double> starts; double end = 0; };
    struct WarpMarker { float source = 0.0f, target = 0.0f; };
    // items: normalised markers (UI); absS / absT: the player's anchors in source samples, built once on the UI thread
    // (0 -> 0, every marker, end -> end, strictly increasing) and only read by the audio thread - any number of markers
    // moves: at least one marker displaces time (source != target). Markers that move nothing do not switch the player
    // into marker mode (v29.12: BPM sync is one stretch factor; markers only where the user really warps)
    struct WarpMarkerSet { uint64_t sampleId = 0; std::vector<WarpMarker> items; std::vector<double> absS, absT; bool moves = false; };
    const std::vector<WarpMarker>& uiWarpMarkers() const { return uiMarkers; }
    void setWarpMarkers (std::vector<WarpMarker>);
    // v29.21 groove: re-time the loop's swung notes with warp markers (0.5 = straight; quantize = also remove the
    // per-hit micro-timing). Returns false without a groove (no analysis yet / no swing found).
    bool applyGroove (double newSwing, bool quantize);
    const SliceTable* uiSlices() const { return uiSliceTable.get(); }
    // root key detection: MIDI note (fractional) of the loaded sample, or -1
    float detectedRoot() const;
    void applyDetectedRoot();                      // UI thread: Root (+ Fine) from the detection
    static void detectPitch (SampleData& d);       // YIN on the sustained part
    std::atomic<bool> startAtLoop { false };   // v55: editor "Loop preview": notes start at Loop Start
private:
    struct Grain { double pos = 0, inc = 0; int age = 0, len = 0; float gl = 0, gr = 0; bool on = false; };
    static constexpr int kGrains = 24;
    struct V
    {
        double pos = 0; int dir = 1; bool playing = false, released = false; float env = 0, prevGate = 0, vel = 1;
        // v16.6
        double sliceS = 0, sliceE = 0; bool sliced = false;
        Grain g[kGrains]; double gTimer = 0, scanPos = 0, cyc = 0;
        double hwPhase = 0; float hold[2] {}; double wow = 0, flutter = 0; float lp[2] {};
        double bz[2][2] {};
        uint32_t rng = 0x12345u;
        uint32_t directionRng = 0x91357u; bool randomReverse = false;
        // v58 Granular playback mode
        double gScanAcc = 0, gUntil = 0, warpSpeed = -1;
        float gSemis = 0, gPan = 0, gPanS = 0; bool gOn = false;
    };
    std::atomic<float> vhead[kMaxVoices];
    std::atomic<int> uiFocusVoice { -1 };
    std::atomic<float> grainView[kGrainView];
    RTObject<SliceTable> spub;
    SliceTable* slices = nullptr;
    RTObject<WarpMarkerSet> markerPub;
    WarpMarkerSet* markers = nullptr;
    std::vector<WarpMarker> uiMarkers;
    std::shared_ptr<SliceTable> uiSliceTable;
    uint64_t sliceSig = 0;
    void rebuildSlices();
    float readAt (const float* d, int len, double pos, int interp) const noexcept;
    V st[kMaxVoices];
    RTObject<SampleData> pub;
    SampleData* sample = nullptr;
    std::shared_ptr<SampleData> uiData;
    std::atomic<float> head { -1.0f };
    FMSlot fm;
    std::vector<float> sincTable;   // 512 phases x 8 taps
    // ---- warp: SGStretch analysis (built on a background thread) + one player per voice
    struct Warp
    {
        std::unique_ptr<stretch::Analysis> a;
        std::vector<stretch::Player> players;
        uint64_t sampleId = 0;
        keydetect::Result keys;                  // computed on the analysis thread
        holdmodel::Model hold;                   // v29.27 partials + noise model of the sustain moment
        std::shared_ptr<const ogmodel::Model> og; // v29.29 the shared OG Model of the sample (cached per audio content)
        double sustainS = -1.0;                  // v29.26 One Shot mode: where the sustain (hold) region starts (source samples)
    };
    RTObject<Warp> wpub;
    int speedPort = -1, scanPort = -1;
    Warp* warp = nullptr;
    double hostBpm = 120.0;
    bool voiceWarp[kMaxVoices] {};
    std::vector<ogmodel::Player> holdVoices;       // v29.29 the hold now plays the shared OG Model (sized in the constructor)
    float holdMix[kMaxVoices] {};                 // the voice was started in warp mode
    struct Job { std::atomic<bool> cancel { false }, done { false }; std::unique_ptr<Warp> result; std::thread th; uint64_t id = 0; };
    std::unique_ptr<Job> job;
    uint64_t analysedId = 0;                       // UI thread: sample id of the published / running analysis
    std::atomic<int> wstate { 0 };
    std::atomic<bool> wantAnalysis { false };
    std::shared_ptr<WarpInfo> uiWarpInfo;
    void startAnalysis();
    void processWarp (const Ctx& c, const float* const* in, float* const* out, const SampleData& sd);
};

//------------------------------------------------------------------------------
struct ResynthData
{
    static constexpr int H = 512, E = 128, B = 24, S = 160, P = 48;   // v29.28: 512 harmonics (was 128: low notes lost the top octaves)
    int numFrames = 0;
    float frameRate = 93.75f;      // analysis frames per second
    float duration = 0;
    float rootPitch = 60;          // detected (median) pitch, MIDI
    float sampleRate = 48000;
    std::vector<float> harm;       // [frame * H + h]   harmonic amplitudes (h = 0 -> harmonic 1)
    std::vector<float> env;        // [frame * E + e]   spectral envelope (log spaced 30 Hz .. 18 kHz)
    std::vector<float> noise;      // [frame * B + b]   residual noise band magnitude
    std::vector<float> f0;         // [frame]           fundamental (Hz)
    std::vector<float> spec;       // [frame * S + s]   normalized dB spectrogram for display
    std::shared_ptr<const ogmodel::Model> og;   // v29.30 the shared OG Model (Mode = OG Model)
    std::vector<float> pr, pa;     // [frame * P + slot] tracked sinusoidal partials: frequency ratio to root, amplitude
    sgstereo::Field fieldStereo;
    std::vector<float> left, right; // empty for mono and legacy patches
    const float* channel (int ch) const { return left.empty() ? mono.data() : (ch ? right : left).data(); }
    std::vector<float> mono;       // source (for saving)
    std::string name;
    static float envFreq (int e) noexcept { return 30.0f * std::pow (600.0f, (float) e / (float) (E - 1)); }
    static float bandFreq (int b) noexcept { return 80.0f * std::pow (200.0f, (float) b / (float) (B - 1)); }
    static float specFreq (int s) noexcept { return 30.0f * std::pow (600.0f, (float) s / (float) (S - 1)); }
    static std::unique_ptr<ResynthData> analyze (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right = {});
};

class ResynthNode : public Node
{
public:
    explicit ResynthNode (const NodeSpec& s);
    void beginBlock (const GlobalInfo&) override { data = pub.acquire(); dataB = pubB.acquire(); }
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override { pub.collect(); pubB.collect(); }
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    // UI thread
    void loadAudio (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right = {});
    void loadAudioB (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right = {});   // morph target
    void clearB();
    const ResynthData* uiData() const { return uiShared.get(); }
    const ResynthData* uiDataB() const { return uiSharedB.get(); }
    float uiPlayhead() const { return head.load(); }
    enum P { pTune, pFine, pLevel, pRoot, pPosition, pSpeed, pPlay, pHarmonics, pTonal, pNoise, pFormant, pFShift,
             pBlur, pBright, pPitchTrack, pFMAmt, pFMMode, pMode, pMorph, pStretch, pOddEven, pHShift, pUnison, pDetune, pStereo,
             pLoopStart, pLoopEnd };
private:
    struct V
    {
        DynamicSpectralVoice osc, oscR;
        float gainL[ResynthData::P] {}, gainR[ResynthData::P] {}, quad[ResynthData::P] {};
        float incL[ResynthData::P] {}, incR[ResynthData::P] {}, incQ[ResynthData::P] {};
        float noiseR[1024] {};
        double pos = 0;
        float prevGate = 0;
        int countdown = 0;
        std::vector<float> noiseOut;   // OLA ring (1024)
        int nPos = 0, nHop = 0;
        Rng rng;
        double uph[8] {};              // unison phases (harmonic mode)
        // partial-mode oscillator bank (complex rotators)
        float zr[ResynthData::P] {}, zi[ResynthData::P] {}, wr[ResynthData::P] {}, wi[ResynthData::P] {};
        float amp[ResynthData::P] {}, ampInc[ResynthData::P] {};
        std::shared_ptr<ogmodel::Player> og; double ogPos = 0; int ogDir = 1;   // v29.30 Mode = OG Model
    };
    float harmonicAmp (const ResynthData* d, int f0i, int f1i, float ft, int k, float fAbs, float shift, bool formant, int bl) const noexcept;
    VoiceSlots<V> vs;                                  // v76: only the patch's voices (was all 128 up front)
    void reserveVoices (int n) override;
    RTObject<ResynthData> pub, pubB;
    ResynthData* data = nullptr;
    ResynthData* dataB = nullptr;
    std::shared_ptr<ResynthData> uiShared, uiSharedB;
    std::atomic<float> head { -1.0f };
    FMSlot fm;
};

//------------------------------------------------------------------------------
class SpectralFilterNode : public Node, public CurveHost
{
public:
    explicit SpectralFilterNode (const NodeSpec& s);
    void prepare (float sr) override;
    void beginBlock (const GlobalInfo&) override { curves.acquireAll(); }
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override { curves.collect(); }
    void saveExtra (ExtraData& d) const override { curves.save (d, "curve"); }
    void loadExtra (const ExtraData& d) override { curves.load (d, "curve"); }
    float latencySamples() const override { return (float) fftSize(); }
    // response for the UI (uses UI-side curves)
    float responseGain (float hz, float notePitch) const;
    // CurveHost
    int numCurves() const override { return 2; }
    std::string curveName (int i) const override { return i == 0 ? "Filter shape (Custom mode)" : "Rez shape (Custom rez)"; }
    Curve getCurve (int i) const override { return curves.ui[std::clamp (i, 0, 1)]; }
    void setCurve (int i, const Curve& c) override;
    std::string xAxisLabel (int) const override { return "20 Hz to 20 kHz (log)"; }
    enum P { pMode, pCutoff, pWidth, pSlope, pKey, pRezMode, pRezFreq, pRezAmt, pRezWidth, pRezKey, pTilt, pSmear, pFreeze, pMix, pSize, pOut, pDrive };
private:
    int fftSize() const noexcept { static const int s[] = { 1024, 2048, 4096 }; return s[std::clamp (pi (pSize), 0, 2)]; }
    float gainAt (float hz, float cutPitch, float rezPitch, float rezAmt, const CurveTable* fc, const CurveTable* rc, const Curve* fcu, const Curve* rcu) const noexcept;
    struct Ch { std::vector<float> inRing, outRing, prevMag, frozenMag, synPhase; };
    struct V { Ch ch[2]; int w = 0, hopCnt = 0, n = 0; bool frozenValid = false; };
    std::vector<V> vs;
    CurveSet<2> curves;
    std::vector<float> win[3];
};

//------------------------------------------------------------------------------
// Wavetable tools (editor backend + audio-to-wavetable resynthesis)
namespace wt
{
    constexpr int kFrame = 2048;
    using Frames = std::vector<std::vector<float>>;
    enum class Import { Fixed = 0, PitchSync = 1, Harmonic = 2, Formant = 3 };
    Frames fromAudio (const std::vector<float>& mono, float sampleRate, Import mode, int numFrames);
    Frames fromBuiltin (int bank);
    // per-frame spectrum (harmonics 1..n): magnitudes 0..1 (normalized to frame peak harmonic) and phases (cycles)
    void analyzeFrame (const std::vector<float>& frame, std::vector<float>& mags, std::vector<float>& phases, int numHarm);
    std::vector<float> synthFrame (const std::vector<float>& mags, const std::vector<float>& phases, int numHarm);
    void normalize (std::vector<float>& f);
    void removeDC (std::vector<float>& f);
    Frames morph (const std::vector<float>& a, const std::vector<float>& b, int numFrames, bool spectral);
    void phaseAlign (std::vector<float>& f);    // rotate so the fundamental starts at zero phase
}

} // namespace sg
