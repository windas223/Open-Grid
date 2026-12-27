// =============================================================================
//  Spectra Grid - Resynth X full-window editor (v16.9)
//    - the sound (or image) as a spectrogram with its tracked partials,
//      transients, loop region, start point and the live playhead
//    - drop audio or an image anywhere (on the B strip / with Shift: B)
//    - the neural net's latent map: every analysed frame of A (cyan) and
//      B (orange) as a point, the playing frame, and the Latent X / Y offset
//      (drag it); training progress and the net's error
//    - all parameters in sections
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "ParamPanel.h"
#include "../Core/SGResynthX.h"
#include "SpectralLutEditor.h"

namespace sgui
{
class ResynthXEditor : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit ResynthXEditor (SpectraGridProcessor& p);
    ~ResynthXEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    enum class Tool { Position, Loop, Paint, Erase };   // v29.30 Paint (Alt = boost) / Erase: spectral painting on the OG Model
    enum class View { Partials, Spectrogram, Lut };
    void setTool (Tool t);
    void setView (View v);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragMove (const juce::StringArray&, int x, int y) override;
    void fileDragExit (const juce::StringArray&) override { dropHover = false; repaint(); }
    void filesDropped (const juce::StringArray&, int x, int y) override;

    // for tests
    juce::Rectangle<float> mainArea() const noexcept { return specArea; }
    juce::Rectangle<float> latentArea() const noexcept { return latArea; }
    juce::Rectangle<float> bStripArea() const noexcept { return bArea; }
    ParamPanel& getPanel() noexcept { return panel; }
    juce::String statusText() const;

private:
    void timerCallback() override;
    std::shared_ptr<sg::Node> nodePtr() const;
    sg::ResynthXNode* rx (std::shared_ptr<sg::Node>& keep) const;
    void chooseFile (bool slotB);
    void buildImages (const sg::rx::Model& m, juce::Image& spec, juce::Image& parts);
    float xToPos (float x) const;
    float posToX (float p) const;
    juce::Point<float> latToPx (float x, float y) const;
    void setLatentFrom (juce::Point<float> p);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    uint64_t liveSig = 0; int slowTick = 0;      // v26: repaint only on change
    ParamPanel panel;
    juce::Viewport panelView;                 // the parameter sections scroll when the window is small
    Tool tool = Tool::Position;
    View view = View::Partials;
    juce::TextButton loadBtn { "Load sound / image..." }, loadBBtn { "Load B..." }, clearBBtn { "Clear B" }, retrainBtn { "Retrain net" }, closeBtn { "Close" },
                     posTool { "Position" }, loopTool { "Loop" }, loopAll { "Whole" }, partView { "Partials" }, specView { "Spectrogram" },
                     freezeBtn { "Freeze" }, auditionBtn { "Audition" }, lutView { "Spectral LUT" },
                     paintTool { "Paint" }, eraseTool { "Erase" }, clearPaint { "Clear paint" };
    void paintAt (juce::Point<float> p, bool erase, bool boost);   // v29.30
    juce::Image paintImg; int paintSig = -1;
    SpectralLutEditor lutEd;                  // v29.10: the (frequency x level) map, painted
    std::shared_ptr<sg::Node> lutKeep;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> topArea, toolArea;
    juce::Rectangle<float> specArea, bArea, latArea, infoArea;
    juce::Image specImg, partImg, bImg, bPartImg;
    const void* imgFor = nullptr; const void* bImgFor = nullptr;
    float loopAnchor = 0.0f;
    bool frozen = false; float speedBeforeFreeze = 1.0f;
    int auditionNote = -1;
    uint64_t auditionPress = 0;
    bool dropHover = false, dropOnB = false, draggingLatent = false;
    float hoverPos = -1.0f;
};
} // namespace sgui
