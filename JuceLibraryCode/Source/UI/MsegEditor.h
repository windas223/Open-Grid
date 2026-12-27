// =============================================================================
//  Spectra Grid - MSEG full-window function editor
//  Breakpoints and grab handles, draw modes (Free,
//  Steps, Ramp Up, Ramp Down), Curve, magnet / grid, shift, x2, basic shapes,
//  presets, copy / paste, sustain point and loop markers, live playhead.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "ParamPanel.h"
#include "../Core/SGCurve.h"

namespace sgui
{
class MsegEditor : public juce::Component, private juce::Timer
{
public:
    explicit MsegEditor (SpectraGridProcessor& p);
    static bool handles (const sg::NodeSpec& s) { return s.id == "mseg"; }
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    enum DrawMode { Free = 0, Steps, RampUp, RampDown };

    // the function view (public for tests)
    class View : public juce::Component, public juce::TooltipClient
    {
    public:
        explicit View (MsegEditor& o) : owner (o) { setWantsKeyboardFocus (true); }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        bool keyPressed (const juce::KeyPress&) override;
        juce::String getTooltip() override;
        juce::Rectangle<float> plot() const;                          // the drawing area
        juce::Point<float> toScreen (float x, float y) const;
        juce::Point<float> toValue (juce::Point<float> p) const;      // clamped 0..1
        int hitPoint (juce::Point<float> p) const;
        int hitHandle (juce::Point<float> p) const;                   // segment index whose grab handle is under p
        juce::Point<float> handlePos (int seg) const;
        std::set<int> selected;
    private:
        friend class MsegEditor;
        MsegEditor& owner;
        enum class Op { None, MovePoint, Handle, Box, Paint, LoopStart, LoopEnd } op = Op::None;
        int active = -1, hover = -1, hoverHandle = -1;
        float handleStart = 0; juce::Point<float> downPos, boxEnd;
        int lastCell = -1;
    };

    View& getView() noexcept { return view; }
    sg::Curve& curve() noexcept { return cur; }
    void commit();                              // push the edited curve to the module
    void setShape (const sg::Curve& c, const juce::String& what);
    // tools (public for tests)
    void shift (int dir);
    void times2();
    void basicShape (int which);
    void setSustain (int pointIndex);           // -1 = none
    int sustainPoint() const;
    void deleteSelected();
    void paintCell (juce::Point<float> valuePos);
    int gridX() const; int gridY() const; bool snap() const;
    DrawMode drawMode = Free;
    bool curveOn = false;
    juce::File presetDir() const;
    bool savePreset (const juce::String& name);
    bool loadPreset (const juce::File& f);
    juce::String clipboardText() const;
    bool pasteFrom (const juce::String& text);

private:
    void timerCallback() override;
    float param (int i) const;
    void setParam (int i, float v);
    void refreshTools();
    void showPresetMenu();
    std::shared_ptr<sg::Node> node() const;
    SpectraGridProcessor& proc;
    int nodeId = -1;
    float lastPlayhead = -2.0f;                 // v26: repaint only on change
    std::shared_ptr<sg::Node> keep;
    sg::Curve cur;
    juce::Colour accent { 0xffb48ead };
    View view { *this };
    ParamPanel panel;
    juce::TextButton closeBtn { "Close" };
    juce::TextButton modeBtns[4], curveBtn { "Curve" }, magnetBtn { "Magnet" }, shiftL { "<" }, shiftR { ">" }, x2Btn { "x2" },
                     presetBtn { "Presets" }, saveBtn { "Save" }, copyBtn { "Copy" }, pasteBtn { "Paste" }, shapeBtns[6];
    juce::ComboBox gridXBox, gridYBox;
    juce::Label gridLabel;
    juce::String presetName { "Init" };
    juce::Rectangle<int> headArea, toolArea;
    uint64_t lastSig = 0;
};
} // namespace sgui
