// =============================================================================
//  Spectra Grid - VST3 hosting
// =============================================================================
#include "HostedPlugin.h"
#include "ClapHost.h"
#include "../Core/SGFaultGuard.h"

namespace sghost
{
#define SG_IN(p, ch)  in[(p) * 2 + (ch)]
#define SG_OUT(p, ch) out[(p) * 2 + (ch)]
static constexpr float kUnplugged = -1000.0f;

//==============================================================================
PluginHost& PluginHost::get()
{
    static PluginHost* h = new PluginHost();   // intentionally leaked: plugin modules must outlive every instance
    return *h;
}

PluginHost::PluginHost() : juce::Thread ("SpectraGrid plugin scanner")
{
    addAllFormats (formats);                       // VST3 / AU + native CLAP
    if (auto xml = juce::parseXML (listFile())) known.recreateFromXml (*xml);
}

PluginHost::~PluginHost() { stopThread (4000); }

juce::File PluginHost::listFile() const
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("plugins.xml");
}

void PluginHost::save()
{
    listFile().getParentDirectory().createDirectory();
    if (auto xml = known.createXml()) xml->writeTo (listFile());
}

bool PluginHost::isPluginFile (const juce::String& path)
{
    const juce::File f (path);
    return f.hasFileExtension ("vst3") || f.hasFileExtension ("component") || f.hasFileExtension ("clap");
}

std::unique_ptr<juce::AudioPluginInstance> PluginHost::create (const juce::PluginDescription& d, double sr, int block, juce::String& error)
{
    return formats.createPluginInstance (d, sr > 0 ? sr : 48000.0, block, error);
}

bool PluginHost::describeFile (const juce::File& f, juce::OwnedArray<juce::PluginDescription>& out)
{
    for (auto* fmt : formats.getFormats())
        if (fmt->fileMightContainThisPluginType (f.getFullPathName()))
            fmt->findAllTypesForFile (out, f.getFullPathName());
    for (auto* d : out) known.addType (*d);
    if (! out.isEmpty()) { save(); ++listVersion; }
    return ! out.isEmpty();
}

const juce::PluginDescription* PluginHost::findByIdentifier (const juce::String& id) const
{
    static juce::PluginDescription found;
    for (auto& d : known.getTypes())
        if (d.createIdentifierString() == id || d.fileOrIdentifier == id) { found = d; return &found; }
    return nullptr;
}

void PluginHost::ensureAutomaticScan()
{
    // Called on the message thread. Never fall back to unsafe scanning automatically.
    if (automaticScanStarted || isThreadRunning() || !scannerExecutable().existsAsFile()) return;
    automaticScanStarted = true;
    startScan();
}

void PluginHost::startScan (juce::FileSearchPath paths, bool allowInProcess)
{
    if (isThreadRunning()) return;
    scanPaths = paths;
    inProcessAllowed = allowInProcess;
    startThread();
}

void PluginHost::scanFromUI (std::function<void (const juce::String&)> statusFn)
{
    if (isThreadRunning()) { if (statusFn) statusFn ("A plugin scan is already running..."); return; }
    if (scannerExecutable().existsAsFile())
    {
        startScan();
        if (statusFn) statusFn ("Scanning plugin folders safely in a helper process...");
        return;
    }
    // AlertWindow::showOkCancelBox with a callback has the same signature in JUCE 7, 8 and 9
    // (MessageBoxOptions::withButton changed between versions: (text) vs (text, resultCode)).
    // Button 1 returns 1, button 2 returns 0.
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Safe plugin scanning",
        "Open Grid scans plugins in a separate helper process (the Open Grid standalone app), so a plugin that "
        "crashes while being scanned can't take your DAW down.\n\n"
        "The helper hasn't been found yet: start the Open Grid standalone app once, then scan again.\n\n"
        "Scanning inside this process instead is risky: one bad plugin can crash the host (it is skipped next time).",
        "Scan anyway (risky)", "Cancel", nullptr,
        juce::ModalCallbackFunction::create ([this, statusFn] (int r)
        {
            if (r == 1) { startScan ({}, true); if (statusFn) statusFn ("Scanning plugin folders inside this process..."); }
        }));
}

static juce::File scannerRecordFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("scanner_path.txt");
}

void PluginHost::recordScannerExecutable (const juce::File& exe)
{
    if (! exe.existsAsFile()) return;
    auto f = scannerRecordFile();
    f.getParentDirectory().createDirectory();
    if (f.loadFileAsString().trim() != exe.getFullPathName()) f.replaceWithText (exe.getFullPathName());
}

juce::File PluginHost::scannerExecutable() const
{
    if (scannerOverride != juce::File()) return scannerOverride;
    const juce::File rec (scannerRecordFile().loadFileAsString().trim());
    if (rec.existsAsFile()) return rec;
   #if JUCE_MAC
    for (auto p : { "/Applications/Open Grid.app/Contents/MacOS/Open Grid", "/Applications/Spectra Grid.app/Contents/MacOS/Spectra Grid", "/Applications/Spectra_grid.app/Contents/MacOS/Spectra_grid" })
        if (juce::File (p).existsAsFile()) return juce::File (p);
   #endif
    return {};
}

// helper process: --sg-scan <format> <plugin file> <out.xml>
int PluginHost::runScannerChild (const juce::StringArray& argsIn)
{
    juce::StringArray args (argsIn);
    args.removeEmptyStrings();
    const int i = args.indexOf ("--sg-scan");
    if (i < 0 || i + 3 >= args.size()) return 3;
    const auto fmtName = args[i + 1].unquoted(), file = args[i + 2].unquoted();
    const juce::File out (args[i + 3].unquoted());
    juce::AudioPluginFormatManager fm;
    addAllFormats (fm);                            // the helper scans CLAP files too
    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* fmt : fm.getFormats())
        if (fmt->getName() == fmtName) fmt->findAllTypesForFile (found, file);
    juce::XmlElement root ("SGSCAN");
    for (auto* d : found) if (auto x = d->createXml()) root.addChildElement (x.release());
    if (! root.writeTo (out)) return 4;
    return found.isEmpty() ? 2 : 0;
}

bool PluginHost::scanInChild (const juce::File& exe, juce::AudioPluginFormat& fmt, const juce::String& file,
                              juce::OwnedArray<juce::PluginDescription>& out, juce::String& why)
{
    auto xmlFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("sg_scan", ".xml", false);
    juce::ChildProcess cp;
    if (! cp.start (juce::StringArray { exe.getFullPathName(), "--sg-scan", fmt.getName(), file, xmlFile.getFullPathName() }, 0))
    { why = "the scanner helper could not be started"; return false; }
    const auto t0 = juce::Time::getMillisecondCounter();
    while (cp.isRunning())
    {
        if (threadShouldExit()) { cp.kill(); xmlFile.deleteFile(); why = "cancelled"; return false; }
        if (juce::Time::getMillisecondCounter() - t0 > (juce::uint32) scanTimeoutMs) { cp.kill(); xmlFile.deleteFile(); why = "timed out"; return false; }
        cp.waitForProcessToFinish (50);
    }
    const auto code = cp.getExitCode();
    if (auto xml = juce::parseXML (xmlFile))
        for (auto* e : xml->getChildIterator())
        {
            auto d = std::make_unique<juce::PluginDescription>();
            if (d->loadFromXml (*e)) out.add (d.release());
        }
    xmlFile.deleteFile();
    if (! out.isEmpty()) return true;
    why = code == 2 ? "no plugin inside" : code == 0 || code > 128 ? "crashed while being scanned" : "failed to load (code " + juce::String ((int) code) + ")";
    return false;
}

bool PluginHost::scanInProcess (juce::AudioPluginFormat& fmt, const juce::String& file, juce::OwnedArray<juce::PluginDescription>& out)
{
    // many plugins must be created on the message thread; a "dead man's pedal" file names the plugin being scanned,
    // so if it takes the process down it is skipped next time
    auto pedal = listFile().getSiblingFile ("scan_crash.txt");
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText (file);
    struct Ctx { juce::AudioPluginFormat* f; juce::String file; juce::OwnedArray<juce::PluginDescription>* out; };
    Ctx c { &fmt, file, &out };
    juce::MessageManager::getInstance()->callFunctionOnMessageThread ([] (void* p) -> void*
    {
        auto* cx = static_cast<Ctx*> (p);
        cx->f->findAllTypesForFile (*cx->out, cx->file);
        return nullptr;
    }, &c);
    pedal.deleteFile();
    return ! out.isEmpty();
}

void PluginHost::run()
{
    { const juce::ScopedLock sl (statusLock); failed.clear(); }
    const auto exe = scannerExecutable();
    const bool safe = exe.existsAsFile();
    if (! safe && ! inProcessAllowed)
    {
        const juce::ScopedLock sl (statusLock);
        status = "Plugin scan needs the Open Grid standalone app (start it once) - nothing scanned";
        return;
    }
    // a plugin that crashed an in-process scan last time stays out
    {
        auto pedal = listFile().getSiblingFile ("scan_crash.txt");
        const auto crashed = pedal.loadFileAsString().trim();
        if (crashed.isNotEmpty()) { known.addToBlacklist (crashed); pedal.deleteFile(); }
    }
    int added = 0;
    for (auto* fmt : formats.getFormats())
    {
        auto paths = scanPaths.getNumPaths() > 0 ? scanPaths : fmt->getDefaultLocationsToSearch();
        // list the files only (nothing is loaded), then skip what is known and unchanged or blacklisted
        juce::StringArray files = fmt->searchPathsForPlugins (paths, true, false);
        const auto black = known.getBlacklistedFiles();
        juce::StringArray todo;
        for (auto& f : files)
            if (! black.contains (f) && ! known.isListingUpToDate (f, *fmt)) todo.add (f);
        for (int i = 0; i < todo.size(); ++i)
        {
            if (threadShouldExit()) return;
            const auto& f = todo[i];
            const auto shortName = juce::File (f).getFileNameWithoutExtension();
            { const juce::ScopedLock sl (statusLock); status = "Scanning " + fmt->getName() + " " + juce::String (i + 1) + "/" + juce::String (todo.size()) + ": " + shortName
                                                              + (safe ? "" : "  (in-process)"); }
            juce::OwnedArray<juce::PluginDescription> found;
            juce::String why;
            const bool ok = safe ? scanInChild (exe, *fmt, f, found, why) : scanInProcess (*fmt, f, found);
            if (ok) { for (auto* d : found) known.addType (*d); added += found.size(); }
            else if (why != "cancelled")
            {
                known.addToBlacklist (f);
                const juce::ScopedLock sl (statusLock);
                failed.add (shortName + (why.isNotEmpty() ? " (" + why + ")" : juce::String()));
            }
            ++listVersion;
        }
    }
    {
        const juce::ScopedLock sl (statusLock);
        status = "Scan complete: " + juce::String (known.getNumTypes()) + " plugins (" + juce::String (added) + " new)"
                 + (failed.isEmpty() ? juce::String() : ", " + juce::String (failed.size()) + " skipped because they failed: " + failed.joinIntoString (", ").substring (0, 300));
    }
    juce::MessageManager::callAsync ([this] { save(); ++listVersion; });
}

//==============================================================================
class PluginWindow : public juce::DocumentWindow, private juce::MenuBarModel, private juce::Timer
{
public:
    PluginWindow (const juce::String& title, juce::AudioProcessorEditor* ed, std::function<void()> onClose, juce::AudioPluginInstance* inst = nullptr)
        : juce::DocumentWindow (title, juce::Colour (0xff11141b), juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton | juce::DocumentWindow::maximiseButton),
          closeFn (std::move (onClose)), plugin (inst)
    {
        setUsingNativeTitleBar (true);
        // the plugin's presets (CLAP preset discovery, VST3 programs) as a menu above the plugin
        if (plugin != nullptr && plugin->getNumPrograms() > 1) setMenuBar (this, 22);
        setContentOwned (ed, true);
        resizeEnabled = ed->isResizable();
        setResizable (resizeEnabled, false);
        centreWithSize (juce::jmax (200, ed->getWidth()), juce::jmax (80, ed->getHeight()));
        setAlwaysOnTop (true);
        setVisible (true);
        startTimerHz (10); // CLAP may discover resize support after native attachment.
    }
    void requestExpanded() { expandPending = true; timerCallback(); }
    ~PluginWindow() override { stopTimer(); setMenuBar (nullptr); }
    void closeButtonPressed() override
    {
        juce::Component::SafePointer<PluginWindow> safe (this);
        juce::MessageManager::callAsync ([safe] { if (safe && safe->closeFn) { auto fn = safe->closeFn; fn(); } });
    }
private:
    void timerCallback() override
    {
        auto* ed = dynamic_cast<juce::AudioProcessorEditor*> (getContentComponent());
        if (ed == nullptr) return;
        const bool canResize = ed->isResizable();
        if (canResize != resizeEnabled) { resizeEnabled = canResize; setResizable (canResize, false); }
        if (expandPending && canResize) { expandPending = false; setFullScreen (true); }
    }
    bool expandPending = false, resizeEnabled = false;
    juce::StringArray getMenuBarNames() override { return { "Presets" }; }
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override
    {
        juce::PopupMenu m;
        if (plugin == nullptr) return m;
        const int n = juce::jmin (plugin->getNumPrograms(), 4000), cur = plugin->getCurrentProgram();
        // big lists are split into sub-menus of 100
        for (int start = 0; start < n; start += 100)
        {
            juce::PopupMenu sub;
            for (int i = start; i < juce::jmin (n, start + 100); ++i) sub.addItem (i + 1, plugin->getProgramName (i).isNotEmpty() ? plugin->getProgramName (i) : "Preset " + juce::String (i + 1), true, i == cur);
            if (n <= 100) return sub;
            m.addSubMenu (juce::String (start + 1) + " - " + juce::String (juce::jmin (n, start + 100)), sub);
        }
        return m;
    }
    void menuItemSelected (int id, int) override { if (plugin != nullptr && id > 0) plugin->setCurrentProgram (id - 1); }
    std::function<void()> closeFn;
    juce::AudioPluginInstance* plugin = nullptr;
};

//==============================================================================
HostedPluginNode::HostedPluginNode (const sg::NodeSpec& s) : sg::Node (s) {}

HostedPluginNode::~HostedPluginNode() { closeEditorWindow(); }

void HostedPluginNode::prepare (float sampleRate)
{
    sg::Node::prepare (sampleRate);
    const bool rateChanged = std::abs (preparedRate - (double) sampleRate) > 0.5;
    preparedRate = sampleRate;
    juce::String err;
    if (pendingLoad)
    {
        pendingLoad = false;
        // security (v72): a patch only NAMES a plugin; it is loaded only if that plugin is in the user's own scanned /
        // installed plugin list. A patch can no longer make Open Grid load an arbitrary library from a path it chose.
        const auto* known = PluginHost::get().findByIdentifier (desc.createIdentifierString());
        if (known == nullptr) known = PluginHost::get().findByIdentifier (desc.fileOrIdentifier);
        if (known == nullptr) { hasPlugin = false; lastError = "plugin not installed / not scanned: " + desc.name; }
        else if (! loadPlugin (*known, err, &pendingState)) { hasPlugin = false; lastError = err.isEmpty() ? "plugin not found" : err; }
        pendingState.reset();
    }
    else if (hasPlugin && rateChanged && uiHolder && uiHolder->inst)
    {
        juce::MemoryBlock state;
        uiHolder->inst->getStateInformation (state);
        loadPlugin (desc, err, &state);
    }
}

bool HostedPluginNode::loadPlugin (const juce::PluginDescription& d, juce::String& error, const juce::MemoryBlock* state)
{
    auto inst = PluginHost::get().create (d, preparedRate > 0 ? preparedRate : 48000.0, sg::kMaxBlock, error);
    if (inst == nullptr) return false;
    if (state != nullptr && state->getSize() > 0) inst->setStateInformation (state->getData(), (int) state->getSize());
    return setInstance (std::move (inst), d);
}

bool HostedPluginNode::setInstance (std::unique_ptr<juce::AudioPluginInstance> inst, const juce::PluginDescription& d)
{
    if (inst == nullptr) return false;
    closeEditorWindow();
    auto h = std::make_unique<Holder>();
    inst->enableAllBuses();
    const double rate = preparedRate > 0 ? preparedRate : 48000.0;
    h->numIn = inst->getTotalNumInputChannels();
    h->numOut = inst->getTotalNumOutputChannels();
    h->numCh = juce::jlimit (2, 32, juce::jmax (h->numIn, h->numOut, 2));
    inst->setRateAndBufferSizeDetails (rate, sg::kMaxBlock);
    inst->prepareToPlay (rate, sg::kMaxBlock);
    h->acceptsMidi = inst->acceptsMidi();
    h->producesMidi = inst->producesMidi();
    inst->setPlayHead (&h->head);
    h->buf.setSize (h->numCh, sg::kMaxBlock);
    h->buf.clear();
    h->midi.ensureSize (8192);
    h->inst = std::move (inst);
    uiHolder = h.get();
    desc = d;
    hasPlugin = true;
    lastError.clear();
    for (auto& m : lastMap) m = -1.0f;
    pluginFault.store (0);
    pub.publish (std::move (h));
    return true;
}

juce::StringArray HostedPluginNode::parameterNames() const
{
    juce::StringArray names;
    if (auto* i = instance())
        for (auto* p : i->getParameters()) names.add (p->getName (64));
    return names;
}

juce::String HostedPluginNode::mapName (int slot) const
{
    const int idx = pi (pMap1 + slot);
    const auto names = parameterNames();
    return idx >= 0 && idx < names.size() ? names[idx] : juce::String ("not mapped");
}

void HostedPluginNode::openEditorWindow (bool expanded)
{
    auto* i = instance();
    if (i == nullptr) return;
    if (window != nullptr) { if (expanded) static_cast<PluginWindow*> (window.get())->requestExpanded(); window->toFront (true); return; }
    juce::AudioProcessorEditor* ed = i->hasEditor() ? i->createEditorAndMakeActive() : nullptr;
    if (ed == nullptr) ed = new juce::GenericAudioProcessorEditor (*i);
    window = std::make_unique<PluginWindow> (desc.name + "  -  Open Grid", ed, [this] { closeEditorWindow(); }, i);
    if (expanded) static_cast<PluginWindow*> (window.get())->requestExpanded();
}

void HostedPluginNode::closeEditorWindow()
{
    if (window == nullptr) return;
    if (auto* i = instance()) if (auto* ed = i->getActiveEditor()) i->editorBeingDeleted (ed);
    window.reset();
}

void HostedPluginNode::process (const sg::Ctx& c, const float* const* in, float* const* out)
{
    const int n = c.n;
    Holder* h = holder;
    if (h != nullptr && h->fault.load() != 0)
    {
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::clear (SG_OUT (0, ch), n);
        return;
    }
    if (h == nullptr || h->inst == nullptr || pi (pBypass) == 1)
    {
        for (int ch = 0; ch < 2; ++ch) std::memcpy (SG_OUT (0, ch), SG_IN (0, ch), sizeof (float) * (size_t) n);
        return;
    }
    auto& buf = h->buf;
    for (int ch = 0; ch < h->numCh; ++ch) juce::FloatVectorOperations::clear (buf.getWritePointer (ch), n);
    if (h->numIn > 0)
    {
        juce::FloatVectorOperations::copy (buf.getWritePointer (0), SG_IN (0, 0), n);
        if (h->numCh > 1) juce::FloatVectorOperations::copy (buf.getWritePointer (1), SG_IN (0, 1), n);
    }
    // MIDI: host / module-generated / gate+pitch ports
    h->midi.clear();
    if (h->acceptsMidi)
    {
        const int src = pi (pMidi);
        auto add = [&] (const sg::MidiEv& e, int pos)
        {
            const int type = e.status & 0xf0;
            const int size = (type == 0xC0 || type == 0xD0) ? 2 : 3;
            const juce::uint8 bytes[3] = { e.status, e.d1, e.d2 };
            h->midi.addEvent (bytes, size, juce::jlimit (0, n - 1, pos));
        };
        if ((src == 0 || src == 1) && c.gi->hostEv)
            for (int k = 0; k < c.gi->numHostEv; ++k) add (c.gi->hostEv[k], c.gi->hostEv[k].pos - c.gi->blockOffset);
        if ((src == 0 || src == 2) && c.gi->genEv)
            for (int k = 0; k < c.gi->numGenEv; ++k)
                if ((c.gi->genEv[k].flags & 8) == 0) add (c.gi->genEv[k], 0);     // never our own (any plugin's) output: no loops
        for (int i = 0; i < n; ++i)
        {
            const float g = SG_IN (6, 0)[i];
            if (g > 0.0f && prevGate <= 0.0f)
            {
                if (curNote >= 0) add ({ 0, 0x80, (juce::uint8) curNote, 0 }, i);
                curNote = juce::jlimit (0, 127, (int) std::lround (SG_IN (5, 0)[i]));
                add ({ 0, 0x90, (juce::uint8) curNote, (juce::uint8) juce::jlimit (1, 127, (int) std::lround (SG_IN (7, 0)[i] * 127.0f)) }, i);
            }
            else if (g <= 0.0f && prevGate > 0.0f && curNote >= 0) { add ({ 0, 0x80, (juce::uint8) curNote, 0 }, i); curNote = -1; }
            prevGate = g;
        }
    }
    {   // transport for the plugin (VST3 and CLAP read it from the play head)
        auto& pos = h->head.pos;
        const double transportRate = c.sr > 0 ? (double) c.sr : 48000.0;
        pos.setBpm (c.gi->bpm);
        pos.setPpqPosition (c.gi->ppq);
        pos.setTimeInSamples (c.gi->sampleCounter);
        pos.setTimeInSeconds ((double) c.gi->sampleCounter / transportRate);
        pos.setIsPlaying (c.gi->playing);
        pos.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
        pos.setPpqPositionOfLastBarStart (std::floor (c.gi->ppq / 4.0) * 4.0);
        pos.setBarCount ((juce::int64) std::floor (c.gi->ppq / 4.0));
    }
    auto call = [&] {
    // parameter modulation from the grid
    const auto& pluginParams = h->inst->getParameters();
    for (int slot = 0; slot < 4; ++slot)
    {
        const int idx = pi (pMap1 + slot);
        if (idx < 0 || idx >= pluginParams.size()) continue;
        const float raw = SG_IN (1 + slot, 0)[n - 1];
        if (raw < kUnplugged * 0.5f) continue;                  // input not patched: leave the plugin knob alone
        const float v = sg::clampf (raw, 0.0f, 1.0f);
        if (std::abs (v - lastMap[slot]) > 1.0e-4f) { pluginParams[idx]->setValue (v); lastMap[slot] = v; }
    }
    juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), h->numCh, n);
    // a crashing plugin is switched off instead of taking the host down
    h->inst->processBlock (view, h->midi);
    };
    if (const int fr = sg::faultguard::run (call, nullptr, 0))
    {
        h->fault.store (fr);
        pluginFault.store (fr);
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::clear (SG_OUT (0, ch), n);
        return;
    }

    // MIDI the plugin produced: into the grid (sequencer-style events, flag 8 = from a hosted plugin)
    if (h->producesMidi && numParams() > pMidiOut && pi (pMidiOut) == 1 && c.gi->midiOut != nullptr)
        for (const auto m : h->midi)
        {
            const auto* d = m.data;
            if (m.numBytes < 1 || m.numBytes > 3) continue;
            c.gi->midiOut->push ({ c.gi->blockOffset + juce::jlimit (0, n - 1, m.samplePosition), d[0], m.numBytes > 1 ? d[1] : (juce::uint8) 0,
                                   m.numBytes > 2 ? d[2] : (juce::uint8) 0, (juce::uint8) (1 | 2 | 8) });
        }
    const float mix = p (pMix), g = sg::dbToGain (p (pOutput));
    const float* l = buf.getReadPointer (0);
    const float* r = buf.getReadPointer (h->numOut > 1 ? 1 : 0);
    for (int i = 0; i < n; ++i)
    {
        SG_OUT (0, 0)[i] = (SG_IN (0, 0)[i] * (1.0f - mix) + l[i] * mix) * g;
        SG_OUT (0, 1)[i] = (SG_IN (0, 1)[i] * (1.0f - mix) + r[i] * mix) * g;
    }
}

void HostedPluginNode::saveExtra (sg::ExtraData& d) const
{
    if (! hasPlugin && ! pendingLoad) return;
    if (auto xml = desc.createXml()) d.strings["pluginDesc"] = xml->toString().toStdString();
    if (pendingLoad && pendingState.getSize() > 0) d.strings["pluginState"] = pendingState.toBase64Encoding().toStdString();
    else if (auto* i = instance())
    {
        juce::MemoryBlock mb;
        i->getStateInformation (mb);
        d.strings["pluginState"] = mb.toBase64Encoding().toStdString();
    }
}

void HostedPluginNode::loadExtra (const sg::ExtraData& d)
{
    auto di = d.strings.find ("pluginDesc");
    if (di == d.strings.end()) return;
    juce::PluginDescription pd;
    if (auto xml = juce::parseXML (juce::String (di->second))) pd.loadFromXml (*xml);
    pendingState.reset();
    auto si = d.strings.find ("pluginState");
    if (si != d.strings.end()) pendingState.fromBase64Encoding (juce::String (si->second));
    desc = pd;
    pendingLoad = true;          // instantiated in prepare() once the real sample rate is known
}

void HostedPluginNode::registerModule()
{
    static bool done = false;
    if (done) return;
    done = true;
    sg::NodeSpec s;
    s.id = "vst_plugin"; s.name = "Plugin (VST3 / CLAP)"; s.cat = sg::Category::Plugin;
    s.help = "Plugin host for VST3 and CLAP: drop a .vst3 or .clap on the grid or pick one from the Plugins list. Audio in/out, MIDI from the host, "
             "sequencers or the Gate/Pitch inputs, 4 modulation inputs mappable to any plugin parameter, dry/wet, bypass. Double-click to open the plugin window.";
    s.params = { sg::prm ("Mix", 0, 1, 1), sg::prm ("Output", -24, 12, 0, "dB"), sg::choice ("Bypass", { "Off", "On" }),
                 sg::choice ("MIDI In", { "Host + Sequencer", "Host only", "Sequencer only", "None" }),
                 sg::prmInt ("Map 1", -1, 4095, -1), sg::prmInt ("Map 2", -1, 4095, -1), sg::prmInt ("Map 3", -1, 4095, -1), sg::prmInt ("Map 4", -1, 4095, -1),
                 sg::choice ("MIDI Out", { "Off", "To grid" }) };              // appended: old patches keep their indices
    s.ins = { sg::pin ("In", sg::SigType::Audio), sg::pin ("Mod 1", sg::SigType::Mod, -1, sg::InMode::Add, sg::DefSrc::Constant, kUnplugged), sg::pin ("Mod 2", sg::SigType::Mod, -1, sg::InMode::Add, sg::DefSrc::Constant, kUnplugged), sg::pin ("Mod 3", sg::SigType::Mod, -1, sg::InMode::Add, sg::DefSrc::Constant, kUnplugged),
              sg::pin ("Mod 4", sg::SigType::Mod, -1, sg::InMode::Add, sg::DefSrc::Constant, kUnplugged), sg::pin ("Pitch", sg::SigType::Pitch, -1, sg::InMode::Add, sg::DefSrc::Constant, 60.0f),
              sg::pin ("Gate", sg::SigType::Gate), sg::pin ("Velocity", sg::SigType::Mod, -1, sg::InMode::Add, sg::DefSrc::Constant, 0.8f) };
    s.outs = { sg::pout ("Out", sg::SigType::Audio) };
    s.forceGlobal = true; s.midiNode = true; s.editor = "plugin";
    sg::Registry::get().add (s, [] (const sg::NodeSpec& sp) { return std::unique_ptr<sg::Node> (new HostedPluginNode (sp)); });
}

} // namespace sghost

// v29.8: the CLAP host is compiled here (see ClapHost.cpp)
#define OG_CLAPHOST_FROM_HOSTEDPLUGIN 1
#include "ClapHost.cpp"
