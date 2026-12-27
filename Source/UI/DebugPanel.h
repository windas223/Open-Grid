// =============================================================================
//  Spectra Grid - debugger: probe scope / spectrum, compile log, profiler,
//  system & CPU optimisation controls, pause / single-step
// =============================================================================
#pragma once
#include "Theme.h"
#include "AutomatedQA.h"
#include "CompilerLogText.h"
#include "BuildSystem.h"
#include "../Plugin/PluginProcessor.h"
#include <deque>

namespace sgui
{
class ProbeScope : public juce::Component
{
public:
    explicit ProbeScope (SpectraGridProcessor& p) : proc (p) {}
    void setTarget (int node, int port) { tNode = node; tPort = port; }
    void paint (juce::Graphics&) override;
    bool freeze = false;
private:
    SpectraGridProcessor& proc;
    int tNode = -1, tPort = 0;
    std::vector<float> buf = std::vector<float> (4096), spec = std::vector<float> (1024);
};

// Read-only IDE-style text; freeze live updates while a selection is active.
class DiagnosticText : public CompilerLogText
{
public:
    explicit DiagnosticText(const char* key) : settingKey(key) { zoom=juce::jlimit(.75f,3.f,(float)toolchain::settings().getDoubleValue(settingKey,1.0)); setFont(uiFont(12.f*zoom)); setMultiLine(true, true); setReadOnly(true); setScrollbarsShown(true); setCaretVisible(false); setPopupMenuEnabled(true); setColour(backgroundColourId,col::bg); setColour(outlineColourId,col::outline); setColour(textColourId,col::text); }
    void update(const juce::String& text, juce::Colour colour = col::text)
    {
        if (getHighlightedRegion().getLength() != 0) return;
        if (text == getText() && colour == lastColour) return;
        lastColour=colour;
        setColour(textColourId, colour); setFont(uiFont(12.f * zoom)); const int caretPosition=getCaretPosition(); setText(text,false); setCaretPosition(juce::jmin(caretPosition,getTotalNumChars()));
    }
    void mouseWheelMove(const juce::MouseEvent& e,const juce::MouseWheelDetails& d) override
    { if(e.mods.isCtrlDown()||e.mods.isCommandDown()) { zoom=juce::jlimit(.75f,3.f,zoom+(d.deltaY>0?.1f:-.1f)); applyZoom(); } else juce::TextEditor::mouseWheelMove(e,d); }
    bool keyPressed(const juce::KeyPress& k) override
    { if((k.getModifiers().isCtrlDown()||k.getModifiers().isCommandDown())&&k.getTextCharacter()=='0'){zoom=1.f;applyZoom();return true;} return juce::TextEditor::keyPressed(k); }
private:
    void applyZoom(){applyFontToAllText(uiFont(12.f*zoom));toolchain::settings().setValue(settingKey,(double)zoom);}
    juce::String settingKey; juce::Colour lastColour; float zoom=1.f;
};

class ProfilerView : public juce::Component
{
public:
    explicit ProfilerView (SpectraGridProcessor& p) : proc (p) { addAndMakeVisible(table); table.setViewedComponent(&body, false); table.setScrollBarsShown(true, false); }
    struct PerformanceRow { juce::String name, domain, time, share; float fraction; };
    class PerformanceBody : public juce::Component
    {
    public:
        std::vector<PerformanceRow> rows;
        int rowHeight = 24;
        void paint(juce::Graphics& g) override;
    };
    void paint (juce::Graphics&) override;
private:
    PerformanceBody body;
    juce::Viewport table;
    SpectraGridProcessor& proc;
};

// Adaptive compiler summary: a UI-side snapshot of the last CompileReport (copied on the message thread under the patch lock)
struct CompileSnapshot
{
    bool valid = false, ok = true;
    int version = -1;
    double compileMs = 0, sampleRate = 0;
    int numNodes = 0, numLive = 0, numFeedback = 0, maxWidth = 0;
    int cables = -1, threads = -1, stagesDone = 0;
    size_t bufferBytes = 0;
    std::vector<std::string> log, warnings;
};

class CompilerView : public juce::Component
{
public:
    CompilerView() { addAndMakeVisible(details); }
    void setSnapshot (const CompileSnapshot& s, const CompileSnapshot* lastGood);
    void paint (juce::Graphics&) override;
    std::function<void()> onOpenTerminal;
    void mouseUp (const juce::MouseEvent&) override;
private:
    DiagnosticText details { "debugCompilerZoom" };
    CompileSnapshot snap, good;
    bool hasGood = false;
    juce::Rectangle<int> moreLink;
};

class SystemView : public juce::Component
{
public:
    explicit SystemView (SpectraGridProcessor& p);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshControls();
    std::function<void (bool)> onHeatToggled;
private:
    SpectraGridProcessor& proc;
    DiagnosticText details { "debugSystemZoom" };
    juce::ComboBox threads, block;
    juce::ToggleButton mt { "Multithreading" }, guard { "CPU guard (voice limiting)" }, profiler { "Profiler" }, heat { "CPU heat overlay" };
    juce::Label threadsL { {}, "Threads" }, blockL { {}, "Internal block" };
};

class DebugPanel : public juce::Component, private juce::Timer
{
public:
    explicit DebugPanel (SpectraGridProcessor& p);
    ~DebugPanel() override;
    void setProbe (int node, int port);
    void showTab (int i) { tabs.setCurrentTabIndex (i); }
    std::function<void (bool)> onHeatToggled;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    void timerCallback() override;
    SpectraGridProcessor& proc;
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    ProbeScope scope;
    CompilerView compilerView;
    CompilerLogText log;                       // the full original compile log (terminal)
    juce::TextButton terminalBtn { "Terminal" }, copyBtn { "Copy Log" };
    juce::Label terminalL { {}, "Diagnostic log" };
    bool terminalOpen = false;
    std::deque<CompileSnapshot> history;        // bounded compile history shown in the terminal
    CompileSnapshot lastGood;
    void setTerminal (bool open);
    void rebuildLog();
    static CompileSnapshot snapshotOf (const sg::CompileReport&, int version, double sr);
    ProfilerView profilerView;
    SystemView systemView;
    AutomatedQA automatedQA;
    juce::TextButton pauseBtn { "Pause" }, stepBtn { "Step" }, step10Btn { "Step x10" }, recompileBtn { "Recompile" };
    juce::String lastMutatorDiagnostics;
    bool logDirty = true;
    int lastReport = -1;
    int probeNode = -1, probePort = 0;
};

} // namespace sgui
