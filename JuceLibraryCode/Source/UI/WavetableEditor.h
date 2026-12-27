// =============================================================================
//  Spectra Grid - wavetable editor: 3D waterfall, frame list,
//  draw / line / smooth tools, harmonic editor, formulas, generators,
//  processing, morphing and audio-to-wavetable resynthesis (4 modes)
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGNodesExt.h"
#include "ModuleEditors.h"

namespace sgui
{
class WavetableEditor : public juce::Component, private juce::Timer
{
public:
    explicit WavetableEditor (SpectraGridProcessor& p);
    ~WavetableEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    juce::TextButton auditionButton { "Audition" };

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

    // shared helpers (also used by tests)
    static sg::wt::Frames generate (int which, int numFrames);
    static bool applyFormula (const juce::String& expr, sg::wt::Frames& frames, juce::String& error);

private:
    void timerCallback() override;
    void commit (bool now);          // frames -> node (debounced)
    void beginEdit (const juce::String& what);
    void selectFrame (int f, bool setPosition);
    void refreshHarmonics();
    void applyHarmonics();
    void showFrameMenu();
    void showGenerateMenu();
    void showProcessMenu();
    void showMorphMenu();
    void showFormula();
    void importAudio();
    void exportWav();

    juce::Rectangle<float> listArea, fallArea, waveArea, harmArea;
    float frameRowH() const { return 34.0f; }
    int frameAt (juce::Point<float>) const;
    void drawWaterfall (juce::Graphics&, juce::Rectangle<float>);
    void drawWave (juce::Graphics&, juce::Rectangle<float>);
    void drawHarmonics (juce::Graphics&, juce::Rectangle<float>);
    void drawFrameList (juce::Graphics&, juce::Rectangle<float>);
    void drawAt (juce::Point<float> p, bool begin);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    juce::String title, tableName { "User" };
    sg::wt::Frames frames;
    int cur = 0, listScroll = 0;
    std::vector<float> mags, phases;
    static constexpr int kHarm = 256, kHarmShown = 64;
    bool showPhase = false, dirty = false;
    int dirtyTicks = 0;

    enum class Tool { Draw, Line, Smooth } tool = Tool::Draw;
    enum class Drag { None, Wave, Harm, List, Warped } drag = Drag::None;
    juce::Point<float> downPos, prevPos;
    std::vector<float> backup;
    int gridDiv = 0;

    juce::TextButton drawBtn { "Draw" }, lineBtn { "Line" }, smoothBtn { "Smooth" }, magBtn { "Magnitude" }, phaseBtn { "Phase" },
                     genBtn { "Generate" }, procBtn { "Process" }, morphBtn { "Morph" }, formulaBtn { "Formula" },
                     importBtn { "Import audio..." }, exportBtn { "Export .wav" }, frameBtn { "Frames" }, closeBtn { "Close" };
    juce::ComboBox bankBox, modeBox, countBox, gridBox;
    // v15: warp view (phase warp modes, drawn Remap curve, live preview of the warped frame)
    juce::TextButton warpBtn { "Warp" };
    juce::ComboBox warpBox;
    juce::Slider warpAmt { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    CurveEditor remapEd;
    std::unique_ptr<ParamPanel> insertParams;    // v42: Ratio, Start Phase, Fade, Scan, Scan Time (warp view)
    sg::CurveTable remapTab;
    bool warpView = false, warpDragging = false;
    juce::Rectangle<float> warpPreview;
    void drawWarp (juce::Graphics&, juce::Rectangle<float>);
    void drawOnWarped (juce::Point<float> p, bool begin);   // draw the warped frame: each pixel writes the source sample it shows
    juce::Rectangle<float> warpedPlot() const { return warpPreview.reduced (6.0f, 16.0f); }
    void syncWarpFromNode();
public:
    void setWarpView (bool on);
    bool isWarpView() const noexcept { return warpView; }
    CurveEditor& getRemapEditor() noexcept { return remapEd; }
private:
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String status;
};

} // namespace sgui
