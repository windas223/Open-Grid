// =============================================================================
//  Spectra Grid - oscillator visualiser
//  Renders a copy of an oscillator module offline (own small engine, same
//  parameters and drawn data, one note) and shows one or two cycles of the
//  waveform and its harmonic spectrum. Used by the full oscillator editors and
//  the Additive partial editor. Never touches the audio thread.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include <thread>
#include <mutex>
#include <condition_variable>

namespace sgui
{
// Offline renderer: a private engine with one copy of the module wired to an Audio Out.
class OscRenderer
{
public:
    OscRenderer();
    ~OscRenderer();
    // Copies type, parameters and extra data from 'src' and renders 'n' samples (left channel) of one note,
    // after 'skip' samples of warm-up. Returns false if the module cannot be rendered.
    bool render (const std::string& type, const std::vector<float>& params, const sg::ExtraData& extra,
                 int note, int skip, int n, std::vector<float>& out);
private:
    std::unique_ptr<sg::Engine> engine;
};

// Renders and returns two cycles (512 points, peak-normalised) of the module at 'note'; peak = absolute peak level.
bool renderCycles (OscRenderer& r, const std::string& type, const std::vector<float>& params, const sg::ExtraData& extra,
                   int note, float tuneSemis, std::vector<float>& wave, float& peak);

class OscScope : public juce::Component, private juce::Timer
{
public:
    explicit OscScope (SpectraGridProcessor& p);
    ~OscScope() override;
    void setNode (int nodeId);              // -1 = none
    void setNote (int midiNote) { note = midiNote; invalidate(); }
    int  getNote() const noexcept { return note; }
    void invalidate() { forceRender = true; }   // e.g. after drawing partials
    enum class Layout { Stacked, SideBySide, WaveOnly };
    void setLayout (Layout l) { layout = l; repaint(); }
    juce::Colour colour { 0xff5ee8d2 };

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // v16.13: free drawing on the display. When enabled, dragging on the waveform pane draws one cycle
    // (both shown cycles are the same cycle) and dragging on the harmonics pane sets bar levels.
    // The callbacks fire when the mouse is released.
    void setDrawEnabled (bool on) { drawEnabled = on; drawing = 0; repaint(); }
    bool isDrawEnabled() const noexcept { return drawEnabled; }
    std::function<void (const std::vector<float>&)> onDrawWave;          // one cycle, 512 points, -1..1
    std::function<void (const std::vector<float>&)> onDrawHarmonics;     // dB of harmonics 1..64 (0 = loudest, -72 = off)
    juce::Rectangle<float> waveArea() const;                             // where the panes are (also for tests)
    juce::Rectangle<float> harmArea() const;
    const std::vector<float>& drawnCycle() const noexcept { return drawCyc; }
    // v77: drawing resolution (512 = 255 partials; the additive uses 4096 = 2047 partials) and an optional seed: the
    // cycle the drawing starts from (else the displayed, peak-normalised wave)
    int drawResolution = 512;
    std::function<std::vector<float>()> seedCycle;
    const std::vector<float>& drawnSeed() const noexcept { return seedCyc; }
    const std::vector<float>& drawnHarmonics() const noexcept { return drawHarm; }
    const std::vector<float>& drawnHarmonicSeed() const noexcept { return seedHarm; }

    // results (also for tests)
    // animation: show a pre-rendered frame instead of rendering (Animate mode); the display eases towards it
    void showFrame (const std::vector<float>& w, const std::vector<float>& h, const juce::String& caption);
    void endFrames() { framesMode = false; caption = {}; acceptedRender = ++renderSequence; invalidate(); }
    bool isShowingFrames() const noexcept { return framesMode; }
    std::function<float (int)> liveHarmonic;                                // optional: live level of harmonic k (0..63) of the playing voice
    const std::vector<float>& cycleWave() const noexcept { return wave; }     // two cycles, peak-normalised
    const std::vector<float>& harmonics() const noexcept { return harm; }     // dB of harmonics 1..64 (relative to the strongest)
    float peak() const noexcept { return peakLevel; }
    int renders() const noexcept { return renderCount; }
    bool renderNow();                                                        // synchronous (tests, first open)

private:
    void timerCallback() override;
    SpectraGridProcessor& proc;
    OscRenderer renderer;
    // v26: background rendering (the newest request wins; results are picked up by the timer)
    struct Job { std::string type; std::vector<float> params; sg::ExtraData extra; int note = 48, nodeId = -1, patchVersion = 0; float tune = 0.0f; uint64_t sequence = 0; };
    struct Result { bool ok = false; juce::String status; std::vector<float> wave, harm; float peak = 0.0f, f0 = 0.0f; int note = 48, nodeId = -1, patchVersion = 0; uint64_t sequence = 0; };
    uint64_t renderSequence = 0, acceptedRender = 0;
    bool gatherJob (Job&);
    static void compute (OscRenderer&, const Job&, Result&);
    bool apply (Result&);
    void requestRender();
    void workerLoop();
    OscRenderer workerRenderer;
    std::mutex jobMx;
    std::condition_variable jobCv;
    Job pendingJob;
    Result doneResult;
    bool hasJob = false, hasResult = false, quit = false;
    std::thread worker;
    int nodeId = -1, note = 48;
    Layout layout = Layout::Stacked;
    std::vector<float> wave, harm;
    std::vector<float> seedCyc;
    std::vector<float> dispWave, dispHarm;                                   // what is drawn: eases towards wave / harm (smooth morphs)
    bool framesMode = false;
    juce::String caption;
    float peakLevel = 0.0f, f0 = 0.0f;
    uint64_t lastSig = 0;
    bool forceRender = true;
    int ticks = 0, renderCount = 0;
    juce::String status;
    bool drawEnabled = false;
    int drawing = 0;                                                         // 0 none, 1 wave, 2 harmonics
    std::vector<float> drawCyc, drawHarm, seedHarm;
    float lastDX = -1.0f, lastDY = 0.0f;
    void layoutAreas (juce::Rectangle<float>& wr, juce::Rectangle<float>& sr) const;
    void drawAt (juce::Point<float> p, bool first);
};
} // namespace sgui
