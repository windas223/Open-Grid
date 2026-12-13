// =============================================================================
//  Spectra Grid - granular engine
// =============================================================================
#pragma once
#include "SGNode.h"
#include "SGStretch.h"
#include <thread>

namespace sg
{
struct SampleData
{
    struct WarpMarker { float source = 0.0f, target = 0.0f; };
    std::vector<float> ch[2];
    float sampleRate = 48000.0f;
    std::string name;
    uint64_t id = 0;                  // identity of the audio (analyses refer to it)
    float rootHz = 0.0f;              // detected pitch of the sample (0 = none / unpitched)
    float rootConfidence = 0.0f;      // 0..1
    double metaTempo = 0.0;           // v60: tempo from the file's metadata (ACID chunk etc.), 0 = none
    int length() const noexcept { return (int) ch[0].size(); }
};

class GranularNode : public Node
{
public:
    static constexpr int kMaxGrains = 128;
    static constexpr int pSource = 0, pPosition = 1;
    explicit GranularNode (const NodeSpec& s) : Node (s) {}
    ~GranularNode() override;
    // v57: while an editor previews one sample player, every other sampler / granular module is silent
    // (the preview plays a note through the patch; it used to start the Sampler too)
    static std::atomic<const Node*> previewSolo;

    void prepare (float s) override;
    void beginBlock (const GlobalInfo&) override { sample = samplePub.acquire(); warpMap = warpPub.acquire(); mips = mipPub.acquire(); stp = stPub.acquire(); }
    void noteOn (int v, const VoiceInfo&) override;
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override;
    int stretchState() const noexcept { return stState.load(); }   // 0 none, 1 analysing, 2 ready (Stretch mode)
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;

    // UI thread
    void setSample (std::vector<float> left, std::vector<float> right, float sampleRate, const std::string& name);
    void setWarpMarkers (std::vector<SampleData::WarpMarker> markers);
    const std::vector<SampleData::WarpMarker>& uiWarpMarkers() const
    { static const std::vector<SampleData::WarpMarker> empty; return uiData ? uiMarkers : empty; }
    const SampleData* uiSample() const { return uiData.get(); }
    float uiPlayhead() const { return playhead.load(); }
    void setUiPlayhead (float p) noexcept { playhead.store (std::clamp (p, 0.0f, 1.0f)); }
    void seekSample (float p) noexcept
    {
        seekPosition.store (std::clamp (p, 0.0f, 1.0f), std::memory_order_relaxed);
        seekSerial.fetch_add (1, std::memory_order_release);
        setUiPlayhead (p);
    }
    void setPreviewTransport (bool playing, bool loop, float speed = 0.0f) noexcept
    { previewLoop.store (loop); previewSpeed.store (std::max (0.0f, speed)); previewPlaying.store (playing); }
    bool isPreviewPlaying() const noexcept { return previewPlaying.load(); }

private:
    // v49 granular engine rewrite (Kilohearts / Avenger class): band-limited windowed-sinc grains read from a mip-mapped
    // source, table windows with skew, sub-sample grain onsets, coherence-aware overlap gain, click-free note-on fades
    static constexpr int kSpectralFrame = 2048;
    static constexpr int kSpecPool = 24;            // spectral grains alive at once (each holds a rendered frame)
    static constexpr int kPad = 16;                 // guard samples around every buffer (sinc taps never wrap)
    static constexpr int kLevels = 5;               // mip levels: 1x, 1/2, 1/4, 1/8, 1/16
    struct Grain
    {
        bool  active = false, reverse = false, classic = true;
        double age = 0.0;                           // fractional: grains start between samples
        int   len = 1;
        float gl = 1, gr = 1, amp = 1;
        int   window = 0; float skew = 0.0f;
        double start = 0.0, rate[2] { 1.0, 1.0 };  // start / rate in the chosen mip level's samples
        int   level = 0, cut[2] { 0, 0 };
        int   frameOffset = 0, spec = -1;
        int   fade = -1, fadeLen = 1;               // >= 0: fading out (note-on steal)
    };
    struct SpecFrame { bool used = false; std::array<float, kSpectralFrame> audio[2] {}; };
    struct VoiceState
    {
        std::vector<float> buf[2];                  // live buffer: logical sample i is at [kPad + i], mirrored guards
        int write = 0;
        Grain grains[kMaxGrains];
        SpecFrame spec[kSpecPool];
        uint32_t spawned = 0;
        std::array<std::complex<float>, kSpectralFrame> fft[2] {};
        std::array<std::complex<float>, kSpectralFrame> mapped[2] {};
        double untilNext = 0;
        double scan = 0;
        uint32_t seenSeekSerial = 0;
        float prevTrig = 0;
        Rng rng;
        // v57 Stretch mode (the Sampler's spectral engine)
        bool stOn = false;
        double stScan = 0, stUntil = 0;
        float stSemis = 0;
    };
    struct StretchPack { std::unique_ptr<stretch::Analysis> a; std::vector<stretch::Player> players; uint64_t id = 0; };
    RTObject<StretchPack> stPub;
    StretchPack* stp = nullptr;
    struct Job { std::thread th; std::atomic<bool> cancel { false }, done { false }; std::unique_ptr<StretchPack> result; uint64_t id = 0; };
    std::unique_ptr<Job> job;
    uint64_t analysedId = 0;
    std::atomic<int> stState { 0 };
    void processStretch (const Ctx& c, const float* const* in, float* const* out, VoiceState& s);
    struct Mips { std::vector<float> ch[kLevels][2]; int len[kLevels] {}; int levels = 0; };   // each with kPad guards
    RTObject<Mips> mipPub;
    Mips* mips = nullptr;
    static std::shared_ptr<Mips> buildMips (const SampleData& d);
    static float window (int type, float t) noexcept;
    VoiceSlots<VoiceState> vs;
    void reserveVoices (int n) override;
    int liveLen = 1;
    RTObject<SampleData> samplePub;
    SampleData* sample = nullptr;
    struct WarpMap { std::vector<SampleData::WarpMarker> markers; };
    RTObject<WarpMap> warpPub;
    WarpMap* warpMap = nullptr;
    std::shared_ptr<SampleData> uiData;
    std::vector<SampleData::WarpMarker> uiMarkers;
    std::atomic<float> playhead { 0 };
    std::atomic<float> seekPosition { 0 };
    std::atomic<uint32_t> seekSerial { 0 };
    std::atomic<float> previewSpeed { 0.0f };
    std::atomic<bool> previewPlaying { false }, previewLoop { false };
    int fmPort = -1, fmAmtP = -1, fmModeP = 0;
};

} // namespace sg
