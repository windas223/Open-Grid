// =============================================================================
//  Spectra Grid - additive partial editor (2048 partials, A/B)
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include "OscPreview.h"
#include "ParamPanel.h"
#include "ModuleEditors.h"

namespace sgui
{
class PartialEditor : public juce::Component, private juce::Timer
{
public:
    explicit PartialEditor (SpectraGridProcessor& p);
    ~PartialEditor() override;
    void setNode (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    juce::TextButton auditionButton { "Audition" };
    std::function<void (int)> onOpenWarps;      // v16.13: open the full editor (warps, drawn warp map, mask, draw on display)

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override;
    void publish();
    void pullFromNode();
    void selectFrame (int);
    void showFrameMenu();
    juce::Rectangle<float> ampArea() const;
    juce::Rectangle<float> phaseArea() const;
    int   partialAt (float x) const;
    float xForPartial (int k) const;
    void  setValue (bool phaseLane, int k, float v);
    void  drawLine (bool phaseLane, int k0, float v0, int k1, float v1);
    float ampToY (float a, juce::Rectangle<float> r) const;
    float yToAmp (float y, juce::Rectangle<float> r) const;
    void  applyPreset (int id);
    void  applyOp (int id);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    int set = 0;
    std::vector<std::vector<float>> amps { 2 }, phases { 2 };
    bool dirty = false, bothEndpointsDirty = false;
    int previewLimit = kDefaultPreviewLimit;
    static constexpr int kDefaultPreviewLimit = 2048;
    int viewStart = 1, viewCount = 64;
    bool dbScale = false, showOther = true;

    // interaction
    bool drawing = false, drawPhase = false, erasing = false, lineMode = false;
    int lastK = -1; float lastV = 0;
    int lineK0 = -1; float lineV0 = 0; juce::Point<float> lineEnd;
    int hoverK = -1; bool hoverPhase = false;

    juce::TextButton setA { "A" }, setB { "B" }, presetBtn { "Presets" }, opsBtn { "Operations" },
                     scaleBtn { "Linear" }, otherBtn { "Other frame" }, closeBtn { "Close" };
    juce::TextButton scopeBtn { "Scope" };
    juce::TextButton warpsBtn { "Draw on scope..." };
    juce::TextButton frameBtn { "Frames" };
    // v76: Warp and Curves are tabs of this editor (no second window needed)
    juce::TextButton tabPartials { "Partials" }, tabWarp { "Warp" }, tabCurves { "Curves" };
    juce::TextButton customWarpBtn { "Custom Warp" };
    int tab = 0;                                  // 0 partials, 1 warp, 2 curves
    void setTab (int t);
    juce::Rectangle<int> tabArea() const;         // the area the lanes use, shared by the Warp / Curves tabs
    // v77 layout: header | tab strip | tool bar (Partials) | content card + preview card | status bar
    juce::Rectangle<int> headerR, tabBarR, toolR, contentR, previewR, statusR;
    juce::Rectangle<int> lblFrame, lblMorph, lblEdit, lblView;
    bool toolTwoRows = false;
    ParamPanel warpPanel;
    CurveEditor curveEd;
    juce::ComboBox curveSel;
    juce::TextButton curveDrawBtn { "Draw" }, curveSmoothBtn { "Smooth" }, curveResetBtn { "Reset" };
    int curveIndex = 0; bool curveDirty = false;
    void selectCurve (int i);
    void pushCurve();
    juce::ComboBox notePicker;
    juce::Slider morph { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::Label bandLabel;
    bool morphDragged = false;
    OscScope scope;                       // the sound of the drawn partials (rendered offline)
    bool showScope = true;
    juce::Rectangle<int> scopeArea() const;
public:
    OscScope& getScope() noexcept { return scope; }
private:
    juce::Slider zoomSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::ScrollBar scroll { false };
    juce::Label zoomLabel;

    struct ScrollListener : juce::ScrollBar::Listener
    {
        PartialEditor& e; explicit ScrollListener (PartialEditor& ed) : e (ed) {}
        void scrollBarMoved (juce::ScrollBar*, double start) override { e.viewStart = juce::jmax (1, (int) start + 1); e.repaint(); }
    } scrollListener { *this };
};

} // namespace sgui
