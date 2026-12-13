// =============================================================================
//  Spectra Grid - full-window editor for the v16 modules (double-click one):
//  the module's modern display at full size (with the extra editing it allows
//  there: vector path points, segment times, lane densities), every parameter
//  in titled sections, and for the oscillators a live oscilloscope + spectrum
//  and an audition key.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "ParamPanel.h"
#include "OscPreview.h"
#include "ModernFaces.h"

namespace sgui
{
class ModernEditor : public juce::Component, private juce::Timer
{
public:
    explicit ModernEditor (SpectraGridProcessor& p);
    ~ModernEditor() override;
    static bool handles (const sg::NodeSpec& s) { return modern::handles (s.editor); }
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };

    void paint (juce::Graphics&) override;
    void resized() override;

    // the big display (also used by tests)
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit Display (ModernEditor& o) : owner (o) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        bool dragging() const noexcept { return st.target >= 0; }
    private:
        ModernEditor& owner;
        modern::DragState st;
    };
    Display& getDisplay() noexcept { return display; }
    ParamPanel& getPanel() noexcept { return panel; }
    bool hasScope() const noexcept { return scope.isVisible(); }

private:
    void timerCallback() override;
    std::shared_ptr<sg::Node> node() const;
    SpectraGridProcessor& proc;
    int nodeId = -1;
    std::shared_ptr<sg::Node> keep;
    juce::String title, subtitle;
    juce::Colour accent { 0xff5ee8d2 };
    Display display { *this };
    ParamPanel panel;
    OscScope scope;
    juce::TextButton closeBtn { "Close" }, auditionBtn { "Audition" };
    void applyDrawnCycle (const std::vector<float>&);
    int auditionNote = -1;
    uint64_t auditionPress = 0;
    juce::Rectangle<int> topArea;
    uint64_t lastSig = 0;
};
} // namespace sgui
