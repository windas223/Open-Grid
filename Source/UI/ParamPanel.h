// =============================================================================
//  Spectra Grid - parameter panel for the full-window module editors:
//  knobs and menus for a module's parameters, in titled groups, with undo,
//  default on double-click, and live follow of changes made elsewhere.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include <map>
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
class ParamPanel : public juce::Component, private juce::Timer
{
public:
    struct Group { juce::String title; std::vector<int> params; juce::Colour colour { 0xff5ee8d2 }; };
    explicit ParamPanel (SpectraGridProcessor& p);
    ~ParamPanel() override;
    // builds the controls; parameters not named in any group go to a "More" group at the end
    void setNode (int nodeId, std::vector<Group> groups, const juce::String& undoName, int excludedParam = -1);
    void clear();
    bool refreshConnectionLayout();
    void auditLayout(juce::XmlElement& out) const;
    void auditBindings(juce::XmlElement& out); // isolated QA fixture only
    int numControls() const noexcept { return (int) controls.size(); }
    bool isDragging() const noexcept
    {
        for (const auto& control : controls)
            if (control->dragging) return true;
        return false;
    }
    juce::Slider* sliderFor (int param) const;
    juce::ComboBox* comboFor (int param) const;
    int idealHeight (int width) const;            // height that shows every section at full knob size
    void planLayout (int width, std::vector<int>& cols, std::vector<int>& shelfOf, std::vector<int>& shelfRows) const;   // v66
    int cellW = 74, cellH = 86, columns = 0;      // columns 0 = as many as fit
    std::function<void (int param)> onChange;
    // v48: a knob can show and edit a derived quantity (e.g. the sampler's Speed as a tempo in BPM): the knob runs
    // linearly over [lo, hi] in display units; toParam / fromParam convert (they may read live state, e.g. the BPM)
    struct Display { juce::String name, suffix; double lo = 0, hi = 1; int decimals = 1;
                     std::function<double (double)> toParam, fromParam; };
    void setDisplay (int param, Display d) { displays[param] = std::move (d); }
    void clearDisplays() { displays.clear(); }

    void resized() override;
    // v39: right-click menu on a control - lock, copy / paste, type value, default
    void showParamMenu (int param);
    bool isLocked (int param) const;
    void setLocked (int param, bool on);

private:
    std::map<int, Display> displays;
    void setValueFromMenu (int param, float v);
    struct Control
    {
        int param = -1, group = 0;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ComboBox> combo;
        juce::String name;
        juce::Rectangle<int> labelArea;
        bool dragging = false;
    };
    void timerCallback() override;
    int columnCount (int width, int group = -1) const noexcept;
    int layoutHeight (int width, int rowHeight) const;
    void paintContent (juce::Graphics&);
    std::shared_ptr<sg::Node> node() const;
    SpectraGridProcessor& proc;
    int nodeId = -1;
    std::weak_ptr<sg::Node> boundNode;
    std::string boundType;
    bool bindingAudit = false;
    juce::String undo;
    std::vector<Group> groups, requestedGroups;
    int requestedExcluded = -1;
    bool lastFmWired = false;
    mutable float measuredScale = -1.f;
    mutable std::vector<int> measuredGroupWidths;
    int layoutCellWidth(int group = -1) const;
    int labelHeight() const noexcept;
    int headingHeight() const noexcept;
    int choiceRowHeight() const noexcept;
    std::vector<std::vector<bool>> knobRows(const std::vector<int>& cols,
        const std::vector<int>& shelfOf, const std::vector<int>& shelfRows) const;
    std::vector<juce::Rectangle<int>> groupAreas;
    std::vector<std::unique_ptr<Control>> controls;
    struct Content : juce::Component
    {
        explicit Content (ParamPanel& p) : panel (p) {}
        void paint (juce::Graphics& g) override { panel.paintContent (g); }
        ParamPanel& panel;
    } content { *this };
    juce::Viewport viewport;
};
} // namespace sgui
