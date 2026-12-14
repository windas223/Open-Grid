// =============================================================================
//  Spectra Grid - Resynth X (v16.9): next-generation resynthesis engine
//
//  v30 sound model = bandwidth-enhanced partials + transients (Fitz & Haken's reassigned bandwidth-enhanced
//  additive model): there is no separate noise layer any more. Every partial has a frequency, an amplitude and a
//  noisiness (bandwidth) 0..1 and plays  A cos(phi) (sqrt (1 - bw) + sqrt (bw) z(t)), z = narrowband noise locked to
//  the partial. Non-sinusoidal energy is associated with the partial it surrounds (breath on a flute harmonic, bow
//  hiss, rosin); energy far from any partial goes to a fixed bank of NC bandwidth-enhanced "air" partials.
//  Analysed from audio or painted
//  from an image (x = time, y = pitch, brightness = level,
//  red / green = left / right):
//    - up to 1200 tracked partials per frame (peak picking with parabolic
//      interpolation, frame-to-frame tracking so every partial keeps its
//      oscillator), f0 track and root detection (harmonic sieve)
//    - noise residual in 32 bands (sines removed from the spectrum first)
//    - onsets: the original attacks are kept and replayed (transient layer)
//    - a light neural net (69-48-6-48-69 autoencoder) learns
//      the timbre space of A (+ B) in the background after loading; its
//      latent space is rotated to principal axes so Latent X / Y are the two
//      main ways the timbre changes. Used for Neural morph A <-> B (latent
//      interpolation), latent exploration, drift and timbre smoothing.
//  Playback: One-shot, Loop (with crossfade), Ping-pong, Scan; time and pitch
//  independent; formant preserve / shift, harmonic lock, stretch, unison.
//  No JUCE: the UI decodes files / images and hands over plain arrays.
// =============================================================================
#pragma once
#include "SGStereoSource.h"
#include "SGModel.h"
#include "SGNode.h"
#include "SGCore.h"
#include <thread>
#include <mutex>
#include <memory>
#include "SGPartialField.h"

namespace sg
{
namespace rx
{
constexpr int K = 1200;         // tracked partial / harmonic oscillator slots
constexpr int NB = 32;          // timbre / noise bands (40 Hz .. 16 kHz, log spaced)
constexpr int S = 128;          // display rows (spectrogram)
constexpr int NC = 64;          // bandwidth-enhanced "air" partials (slots K - NC .. K - 1): energy not near any tracked partial
inline float carrierHz (int j) noexcept { return 30.0f * std::pow (20000.0f / 30.0f, (float) j / (float) (NC - 1)); }
// low-pass cutoff of a partial's noise modulator (its bandwidth, +- this many Hz around the partial)
inline float partialNoiseHz (float hz) noexcept { return std::clamp (0.03f * hz, 25.0f, 300.0f); }
inline float carrierNoiseHz (float hz) noexcept { return 0.055f * hz; }      // half the carrier spacing: the bank tiles the spectrum
inline float bandFreq (int b) noexcept { return 40.0f * std::pow (400.0f, (float) b / (float) (NB - 1)); }
inline float bandPos (float hz) noexcept { return std::log (std::max (hz, 1.0f) / 40.0f) / std::log (400.0f) * (float) (NB - 1); }
inline float specFreq (int s) noexcept { return 30.0f * std::pow (600.0f, (float) s / (float) (S - 1)); }

// per-frame sound features the neural net learns (v16.10: every aspect of the model, not only the timbre)
namespace feat
{
    constexpr int Tonal = 0;            // 32 log band levels of the partials
    constexpr int Noise = NB;           // 32 log band levels of the noise
    constexpr int Pitch = 2 * NB;       // pitch deviation from the root (octaves), 0 when unvoiced
    constexpr int Voiced = Pitch + 1;   // 0 / 1
    constexpr int Inharm = Pitch + 2;   // how far the partials sit from the harmonic series (x4)
    constexpr int Flux = Pitch + 3;     // attack / change strength 0..1
    constexpr int Density = Pitch + 4;  // how many partials sound (log scale 0..1)
    constexpr int Count = Pitch + 5;
}

// the light neural net: autoencoder over the per-frame features
struct Net
{
    static constexpr int I = feat::Count, H = 48, Z = 6;
    static constexpr int kW1 = 0, kB1 = kW1 + H * I, kW2 = kB1 + H, kB2 = kW2 + Z * H, kW3 = kB2 + Z, kB3 = kW3 + H * Z, kW4 = kB3 + H, kB4 = kW4 + I * H,
                         kParams = kB4 + I;
    std::vector<float> w = std::vector<float> ((size_t) kParams, 0.0f);
    float mean[I] {}, scale[I] {};              // input normalisation
    float zStd[Z] { 1, 1, 1, 1 };               // spread of the latent codes (after the principal-axes rotation)
    float loss = 0;                             // final reconstruction error (normalised units, MSE)
    int steps = 0;
    bool trained = false;
    void encode (const float* x, float* z) const noexcept;       // x: raw log envelope
    void decode (const float* z, float* x) const noexcept;       // x: raw log envelope
    std::vector<float> save() const;
    bool load (const std::vector<float>& v);
};

struct Model
{
    std::string name;
    bool fromImage = false;
    float sampleRate = 48000, frameRate = 187.5f, duration = 0, rootPitch = 60;
    float noiseToRms = 0;                       // noise band level -> noise RMS (depends on the analysis FFT size)
    int frames = 0;
    std::vector<float> fr, am, pan;             // [f * K + k]  Hz, linear amplitude, -1..1 (pan: images only, else empty)
    std::vector<float> bw;                      // [f * K + k]  noisiness 0 (pure sine) .. 1 (pure noise band); empty = all 0
    std::vector<uint16_t> rank;                 // [f * K + k]  loudness rank in the frame (0xffff = slot silent)
    std::vector<float> f0;                      // [f]          Hz, 0 = unvoiced
    std::vector<float> noise;                   // [f * NB + b] non-sinusoidal band level (linear, analysis units): net feature only
    std::vector<float> timbre;                  // [f * NB + b] log band envelope of the whole frame (formants)
    std::vector<float> features;                // [f * Net::I] what the net learns (see rx::feat)
    std::vector<float> flux;                    // [f] onset strength 0..1
    std::vector<float> lat;                     // [f * Net::Z] latent codes (filled after training)
    std::vector<float> spec;                    // [f * S + s]  display 0..1
    std::vector<int> onsetFrame, onsetSample;   // detected attacks
    sgstereo::Field fieldStereo;
    std::vector<float> left, right; // empty for mono and legacy patches
    const float* channel (int ch) const { return left.empty() ? mono.data() : (ch ? right : left).data(); }
    std::vector<float> mono;                    // source audio (saved with the patch, transient layer)
    int imgW = 0, imgH = 0;                     // source image (saved with the patch)
    std::vector<float> imgLum, imgPan;
};

// v29.10 lookup-table spectral transformation (after Kobayashi, "Lookup Table Based Audio Spectral Transformation",
// DAFx 2025): a 2D map over (frequency, level) - like a colour-grading LUT - that gives every partial a gain and a pitch
// shift. One map can be an EQ, a spectral compressor / expander / gate, a level-dependent pitch warp, an octave fold or
// an inharmonic stretch, and any combination of them. Applied per partial (no FFT), bilinear between the cells.
struct SpectralLut
{
    static constexpr int NF = 32, NL = 25;                     // columns: 20 Hz .. 20 kHz (log); rows: -96 .. 0 dB (4 dB)
    float gainDb[NL * NF] {};                                  // [row * NF + col]
    float semis[NL * NF] {};
    static float colOf (float hz) noexcept { return std::clamp (std::log2 (std::max (hz, 1.0f) / 20.0f) / std::log2 (1000.0f) * (float) (NF - 1), 0.0f, (float) (NF - 1)); }
    static float rowOf (float db) noexcept { return std::clamp ((db + 96.0f) / 4.0f, 0.0f, (float) (NL - 1)); }
    static float colHz (int c) noexcept { return 20.0f * std::pow (1000.0f, (float) c / (float) (NF - 1)); }
    static float rowDb (int r) noexcept { return -96.0f + 4.0f * (float) r; }
    void lookup (float hz, float db, float& g, float& st) const noexcept
    {
        const float x = colOf (hz), y = rowOf (db);
        const int c0 = std::min ((int) x, NF - 2), r0 = std::min ((int) y, NL - 2);
        const float fx = x - (float) c0, fy = y - (float) r0;
        auto at = [&] (const float* t) { const float a = t[r0 * NF + c0] * (1 - fx) + t[r0 * NF + c0 + 1] * fx, b = t[(r0 + 1) * NF + c0] * (1 - fx) + t[(r0 + 1) * NF + c0 + 1] * fx; return a * (1 - fy) + b * fy; };
        g = at (gainDb); st = at (semis);
    }
};
// built-in maps: 0 Off, 1 Spectral Compressor, 2 Upward Compressor, 3 Expander / Gate, 4 Smile EQ, 5 Loud Up / Quiet Down,
// 6 Octave Fold (> 2 kHz down an octave), 7 Inharmonic Stretch, 8 Quiet Shimmer (quiet partials +12), 9 Custom (user)
constexpr int kLutPresets = 10;
const SpectralLut& lutPreset (int i);
inline const char* lutPresetName (int i)
{
    static const char* n[] = { "Off", "Spectral Compressor", "Upward Compressor", "Expander / Gate", "Smile EQ", "Loud Up / Quiet Down",
                               "Octave Fold", "Inharmonic Stretch", "Quiet Shimmer", "Custom" };
    return n[std::clamp (i, 0, kLutPresets - 1)];
}

std::unique_ptr<Model> analyzeAudio (std::vector<float> mono, float sampleRate, const std::string& name, const std::atomic<bool>* cancel = nullptr, std::vector<float> right = {});
// lum / pan: row-major, row 0 = top (highest pitch); 0..1 and -1 (red, left) .. +1 (green, right)
std::unique_ptr<Model> fromImage (int w, int h, std::vector<float> lum, std::vector<float> pan, const std::string& name, float seconds = 0);
void computeFeatures (Model& m);                // fills m.features (after analysis / image)
// trains on every frame of the given models; false if cancelled. progress 0..1
bool train (Net& net, const std::vector<const Model*>& data, int steps, std::atomic<float>* progress, const std::atomic<bool>* cancel, uint32_t seed = 0x5eedu);
void encodeAll (const Net& net, Model& m);
} // namespace rx

class ResynthXNode : public Node
{
public:
    explicit ResynthXNode (const NodeSpec& s);
    ~ResynthXNode() override;
    void prepare (float sr) override;
    void reserveVoices (int n) override;
    void beginBlock (const GlobalInfo&) override { cur = pub.acquire(); }
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override;
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;
    // v29.10 custom spectral LUT (preset "Custom"): UI thread writes, the audio thread reads the published copy
    rx::SpectralLut customLut() const { std::lock_guard<std::mutex> g (lutLock); return lutBuf[lutIdx.load()]; }
    void setCustomLut (const rx::SpectralLut& t)
    {
        std::lock_guard<std::mutex> g (lutLock);
        const int next = 1 - lutIdx.load();
        lutBuf[next] = t;
        lutIdx.store (next, std::memory_order_release);
    }

    // UI thread: loading starts the analysis + training in the background
    void loadAudio (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right = {});
    void loadAudioB (std::vector<float> mono, float sampleRate, const std::string& name, std::vector<float> right = {});
    void loadImage (int w, int h, std::vector<float> lum, std::vector<float> pan, const std::string& name);
    void loadModelB (std::shared_ptr<rx::Model> b);           // e.g. an image as the morph target
    void clearB();
    void retrain();
    bool waitReady (int timeoutMs);             // tests / export: pumps collectGarbage until analysis + training are done
    // what the UI shows
    std::shared_ptr<const rx::Model> modelA() const { std::lock_guard<std::mutex> g (lock); return uiA; }
    std::shared_ptr<const rx::Model> modelB() const { std::lock_guard<std::mutex> g (lock); return uiB; }
    std::shared_ptr<const rx::Net> net() const { std::lock_guard<std::mutex> g (lock); return uiNet; }
    int stage() const noexcept { return stageV.load(); }          // 0 idle / ready, 1 analysing, 2 training
    float progress() const noexcept { return progressV.load(); }
    float uiPlayhead() const noexcept { return head.load(); }     // frame position of the newest voice (-1 = none)
    float uiLatent (int i) const noexcept { return headLat[std::clamp (i, 0, 1)].load(); }

    enum P { pTune, pFine, pLevel, pRoot, pPosition, pSpeed, pPlay, pLoopStart, pLoopEnd, pLoopFade, pPartials, pTonal, pNoise, pTrans,
             pBright, pPitchTrack, pLock, pStretch, pFormant, pFShift, pBlur, pNeural, pLatX, pLatY, pDrift, pMorph, pUnison, pDetune,
             pStereo, pAttack, pRelease, pSynthesis, pLut, pLutAmt, pLutFreq, pLutLevel,
             pField0, pMorphMode = pField0 + 14, pAlign, pBeatLock, pDetTilt, pDetRnd,
             pToneNoise, pRealSynth, pHoldMode, pZones, pNumParams };   // v29.30 OG Model macros   // v29.18
    static constexpr int kMaxUni = 4;
    // neural / morph result for one control block: log gains per band (tonal, noise), pitch offset (semitones),
    // stretch change, transient gain, partial density factor
    struct Aspects { float tonal[rx::NB] {}, noise[rx::NB] {}; float semis = 0, stretch = 0, trans = 1, density = 1; };
private:
    mutable std::mutex lutLock;
    rx::SpectralLut lutBuf[2];
    std::atomic<int> lutIdx { 0 };
    struct Bundle { std::shared_ptr<const rx::Model> a, b; std::shared_ptr<const rx::Net> net; std::shared_ptr<const ogmodel::Model> og, ogB; };   // og: v29.30 shared OG Model of A, ogB: v29.34 of B (partial morph)
    std::vector<std::unique_ptr<ogmodel::Player>> ogp;   // v29.30 one OG player per voice (Synthesis = OG Model)
    std::vector<double> ogPrev;
    std::vector<int> ogZone;                             // v29.31 the zone each voice plays (-1 = none)
    struct V
    {
        double pos = 0; int dir = 1;
        double fieldT = 0;                                  // v29.18: seconds since note-on (partial field)
        float env = 0; bool active = false;
        float zr[kMaxUni][rx::K] {}, zi[kMaxUni][rx::K] {};
        float aL[kMaxUni][rx::K] {}, aR[kMaxUni][rx::K] {};          // current amplitudes per channel (ramped)
        float sm[rx::K] {};                                            // blur state
        float drift[rx::Net::Z] {}, driftV[rx::Net::Z] {};
        float semis = 0;                                               // smoothed neural pitch offset
        bool live[rx::K] {};
        // bandwidth enhancement: noise amplitude (ramped) and the 2-pole noise modulator per oscillator
        float bL[kMaxUni][rx::K] {}, bR[kMaxUni][rx::K] {};
        float n1[kMaxUni][rx::K] {}, n2[kMaxUni][rx::K] {};
        uint32_t seed[kMaxUni][rx::K] {};
        // transient
        ogmodel::AttackReplay attacks;
        double attackEnd = -1.0;
        Rng rng;
    };
    void startJob (std::function<void()> fn);
    void runTraining (std::shared_ptr<rx::Model> a, std::shared_ptr<rx::Model> b, std::shared_ptr<rx::Net> pre);
    void aspects (const Bundle& B, float posA, float morph, float neural, const float* latOff, Aspects& out) const noexcept;
    VoiceSlots<V> vs;
    RTObject<Bundle> pub;
    Bundle* cur = nullptr;
    mutable std::mutex lock;
    std::shared_ptr<const rx::Model> uiA, uiB;
    std::shared_ptr<const rx::Net> uiNet;
    std::unique_ptr<Bundle> ready;              // finished by the worker, published by the UI thread
    std::thread worker;
    std::atomic<bool> cancel { false };
    std::atomic<int> stageV { 0 };
    std::atomic<float> progressV { 0 };
    std::atomic<float> head { -1.0f };
    std::atomic<float> headLat[2] {};
public:
    bool demoPending = true;
    std::atomic<bool> autoSetup { false };
    // v29.30 spectral painting (Synthesis = OG Model): UI thread edits a copy and publishes it; the audio thread reads
    ogmodel::PaintMap paintCopy() const { std::lock_guard<std::mutex> g (paintLock); return paintBuf[paintIdx.load()]; }
    void setPaint (const ogmodel::PaintMap& pm) { std::lock_guard<std::mutex> g (paintLock); const int nx = 1 - paintIdx.load(); paintBuf[nx] = pm; paintIdx.store (nx, std::memory_order_release); }
    mutable std::mutex paintLock;
    ogmodel::PaintMap paintBuf[2];
    std::atomic<int> paintIdx { 0 };      // v29.30: the next analysed drop configures the module automatically
    std::atomic<int> activePartials { 0 };      // oscillators running in the last block (newest voice)
    static std::vector<float> demoSound (float sampleRate);                    // a fresh module plays a built-in demo sound until something is loaded
    std::atomic<uint64_t> headAge { 0 };
    std::vector<float> savedNet;                // weights loaded with a patch: used instead of training
};
} // namespace sg
