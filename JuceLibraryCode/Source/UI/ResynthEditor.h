// =============================================================================
//  Spectra Grid - Resynth full-window editor with dedicated tools:
//    Position tool  - click / drag the start point
//    Loop tool      - drag a loop region on the spectrogram (Loop playback wraps inside it)
//    Root tool      - click at a pitch to set the root (the f0 track is drawn to help)
//    Freeze         - stops the scan (Speed 0) and restores it when released
//    Views          - spectrogram or the 128-harmonic matrix that is resynthesised
//    Frame inspector- harmonics, spectral envelope and noise bands of the frame under the
//                     mouse (or at the playhead / start point)
//  plus Load A / Load B / Clear B, audition and every parameter in sections.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "ParamPanel.h"
#include "../Core/SGNodesExt.h"

namespace sgui
{
class ResynthEditor : public juce::Component, private juce::Timer
{
public:
    explicit ResynthEditor (SpectraGridProcessor& p);
    ~ResynthEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    enum class Tool { Position, Loop, Root };
    enum class View { Spectrogram, Harmonics };
    void setTool (Tool t);
    Tool getTool() const noexcept { return tool; }
    void setView (View v);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // for tests
    juce::Rectangle<float> mainArea() const noexcept { return specArea; }
    int inspectedFrame() const noexcept { return frameShown; }
    ParamPanel& getPanel() noexcept { return panel; }
    void toggleFreeze();
    bool isFrozen() const noexcept { return frozen; }

private:
    void timerCallback() override;
    std::shared_ptr<sg::Node> nodePtr() const;
    sg::ResynthNode* resynth (std::shared_ptr<sg::Node>& keep) const;
    void loadA();
    void loadB();
    void buildImages (const sg::ResynthData& d);
    float xToPos (float x) const;
    float posToX (float p) const;
    float yToPitch (float y) const;
    float pitchToY (float midi) const;
    void drawFrame (juce::Graphics&, const sg::ResynthData&, int frame, juce::Rectangle<float>);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    uint64_t liveSig = 0; int slowTick = 0;      // v26: repaint only on change
    ParamPanel panel;
    Tool tool = Tool::Position;
    View view = View::Spectrogram;
    juce::TextButton loadBtn { "Load A..." }, loadBBtn { "Load B..." }, clearBBtn { "Clear B" }, closeBtn { "Close" },
                     posTool { "Position" }, loopTool { "Loop" }, rootTool { "Root" },
                     specView { "Spectrogram" }, harmView { "Harmonics" }, freezeBtn { "Freeze" }, auditionBtn { "Audition" }, loopAll { "Whole" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> topArea, toolArea;
    juce::Rectangle<float> specArea, frameArea, bArea;
    juce::Image specImg, harmImg;
    const void* imgFor = nullptr;
    int hoverFrame = -1, frameShown = -1;
    float loopAnchor = 0.0f;
    bool frozen = false; float speedBeforeFreeze = 1.0f;
    int auditionNote = -1;
    uint64_t auditionPress = 0;
    bool undoPushed = false;
};
} // namespace sgui
