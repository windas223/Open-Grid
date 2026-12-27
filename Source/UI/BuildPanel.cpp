// =============================================================================
//  Spectra Grid - BUILD tab
// =============================================================================
#include "BuildPanel.h"
#include "FreeToolchain.h"

namespace sgui
{
static constexpr int kFormW = 420;

BuildPanel::BuildPanel (SpectraGridProcessor& p) : proc (p), productPreview (p)
{
    for (auto* e : { &nameEd, &companyEd, &codeEd, &versionEd })
    {
        addAndMakeVisible (e);
        e->setFont (uiFont (14.0f));
        e->setIndents (6, 5);
        e->onTextChange = [this] { saveSettings(); };
    }
    codeEd.setInputRestrictions (4, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
    codeEd.setTooltip ("Unique 4-character plugin code (one upper-case letter recommended). Hosts use it to tell plugins apart.");
    versionEd.setInputRestrictions (12, "0123456789.");

    typeBox.addItemList ({ "Instrument (synth)", "Audio effect", "Note FX (MIDI out)" }, 1);
    configBox.addItemList ({ "Release (optimised)", "Debug (symbols, for debugging)" }, 1);
    genBox.addItemList (BuildSettings::generatorNames(), 1);
    archBox.addItemList (BuildSettings::archNames(), 1);
    archBox.setTooltip ("Target CPU. ARM64 = Windows on ARM (Snapdragon) / Apple silicon. On Windows it uses Visual Studio's 'MSVC ARM64 build tools', "
                        "or cross-compiles with the free LLVM Clang toolchain. macOS Universal = one binary for Apple silicon and Intel.");
    jobsBox.addItem ("All cores (" + juce::String (juce::SystemStats::getNumCpus()) + ")", 1);
    for (int j = 1; j <= juce::jmin (64, juce::SystemStats::getNumCpus()); ++j) jobsBox.addItem (juce::String (j) + (j == 1 ? " job" : " jobs"), j + 1);
    for (auto* c : { &typeBox, &configBox, &genBox, &jobsBox, &archBox }) { addAndMakeVisible (c); c->onChange = [this] { saveSettings(); repaint (monitorArea); }; }
    genBox.onChange = [this] { detectToolchain(); repaint(); };
    genBox.setTooltip ("Auto prefers Free LLVM Clang + Ninja on Windows and uses Visual Studio when LLVM cannot build the selected architecture. macOS and Linux use Ninja or Makefiles.");
    archBox.onChange = [this] { detectToolchain(); repaint(); };

    clapTg.setTooltip ("CLAP plugin for compatible hosts via clap-juce-extensions (MIT). "
                       "The first CLAP build downloads the SDK automatically from GitHub.");
    for (auto* t : { &vst3Tg, &standaloneTg, &auTg, &lv2Tg, &clapTg, &installTg, &runAfterTg, &glTg, &cleanTg, &ltoTg, &vulkanTg })
    {
        addAndMakeVisible (t);
        t->onClick = [this] { saveSettings(); repaint (monitorArea); };
    }
   #if ! JUCE_MAC
    auTg.setEnabled (false);
    auTg.setTooltip ("Audio Unit builds need macOS + Xcode");
   #endif
    lv2Tg.setTooltip ("LV2 plugin for compatible hosts");
    installTg.setTooltip ("Copy the built .vst3 to " + toolchain::userVST3Folder().getFullPathName() + " (per-user VST3 folder that hosts scan)");
    runAfterTg.setTooltip ("Launch the built standalone with its console output captured in the Run / Debug tab");
    glTg.setTooltip ("Build with the OpenGL accelerated UI (turn off for machines without OpenGL)");
    glTg.setVisible (false);
    vulkanTg.setTooltip ("Compile and test Vulkan compute for filter response and spectrum FFTs. Uses CPU fallback. Native C++ compilation and audio processing stay on CPU.");
    cleanTg.setTooltip ("Delete the build folder first (full rebuild)");
    ltoTg.setTooltip ("Link-time optimisation for the final release (slower links - leave off while iterating)");

    for (auto* l : { &srcPath, &jucePath, &outPath })
    {
        addAndMakeVisible (l);
        l->setFont (uiFont (12.5f));
        l->setColour (juce::Label::backgroundColourId, col::bg);
        l->setColour (juce::Label::outlineColourId, col::outline);
        l->setMinimumHorizontalScale (0.6f);
    }
    srcBtn.onClick = [this] { chooseFolder (0); };
    juceBtn.onClick = [this] { chooseFolder (1); };
    outBtn.onClick = [this] { chooseFolder (2); };
    detectBtn.onClick = [this] { freetc::refresh(); detectToolchain(); repaint(); };
    freeBtn.setTooltip ("Download a free, open-source toolchain (LLVM Clang via llvm-mingw + CMake + Ninja) - no Visual Studio needed. "
                        "Verified with SHA-256, installed once for the app and the VST3.");
    freeBtn.onClick = [safe = juce::Component::SafePointer<BuildPanel> (this)]
    {
        freetc::showInstallDialog ([safe] { if (safe != nullptr) { safe->detectToolchain(); safe->repaint(); } });
    };
    for (auto* b : { &srcBtn, &juceBtn, &outBtn, &detectBtn, &freeBtn, &buildBtn, &updateBothBtn, &cancelBtn, &exportBtn, &openBtn, &runBtn, &stopBtn, &copyLogBtn, &slnBtn, &openSlnBtn, &editLayoutBtn }) addAndMakeVisible (b);
    // v39: move / resize the product UI's controls right here (the same editor as the PANEL tab)
    editLayoutBtn.setClickingTogglesState (true);
    editLayoutBtn.setTooltip ("Edit the product UI: drag controls to move them, drag their corners to resize, add or delete controls. Click again to play it.");
    editLayoutBtn.onClick = [this]
    {
        const bool on = editLayoutBtn.getToggleState();
        tabs.setCurrentTabIndex (0);
        productPreview.loadFromPatch();
        productPreview.setEditMode (on);
        editLayoutBtn.setButtonText (on ? "Done" : "Edit layout");
    };
    slnBtn.setTooltip ("Create a Visual Studio 2026 solution (Standalone + VST3) for this patch without building it");
    slnBtn.onClick = [this]
    {
        if (runner.isBusy()) return;
        auto st = currentSettings();
        st.configureOnly = true;
       #if JUCE_WINDOWS
        st.generator = 2;        // Visual Studio solution
       #endif
        outDir.createDirectory(); saveSettings();
        log.clear(); logLines = 0; issueCache.clear(); problems.updateContent();
        runner.start (st, prepareProductPatch());
    };
    openSlnBtn.setTooltip ("Open the generated solution in Visual Studio");
    openSlnBtn.onClick = [this] { if (auto f = runner.getSolutionFile(); f.existsAsFile()) f.startAsProcess(); };
    buildBtn.setColour (juce::TextButton::buttonColourId, col::accent.withAlpha (0.55f));
    buildBtn.setTooltip ("Export this patch as a plugin project and compile it (Ctrl+B)");
    buildBtn.onClick = [this] { startBuild(); };
    updateBothBtn.setTooltip ("Build the current patch as both a VST3 and a standalone app; install the VST3 in your user plugin folder.");
    updateBothBtn.setColour (juce::TextButton::buttonColourId, col::accent.withAlpha (0.28f));
    updateBothBtn.onClick = [this] { updateVST3AndStandalone(); };
    cancelBtn.setEnabled (false);
    cancelBtn.setTooltip ("Stop the current build");
    cancelBtn.onClick = [this] { runner.cancel(); };
    exportBtn.onClick = [this] { exportOnly(); };
    exportBtn.setTooltip ("Write the project (.jucer + CMakeLists.txt + sources + embedded patch) without compiling");
    openBtn.onClick = [this]
    {
        // the actual output directory: where the last products were written, else the configured output folder
        juce::File d = outDir;
        if (auto prods = runner.getProducts(); ! prods.isEmpty()) d = prods.getFirst().getParentDirectory().getParentDirectory();
        else if (auto project = runner.getProjectDir(); project.getParentDirectory() == outDir.getChildFile ("Projects")) d = project;
        if (! d.isDirectory()) d = outDir;
        d.createDirectory();
        if (d.isDirectory()) d.startAsProcess();
    };
    runBtn.onClick = [this] { runLog.clear(); runner.runStandalone(); setTerminal (true, true); };
    stopBtn.onClick = [this] { runner.stopStandalone(); };
    copyLogBtn.onClick = [this]
    {
        auto& t = showRunLog ? runLog : log;
        const auto sel = t.getHighlightedText();
        juce::SystemClipboard::copyTextToClipboard (sel.isNotEmpty() ? sel : t.getText());
    };

    for (auto* t : { &log, &runLog })
    {
        t->setMultiLine (true, false);
        t->setReadOnly (true);
        t->setPopupMenuEnabled (true);
        t->setScrollbarsShown (true);
        t->setCaretVisible (false);
        t->setFont (monoFont (12.5f));
        t->setColour (juce::TextEditor::backgroundColourId, col::bg);
    }
    problems.setRowHeight (24);
    problems.setMultipleSelectionEnabled (true);
    problems.setColour (juce::ListBox::backgroundColourId, col::bg);
    sourcePage.title.setFont (monoFont (12.5f));
    sourcePage.title.setText ("Double-click a problem to open the source line here", juce::dontSendNotification);
    sourcePage.ed = std::make_unique<juce::CodeEditorComponent> (doc, &tokeniser);
    sourcePage.ed->setReadOnly (true);
    sourcePage.ed->setFont (monoFont (13.0f));
    sourcePage.ed->setColour (juce::CodeEditorComponent::backgroundColourId, col::bg);
    sourcePage.ed->setColour (juce::CodeEditorComponent::lineNumberBackgroundId, col::panel);
    sourcePage.ed->setColour (juce::CodeEditorComponent::lineNumberTextId, col::textDim);
    sourcePage.ed->setColour (juce::CodeEditorComponent::highlightColourId, col::error.withAlpha (0.35f));
    sourcePage.ed->setColour (juce::CodeEditorComponent::defaultTextColourId, col::text);
    sourcePage.addAndMakeVisible (sourcePage.title);
    sourcePage.addAndMakeVisible (*sourcePage.ed);

    // navigation: Product UI -> Problems -> Source -> Output Folder -> Terminal
    productPreview.productOnly = true;
    productPreview.hideModeButton = true;           // Edit Layout (on the tab row) switches editing; no PLAY button
    tabs.addTab ("Product UI", col::panel, &productPreview, false);
    tabs.addTab ("Problems", col::panel, &problems, false);
    tabs.addTab ("Source", col::panel, &sourcePage, false);
    addChildComponent (log); addChildComponent (runLog);
    for (auto* b : { &buildLogBtn, &runLogBtn }) { addChildComponent (b); b->setRadioGroupId (0xb17d); b->setClickingTogglesState (true); }
    buildLogBtn.setToggleState (true, juce::dontSendNotification);
    buildLogBtn.onClick = [this] { setTerminal (true, false); };
    runLogBtn.onClick = [this] { setTerminal (true, true); };
    buildLogBtn.setTooltip ("Full build output"); runLogBtn.setTooltip ("Console output of the built standalone (Run / Debug)");
    addAndMakeVisible (termBtn);
    termBtn.setClickingTogglesState (true);
    termBtn.setTitle ("Terminal");
    termBtn.setTooltip ("Terminal: show or hide the full build log and the Run / Debug console");
    termBtn.onClick = [this] { setTerminal (termBtn.getToggleState(), showRunLog); };
    openBtn.setButtonText ("Output Folder");
    openBtn.setTooltip ("Open the output folder of the built products");
    copyLogBtn.setButtonText ("Copy Log");
    copyLogBtn.setTooltip ("Copy the selected text, or the whole log shown in the terminal");
    buildBtn.setButtonText ("Build Product");
    cancelBtn.setButtonText ("Stop");
    {
        const char* names[] { "Advanced Build Settings", "Project & Output Paths", "Compiler & Toolchain", "Developer Tools" };
        for (int i = 0; i < 4; ++i)
        {
            secBtn[i].setButtonText (names[i]);
            secBtn[i].setTitle (juce::String (names[i]) + " section");
            secBtn[i].onClick = [this, i] { openSection = openSection == i ? -1 : i; resized(); repaint(); };
            addAndMakeVisible (secBtn[i]);
        }
    }
    tabs.setTabBarDepth (30);
    tabs.setOutline (0);
    addAndMakeVisible (tabs);

    formWidth = toolchain::settings().getIntValue ("uiBuildFormWidth", kFormW);
    addAndMakeVisible (formSplit);
    formSplit.setTooltip ("Drag to resize the build settings column (double-click resets)");
    formSplit.onDrag = [this] (int dx) { formWidth = formArea.getWidth() + dx; resized(); repaint(); };
    formSplit.onEnd = [this] { toolchain::settings().setValue ("uiBuildFormWidth", formWidth); toolchain::settings().saveIfNeeded(); };
    formSplit.onDoubleClick = [this] { formWidth = kFormW; formSplit.onEnd(); resized(); repaint(); };
    loadSettings();
    detectToolchain();
    startTimerHz (15);
}

BuildPanel::~BuildPanel()
{
    stopTimer();
    saveSettings();
    runner.cancel();
    runner.stopStandalone();
}

void BuildPanel::visibilityChanged()
{
    if (isVisible() && nameEd.getText().isEmpty()) nameEd.setText (juce::String (proc.patch.name).replaceCharacter (' ', '_'), juce::dontSendNotification);
    if (isVisible())   // the plugin type follows the patch mode (Patch > Mode)
    {
        productPreview.loadFromPatch();
        if (productPreview.isEmpty()) productPreview.autoBuild();
        productPreview.setEditMode (editLayoutBtn.getToggleState());
        tabs.setCurrentTabIndex (0); // open on the finished instrument / effect UI
        previewPatchVersion = proc.patchVersion.load();
        const int want = 1 + (int) proc.patch.settings.gridMode;
        if (typeBox.getSelectedId() != want) { typeBox.setSelectedId (want, juce::dontSendNotification); saveSettings(); }
    }
}

//------------------------------------------------------------------------------
void BuildPanel::loadSettings()
{
    auto& s = toolchain::settings();
    nameEd.setText (juce::String (proc.patch.name).isNotEmpty() ? juce::String (proc.patch.name) : juce::String ("MyGridPlugin"), juce::dontSendNotification);
    auto company = s.getValue ("company", "Open Grid");
    if (company == "Spectra Grid") company = "Open Grid";
    companyEd.setText (company, juce::dontSendNotification);
    codeEd.setText (s.getValue ("code", "Sgp" + juce::String (juce::Random::getSystemRandom().nextInt (10))), juce::dontSendNotification);
    versionEd.setText (s.getValue ("version", "1.0.0"), juce::dontSendNotification);
    typeBox.setSelectedId (s.getIntValue ("type", 1), juce::dontSendNotification);
    configBox.setSelectedId (s.getIntValue ("config", 1), juce::dontSendNotification);
   #if JUCE_WINDOWS
    constexpr int defaultGeneratorId = 6; // Free LLVM Clang + Ninja
   #else
    constexpr int defaultGeneratorId = 1; // Auto
   #endif
    genBox.setSelectedId (s.getIntValue ("generator", defaultGeneratorId), juce::dontSendNotification);
    jobsBox.setSelectedId (s.getIntValue ("jobs", 1), juce::dontSendNotification);
    vst3Tg.setToggleState (s.getBoolValue ("vst3", true), juce::dontSendNotification);
    standaloneTg.setToggleState (s.getBoolValue ("standalone", true), juce::dontSendNotification);
    auTg.setToggleState (s.getBoolValue ("au", false) && auTg.isEnabled(), juce::dontSendNotification);
    lv2Tg.setToggleState (s.getBoolValue ("lv2", false), juce::dontSendNotification);
    clapTg.setToggleState (s.getBoolValue ("clap", false), juce::dontSendNotification);
    archBox.setSelectedId (s.getIntValue ("arch", 1), juce::dontSendNotification);
    installTg.setToggleState (s.getBoolValue ("install", true), juce::dontSendNotification);
    runAfterTg.setToggleState (s.getBoolValue ("runAfter", false), juce::dontSendNotification);
    glTg.setToggleState (s.getBoolValue ("opengl", true), juce::dontSendNotification);
    ltoTg.setToggleState (s.getBoolValue ("lto", false), juce::dontSendNotification);
    vulkanTg.setToggleState (s.getBoolValue ("vulkanFFT", false), juce::dontSendNotification);
    srcDir = toolchain::findSourceRoot (s.getValue ("sourceDir", proc.sourceFolderForExport));
    juceDir = toolchain::findJuce (srcDir, s.getValue ("juceDir"));
    outDir = juce::File (s.getValue ("outputDir", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Spectra Grid Builds").getFullPathName()));
}

void BuildPanel::saveSettings()
{
    auto& s = toolchain::settings();
    s.setValue ("company", companyEd.getText());
    s.setValue ("code", codeEd.getText());
    s.setValue ("version", versionEd.getText());
    s.setValue ("type", typeBox.getSelectedId());
    s.setValue ("config", configBox.getSelectedId());
    s.setValue ("generator", genBox.getSelectedId());
    s.setValue ("jobs", jobsBox.getSelectedId());
    s.setValue ("vst3", vst3Tg.getToggleState());
    s.setValue ("standalone", standaloneTg.getToggleState());
    s.setValue ("au", auTg.getToggleState());
    s.setValue ("lv2", lv2Tg.getToggleState());
    s.setValue ("clap", clapTg.getToggleState());
    s.setValue ("arch", archBox.getSelectedId());
    s.setValue ("install", installTg.getToggleState());
    s.setValue ("runAfter", runAfterTg.getToggleState());
    s.setValue ("opengl", glTg.getToggleState());
    s.setValue ("lto", ltoTg.getToggleState());
    s.setValue ("vulkanFFT", vulkanTg.getToggleState());
    if (srcDir != juce::File()) { s.setValue ("sourceDir", srcDir.getFullPathName()); proc.sourceFolderForExport = srcDir.getFullPathName(); }
    if (juceDir != juce::File()) s.setValue ("juceDir", juceDir.getFullPathName());
    s.setValue ("outputDir", outDir.getFullPathName());
    s.saveIfNeeded();
    auto show = [] (juce::Label& l, const juce::File& f, const char* missing)
    {
        l.setText (f == juce::File() ? juce::String (missing) : f.getFullPathName(), juce::dontSendNotification);
        l.setColour (juce::Label::textColourId, f == juce::File() ? col::error : col::text);
        l.setTooltip (f.getFullPathName());
    };
    show (srcPath, srcDir, "not found - choose the Open Grid source folder");
    show (jucePath, juceDir, "not found - choose your JUCE 9 folder");
    show (outPath, outDir, "choose an output folder");
}

void BuildPanel::detectToolchain()
{
    const int arch = juce::jmax (0, archBox.getSelectedId() - 1);
    const int gen = toolchain::resolveGenerator (juce::jmax (0, genBox.getSelectedId() - 1), arch);
    const auto cm = gen == 5 ? freetc::tools().cmake : toolchain::findCMake();
    cmakeOk = cm.existsAsFile();
    cmakeInfo = cmakeOk ? "CMake " + toolchain::cmakeVersion (cm) + "   " + cm.getFullPathName()
                       : gen == 5 ? juce::String ("CMake not found. Use Get free compiler.")
                                  : juce::String ("CMake not found. Install CMake or your IDE's CMake tools.");
    compilerInfo = toolchain::compilerDescription (gen);
    if (gen == 5 && ! toolchain::hasFreeBuildTools (arch))
        compilerInfo = "Free build tools not found for the selected architecture. Use Get free compiler.";
    if (srcDir == juce::File()) srcDir = toolchain::findSourceRoot ({});
    if (! toolchain::isJuceDir (juceDir)) juceDir = toolchain::findJuce (srcDir, {});
    saveSettings();
}

void BuildPanel::chooseFolder (int which)
{
    const char* titles[] = { "Locate the Open Grid source folder (contains Source/Core)", "Locate your JUCE 9 folder (contains modules/)", "Choose where built projects go" };
    const juce::File start = which == 0 ? srcDir : which == 1 ? juceDir : outDir;
    chooser = std::make_unique<juce::FileChooser> (titles[which], start);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this, which, safe = juce::Component::SafePointer<BuildPanel> (this)] (const juce::FileChooser& fc)
    {
        if (! safe) return;
        const auto f = fc.getResult();
        if (f == juce::File()) return;
        if (which == 0)
        {
            if (! Exporter::isSourceRoot (f)) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Wrong folder", "Source/Core/SGEngine.h was not found in that folder."); return; }
            srcDir = f;
            if (juceDir == juce::File()) juceDir = toolchain::findJuce (srcDir, {});
        }
        else if (which == 1)
        {
            if (! toolchain::isJuceDir (f)) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Not a JUCE folder", "CMakeLists.txt and modules/juce_core were not found there."); return; }
            juceDir = f;
        }
        else outDir = f;
        saveSettings();
        repaint();
    });
}

BuildSettings BuildPanel::currentSettings() const
{
    BuildSettings s;
    s.opts.name = nameEd.getText().trim().isNotEmpty() ? nameEd.getText().trim() : juce::String ("MyGridPlugin");
    s.opts.company = companyEd.getText().trim();
    s.opts.code = codeEd.getText().trim();
    s.opts.version = versionEd.getText().trim().isNotEmpty() ? versionEd.getText().trim() : juce::String ("1.0.0");
    s.opts.isSynth = typeBox.getSelectedId() != 2;
    s.opts.noteFx = typeBox.getSelectedId() == 3;
    s.opts.vst3 = vst3Tg.getToggleState();
    s.opts.standalone = standaloneTg.getToggleState();
    s.opts.au = auTg.getToggleState() && auTg.isEnabled();
    s.opts.lv2 = lv2Tg.getToggleState();
    s.opts.clap = clapTg.getToggleState();
    s.opts.clapExtDir = freetc::tools().clapExt;
    s.arch = juce::jmax (0, archBox.getSelectedId() - 1);
    s.opts.openGL = glTg.getToggleState();
    s.opts.vulkanFFT = vulkanTg.getToggleState();
    s.opts.juceDir = juceDir;
    s.release = configBox.getSelectedId() != 2;
    s.generator = juce::jmax (0, genBox.getSelectedId() - 1);
    s.jobs = juce::jmax (0, jobsBox.getSelectedId() - 1);
    s.installVST3 = installTg.getToggleState();
    s.runAfter = runAfterTg.getToggleState();
    s.cleanFirst = cleanTg.getToggleState();
    s.lto = ltoTg.getToggleState();
    s.sourceRoot = srcDir;
    s.outputParent = outDir;
    // advanced: extra compile definitions (e.g. JUCE_ALSA=0) kept in the settings file
    s.extraDefinitions.addTokens (toolchain::settings().getValue ("extraDefinitions"), ";", "");
    s.extraDefinitions.removeEmptyStrings();
    return s;
}

juce::String BuildPanel::prepareProductPatch()
{
    // Resolve the current design before taking the immutable build snapshot.
    productPreview.loadFromPatch();
    if (productPreview.isEmpty()) productPreview.autoBuild();
    productPreview.setEditMode (editLayoutBtn.getToggleState());
    previewPatchVersion = proc.patchVersion.load();
    return proc.productPatchToString (productPreview.productPanelXml());
}

void BuildPanel::startBuild()
{
    if (runner.isBusy()) return;
    auto s = currentSettings();
    if (! (s.opts.vst3 || s.opts.standalone || s.opts.au || s.opts.lv2 || s.opts.clap))
    { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Nothing to build", "Tick at least one plugin format."); return; }
    if (toolchain::resolveGenerator (s.generator, s.arch) == 5 && ! toolchain::hasFreeBuildTools (s.arch))
    {
        freeBtn.onClick();
        return;
    }
    outDir.createDirectory();
    saveSettings();
    log.clear(); logLines = 0; issueCache.clear(); problems.updateContent();
    runner.start (s, prepareProductPatch());
    cleanTg.setToggleState (false, juce::dontSendNotification);
}

void BuildPanel::updateVST3AndStandalone()
{
    if (runner.isBusy()) return;
    vst3Tg.setToggleState (true, juce::dontSendNotification);
    standaloneTg.setToggleState (true, juce::dontSendNotification);
    installTg.setToggleState (true, juce::dontSendNotification);
    saveSettings();
    startBuild();
}

void BuildPanel::exportOnly()
{
    if (runner.isBusy()) return;
    outDir.createDirectory();
    saveSettings();
    log.clear(); logLines = 0;
    runner.exportOnly (currentSettings(), prepareProductPatch());
}

//------------------------------------------------------------------------------
void BuildPanel::appendLog (const juce::String& line)
{
    if (++logLines > 20000) { log.clear(); logLines = 0; }
    juce::Colour c = col::text.withAlpha (0.85f);
    BuildIssue is;
    if (line.startsWith ("====")) c = col::accent;
    else if (line.startsWith ("> ")) c = col::textDim;
    else if (line.startsWith ("Built:") || line.startsWith ("Installed")) c = juce::Colour (0xff7bed9f);
    else if (toolchain::parseIssue (line, is)) c = is.isError ? col::error : col::warn;
    else if (line.containsIgnoreCase ("error")) c = col::error.withAlpha (0.85f);
    else if (line.containsIgnoreCase ("warning")) c = col::warn.withAlpha (0.85f);
    const auto selection = log.getHighlightedRegion();
    log.moveCaretToEnd();
    log.setColour (juce::TextEditor::textColourId, c);
    log.insertTextAtCaret (line + "\n");
    if (! selection.isEmpty()) log.setHighlightedRegion (selection);
}

void BuildPanel::timerCallback()
{
    if (isVisible() && proc.patchVersion.load() != previewPatchVersion)
    {
        // v39: modules added / removed on the grid appear / disappear here at once (also while editing the layout)
        if (! (productPreview.isEditMode() && juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()))
        {
            previewPatchVersion = proc.patchVersion.load();
            productPreview.loadFromPatch();
            if (productPreview.isEmpty()) productPreview.autoBuild();
            productPreview.setEditMode (editLayoutBtn.getToggleState());
        }
    }
    juce::StringArray lines;
    runner.drainLines (lines);
    for (auto& l : lines) appendLog (l);
    juce::StringArray rl;
    runner.drainRunLines (rl);
    for (auto& l : rl)
    {
        const auto selection = runLog.getHighlightedRegion();
        runLog.moveCaretToEnd();
        runLog.setColour (juce::TextEditor::textColourId, l.contains ("exit code") ? (l.contains ("exit code 0 ") ? col::accent : col::error)
                                                         : (l.containsIgnoreCase ("error") || l.containsIgnoreCase ("assert") ? col::error : col::text));
        runLog.insertTextAtCaret (l + "\n");
        if (! selection.isEmpty()) runLog.setHighlightedRegion (selection);
    }
    const auto st = runner.getState();
    if (lines.size() > 0 || st != lastState)
    {
        auto is = runner.getIssues();
        if (is.size() != issueCache.size())
        {
            issueCache = std::move (is);
            problems.updateContent(); problems.repaint();
            int errs = 0; for (auto& i : issueCache) errs += i.isError ? 1 : 0;
            tabs.setTabName (1, "Problems (" + juce::String (errs) + " errors, " + juce::String ((int) issueCache.size() - errs) + " warnings)");
        }
    }
    if (st != lastState)
    {
        if (lastState == BuildRunner::State::Running && st == BuildRunner::State::Failed)
        {
            for (auto& i : issueCache) if (i.isError && i.file.isNotEmpty()) { showSourceAt (i.file, i.line); break; }
            tabs.setCurrentTabIndex (1);
            setTerminal (true, false);                  // failures expand the terminal with the full log
        }
        if (st == BuildRunner::State::Succeeded && runner.isStandaloneRunning()) setTerminal (true, true);
        lastState = st;
    }
    const bool busy = runner.isBusy();
    buildBtn.setEnabled (! busy);
    updateBothBtn.setEnabled (! busy);
    exportBtn.setEnabled (! busy);
    slnBtn.setEnabled (! busy);
    openSlnBtn.setEnabled (! busy && runner.getSolutionFile().existsAsFile());
    cancelBtn.setEnabled (busy);
    runBtn.setEnabled (! busy && runner.getStandaloneExecutable().existsAsFile());
    stopBtn.setEnabled (runner.isStandaloneRunning());
    if (isShowing() && (busy || lines.size() > 0)) repaint (monitorArea);
}

void BuildPanel::setTerminal (bool open, bool runLogView)
{
    terminalOpen = open; showRunLog = runLogView;
    termBtn.setToggleState (open, juce::dontSendNotification);
    buildLogBtn.setToggleState (! runLogView, juce::dontSendNotification);
    runLogBtn.setToggleState (runLogView, juce::dontSendNotification);
    resized();
}

bool BuildPanel::toolchainReady() const
{
    return cmakeOk && ! compilerInfo.containsIgnoreCase ("not found") && toolchain::isJuceDir (juceDir);
}

juce::String BuildPanel::toolchainSummary() const
{
    if (toolchainReady()) return "Toolchain Ready";
    if (compilerInfo.startsWith ("Free build tools not found"))
        return "Free build tools missing";
    if (! cmakeOk) return "CMake missing";
    if (compilerInfo.containsIgnoreCase ("not found")) return "No compiler";
    return "JUCE folder not set";
}

//------------------------------------------------------------------------------
int BuildPanel::getNumRows() { return (int) issueCache.size(); }

void BuildPanel::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected)
{
    if (row < 0 || row >= (int) issueCache.size()) return;
    const auto& is = issueCache[(size_t) row];
    if (selected) g.fillAll (col::accent.withAlpha (0.18f));
    g.setColour (is.isError ? col::error : col::warn);
    g.fillEllipse (8.0f, (float) h * 0.5f - 4.0f, 8.0f, 8.0f);
    const auto file = is.file.isNotEmpty() ? juce::File::createFileWithoutCheckingPath (is.file).getFileName() + (is.line > 0 ? ":" + juce::String (is.line) : juce::String()) : is.code;
    g.setFont (monoFont (12.5f));
    g.setColour (col::textDim);
    g.drawText (file, 24, 0, 230, h, juce::Justification::centredLeft, true);
    g.setColour (col::text);
    g.drawText ((is.code.isNotEmpty() && is.file.isNotEmpty() ? is.code + "  " : juce::String()) + is.message, 260, 0, w - 266, h, juce::Justification::centredLeft, true);
}

void BuildPanel::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu() || row < 0 || row >= (int) issueCache.size()) return;
    auto format = [] (const BuildIssue& i) { return i.file + ":" + juce::String (i.line) + " " + i.code + " " + i.message; };
    juce::StringArray all, errors, warnings;
    for (const auto& issue : issueCache) { all.add (format (issue)); (issue.isError ? errors : warnings).add (format (issue)); }
    const auto selected = format (issueCache[(size_t) row]);
    juce::PopupMenu menu;
    menu.addItem (1, "Copy"); menu.addItem (2, "Copy All");
    menu.addItem (3, "Copy Errors"); menu.addItem (4, "Copy Warnings"); menu.addItem (5, "Select All");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&problems),
        [safe = juce::Component::SafePointer<BuildPanel> (this), selected, all, errors, warnings] (int choice)
        {
            if (! safe || choice == 0) return;
            if (choice == 5) { if (safe->getNumRows() > 0) safe->problems.selectRangeOfRows (0, safe->getNumRows() - 1); return; }
            juce::SystemClipboard::copyTextToClipboard (choice == 1 ? selected : (choice == 2 ? all : choice == 3 ? errors : warnings).joinIntoString ("\n"));
        });
}

void BuildPanel::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (row >= 0 && row < (int) issueCache.size()) { showSourceAt (issueCache[(size_t) row].file, issueCache[(size_t) row].line); tabs.setCurrentTabIndex (2); }
}

void BuildPanel::selectedRowsChanged (int row)
{
    if (row >= 0 && row < (int) issueCache.size()) showSourceAt (issueCache[(size_t) row].file, issueCache[(size_t) row].line);
}

void BuildPanel::showSourceAt (const juce::String& path, int line)
{
    juce::File f;
    if (juce::File::isAbsolutePath (path)) f = juce::File (path);
    else if (auto d = runner.getProjectDir(); d.isDirectory())
    {
        f = d.getChildFile (path);
        if (! f.existsAsFile()) f = d.getChildFile ("build").getChildFile (path);
    }
    if (! f.existsAsFile()) { sourcePage.title.setText (path + " (file not found)", juce::dontSendNotification); return; }
    doc.replaceAllContent (f.loadFileAsString());
    doc.clearUndoHistory();
    sourcePage.title.setText ("  " + f.getFullPathName() + (line > 0 ? "   line " + juce::String (line) : juce::String()), juce::dontSendNotification);
    if (line > 0)
    {
        juce::CodeDocument::Position a (doc, line - 1, 0), b (doc, line, 0);
        sourcePage.ed->selectRegion (a, b);
        sourcePage.ed->scrollToLine (juce::jmax (0, line - 12));
    }
}

//------------------------------------------------------------------------------
namespace
{
    float bscale() noexcept { return juce::jmax (0.75f, textScaleRef()); }
    int bs (float v) noexcept { return juce::roundToInt (v * bscale()); }
    const juce::Colour okCol (0xff7bed9f);
}

void BuildPanel::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    // left column card
    g.setColour (col::panel); g.fillRect (formArea.expanded (8));
    // heading + compact toolchain status
    {
        auto h = headerArea;
        g.setColour (col::text); g.setFont (uiFont (19.0f, true));
        g.drawText ("Build Studio", h, juce::Justification::centredLeft);
        const bool ready = toolchainReady();
        const auto txt = toolchainSummary();
        g.setFont (uiFont (11.5f, true));
        const int w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), txt) + 26;
        auto pill = h.removeFromRight (w).withSizeKeepingCentre (w, bs (22.0f)).toFloat();
        const auto c = ready ? col::accent : col::warn;
        g.setColour (c.withAlpha (0.14f)); g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
        g.setColour (c); g.fillEllipse (pill.getX() + 9.0f, pill.getCentreY() - 3.0f, 6.0f, 6.0f);
        g.drawText (txt, pill.withTrimmedLeft (19.0f), juce::Justification::centredLeft);
    }
    g.setFont (uiFont (11.0f, true));
    for (auto& [t, r] : sectionTitles) { g.setColour (col::textDim); g.drawText (t, r, juce::Justification::bottomLeft); }

    // toolchain detail lines (inside Compiler & Toolchain)
    if (openSection == 2 && ! toolArea.isEmpty())
    {
        auto ta = toolArea;
        auto line = [&] (bool ok, const juce::String& txt)
        {
            auto r = ta.removeFromTop (bs (18.0f));
            g.setColour (ok ? okCol : col::error);
            g.fillEllipse ((float) r.getX(), (float) r.getCentreY() - 3.5f, 7.0f, 7.0f);
            g.setColour (ok ? col::textDim : col::error);
            g.setFont (uiFont (12.0f));
            g.drawText (txt, r.withTrimmedLeft (14), juce::Justification::centredLeft, true);
        };
        line (cmakeOk, cmakeInfo);
        line (! compilerInfo.containsIgnoreCase ("not found"), compilerInfo);
        line (toolchain::isJuceDir (juceDir), toolchain::isJuceDir (juceDir) ? "JUCE " + juceDir.getFullPathName() : juce::String ("JUCE folder not set"));
    }

    // Build Monitor: real runner state, progress, targets, threads, problems and elapsed time
    {
        auto in = monitorArea.reduced (14, 10);
        const auto st = runner.getState();
        const bool outputWarning = st == BuildRunner::State::Succeeded
            && std::any_of (issueCache.begin(), issueCache.end(), [] (const auto& issue) { return issue.code == "output"; });
        const auto c = outputWarning ? col::warn : st == BuildRunner::State::Succeeded ? okCol : st == BuildRunner::State::Failed ? col::error
                     : st == BuildRunner::State::Cancelled ? col::warn : col::accent;
        juce::String head, sub;
        switch (st)
        {
            case BuildRunner::State::Idle:      head = "Ready to build"; sub = "Builds the current patch as a plugin with its panel embedded."; break;
            case BuildRunner::State::Running:   head = "Building"; sub = runner.getStage(); break;
            case BuildRunner::State::Succeeded:
                head = outputWarning ? "Built with output warnings" : "Build succeeded";
                sub = outputWarning ? juce::String ("See Problems for file locations")
                                    : juce::String (runner.getProducts().size()) + " product(s) in the output folder";
                break;
            case BuildRunner::State::Failed:    head = "Build failed"; sub = "See Problems and the Terminal"; break;
            case BuildRunner::State::Cancelled: head = "Build stopped"; sub = "Cancelled by the user"; break;
        }
        auto top = in.removeFromTop (bs (20.0f));
        g.setColour (col::text); g.setFont (uiFont (13.5f, true));
        g.drawText ("Build Monitor", top, juce::Justification::centredLeft);
        g.setColour (c); g.setFont (uiFont (12.5f, true));
        g.drawText (head, top, juce::Justification::centredRight);
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        g.drawText (sub, in.removeFromTop (bs (18.0f)), juce::Justification::centredLeft, true);
        in.removeFromTop (4);
        auto bar = in.removeFromTop (6).toFloat();
        g.setColour (col::outline); g.fillRoundedRectangle (bar, 3.0f);
        const float pr = st == BuildRunner::State::Idle ? 0.0f : juce::jlimit (0.0f, 1.0f, runner.getProgress());
        if (pr > 0.0f) { g.setColour (c); g.fillRoundedRectangle (bar.withWidth (juce::jmax (6.0f, bar.getWidth() * pr)), 3.0f); }
        in.removeFromTop (8);
        // metric cards
        juce::StringArray targets;
        if (vst3Tg.getToggleState()) targets.add ("VST3");
        if (standaloneTg.getToggleState()) targets.add ("Standalone");
        if (clapTg.getToggleState()) targets.add ("CLAP");
        if (lv2Tg.getToggleState()) targets.add ("LV2");
        if (auTg.getToggleState() && auTg.isEnabled()) targets.add ("AU");
        int errs = 0; for (auto& i : issueCache) errs += i.isError ? 1 : 0;
        const int warns = (int) issueCache.size() - errs;
        const auto dash = juce::String::fromUTF8 ("\xe2\x80\x94");
        const bool ran = st != BuildRunner::State::Idle;
        juce::String elapsed = dash;
        if (runner.getElapsed() > 0) { const int secs = (int) runner.getElapsed(); elapsed = juce::String (secs / 60) + ":" + juce::String (secs % 60).paddedLeft ('0', 2); }
        const juce::String threads = jobsBox.getSelectedId() <= 1 ? juce::String (juce::SystemStats::getNumCpus()) : juce::String (jobsBox.getSelectedId() - 1);
        struct M { juce::String n, v; juce::Colour c; };
        const M ms[] { { "Progress", ran ? juce::String ((int) (pr * 100.0f)) + " %" : dash, col::text },
                       { "Targets", targets.isEmpty() ? dash : targets.joinIntoString (", "), col::text },
                       { "Threads", threads, col::text },
                       { "Errors", ran ? juce::String (errs) : dash, errs > 0 ? col::error : col::text },
                       { "Warnings", ran ? juce::String (warns) : dash, warns > 0 ? col::warn : col::text },
                       { "Elapsed", elapsed, col::text } };
        const int gap = 8, minW = bs (110.0f), ch = bs (44.0f);
        const int per = juce::jmax (1, juce::jmin (6, (in.getWidth() + gap) / (minW + gap)));
        const int cw = (in.getWidth() - gap * (per - 1)) / per;
        for (int i = 0; i < 6; ++i)
        {
            const int cx = i % per, cy = i / per;
            auto card = juce::Rectangle<int> (in.getX() + cx * (cw + gap), in.getY() + cy * (ch + gap), cw, ch);
            if (card.getBottom() > monitorArea.getBottom() - 4) break;
            g.setColour (col::outline);
            g.drawHorizontalLine (card.getY(), (float) card.getX() + 10.0f, (float) card.getRight() - 10.0f);
            auto cr = card.reduced (10, 4);
            g.setColour (col::textDim); g.setFont (uiFont (10.5f));
            g.drawText (ms[i].n, cr.removeFromTop (cr.getHeight() * 2 / 5), juce::Justification::bottomLeft);
            g.setColour (ms[i].c); g.setFont (uiFont (15.0f, true));
            g.drawFittedText (ms[i].v, cr, juce::Justification::centredLeft, 1, 0.7f);
        }
    }
    if (terminalOpen)
    {
        g.setColour (col::textDim); g.setFont (uiFont (11.5f, true));
        g.drawText ("TERMINAL", terminalHeader, juce::Justification::centredLeft);
    }
}

void BuildPanel::layoutForm (juce::Rectangle<int> r)
{
    sectionTitles.clear();
    const int rh = bs (28.0f);
    auto section = [&] (const char* t) { sectionTitles.push_back ({ t, r.removeFromTop (bs (20.0f)) }); r.removeFromTop (3); };
    auto row = [&] (int h = 0) { auto x = r.removeFromTop (h > 0 ? h : rh); r.removeFromTop (5); return x; };
    headerArea = r.removeFromTop (bs (34.0f));
    r.removeFromTop (6);
    section ("PRODUCT");
    // manufacturer, plugin code and version stay in the saved build settings and the build (not shown)
    for (auto* e : { &companyEd, &codeEd, &versionEd }) { e->setVisible (false); e->setBounds ({}); }
    { auto x = row(); nameEd.setBounds (x.removeFromLeft (x.getWidth() / 2 - 3)); x.removeFromLeft (6); typeBox.setBounds (x); }
    section ("OUTPUT FORMATS");
    { auto x = row (bs (24.0f)); const int w = x.getWidth() / 5; vst3Tg.setBounds (x.removeFromLeft (w)); standaloneTg.setBounds (x.removeFromLeft (w + 18)); clapTg.setBounds (x.removeFromLeft (w - 6));
      lv2Tg.setBounds (x.removeFromLeft (w - 6)); auTg.setBounds (x); }
    section ("BUILD PROFILE");
    configBox.setBounds (row());
    r.removeFromTop (4);
    {
        auto actions = row (bs (38.0f));
        cancelBtn.setBounds (actions.removeFromRight (juce::jmax (bs (64.0f), actions.getWidth() / 5)));
        actions.removeFromRight (6);
        buildBtn.setBounds (actions);
    }
    r.removeFromTop (6);
    // collapsed sections: one open at a time keeps the column within the window
    const std::vector<std::vector<juce::Component*>> members {
        { &genBox, &archBox, &jobsBox, &cleanTg, &ltoTg, &installTg, &runAfterTg, &vulkanTg },
        { &srcPath, &srcBtn, &jucePath, &juceBtn, &outPath, &outBtn },
        { &detectBtn, &freeBtn },
        { &updateBothBtn, &exportBtn, &runBtn, &stopBtn, &slnBtn, &openSlnBtn } };
    toolArea = {};
    for (int i = 0; i < 4; ++i)
    {
        const bool open = openSection == i;
        secBtn[i].setButtonText (juce::String::fromUTF8 (open ? "\xe2\x96\xbe  " : "\xe2\x96\xb8  ") + juce::String (i == 0 ? "Advanced Build Settings" : i == 1 ? "Project & Output Paths"
                                                                                               : i == 2 ? "Compiler & Toolchain" : "Developer Tools"));
        secBtn[i].setToggleState (open, juce::dontSendNotification);
        secBtn[i].setBounds (row (bs (26.0f)));
        for (auto* c : members[(size_t) i]) c->setVisible (open);
        if (! open) continue;
        if (i == 0)
        {
            { auto x = row(); genBox.setBounds (x.removeFromLeft (x.getWidth() / 2 - 3)); x.removeFromLeft (6); archBox.setBounds (x); }
            { auto x = row(); jobsBox.setBounds (x.removeFromLeft (x.getWidth() / 2 - 3)); x.removeFromLeft (6); cleanTg.setBounds (x.removeFromLeft (x.getWidth() / 2)); ltoTg.setBounds (x); }
            { auto x = row (bs (24.0f)); const int half = x.getWidth() / 2; installTg.setBounds (x.removeFromLeft (half - 3)); x.removeFromLeft (6); runAfterTg.setBounds (x); }
            vulkanTg.setBounds (row (bs (24.0f)));
        }
        else if (i == 1)
        {
            auto pathRow = [&] (juce::Label& l, juce::TextButton& b) { auto x = row (bs (26.0f)); b.setBounds (x.removeFromRight (34)); x.removeFromRight (4); l.setBounds (x); };
            pathRow (srcPath, srcBtn); pathRow (jucePath, juceBtn); pathRow (outPath, outBtn);
        }
        else if (i == 2)
        {
            toolArea = r.removeFromTop (bs (56.0f));
            auto b = row (bs (26.0f)); detectBtn.setBounds (b.removeFromRight (b.getWidth() / 3)); b.removeFromRight (6); freeBtn.setBounds (b);
        }
        else
        {
            updateBothBtn.setBounds (row());
            exportBtn.setBounds (row());
            { auto x = row(); runBtn.setBounds (x.removeFromLeft (x.getWidth() / 2 - 3)); x.removeFromLeft (6); stopBtn.setBounds (x); }
            { auto x = row(); slnBtn.setBounds (x.removeFromLeft (x.getWidth() / 2 - 3)); x.removeFromLeft (6); openSlnBtn.setBounds (x); }
        }
        r.removeFromTop (4);
    }
}

void BuildPanel::resized()
{
    auto r = getLocalBounds().reduced (14);
    const int minW = bs (300.0f);
    formWidth = juce::jlimit (minW, juce::jmax (minW, r.getWidth() - 420), formWidth);
    formArea = r.removeFromLeft (formWidth);
    layoutForm (formArea);
    formSplit.setBounds (formArea.getRight() + 8, formArea.getY(), 6, formArea.getHeight());
    r.removeFromLeft (22);
    statusArea = {};
    {
        const int perRow = juce::jmax (1, juce::jmin (6, (r.getWidth() - 28 + 8) / (bs (110.0f) + 8)));
        const int cardRows = (6 + perRow - 1) / perRow;
        monitorArea = r.removeFromTop (bs (76.0f) + cardRows * (bs (44.0f) + 8));
    }
    r.removeFromTop (10);
    // terminal (collapsed by default) docks at the bottom of the right column
    log.setVisible (terminalOpen && ! showRunLog);
    runLog.setVisible (terminalOpen && showRunLog);
    buildLogBtn.setVisible (terminalOpen); runLogBtn.setVisible (terminalOpen); copyLogBtn.setVisible (terminalOpen);
    terminalHeader = {};
    if (terminalOpen)
    {
        auto term = r.removeFromBottom (juce::jmax (bs (120.0f), r.getHeight() * 2 / 5));
        r.removeFromBottom (8);
        auto hdr = term.removeFromTop (bs (26.0f));
        termBtn.setButtonText ("Hide"); termBtn.setTooltip ("Hide the terminal");
        termBtn.setBounds (hdr.removeFromRight (bs (60.0f)).reduced (0, 1)); hdr.removeFromRight (6);
        copyLogBtn.setBounds (hdr.removeFromRight (bs (84.0f)).reduced (0, 1));
        hdr.removeFromRight (6);
        runLogBtn.setBounds (hdr.removeFromRight (bs (96.0f)).reduced (0, 1));
        buildLogBtn.setBounds (hdr.removeFromRight (bs (84.0f)).reduced (0, 1));
        terminalHeader = hdr;
        term.removeFromTop (4);
        log.setBounds (term); runLog.setBounds (term);
    }
    tabs.setBounds (r);
    // tab row: Product UI | Problems | Source, then Output Folder and the Terminal icon; Edit layout at the right end
    {
        auto& bar = tabs.getTabbedButtonBar();
        const int bh = 24;
        int x = r.getX() + 300, cy = r.getY() + 15;
        if (auto* last = bar.getTabButton (bar.getNumTabs() - 1))
        {
            const auto lb = getLocalArea (last, last->getLocalBounds());
            x = lb.getRight() + 10; cy = lb.getCentreY();
        }
        // Product UI | Problems | Source, then Edit layout and Output Folder (the >_ terminal button is removed:
        // the terminal opens by itself on a failed build and with Run standalone)
        const int ow = bs (104.0f), ew = bs (96.0f);
        editLayoutBtn.setBounds (x, cy - bh / 2, ew, bh);
        openBtn.setBounds (editLayoutBtn.getRight() + 6, cy - bh / 2, ow, bh);
    }
    termBtn.setVisible (terminalOpen);                 // shown only inside the open terminal, as its Hide button
    for (auto* c : { (juce::Component*) &openBtn, (juce::Component*) &editLayoutBtn }) { c->setVisible (true); c->toFront (false); }
    nameEd.setTextToShowWhenEmpty ("Plugin name", col::textDim);
    companyEd.setTextToShowWhenEmpty ("Company", col::textDim);
    codeEd.setTextToShowWhenEmpty ("Code", col::textDim);
    versionEd.setTextToShowWhenEmpty ("1.0.0", col::textDim);
}

} // namespace sgui
