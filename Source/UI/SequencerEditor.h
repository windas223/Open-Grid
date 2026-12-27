// =============================================================================
//  Spectra Grid - sequencer editor: piano roll + step lanes,
//  generators, note tools, MIDI drag & drop in / out
// =============================================================================
#pragma once
#include "Theme.h"
#include "ParamPanel.h"
#include <set>
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGSequencer.h"

namespace sgui
{
bool isMidiFile (const juce::String& path);
// .mid -> sequencer pattern (first track with notes; length rounded up to whole bars)
bool midiFileToPattern (const juce::File& f, sg::SeqPattern& out);
juce::File patternToMidiFile (const sg::SeqPattern& p, const juce::String& name);
bool importMidiFileIntoNode (SpectraGridProcessor& proc, int nodeId, const juce::File& f);
juce::String noteName (int pitch);           // "C#4" (C4 = 60)

//------------------------------------------------------------------------------
class PianoRoll : public juce::Component, private juce::ScrollBar::Listener
{
public:
    PianoRoll();
    ~PianoRoll() override;
    sg::SeqPattern pat;
    std::set<int> sel;                 // selected note indices
    float snap = 0.25f;                // beats, 0 = off
    float zoomX = 90.0f;               // px per beat
    float rowH = 14.0f;
    float scrollX = 0, scrollY = 0;    // beats / semitones from top
    int topPitch = 84;
    uint16_t scaleMask = 0xFFF; int root = 0;
    float playhead = -1.0f;
    bool drawTool = true;
    int lane = 0;                      // 0 vel, 1 prob, 2 ratchet, 3 slide
    std::function<void()> onBeginEdit, onChange;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void centreOnNotes();

    juce::Rectangle<float> keysArea() const;
    juce::Rectangle<float> rollArea() const;
    juce::Rectangle<float> laneArea() const;
    juce::Rectangle<float> rulerArea() const;
private:
    static constexpr int pitchBarWidth = 14;
    juce::ScrollBar pitchBar { true };
    void scrollBarMoved (juce::ScrollBar*, double start) override;
    void setPitchScroll (float);
    float beatToX (float b) const;
    float xToBeat (float x) const;
    float pitchToY (int p) const;
    int   yToPitch (float y) const;
    float snapB (float b, bool noSnap) const { return (snap <= 0.0f || noSnap) ? b : std::round (b / snap) * snap; }
    juce::Rectangle<float> noteRect (const sg::SeqNote&) const;
    int hitNote (juce::Point<float>, bool& edge) const;
    void laneEdit (juce::Point<float>, bool begin);
    void changed() { pat.lengthBeats = std::max (0.25f, pat.lengthBeats); if (onChange) onChange(); repaint(); }

    enum class Mode { None, Move, Resize, Marquee, Create, Lane, Ruler, Pan, Minimap } mode = Mode::None;
    // minimap (top right of the roll): whole pattern + visible window, click / drag to navigate
    juce::Rectangle<float> miniRect() const;
    void miniBounds (float& b0, float& b1, int& p0, int& p1) const;
    void drawMinimap (juce::Graphics&);
    void miniJump (juce::Point<float>);
    juce::Point<float> panLast;
public:
    bool showMinimap = true;
private:
    juce::Point<float> downPos;
    std::vector<sg::SeqNote> before;
    float lastLen = 0.25f;
    int primaryNote = -1, hoverNote = -1; bool hoverEdge = false;
    juce::Rectangle<float> marquee;
    std::set<int> marqueeBase;
    float lanePrevX = -1, lanePrevV = 0;
    std::vector<sg::SeqNote> clipboard;
};

//------------------------------------------------------------------------------
class StepLanes : public juce::Component
{
public:
    sg::SeqPattern* pat = nullptr;
    float stepBeats = 0.25f;
    int basePitch = 60;
    float playhead = -1;
    std::function<void()> onBeginEdit, onChange;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
private:
    static constexpr int kLanes = 7;   // gate, pitch, octave, velocity, length, probability, ratchet
    int numSteps() const;
    int totalSteps() const;
    int firstStep = 0;
    int noteAtStep (int s) const;
    juce::Rectangle<float> laneRect (int lane) const;
    void editAt (juce::Point<float>, bool begin, bool erase);
    int dragLane = -1; bool gatePaint = true;
};

//------------------------------------------------------------------------------
class SequencerEditor : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit SequencerEditor (SpectraGridProcessor& p);
    ~SequencerEditor() override;
    bool open (int nodeId);
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose;
    juce::TextButton modulePresetsButton { "Module Presets" };
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
private:
    void timerCallback() override;
    void push();
    void pull();
    void generate (int which);
    void tool (int which);
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;
    juce::File makeMidi();
    bool mpeExport = false, generatedExport = true;
    int exportCycles = 1;
    void exportMidi();
    void importMidi();
    sg::SequencerNode* node();

    SpectraGridProcessor& proc;
    int nodeId = -1;
    PianoRoll roll;
    ParamPanel settingsPanel;
    StepLanes steps;
    juce::TextButton rollBtn { "Piano Roll" }, stepBtn { "Steps" }, drawBtn { "Draw" }, selBtn { "Select" },
                     genBtn { "Generate" }, toolBtn { "Tools" }, importBtn { "Import .mid" }, exportBtn { "Export .mid" },
                     closeBtn { "Close" }, settingsBtn { "Settings" };
    juce::ComboBox snapBox, lenBox, laneBox, playBox, outputBox, gridBox, scaleBox, rootBox;
    juce::Rectangle<int> dragArea;
    bool dragHot = false;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String title;
    uint64_t lastPatternRevision = 0;
    std::weak_ptr<sg::Node> patternNode;
};

} // namespace sgui
