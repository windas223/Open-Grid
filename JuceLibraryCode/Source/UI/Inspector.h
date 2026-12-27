// =============================================================================
//  Spectra Grid - inspector (parameters of the selected module / macros)
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
class Inspector : public juce::Component, private juce::Timer
{
public:
    explicit Inspector (SpectraGridProcessor& p);
    ~Inspector() override;
    void setNode (int id);
    int  getNode() const noexcept { return nodeId; }
    std::function<void (int)> onOpenEditor;
    std::function<void (int)> onQuickBrowse;
    std::function<void()> onStructureChanged;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void loadWavetable();
    void loadSample();

private:
    struct WheelForwarder : juce::MouseListener
    {
        Inspector& owner;
        explicit WheelForwarder (Inspector& i) : owner (i) {}
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    } wheelForwarder { *this };

    struct ParamRow : public juce::Component
    {
        juce::Label name;
        juce::Slider slider { juce::Slider::LinearBar, juce::Slider::TextBoxRight };
        juce::ComboBox combo;
        int param = -1;
        bool isChoice = false, header = false;         // header: a section title (e.g. the oscillator's unison)
        void resized() override
        {
            auto r = getLocalBounds();
            if (header) { name.setBounds (r); return; }
            name.setBounds (r.removeFromLeft (92));
            (isChoice ? (juce::Component&) combo : (juce::Component&) slider).setBounds (r.reduced (0, 2));
        }
    };

    // one macro -> parameter mapping with its range
    struct MapRow : public juce::Component
    {
        juce::Label name;
        juce::Slider range { juce::Slider::TwoValueHorizontal, juce::Slider::NoTextBox };
        juce::TextButton remove { "x" };
        int index = -1;
        void resized() override
        {
            auto r = getLocalBounds();
            auto top = r.removeFromTop (18);
            remove.setBounds (top.removeFromRight (20).reduced (1));
            name.setBounds (top);
            range.setBounds (r.reduced (2, 0));
        }
    };
    juce::OwnedArray<MapRow> mapRows;

    void timerCallback() override;
    void rebuild();
    void removeMacro (int macroIndex);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    juce::Viewport viewport;
    juce::Component content;
    juce::OwnedArray<ParamRow> rows;
    juce::TextButton domainBtn, editorBtn, quickBrowseBtn { "Module presets..." }, clearBtn;
    void ensureMacroControl (int index);       // v19: macro knobs are created on demand
    juce::OwnedArray<juce::Slider> macroSliders;
    juce::OwnedArray<juce::AudioProcessorValueTreeState::SliderAttachment> macroAttachments;
    juce::OwnedArray<juce::Label> macroLabels;
    juce::OwnedArray<juce::TextButton> macroRemoveButtons;
    std::vector<int> visibleMacros;
    int lastPatchVersion = -1, lastMapCount = -1;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String title, subtitle, help;
    juce::Colour titleColour;
    float textScale = 1.0f;
    int headerHeight() const noexcept;                 // title + description area, grows with the text size
    void scaleText (float delta);
};

} // namespace sgui
