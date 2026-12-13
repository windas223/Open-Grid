// =============================================================================
//  Spectra Grid - main editor (resizable, GPU accelerated)
// =============================================================================
#pragma once
#include <map>
#include <array>
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "../UI/Theme.h"
#include "../UI/GridCanvas.h"
#include "../UI/ModuleBrowser.h"
#include "../UI/Inspector.h"
#include "../UI/PartialEditor.h"
#include "../UI/SequencerEditor.h"
#include "../UI/ChronoflowEditor.h"
#include "../UI/WavetableEditor.h"
#include "../UI/ResonatorEditor.h"
#include "../UI/OscEditor.h"
#include "../UI/ModernEditor.h"
#include "../UI/MsegEditor.h"
#include "../UI/ResynthEditor.h"
#include "../UI/ResynthXEditor.h"
#include "../UI/Matrix10Editor.h"
#include "../UI/PresetBrowser.h"
#include "../UI/DebugPanel.h"
#include "../UI/BuildPanel.h"
#include "../UI/CodeEditorPanel.h"
#include "../UI/ModuleEditors.h"
#include "../UI/PanelDesigner.h"
#include "../UI/HelpPanel.h"
#include "../UI/DspLab.h"

class SpectraGridEditor : public juce::AudioProcessorEditor,
                          public juce::DragAndDropContainer,
                          private juce::Timer,
                          private juce::KeyListener
{
public:
    explicit SpectraGridEditor (SpectraGridProcessor&);
    ~SpectraGridEditor() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;      // v41: click the warnings counter to read them
    bool keyPressed (const juce::KeyPress&) override;
    void parentHierarchyChanged() override;            // paints the host / standalone window behind the editor in the app colour

private:
    struct Divider : juce::Component
    {
        std::function<void (int)> onDrag;
        int startY = 0;
        Divider() { setMouseCursor (juce::MouseCursor::UpDownResizeCursor); }
        void paint (juce::Graphics& g) override { g.setColour (sgui::col::outline); g.fillRect (getLocalBounds().withSizeKeepingCentre (getWidth(), 1)); }
        // v70: ghost drag - only this line follows the mouse; the panels re-layout once on release (a live re-layout of
        // the code editor / bench on every mouse move flickered)
        int homeY = 0;
        void mouseDown (const juce::MouseEvent& e) override { startY = e.getScreenY(); homeY = getY(); toFront (false); }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            const int maxY = getParentComponent() != nullptr ? getParentHeight() - getHeight() : homeY;
            setTopLeftPosition (getX(), juce::jlimit (0, juce::jmax (0, maxY), homeY + e.getScreenY() - startY));
        }
        void mouseUp (const juce::MouseEvent& e) override { if (onDrag) onDrag (e.getScreenY() - startY); }
    };
    // resizable workspace panels: vertical splitter between the grid and the Modules browser / Inspector
    struct VDivider : juce::Component, juce::SettableTooltipClient
    {
        std::function<void (int)> onDrag;
        std::function<void()> onEnd;
        int startX = 0;
        VDivider() { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); setTitle ("Panel splitter"); }
        void paint (juce::Graphics& g) override
        {
            g.setColour (isMouseOverOrDragging() ? sgui::col::accent.withAlpha (0.6f) : sgui::col::outline);
            g.fillRect (getLocalBounds().withSizeKeepingCentre (isMouseOverOrDragging() ? 2 : 1, getHeight()));
        }
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        void mouseDown (const juce::MouseEvent& e) override { startX = e.getScreenX(); }
        void mouseDrag (const juce::MouseEvent& e) override { if (onDrag) onDrag (e.getScreenX() - startX); startX = e.getScreenX(); }
        void mouseUp (const juce::MouseEvent&) override { if (onEnd) onEnd(); repaint(); }
        void mouseDoubleClick (const juce::MouseEvent&) override { if (onDoubleClick) onDoubleClick(); }
        std::function<void()> onDoubleClick;
    };
    sgui::PanelSplitter browserSplit, inspectorSplit;     // ghost mode: the grid is laid out once, on release
    int browserW = 230, inspectorW = 300;
    void resetPanelLayout();
    void savePanelLayout();

    // v35 (standalone): play the grid from the computer keyboard
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    bool keyStateChanged (bool isKeyDown, juce::Component*) override;
    bool isStandalone() const noexcept;
    bool qwertyOn = true;
    bool panelOpened = false;
    void restorePlaybackFocus();
    // v35: "Random" next to "Presets" in the full-screen editors (shares the presets button's space, so nothing overlaps)
    struct RandomSlot : juce::ComponentListener
    {
        sgui::RandomButton button { "Random" };
        juce::Component* anchor = nullptr;
        bool adjusting = false;
        void componentMovedOrResized (juce::Component& c, bool, bool) override
        {
            if (adjusting) return;
            const juce::ScopedValueSetter<bool> guard (adjusting, true);
            auto b = c.getBounds();
            if (b.getWidth() < 40) { button.setBounds ({}); return; }
            const int rw = juce::jmax (58, b.getWidth() * 2 / 5);
            c.setBounds (b.withTrimmedRight (rw + 4));
            if (auto* tb = dynamic_cast<juce::TextButton*> (&c)) tb->setButtonText ("Presets");
            button.setBounds (b.withTrimmedLeft (b.getWidth() - rw));
        }
        void componentVisibilityChanged (juce::Component& c) override { button.setVisible (c.isVisible()); }
    };
    std::vector<std::unique_ptr<RandomSlot>> randomSlots;
    int qwertyOct = 4, qwertyVel = 100;
    std::map<int, int> qwertyDown;                // key code -> note
    void qwertyAllOff();
    void clearCanvas();

    void timerCallback() override;
    void showPatchMenu();
    void openEditorFor (int nodeId, bool fromCode = false);
    void syncTopBar();
    void applySettingsFromTopBar();
    void setGL (bool on);

    SpectraGridProcessor& proc;
    sgui::SGLookAndFeel lnf;
   #if ! SG_NO_OPENGL
    struct EditorBackgroundRenderer final : juce::OpenGLRenderer
    {
        void newOpenGLContextCreated() override {}
        void renderOpenGL() override { juce::OpenGLHelpers::clear (sgui::col::bg); }
        void openGLContextClosing() override {}
    };
    EditorBackgroundRenderer glBackground;
    juce::OpenGLContext gl;
   #endif
    std::unique_ptr<juce::TooltipWindow> tooltipWindow;
    void refreshTooltips();
    juce::VBlankAttachment displayFrameSync;

    sgui::GridCanvas canvas;
    sgui::ModuleBrowser browser;
    sgui::Inspector inspector;
    sgui::DebugPanel debug;
    sgui::PartialEditor partialEditor;
    sgui::ModuleEditorOverlay moduleEditor;
    sgui::ModuleQuickBrowser quickModuleBrowser;
    sgui::SequencerEditor seqEditor;
    sgui::ChronoflowEditor chronoEditor;
    sgui::WavetableEditor wtEditor;
    sgui::ResonatorEditor resoEditor;
    sgui::OscEditor oscEditor;
    sgui::ModernEditor modernEditor;
    sgui::MsegEditor msegEditor;
    sgui::ResynthEditor resynthEditor;
    sgui::ResynthXEditor resynthXEditor;
    sgui::Matrix10Editor m10Editor;
    sgui::PresetBrowser presetBrowser;
    sgui::PresetBar presetBar { presetBrowser };
    void openPresetBrowser();
    void hideOverlays();
    void stopEditorAudition();
    int editorAuditionNote = -1;
    uint64_t editorAuditionPress = 0;
    sgui::PanelDesigner panel;
    std::unique_ptr<juce::FileChooser> pluginFileChooser;
    Divider divider;
    sgui::BuildPanel build;
    sgui::CodeEditorPanel codePanel;
    juce::TextButton backToCodeBtn { "Back to Code" };
    sgui::HelpPanel helpPanel;
    // emergency transport: pause / play (silence + reset) and master volume
    struct PauseButton : juce::Button
    {
        PauseButton() : juce::Button ("pause") {}
        bool paused = false;
        void paintButton (juce::Graphics&, bool over, bool down) override;
    } pauseBtn;
    juce::Slider masterKnob { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> masterAttach;
    juce::TextButton panTg { "Pan" }, mapTg { "Map" };
    juce::Rectangle<int> ramArea;
    uint64_t ramBytes = 0, sysRamBytes = 0;
    int ramTick = 0;
    uint64_t lastNumericalFault = 0;
    std::string lastWarnings;                                // v41: new compile warnings are shown in the status bar
    void showWarnings();
    std::unique_ptr<sgui::DspLab> dspLab;
    juce::TextButton labTab { "DSP LAB" };
    bool labMode = false;
    double patchMenuClosedAt = 0.0;                          // v70
    juce::TextButton gridTab { "GRID" }, panelTab { "PANEL" }, buildTab { "BUILD" };
    juce::TextButton quickUpdateBtn { "UPDATE" };
    bool panelMode = false, buildMode = false;
    void showPanel (bool p);
    void showBuild();
    void showHelp();

    struct HistoryView : juce::Component, juce::ListBoxModel
    {
        HistoryView();
        void refresh (SpectraGridProcessor&);
        void paint (juce::Graphics&) override;
        void resized() override;
        int getNumRows() override { return (int) rows.size(); }
        void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
        juce::String getNameForRow (int) override;
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { activate (row); }
        void returnKeyPressed (int row) override { activate (row); }
        void selectedRowsChanged (int row) override;
        void activate (int row);
        std::function<void (int)> onRestore;
        juce::TextButton close { "Close" }, restore { "Restore selected" };
        std::vector<SpectraGridProcessor::HistoryRow> rows;
        sgui::ZoomListBox list { "Edit history", this };
        float textScale = 1.0f;                              // v35: Ctrl + wheel
        void zoomText (float d) { textScale = sgui::zoomStep (textScale, d); list.setRowHeight (juce::roundToInt (38.0f * textScale)); list.updateContent(); repaint(); }
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
        { if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && sgui::wheelOf (d) != 0.0f) zoomText (sgui::wheelOf (d)); else juce::Component::mouseWheelMove (e, d); }
        int version = -1;
    } history;
    struct OutputScope : juce::Component, juce::SettableTooltipClient, private juce::Timer
    {
        // v48: its own 60 fps refresh (it shared the editor's 10 Hz timer and looked laggy); opaque, so only the
        // scope itself is redrawn; idle while hidden or frozen
        explicit OutputScope (SpectraGridProcessor& p) : proc (p)
        { setTooltip ("Main output - click: freeze / run, right-click: Scope / Spectrum / Stereo phase"); setOpaque (true); startTimerHz (60); }
        ~OutputScope() override { stopTimer(); }
        void timerCallback() override { if (! frozen && isShowing()) repaint(); }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent& e) override       // v36: freeze and modes
        {
            if (e.mods.isPopupMenu()) mode = (mode + 1) % 3;
            else { frozen = ! frozen; if (frozen) proc.readOutputScope (fl.data(), fr.data(), (int) fl.size()); }
            repaint();
        }
        SpectraGridProcessor& proc;
        int mode = 0;                                  // 0 scope, 1 spectrum, 2 stereo phase (Lissajous)
        bool frozen = false;
        std::array<float, 1536> fl {}, fr {};          // frozen copy (message thread only)
    };
    OutputScope outputScope { proc };
    void setHistoryOpen (bool);
    void navigateHistory (int steps, bool keepHistory = false);
    juce::TextButton patchBtn { "Options" }, undoBtn { "Undo" }, redoBtn { "Redo" }, historyBtn { "History" },
                     helpBtn { "Help" },
                     zoomOut { "-" }, zoomFit { "Fit" }, zoomIn { "+" }, tidyBtn { "Tidy" },
                     browserBtn { "Modules" }, inspectorBtn { "Inspector" }, debugBtn { "Debugger" }, glBtn { "GPU" }, scopeBtn { "Scope" };
    juce::TextButton presetBtn { "Preset Browser" };
    juce::ComboBox voicesBox, modeBox;
    juce::Slider glide { juce::Slider::LinearBar, juce::Slider::TextBoxRight };
    juce::Label voicesL { {}, "Voices" }, glideL { {}, "Glide" };
    bool glideUndoPushed = false;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::String status;
    int lastNotice = 0;
    int lastPatchVersion = -1;
    int debugH = 240;
    bool showBrowser = true, showInspector = true, showDebug = false;
    juce::Rectangle<int> cpuMeterArea, voiceMeterArea, titleArea;
    int logoW = 182;
    int topH = 44;
    void openQuickBrowser (int nodeId);                       // 84 when the top bar wraps onto two rows
    std::unique_ptr<juce::FileChooser> irChooser;                 // the logo shrinks to its icon in narrow windows (the preset name keeps its room)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectraGridEditor)
};
