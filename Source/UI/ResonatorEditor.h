// =============================================================================
//  Spectra Grid - Resonator editor: both bodies' modes (up to 512 each) on a
//  frequency axis or as one bar per mode, live energy rippling on top. Every mode
//  of every material is editable (paint levels with the mouse; right-click for
//  reset / odd / even), each body can fill the whole editor, and a preset
//  browser holds factory bodies and your own.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGResonator.h"

namespace sgui
{
// the modes view used on the module face and in the editor (bars = one bar per mode instead of a frequency axis)
void drawResonatorModes (juce::Graphics& g, juce::Rectangle<float> r, const sg::ResonatorNode& n, int body, juce::Colour c, bool labels, bool bars = false);

class ResonatorEditor : public juce::Component, private juce::Timer
{
public:
    explicit ResonatorEditor (SpectraGridProcessor& p);
    ~ResonatorEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    juce::TextButton auditionButton { "Audition" };

    void paint (juce::Graphics&) override;
    void resized() override;
    // v26: the display-rate hook runs the update at most ~60 x / s (it used to run on every monitor frame)
    void refreshAtDisplayRate()
    {
        const double t = juce::Time::getMillisecondCounterHiRes();
        if (t - lastFrameMs < 15.0) return;
        lastFrameMs = t;
        timerCallback();
    }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // presets
    struct Factory { const char* name; std::vector<std::pair<const char*, float>> values; };
    static const std::vector<Factory>& factoryPresets();
    bool applyFactory (int index);
    bool savePreset (const juce::String& name);
    bool loadPreset (const juce::File& f);
    static juce::File presetDir();
    void showPresetMenu();

    // view / editing (public for tests)
    bool barsView = true;
    int maximized = -1;                                   // -1 none, 0 = body A fills the editor, 1 = body B
    void setMaximized (int body) { maximized = body; resized(); repaint(); }
    void paintMode (int body, int k, float levelDb);      // level relative to the loudest mode (0 dB = top)
    juce::Rectangle<float> modesArea (int body) const { return body == 0 ? viewA : viewB; }
    juce::Point<float> barPoint (int body, int k, float levelDb) const;
    int numControls() const noexcept { return (int) controls.size(); }

private:
    double lastFrameMs = 0.0; uint64_t liveSig = 0;    // v26: repaint only when something shown changed
    struct Control
    {
        int param = -1;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ComboBox> combo;
        juce::String name;
        juce::Rectangle<int> labelArea;
        bool dragging = false;
    };
    void timerCallback() override;
    std::shared_ptr<sg::Node> node() const;
    sg::ResonatorNode* reso() const;
    Control& add (int param, const juce::String& shortName);
    void layoutRow (std::vector<int> params, juce::Rectangle<int> area, int cellW);
    void paintAt (juce::Point<float> p, bool start);
    int modeAt (int body, float x) const;
    void showModeMenu (int body);
    void setControlsVisible (int body, bool visible);

    SpectraGridProcessor& proc;
    int nodeId = -1;
    int structureBeforeSolo = 0;
    std::vector<std::unique_ptr<Control>> controls;
    juce::TextButton closeBtn { "Close" }, presetBtn { "Presets" }, freqBtn { "Frequency" }, barsBtn { "Modes" }, bodyBSoloBtn { "B Solo" };
    juce::TextButton maxBtn[2] { juce::TextButton ("Full"), juce::TextButton ("Full") };
    juce::TextButton resetBtn[2] { juce::TextButton ("Reset edits"), juce::TextButton ("Reset edits") };
    juce::Rectangle<float> viewA, viewB;
    juce::Rectangle<int> exciterArea, bodyAArea, bodyBArea, topArea;
    int paintBody = -1; juce::Point<float> lastPaint;
    bool undoPushed = false;
    juce::String currentPreset;
};
} // namespace sgui
