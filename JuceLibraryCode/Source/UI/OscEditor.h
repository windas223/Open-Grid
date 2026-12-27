// =============================================================================
//  Spectra Grid - full-window oscillator editor (double-click an oscillator):
//  big oscilloscope + harmonic spectrum of the module as it sounds, a sweep
//  strip that previews the main timbre control at five settings (click one to
//  use it), every parameter as a knob in sections, and an audition key.
//  Used by Spectral Osc, Complex Osc, Phase Distortion and every other
//  oscillator that has no editor of its own.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "OscPreview.h"
#include "ParamPanel.h"
#include "ModuleEditors.h"
#include <future>

namespace sgui
{
class OscEditor : public juce::Component, private juce::Timer
{
public:
    explicit OscEditor (SpectraGridProcessor& p);
    ~OscEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    static bool handles (const sg::NodeSpec& s);       // which modules use this editor

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // for tests
    OscScope& getScope() noexcept { return scope; }
    ParamPanel& getPanel() noexcept { return panel; }
    int sweepParam() const noexcept { return sweepP; }
    int sweepCount() const noexcept { return (int) sweep.size(); }
    juce::Rectangle<int> sweepCell (int i) const;
    bool renderSweep();
    // custom editors (drawn curves: PD custom wave / warp points, spectral mask)
    bool hasCurveEditor() const noexcept { return curveHost; }
    CurveEditor& getCurveEditor() noexcept { return curveEd; }
    void selectCurve (int i);
    // Animate: plays the sweep control through its range as a morph in the oscilloscope
    void setAnimate (bool on);
    bool isAnimating() const noexcept { return animating; }
    int animFrameCount() const noexcept { return (int) anim.size(); }
    // v16.13: free drawing on the oscilloscope (Spectral Osc, Phase Distortion, Additive)
    bool canDrawOnScope() const noexcept { return drawable; }
    void setDrawOnScope (bool on);
    bool applyDrawnWave (const std::vector<float>& cycle);           // one cycle, -1..1
    bool applyDrawnHarmonics (const std::vector<float>& dB, bool fromScope = false);
    static sg::Curve cycleToPhaseMap (const std::vector<float>& cycle, int points = 256);   // PD custom phase map uses 256 frame intervals

private:
    void timerCallback() override;
    void chooseSweep();                       // sweep the active warp / mutator amount, else the main timbre control
    void pushCurve();
    void editPartialAt (juce::Point<int>);
    void refreshPartials();
    struct Thumb { std::vector<float> wave; float value = 0, peak = 0; juce::String label; };
    struct SweepResult { uint64_t signature; int node, param; std::vector<Thumb> frames; };
    std::future<SweepResult> sweepJob;
    juce::String sweepName;
    int highlightedSweep = -1;
    SpectraGridProcessor& proc;
    int nodeId = -1;
    juce::String title, subtitle;
    juce::Colour accent { 0xff5ee8d2 };
    OscScope scope;
    ParamPanel panel;
    OscRenderer sweepRenderer;
    juce::TextButton closeBtn { "Close" }, auditionBtn { "Audition" }, layoutBtn { "Side by side" };
    juce::ComboBox noteBox;
    int sweepP = -1;
    std::vector<Thumb> sweep;
    uint64_t sweepSig = 0;
    int auditionNote = -1;
    uint64_t auditionPress = 0;
    juce::Rectangle<int> topArea, routingArea, sweepArea, curveArea;
    juce::Rectangle<int> partialArea, partialPlot;
    juce::TextButton partialTab { "Partials" }, curvesTab { "Curves" }, phaseTab { "Edit phase" };
    juce::TextButton warpCurveBtn { "Custom Warp" }, mutatorCurveBtn { "Mutator Curve" };
    juce::ComboBox partialPage;
    std::vector<float> partialAmps, partialPhases;
    bool showPartials = false, drawingPartials = false;
    int lastPartial = -1;
    float lastPartialValue = 0.0f;
    // custom curve editor
    bool curveHost = false;
    CurveEditor curveEd;
    juce::ComboBox curveSel;
    juce::TextButton drawBtn { "Draw" }, smoothBtn { "Smooth" }, flatBtn { "Reset" }, libBtn { "Library" };
    void showCurveLibrary();
public:
    static juce::File curveFolder();                                  // Documents/Spectra Grid/Mutators
    static bool saveCurveFile (const juce::String& name, const sg::Curve&);
    static bool loadCurveFile (const juce::File&, sg::Curve&);
private:
    int curveIndex = 0;
    bool curveDirty = false;
    juce::String nodeType;
    uint64_t sweepChoiceSig = 0;
    // animation
    juce::TextButton animBtn { "Animate" };
    float drawSeedPeak = 1.0f;                       // v77 additive: peak of the raw cycle the drawing starts from
    bool drawable = false;
    bool animating = false;
    struct AnimFrame { std::vector<float> wave, harm; float value = 0; };
    std::vector<AnimFrame> anim;
    std::weak_ptr<sg::Node> animatedNode;
    int animatedParam = -1;
    float originalSweepValue = 0.0f, lastSweepValue = 0.0f;
    double animationStartMs = 0.0;
    void visibilityChanged() override;
};
} // namespace sgui
