// =============================================================================
//  Spectra Grid - BUILD tab: compile the current patch as VST3 / Standalone /
//  AU / LV2 from inside the app, with build log, problems list, source viewer
//  and a run / debug console for the built standalone.
// =============================================================================
#pragma once
#include "BuildSystem.h"
#include "PanelDesigner.h"
#include "CompilerLogText.h"

namespace sgui
{
class BuildPanel : public juce::Component, private juce::Timer, private juce::ListBoxModel
{
public:
    void setOnOpenModuleEditor (std::function<void(int)> callback)
    { productPreview.onOpenModuleEditor = std::move (callback); }
    explicit BuildPanel (SpectraGridProcessor& p);
    ~BuildPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

    void startBuild();
    void updateVST3AndStandalone();
    void exportOnly();
    BuildRunner& getRunner() noexcept { return runner; }
    BuildSettings currentSettings() const;
    void showSourceAt (const juce::String& file, int line);
    void selectTab (int i) { tabs.setCurrentTabIndex (i); }
    void setProductName (const juce::String& n) { nameEd.setText (n, juce::dontSendNotification); }

private:
    juce::String prepareProductPatch();
    void timerCallback() override;
    void detectToolchain();
    void loadSettings();
    void saveSettings();
    void chooseFolder (int which);
    void appendLog (const juce::String& line);
    void layoutForm (juce::Rectangle<int> r);

    // ListBoxModel (problems)
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void selectedRowsChanged (int row) override;

    SpectraGridProcessor& proc;
    BuildRunner runner;
    PanelDesigner productPreview;
    int previewPatchVersion = -1;

    juce::TextEditor nameEd, companyEd, codeEd, versionEd;
    juce::ComboBox typeBox, configBox, genBox, jobsBox, archBox;
    juce::ToggleButton vst3Tg { "VST3" }, standaloneTg { "Standalone" }, auTg { "AU" }, lv2Tg { "LV2" }, clapTg { "CLAP" },
                       installTg { "Install plugins" }, runAfterTg { "Run after build" }, glTg { "GPU UI" }, cleanTg { "Clean" }, ltoTg { "LTO" },
                       vulkanTg { "Vulkan FFT" };
    juce::TextButton buildBtn { "Start building" }, updateBothBtn { "Update both" }, cancelBtn { "Stop build" }, exportBtn { "Export project only" },
                     openBtn { "Open folder" }, runBtn { "Run standalone" }, stopBtn { "Stop app" },
                     srcBtn { "..." }, juceBtn { "..." }, outBtn { "..." }, detectBtn { "Re-detect" }, freeBtn { "Get free compiler" }, copyLogBtn { "Copy log" }, editLayoutBtn { "Edit layout" },
                     slnBtn { "Create .sln" }, openSlnBtn { "Open in Visual Studio" };
    juce::Label srcPath, jucePath, outPath;
    juce::File srcDir, juceDir, outDir;
    juce::String cmakeInfo, compilerInfo;
    bool cmakeOk = false;

    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    CompilerLogText log, runLog;
    juce::ListBox problems { "Problems", this };
    std::vector<BuildIssue> issueCache;
    juce::CodeDocument doc;
    juce::CPlusPlusCodeTokeniser tokeniser;
    struct SourcePage : juce::Component
    {
        juce::Label title;
        std::unique_ptr<juce::CodeEditorComponent> ed;
        void resized() override { auto r = getLocalBounds(); title.setBounds (r.removeFromTop (26)); if (ed) ed->setBounds (r); }
    } sourcePage;
    int logLines = 0;
    BuildRunner::State lastState = BuildRunner::State::Idle;
    juce::Rectangle<int> formArea, statusArea, toolArea;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> sectionTitles;
    // Build Studio: collapsed sections (one open at a time), navigation row and the collapsible terminal
    juce::TextButton secBtn[4];
    int openSection = -1;                       // 0 advanced, 1 paths, 2 toolchain, 3 developer tools
    juce::TextButton termBtn { ">_" }, buildLogBtn { "Build log" }, runLogBtn { "Run / Debug" };
    bool terminalOpen = false, showRunLog = false;
    juce::Rectangle<int> headerArea, monitorArea, terminalHeader;
    void setTerminal (bool open, bool runLogView);
    juce::String toolchainSummary() const;
    bool toolchainReady() const;
    PanelSplitter formSplit;                    // resizes the left column (width kept in the settings)
    int formWidth = 420;
};

} // namespace sgui
