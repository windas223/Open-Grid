// =============================================================================
//  Spectra Grid - modern step sequencer / arpeggiator / piano-roll pattern player
//  Piano roll, step lanes and MIDI generation.
// =============================================================================
#pragma once
#include "SGCurve.h"

namespace sg
{
struct SeqNote
{
    float start = 0, len = 0.25f;   // beats
    int   pitch = 60;
    float vel = 0.8f;               // 0..1
    float prob = 1.0f;              // 0..1
    int   ratchet = 1;              // 1..8 repeats inside the note
    bool  slide = false;            // legato into the next note
    bool  muted = false;
    int every = 1, phase = 0, condition = 0; // 0 always, 1 previous played, 2 previous skipped
    float pitchMid = 0, pitchEnd = 0, velocitySpread = 0;
    float timingSpread=0, lengthSpread=0, repeatGate=.7f; int pitchOctaves=0;
};

struct SeqPattern
{
    std::vector<SeqNote> notes;
    float lengthBeats = 4.0f;
    std::vector<float> flatten() const;
    static SeqPattern fromFlat (const std::vector<float>&);
    void sortNotes() { std::stable_sort (notes.begin(), notes.end(), [] (const SeqNote& a, const SeqNote& b) { return a.start < b.start; }); }
};

class SequencerNode : public Node
{
public:
    enum P { pPlay, pGrid, pSpeed, pSwing, pTranspose, pDirection, pGate, pVelScale, pHumTime, pHumVel,
             pScale, pRoot, pOutput, pOctJump, pDensity, pRatchetDecay, pChord, pStrum, pKeyFollow, pRepeat, pSeed };
    explicit SequencerNode (const NodeSpec& s);
    void prepare (float sr) override;
    void beginBlock (const GlobalInfo&) override { pattern = pub.acquire(); }
    void process (const Ctx& c, const float* const* in, float* const* out) override;
    void collectGarbage() override { pub.collect(); }
    bool interceptsHostNotes() const override { const int m = pi (pPlay); return (connectedIns.load (std::memory_order_relaxed) & 1u) && pi (pOutput) == 0 && (m == 2 || m == 3); }
    void saveExtra (ExtraData&) const override;
    void loadExtra (const ExtraData&) override;

    // UI thread
    const SeqPattern& getPattern() const { return ui; }
    uint64_t patternRevision() const noexcept { return uiRevision; } // message thread
    void setPattern (const SeqPattern& p);
    float uiPlayhead() const { return head.load(); }        // beats inside pattern, -1 when stopped
    float gridBeats() const noexcept;                        // step length in beats
    static std::vector<std::string> gridNames();
    static SeqPattern demoPattern();

private:
    struct Active { int pitch; int samplesLeft; };
    void noteOnOut (int pitch, float vel, int samplesUntilOff, const Ctx& c, int offset, float mid = 0, float end = 0);
    void allOff (const Ctx& c, int offset = 0);
    int  quantize (int pitch) const noexcept;
    void stepEvent (int srcStep, double stepStartSample, const Ctx& c, int baseKey, double beatsPerSample, long long cycle);

    SeqPattern ui;
    RTObject<SeqPattern> pub;
    SeqPattern* pattern = nullptr;
    std::vector<Active> active;
    std::atomic<float> head { -1.0f };
    double freeBeat = 0.0;
    long long lastStep = -1;
    int dirStep = 0, brownStep = 0;
    bool wasRunning = false, hasStep = false;
    double hostOrigin = 0.0;
    double lastEndBeat = 0.0;
    int lastPlayMode = -1, lastOutputMode = -1;
    bool previousClock = false, previousReset = false;
    int elapsedClock = 0;
    Rng rng { 90210 };
    // mono signal outputs
    float outPitch = 60, outVel = 0;
    float bendMid=0, bendEnd=0; int bendAge=0, bendLength=1; bool previousPlayed=false;
    int trigSamples = 0, endTrig = 0;
    struct Pending { int pitch; float vel; int delay; int len; float mid=0,end=0; };
    std::vector<Pending> pending;   // strum / ratchet / humanize delays
    std::array<int, 16> heldScratch {};
    uint64_t uiRevision = 0;
};

} // namespace sg
