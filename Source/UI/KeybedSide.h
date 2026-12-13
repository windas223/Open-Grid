// =============================================================================
//  Spectra Grid - keybed side strip for the Panel keyboard (v16.4.1):
//  pitch-bend wheel (springs back), mod wheel (CC 1), MONO button, GLIDE knob
//  and the voice count (active / limit, click to set the polyphony).
//  The wheels send real MIDI into the processor and follow a hardware
//  controller; the engine bends every voice and the mod wheel drives a built-in
//  vibrato until you patch the wheel yourself (right-click MOD -> Assign).
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"

class SpectraGridProcessor;

namespace sgui
{
class KeybedSide : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit KeybedSide (SpectraGridProcessor& p);
    ~KeybedSide() override;
    static constexpr int kWidth = 214;                 // pixels taken from the keyboard's left side
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    juce::Rectangle<float> bendArea() const, modArea() const, voiceArea() const, monoArea() const, glideArea() const;
    // values shown (-1..1 bend, 0..1 mod); set from the UI or followed from MIDI
    float bend = 0.0f, mod = 0.0f;
    std::function<void (int)> onSetVoices;             // the panel applies the new polyphony

    // patch-level actions (undoable, also used by the tests)
    void setVoiceMode (int mode);                      // 0 Poly, 1 Mono, 2 Legato
    void setGlide (float ms, bool final);
    void showGlideMenu();
    void setBendRange (float semitones);
    void setWheelVibrato (float semitones);
    bool assignModWheel (int nodeId, int input);       // Note In "Mod" -> Scale/Offset -> that knob's modulation input
    int  removeModWheelAssignments();
    bool modWheelPatched() const;
private:
    void timerCallback() override;
    void sendBend (float b);
    void sendMod (float m);
    void showModMenu(), showBendMenu(), showModeMenu();
    SpectraGridProcessor& proc;
    enum class Drag { None, Bend, Mod, Glide } drag = Drag::None;
    float startVal = 0.0f; float startY = 0.0f;
    float springFrom = 0.0f; double springT0 = -1.0;     // pitch bend return animation
    int shownActive = -1, shownLimit = -1, shownMode = -1; float shownGlide = -1.0f;
    int lastMonoMode = 1;                                // what MONO switches to (Mono or Legato)
};
} // namespace sgui
