// =============================================================================
//  Spectra Grid - smart code editor: Spectra Script for Code nodes (live
//  compile, autocomplete, inline errors, test bench) and the C++ source of
//  any built-in module (view / edit / save, then BUILD).
// =============================================================================
#pragma once
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"
#include "../Core/SGNodesV5.h"
#include "../Core/SGCppNode.h"
#include "../Core/SGCodeAssist.h"
#include "../Core/SGBench.h"
#include "CodeLibrary.h"

namespace sgui
{
class ScriptTokeniser : public juce::CodeTokeniser
{
public:
    enum { tError, tComment, tKeyword, tDirective, tFunc, tBuiltin, tNumber, tString, tOperator, tIdent, tDeclared };
    int readNextToken (juce::CodeDocument::Iterator&) override;
    juce::CodeEditorComponent::ColourScheme getDefaultColourScheme() override;
    std::set<juce::String> declared;
};

class SmartCodeEditor : public juce::CodeEditorComponent, public juce::TooltipClient
{
public:
    SmartCodeEditor (juce::CodeDocument& d, juce::CodeTokeniser* t) : juce::CodeEditorComponent (d, t) {}
    bool keyPressed (const juce::KeyPress&) override;
    void paintOverChildren (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    std::function<void (float)> onZoomText;                    // Ctrl + wheel / Ctrl + '+' '-': text size
    std::function<bool (const juce::KeyPress&)> onKeyFirst;   // completion popup navigation
    std::function<void()> onEdited, onCaretMoved;
    struct Mark { int line, col; bool error; juce::String message; };
    std::vector<Mark> marks;
    bool inlineMessages = true;                                // error lens: the message is written after the line
    std::function<juce::String (int offset)> hoverText;        // help for the symbol under the mouse
    juce::String getTooltip() override;
    // right-click menu: Cut / Copy / Paste ... plus the error on this line and all errors
    void addPopupMenuItems (juce::PopupMenu&, const juce::MouseEvent*) override;
    void performPopupMenuAction (int) override;
    std::function<juce::String()> allErrorsText;
    int menuLine = -1;
    int textLeft() const { return getCharacterBounds (juce::CodeDocument::Position (getDocument(), 0, 0)).getX(); }   // x of column 0 (gutter width)
    int flashLine = -1;
};

class CodeEditorPanel : public juce::Component, private juce::Timer, private juce::CodeDocument::Listener, private juce::ListBoxModel
{
public:
    explicit CodeEditorPanel (SpectraGridProcessor& p);
    ~CodeEditorPanel() override;
    bool openScript (int nodeId);
    bool openCpp (int nodeId);
    bool isScriptMode() const noexcept { return ! cppMode; }
    bool isCppModule() const noexcept { return cppNode; }
    bool cppBuilding() const noexcept { return pending != nullptr; }
    int forkToCode (int nodeId, const std::string& editedSource);
    void zoomText (float steps);         // Ctrl + wheel in the code: larger / smaller text (kept for the session)
    static float& textSize() { static float s = 14.0f; return s; }         // replaces a module by an equivalent Code node, returns the new id
    int getNode() const noexcept { return nodeId; }
    std::function<void()> onClose, onBuild;
    std::function<void (int)> onOpenModuleUi, onScriptForked;
    juce::TextButton modulePresetsButton { "Module Presets" };
    std::function<void (const juce::String&)> onStatus;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void runTest();
    juce::String getText() const { return doc.getAllContent(); }
    void setText (const juce::String& t) { doc.replaceAllContent (t); }
    bool lastCompileOk() const { return lastOk; }
    int lastDiagCount() const { return (int) diags.size(); }

private:
    void timerCallback() override;
    void codeDocumentTextInserted (const juce::String&, int) override { edited(); }
    void codeDocumentTextDeleted (int, int) override { edited(); }
    void edited();
    void compileNow (bool applyIfOk);
    void updateCompletion (bool force);
    void acceptCompletion();
    void updateHelpLine();
    juce::String hoverAt (int charPos);       // help for the symbol at this position
    juce::String wordBeforeCaret (int& startPos) const;
    void showExamples();                           // Library menu: My Code, examples, files
    void saveToLibrary();
    juce::File saveCodeAs (const juce::String& name, const juce::String& category);    // v16.13 (also used by tests)                          // name prompt -> Documents/Spectra Grid/Code
    void loadCodeFile (const juce::File& f);
    std::unique_ptr<juce::FileChooser> chooser;
    void saveCpp();
    void compileCppModule (bool applyIfOk);
    void pollCppBuild();
    juce::String crashText() const;               // the running C++ module crashed: what happened
    mutable juce::String lastCrash;
    void setDiags (const std::vector<sg::cpp::Diag>& d);
    void refreshCppDiags();                        // live lint + the last compiler errors, explained
    void showDiags();                              // diags -> marks + problems list
    std::vector<sg::cpp::Diag> compilerDiags;      // as reported by the last C++ build / SG_ parse
    int lintTicks = -1;
    int runtimeIssues = 0;

    // ListBoxModel (problems)
    int getNumRows() override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void listBoxItemClicked (int, const juce::MouseEvent&) override;

    struct Completion : juce::Component, juce::ListBoxModel
    {
        juce::ListBox list { "completions", this };
        juce::StringArray items, help, inserts;            // inserts: text put in the code (may differ from the label)
        juce::Array<int> kinds;                            // sg::assist::Kind for the coloured badge, -1 none
        Completion() { addAndMakeVisible (list); list.setRowHeight (20); list.setColour (juce::ListBox::backgroundColourId, col::panel2); }
        int getNumRows() override { return items.size(); }
        void paintListBoxItem (int r, juce::Graphics& g, int w, int h, bool sel) override;
        void resized() override { list.setBounds (getLocalBounds().withTrimmedTop (24).reduced (1)); }
        void paint (juce::Graphics& g) override
        {
            g.fillAll (col::outline);
            auto header = getLocalBounds().removeFromTop (24).reduced (8, 0);
            g.setColour (col::panel2); g.fillRect (header.withX (1).withWidth (getWidth() - 2));
            g.setColour (col::accent); g.setFont (uiFont (10.5f, true));
            g.drawText ("SUGGESTIONS", header.removeFromLeft (96), juce::Justification::centredLeft);
            g.setColour (col::textDim); g.setFont (uiFont (10.0f));
            g.drawText ("Up/Down choose   Enter / Tab insert   Esc close", header, juce::Justification::centredRight, true);
        }
        std::function<void()> onPick;
        void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override { if (onPick) onPick(); }
    } completion;

    struct TestView : juce::Component
    {
        std::vector<float> wave, spec;
        juce::String stats;
        std::shared_ptr<sg::bench::Report> bench;        // v45: the BENCH report (shown instead of the test render)
        int benchScroll = 0;
        float textScale = 1.0f;                          // v70: Ctrl + wheel
        int graph = 0;                                   // v50 analyzer page (response, THD / f, transfer, aliasing, IMD / tuning)
        std::vector<std::pair<juce::Rectangle<float>, int>> graphTabs, rowLines;   // hit areas from the last paint
        std::function<void (int)> onJumpToLine;
        void paint (juce::Graphics&) override;
        void paintBench (juce::Graphics&);
        void mouseDown (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    } testView;
    juce::TextButton benchBtn { "Bench" };
    juce::ToggleButton qaToggle { "Silent QA" };
    juce::TextButton repairBtn { "Auto Repair" };
    std::shared_ptr<sg::cpp::Module> repairPending;
    juce::String repairOriginal, repairCandidate;
    int repairNode = -1;
    void startRepair();
    void finishRepair();
    int benchSerial = 0;
    void runBench (bool quick);
    sg::bench::Factory makeFactory (juce::String& problem, const juce::String* candidate = nullptr, std::shared_ptr<sg::cpp::Module> candidateModule = {});   // v50: the module under test (Script, C++ Code or a built-in module)
    std::vector<std::pair<int, std::string>> sourceForChecks() const;
    std::string cppTypeId; juce::String cppClass; int cppDefLine = 0;
    void benchSoon();                                    // re-run (quick) a moment after the code was applied

    SpectraGridProcessor& proc;
    int nodeId = -1;
    bool cppMode = false;
    bool scriptDraft = false;
    std::weak_ptr<sg::Node> draftOrigin;
    juce::TextButton moduleUiBtn { "Module UI" };
    // v71 one Code editor: Script / C++ mode switch (Script = instant, C++ = full native module)
    juce::TextButton modeScriptBtn { "Script" }, modeCppBtn { "C++" };
    void convertToCpp();
    void updateModeSwitch();
    bool cppNode = false;                         // editing a C++ Code module (real C++, compiled in the background)
    std::shared_ptr<sg::cpp::Module> pending;     // being compiled; swapped in when it succeeds
    juce::String cppStatus;
    juce::File cppFile;
    juce::String title, cppInfo;
    juce::CodeDocument doc;
    ScriptTokeniser scriptTok;
    juce::CPlusPlusCodeTokeniser cppTok;
    std::unique_ptr<SmartCodeEditor> editor;
    juce::TextButton applyBtn { "Apply  (F5)" }, examplesBtn { "Library" }, saveCodeBtn { "Save code..." }, revertBtn { "Revert" }, closeBtn { "Close" },
                     forkBtn { "Open Script draft" }, saveBtn { "Save  (Ctrl+S)" }, buildBtn { "BUILD tab..." }, testBtn { "Run test" };
    juce::ToggleButton liveTg { "Live" };
    juce::ComboBox testSrc;
    // the problems list: select one or more (click, Shift / Ctrl + click, Ctrl+A), Ctrl+C copies them
    struct ProblemList : juce::ListBox
    {
        using juce::ListBox::ListBox;
        std::function<bool (const juce::KeyPress&)> onKey;
        bool keyPressed (const juce::KeyPress& k) override { if (onKey && onKey (k)) return true; return juce::ListBox::keyPressed (k); }
    };
    ProblemList problems { "problems", this };
    juce::TextButton problemsTab { "Problems" }, outputTab { "Output" }, benchTab { "DSP Bench" }, drawerBtn { "Details" };
    juce::TextEditor outputView;
    int drawerPage = 0;
    bool drawerOpen = false;
    void updateDrawer();
    juce::TextButton copyErrBtn { "Copy errors" };
public:
    juce::String problemsText (bool selectedOnly) const;     // "line 3:5  error  message" lines
    void selectProblemCode (int row);                         // select the offending code in the editor
    juce::ListBox& getProblems() noexcept { return problems; }
private:
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    juce::Label helpLine;
    int nativePoll = 0;
    std::vector<sg::script::Diagnostic> diags;
    juce::String appliedSource;
    bool dirty = false, lastOk = true;
    int idleTicks = -1;
    int historyRestoreVersion = -1;
    int compStart = -1;
    juce::Rectangle<int> testArea;
    juce::Rectangle<int> cppInfoArea;              // C++ source view: info text row below the buttons
    juce::Rectangle<int> titleArea, statusArea;
    juce::String lastSavedCategory;          // v16.13: laid out in resized() (two rows when the window is narrow)
};

} // namespace sgui
