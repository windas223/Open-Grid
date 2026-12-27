#pragma once
#include <chrono>
#include <deque>

#include "Theme.h"
#include "NativeCode.h"
#include "../Core/SGDiscoveryRepair.h"
#include "../Core/SGMutatorFamilies.h"
#include "CodeLibrary.h"
#include "PanelDesigner.h"
#include "PresetBrowser.h"
#include "UserLibraryList.h"
#include "DspLabArchive.h"
#include "../Core/SGCppNode.h"
#include "../Core/SGNativeDiscoveryV10.h"
#include "../Core/SGDspProduct.h"
#include "../Core/SGLabNeural.h"
#include "../Core/SGDspNeuralDiscovery.h"
#include "../Core/SGVulkanNeural.h"
#include "../Core/SGDspNeuroEvolution.h"
#include "../Core/SGDspDistillation.h"
#include "../Core/SGDspGraphEvolution.h"
#include "../Core/SGOscillatorDiscovery.h"
#include "../Core/SGOscillatorDocs.h"
#include "../Core/SGOscillatorModules.h"
#include "../Core/SGVulkanTypedGraph.h"
#include "../Plugin/PatchIO.h"
#include "../Plugin/PluginProcessor.h"
#include <optional>
#include <type_traits>

namespace sgui
{
class DspLab final : public juce::Component, private juce::Timer
{
public:
    // Display names are independent of immutable research IDs and checkpoint paths.
    static juce::String readableName (juce::String name)
    {
        name = name.trim();
        const auto tail = name.fromLastOccurrenceOf (" ", false, false);
        if (tail.length() >= 6 && tail.length() <= 16 && tail.containsOnly ("0123456789abcdefABCDEF"))
            name = name.upToLastOccurrenceOf (" ", false, false).trim();
        return name.isNotEmpty() ? name : juce::String ("DSP Discovery");
    }
    static juce::String discoveryName (const juce::File& file)
    {
        if (file.getSize() <= 128 * 1024 * 1024)
            if (const auto xml = juce::parseXML (file))
                if (xml->hasTagName ("OpenGridDSPLab"))
                    return xml->getStringAttribute ("displayName", readableName (xml->getStringAttribute ("name", "DSP Discovery")));
        return "DSP Discovery";
    }
    static bool renameDiscovery (const juce::File& file, const juce::String& name)
    {
        juce::InterProcessLock lock ("OpenGrid DSP Lab publication");
        if (! lock.enter (0)) return false;
        struct Unlock { juce::InterProcessLock& lock; ~Unlock() { lock.exit(); } } unlock { lock };
        if (name.isEmpty() || name.length() > 120 || file.getSize() > 128 * 1024 * 1024) return false;
        auto xml = juce::parseXML (file);
        if (! xml || ! xml->hasTagName ("OpenGridDSPLab")) return false;
        xml->setAttribute ("displayName", name);
        for (const auto& entry : folder().findChildFiles (juce::File::findFiles, false, "*.sglab"))
            if (entry != file && discoveryName (entry).equalsIgnoreCase (name)) return false;
        return file.replaceWithText (xml->toString());
    }
    explicit DspLab (SpectraGridProcessor& p) : proc (p)
    {
        addAndMakeVisible (patchMutator);
        addAndMakeVisible (mutatorFamily);
        mutatorFamily.addItem ("All categories", 1);
        mutatorFamily.addItem ("Brass", sg::mutator::Brass+1);
        mutatorFamily.addItem ("ARP / SEQ", sg::mutator::ArpSeq+1);
        mutatorFamily.addItem ("Acoustic", sg::mutator::Acoustic+1);
        mutatorFamily.setSelectedId (1, juce::dontSendNotification);
        mutatorFamily.setTooltip ("Choose a dedicated instrument/pattern research family before opening Preset Mutator.");
        patchMutator.setTooltip ("Open the shared DSP-validated Preset Mutator search.");
        patchMutator.onClick = [this] { if(onPatchMutator) onPatchMutator(mutatorFamily.getSelectedId()==1?-1:mutatorFamily.getSelectedId()-1); };
        for (auto* b : { &capture, &load, &importPatch, &bench, &evolve, &stop, &discover, &exportCode, &products, &intelligence, &neuralDiscovery, &research, &gpuCompute })
            addAndMakeVisible (*b);
        for (auto* b : { &start, &resume, &outputSettings, &advanced, &audition }) addAndMakeVisible (*b);
        addAndMakeVisible (experiment);
        addAndMakeVisible (destination);
        experiment.setTitle ("Research experiment");
        experiment.setTooltip ("OSC, Filter and FX Discovery share the existing research engine. Standalone C++ research candidates receive an offline compiler/probe check and bounded syntax repair before publication; host compositions are kept separate.");
        experiment.addItem ("DSP Algorithm", 1);
        experiment.addItem ("Autonomous DSP from Scratch", 5);
        experiment.addItem ("Instrument", 2);
        experiment.addItem ("FX Discovery", 3);
        experiment.addItem ("OSC Discovery", 6);
        experiment.addItem ("Filter Discovery", 7);
        experiment.addItem ("Free Exploration", 4);
        experiment.setSelectedId (1, juce::dontSendNotification);

        experiment.onChange = [this] { refreshControls(); resized(); };
        start.onClick = [this] { launchExperiment(); };
        addAndMakeVisible (backend);
        backend.setTitle ("Research compute backend");
        backend.addItem ("Auto", 4); backend.addItem ("CPU", 1); backend.addItem ("GPU", 2); backend.addItem ("Hybrid", 3);
        backend.setSelectedId (backendId (computeBudget().backend), juce::dontSendNotification);
        {
            const char* tips[] { "Auto: let the lab pick CPU or Vulkan per batch", "CPU only", "GPU: run equation batches on the Vulkan device",
                                 "Hybrid: Vulkan batches with CPU FP64 verification; falls back to CPU without a device" };
            for (int i = 0; i < 4; ++i)
            {
                auto* b = backendSeg[i];
                addChildComponent (*b);
                b->setRadioGroupId (0x5eb4);
                b->setTitle (juce::String ("Compute backend ") + b->getButtonText());
                b->setTooltip (tips[i]);
                b->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 3 ? juce::Button::ConnectedOnRight : 0));
                const int id = i == 0 ? 4 : i;
                b->onClick = [this, id] { selectBackend (id); };
            }
        }
        backend.onChange = [this]
        {
            const auto options = computeBudget();
            juce::XmlElement xml ("OpenGridGPUCompute");
            xml.setAttribute ("backend", int (backendOf (backend.getSelectedId())));
            xml.setAttribute ("memoryMiB", int (options.bytes / (1024 * 1024)));
            xml.setAttribute ("batch", int (options.maxBatch));
            if (folder().createDirectory().failed() || ! computeSettings().replaceWithText (xml.toString()))
                setResult ("Could not save the selected compute backend.");
        };
        addAndMakeVisible (endSession);
        endSession.onClick = [this]
        {
            if (endResearch && ! research.isEnabled())
            {
                endResearch->store (true);
                if (cancel) cancel->store (true);
            }
            else if (research.isEnabled())
                runResearch (0, sg::research::Objective::dynamics, true);
            else if (cancel) cancel->store (true);
        };
        resume.onClick = [this] { if (research.isEnabled()) runResearch (0, sg::research::Objective::dynamics, false); };
        advanced.onClick = [this]
        {
            showAdvanced = ! showAdvanced;
            advanced.setButtonText (showAdvanced ? "Hide advanced" : "Advanced");
            resized();
            refreshReport();
        };
        outputSettings.onClick = [this] { publicationMenu(); };
        audition.onClick = [this] { auditionDiscovery(); };
        refreshDestination();
        addAndMakeVisible (name);
        // Keep the combo as the internal single active checkpoint index only.
        addAndMakeVisible (manageDiscoveries);
        addAndMakeVisible (discoverySource);
        discoverySource.onClick = [this] { discoverySourceMenu(); };
        addAndMakeVisible (manageDiscoveryCode);
        manageDiscoveryCode.onClick = [this]
        {
            juce::Array<juce::File> exports;
            for (const auto& file : codelib::list())
                if (file.getParentDirectory() == moduleDestination()) exports.add (file);
            UserLibraryList::show ("DSP Lab Exported Code", *this, std::move (exports), {});
        };
        manageDiscoveries.onClick = [this]
        {
            reload();
            juce::Component::SafePointer<DspLab> safe (this);
            UserLibraryList::show ("DSP Lab Discoveries", *this, files, [safe](const auto& file)
            {
                if (safe == nullptr) return;
                safe->reload (file);
                safe->checkout();
            }, [safe] { if (safe != nullptr) safe->reload(); }, discoveryName, renameDiscovery);
        };
        addChildComponent (report);
        addAndMakeVisible (diagnostics);
        addAndMakeVisible (details);
        addAndMakeVisible (diagSection);
        diagSection.setTitle ("Diagnostics and details section");
        diagSection.onClick = [this] { showDiagSection = ! showDiagSection; resized(); };
        advanced.setTitle ("Advanced research section");
        start.setButtonText (juce::String::fromUTF8 ("\xe2\x96\xb6  Start Research"));
        resume.setButtonText (juce::String::fromUTF8 ("\xe2\x96\xb6  Resume Research"));
        start.setTooltip ("Start the selected research objective");
        resume.setTooltip ("Resume the unfinished round from its checkpoint");
        stop.setButtonText ("II"); stop.setTitle ("Pause research");
        endSession.setButtonText (juce::String::fromUTF8 ("\xe2\x96\xa0")); endSession.setTitle ("Stop research");
        endSession.setTooltip ("Stop research: end the session and keep the last checkpoint");
        outputSettings.setButtonText ("...");
        outputSettings.setTitle ("Discovery Location");
        outputSettings.setTooltip ("Discovery Location: choose where discoveries and exported code are published");
        destination.setColour (juce::Label::textColourId, col::textDim);
        diagnostics.onClick = [this] { showDiagnostics = ! showDiagnostics; showDetails = false; resized(); };
        details.onClick = [this] { showDetails = ! showDetails; showDiagnostics = false; resized(); };
        name.setTextToShowWhenEmpty ("Checkpoint name (optional)", col::textDim);
        name.setTitle ("Checkpoint name");
        branches.setTextWhenNothingSelected ("Choose a saved checkpoint");
        branches.setTitle ("Discovery browser");
        branches.setTooltip ("Choosing a generated discovery loads it into this instance. Use Undo to restore the previous patch.");
        report.setTitle ("DSP Lab results");
        report.setMultiLine (true);
        report.setReadOnly (true);
        report.setScrollbarsShown (true);
        report.setColour (juce::TextEditor::backgroundColourId, col::bg);
        report.setColour (juce::TextEditor::textColourId, col::text);
        report.setFont (monoFont (13.0f));
        setResult ("Capture the current graph, or select a module on the grid and run DSP Bench.");
        capture.onClick = [this]
        {
            const auto label = name.getText().trim();
            save (proc.patchToString(), label.isEmpty() ? "Checkpoint" : label, activeBranch, true);
        };
        load.onClick = [this] { checkout(); };
        importPatch.onClick = [this] { choosePatch(); };
        bench.onClick = [this] { analyze(); };
        branches.onChange = [this]
        {
            load.setEnabled (branches.getSelectedId() > 0);
            if (load.isEnabled()) checkout (true);
        };
        load.setEnabled (false);
        evolve.onClick = [this] { search(); };
        discover.onClick = [this] { discoveryMenu(); };
        neuralDiscovery.onClick = [this] { neuralDiscoveryMenu(); };
        research.onClick = [this] { researchMenu(); };
        gpuCompute.onClick = [this] { gpuComputeMenu(); };
        gpuCompute.setTooltip ("Offline Vulkan device, equation benchmark and resource limits");
        products.onClick = [this] { productMenu(); };
        intelligence.onClick = [this] { neuralMenu(); };
        exportCode.onClick = [this] { exportDiscovery(); };
        exportCode.setTooltip ("Publish a discovered equation to the My Code browser");
        stop.setEnabled (false);
        stop.onClick = [this] { if (cancel) cancel->store (true); stop.setEnabled (false); };
        evolve.setTooltip ("Generate and compare six registry-based audio graphs with DSP Bench");
        stop.setTooltip ("Pause research: stop after the current measurement. Saved candidates stay available.");
    }

    ~DspLab() override { stopTimer(); if (cancel) cancel->store (true); }

    std::function<int()> selectedNode;
    std::function<void()> onCheckout;
    std::function<void(int)> onPatchMutator;
    int minimumDockHeight() const
    {
        const int extras = (showAdvanced ? 4 : 0) + (showDiagSection ? 1 : 0);
        const int reportH = showDiagSection && (showDiagnostics || showDetails) ? 140 : 0;
        return 106 + extras * 6 + juce::roundToInt ((490 + extras * 30 + reportH) * scale());
    }

    void reload (const juce::File& select = {})
    {
        if (! isTimerRunning()) startTimerHz (20);
        const int current = branches.getSelectedItemIndex();
        const juce::File selected = select != juce::File() ? select
            : juce::isPositiveAndBelow (current, files.size()) ? files[current] : juce::File();
        files = folder().findChildFiles (juce::File::findFiles, false, "*.sglab");
        struct Recent
        {
            static int compareElements (const juce::File& a, const juce::File& b)
            {
                const auto x = a.getLastModificationTime(), y = b.getLastModificationTime();
                return x > y ? -1 : x < y ? 1 : a.getFileName().compare (b.getFileName());
            }
        } recent;
        files.sort (recent);
        branches.clear (juce::dontSendNotification);
        for (int i = 0; i < files.size(); ++i)
        {
            auto title = discoveryName (files[i]);
            branches.addItem (title, i + 1);
        }
        branches.setSelectedItemIndex (files.indexOf (selected), juce::dontSendNotification);
        load.setEnabled (branches.getSelectedId() > 0);
        manageDiscoveries.setButtonText ("Browse Discoveries (" + juce::String (files.size()) + ")");
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (col::panel);
        g.setColour (col::outline);
        g.drawVerticalLine (0, 0.0f, static_cast<float> (getHeight()));
        // heading
        if (! headArea.isEmpty())
        {
            auto h = headArea;
            g.setColour (col::text); g.setFont (uiFont (19.0f, true));
            g.drawText ("DSP Lab", h.removeFromTop (h.getHeight() * 3 / 5), juce::Justification::bottomLeft);
            g.setColour (col::textDim); g.setFont (uiFont (12.0f));
            g.drawText ("Autonomous DSP Research", h, juce::Justification::centredLeft);
        }
        g.setColour (col::textDim); g.setFont (uiFont (12.0f));
        if (! objectiveLabel.isEmpty()) g.drawText ("Research objective", objectiveLabel, juce::Justification::bottomLeft);
        if (! backendLabel.isEmpty()) g.drawText ("Compute backend", backendLabel, juce::Justification::bottomLeft);
        if (statusArea.isEmpty()) return;
        // Research Monitor: real worker state, stage text, published-per-generation history and counters
        if (statusArea.isEmpty()) return;
        auto area = statusArea.toFloat();
        g.setColour (col::panel2); g.fillRoundedRectangle (area, 8.0f);
        g.setColour (col::outline); g.drawRoundedRectangle (area.reduced (0.5f), 8.0f, 1.0f);
        area = area.reduced (12.0f, 10.0f);
        const auto st = workerState();
        const auto tint = correcting ? col::warn : failed ? col::error : col::accent;
        {
            auto top = area.removeFromTop (20.0f * scale());
            g.setColour (col::text); g.setFont (uiFont (13.5f, true));
            g.drawFittedText ("Research Monitor", top.removeFromLeft (top.getWidth() * 0.53f).toNearestInt(), juce::Justification::centredLeft, 1);
            g.setColour (tint); g.setFont (uiFont (12.5f, true));
            g.drawFittedText (correcting ? "Self error correction" : st, top.toNearestInt(), juce::Justification::centredRight, 1);
        }
        g.setColour (failed ? col::error : col::text); g.setFont (uiFont (12.0f));
        g.drawFittedText (stage, area.removeFromTop (32.0f * scale()).toNearestInt(), juce::Justification::centredLeft, 2);
        // chart: actual "Published" counter per reported generation (bounded), or the running indicator
        auto counters = area.removeFromBottom (40.0f * scale());
        auto chart = area.withTrimmedBottom (6.0f);
        g.setColour (col::outline);
        for (int i = 1; i < 4; ++i) g.drawHorizontalLine (int (chart.getY() + chart.getHeight() * float (i) / 4.0f), chart.getX(), chart.getRight());
        if (history.size() >= 2)
        {
            float lo = history.front().second, hi = lo;
            for (auto& p : history) { lo = juce::jmin (lo, p.second); hi = juce::jmax (hi, p.second); }
            const float span = juce::jmax (1.0f, hi - lo);
            juce::Path path;
            for (size_t i = 0; i < history.size(); ++i)
            {
                const float x = chart.getX() + chart.getWidth() * float (i) / float (history.size() - 1);
                const float y = chart.getBottom() - 2.0f - (history[i].second - lo) / span * (chart.getHeight() - 4.0f);
                if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
            }
            g.setColour (col::accent); g.strokePath (path, juce::PathStrokeType (1.8f));
            g.setColour (col::textDim); g.setFont (uiFont (10.5f));
            g.drawText ("Published discoveries per generation (" + juce::String (int (lo)) + " - " + juce::String (int (hi)) + ")",
                        chart.reduced (2.0f), juce::Justification::topLeft);
        }
        else
        {
            g.setColour (col::textDim); g.setFont (uiFont (11.0f));
            g.drawText (st == "Running" ? "Waiting for the first generation report" : "Awaiting research data", chart, juce::Justification::centred);
        }
        if (st == "Running" && ! correcting)
        {
            auto track = chart.removeFromBottom (3.0f);
            const float width = track.getWidth() * 0.28f;
            const float x = float (std::fmod (juce::Time::getMillisecondCounterHiRes() / 1600.0, 1.0));
            g.setColour (tint.withAlpha (0.7f)); g.fillRoundedRectangle (track.withX (track.getX() + x * (track.getWidth() - width)).withWidth (width), 1.5f);
        }
        area = counters;
        // counters: live discovery count plus the worker's own Generation / Published / Corrections values
        const auto counter = [this] (const char* key) -> juce::String
        {
            if (! metricsText.contains (key)) return juce::String::fromUTF8 ("\xe2\x80\x94");
            return juce::String (metricsText.fromFirstOccurrenceOf (key, false, false).trim().getIntValue());
        };
        const juce::String values[] { juce::String (files.size()), counter ("Generation"), counter ("Published") };
        const char* names[] { "Discoveries", "Generation", "Published" };
        const bool corrections = metricsText.contains ("Corrections") && counter ("Corrections") != "0";
        const float w = area.getWidth() / (corrections ? 4.0f : 3.0f);
        for (int i = 0; i < (corrections ? 4 : 3); ++i)
        {
            auto cell = area.withX (area.getX() + i * w).withWidth (w - 3.0f).toNearestInt();
            g.setColour (col::textDim); g.setFont (uiFont (11.0f));
            g.drawFittedText (i == 3 ? "Corrections" : names[i], cell.removeFromTop (juce::roundToInt (16 * scale())), juce::Justification::centredLeft, 1);
            g.setColour (i == 3 ? col::warn : col::accent); g.setFont (uiFont (18.0f, true));
            g.drawFittedText (i == 3 ? counter ("Corrections") : values[i], cell, juce::Justification::centredLeft, 1);
        }
    }

    void resized() override
    {
        if (auto* viewport = findParentComponentOfClass<juce::Viewport>())
        {
            const int height = juce::jmax (viewport->getHeight(), minimumDockHeight());
            const int width = viewport->getWidth() - (height > viewport->getHeight() ? viewport->getScrollBarThickness() : 0);
            if (width > 0 && (getWidth() != width || getHeight() != height)) { setSize (width, height); return; }
        }
        const float s = scale();
        const int rh = juce::roundToInt (30.0f * s), lh = juce::roundToInt (18.0f * s);
        auto r = getLocalBounds().reduced (12, 10);
        const auto row = [&] (std::initializer_list<juce::Component*> controls, int h = 0)
        {
            auto area = r.removeFromTop (h > 0 ? h : rh);
            int remaining = int (controls.size());
            for (auto* control : controls) control->setBounds (area.removeFromLeft (area.getWidth() / remaining--).reduced (2, 1));
            r.removeFromTop (6);
        };
        headArea = r.removeFromTop (juce::roundToInt (44.0f * s)).toFloat();
        r.removeFromTop (6);
        objectiveLabel = r.removeFromTop (lh).toFloat();
        row ({ &experiment });
        backendLabel = r.removeFromTop (lh).toFloat();
        // segmented selector; the existing dropdown takes over on narrow docks
        const bool narrow = r.getWidth() < juce::roundToInt (250.0f * s);
        backend.setVisible (narrow);
        for (auto* b : backendSeg) b->setVisible (! narrow);
        if (narrow) row ({ &backend });
        else row ({ backendSeg[0], backendSeg[1], backendSeg[2], backendSeg[3] });
        r.removeFromTop (4);
        // one prominent Start (or Resume after a pause) with compact Pause / Stop
        {
            auto area = r.removeFromTop (juce::roundToInt (34.0f * s));
            const int compactW = juce::jmax (rh + 6, area.getWidth() / 6);
            endSession.setBounds (area.removeFromRight (compactW).reduced (2, 1));
            stop.setBounds (area.removeFromRight (compactW).reduced (2, 1));
            const bool paused = workerState() == "Paused";
            start.setVisible (! paused); resume.setVisible (paused);
            (paused ? resume : start).setBounds (area.reduced (2, 1));
            r.removeFromTop (8);
        }
        const int extraRows = (showAdvanced ? 4 : 0) + (showDiagSection ? 1 : 0);
        const int reportH = showDiagSection && (showDiagnostics || showDetails) ? juce::roundToInt (140 * s) : 0;
        const int reserved = 44 + 4 * rh + 2 * juce::roundToInt (26 * s) + extraRows * (rh + 6);
        statusArea = r.removeFromTop (juce::jmax (0, r.getHeight() - reserved - reportH));
        r.removeFromTop (8);
        row ({ &manageDiscoveries });
        { auto line=r.removeFromTop(rh); mutatorFamily.setBounds(line.removeFromLeft(line.getWidth()*2/5).reduced(2,1)); patchMutator.setBounds(line.reduced(2,1)); r.removeFromTop(6); }
        row ({ &audition, &discoverySource, &load });
        for (auto* component : { &capture, &importPatch, &bench, &evolve, &discover, &exportCode, &products,
                                 &intelligence, &neuralDiscovery, &research, &gpuCompute })
            component->setVisible (showAdvanced);
        name.setVisible (showAdvanced);
        manageDiscoveryCode.setVisible (showAdvanced);
        row ({ &advanced }, juce::roundToInt (26.0f * s));
        if (showAdvanced)
        {
            row ({ &name, &capture, &importPatch });
            row ({ &bench, &discover, &exportCode, &manageDiscoveryCode });
            row ({ &research, &evolve, &products });
            row ({ &intelligence, &gpuCompute, &neuralDiscovery });
        }
        // folder action and current destination stay pinned to the bottom
        auto foot = r.removeFromBottom (rh);
        r.removeFromBottom (6);
        outputSettings.setBounds (foot.removeFromRight (juce::roundToInt (40.0f * s)).reduced (2, 1));
        destination.setBounds (foot);
        row ({ &diagSection }, juce::roundToInt (26.0f * s));
        details.setVisible (showDiagSection); diagnostics.setVisible (showDiagSection);
        if (showDiagSection) row ({ &details, &diagnostics });
        report.setVisible (showDiagSection && (showDiagnostics || showDetails));
        report.setBounds (r);
        advanced.setButtonText (juce::String::fromUTF8 (showAdvanced ? "\xe2\x96\xbe  Advanced Research" : "\xe2\x96\xb8  Advanced Research"));
        diagSection.setButtonText (juce::String::fromUTF8 (showDiagSection ? "\xe2\x96\xbe  Diagnostics & Details" : "\xe2\x96\xb8  Diagnostics & Details"));
        diagnostics.setButtonText (showDiagnostics ? "Hide diagnostics" : "Diagnostics");
        details.setButtonText (showDetails ? "Hide details" : "Details");
        refreshReport();
        refreshControls();
        repaint();
    }

private:
    static juce::File folder()
    {
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
            .getChildFile ("Spectra Grid").getChildFile ("DSP Lab");
    }

    static float scale() noexcept { return juce::jmax (0.5f, textScaleRef()); }

    // actual worker state from the existing controls and the worker's own final text
    juce::String workerState() const
    {
        const bool running = ! start.isEnabled() || ! bench.isEnabled();
        if (running) return cancel != nullptr && cancel->load() ? "Stopping" : "Running";
        if (failed) return "Failed";
        if (lastResult.contains ("Paused.")) return "Paused";
        if (lastResult.contains ("Stopped.")) return "Stopped";
        return history.empty() ? "Idle" : "Completed";
    }

    static int backendId (sg::vulkan::Backend b) { return b == sg::vulkan::Backend::automatic ? 4 : int (b); }
    static sg::vulkan::Backend backendOf (int id) { return id == 4 ? sg::vulkan::Backend::automatic : static_cast<sg::vulkan::Backend> (juce::jlimit (1, 3, id)); }

    void selectBackend (int id)
    {
        backend.setSelectedId (id, juce::dontSendNotification);
        if (backend.onChange) backend.onChange();
        refreshControls();
    }

    void refreshControls()
    {
        const auto st = workerState();
        const bool idle = st != "Running" && st != "Stopping";
        experiment.setEnabled (idle);
        backend.setEnabled (idle);
        // a Vulkan device that was already probed and not found is shown disabled (no probe from the UI)
        const auto& hw = gpuResearch().info();
        const bool gpuMissing = ! hw.status.empty() && hw.device.empty();
        const int sel = backend.getSelectedId();
        for (int i = 0; i < 4; ++i)
        {
            auto* b = backendSeg[i];
            const int id = i == 0 ? 4 : i;
            b->setToggleState (sel == id, juce::dontSendNotification);
            b->setEnabled (idle && ! (id == 2 && gpuMissing));
        }
        backendSeg[2]->setTooltip (gpuMissing ? "GPU (Vulkan) unavailable: " + juce::String (hw.status)
                                              : "GPU: run equation batches on the Vulkan device");
        stop.setEnabled (st == "Running");
    }

    void timerCallback() override
    {
        const auto st = workerState();
        if (st != lastState)                     // state changes re-layout (Start <-> Resume) and refresh enablement
        {
            lastState = st;
            if (st == "Failed" && ! showDiagSection) { showDiagSection = true; showDetails = true; showDiagnostics = false; }
            resized();
        }
        if (st == "Running" && isShowing()) repaint (statusArea);
    }

    void refreshReport()
    {
        report.setText (showDiagnostics ? diagnosticHistory : lastResult, false);
    }

    void setResult (const juce::String& text)
    {
        lastResult = text;
        diagnosticHistory = (diagnosticHistory + "\n\n" + text).getLastCharacters (120000);
        const auto lines = juce::StringArray::fromLines (text);
        stage = lines.isEmpty() ? juce::String() : lines[0];
        failed = text.containsIgnoreCase ("could not") || text.containsIgnoreCase ("unreadable") || text.containsIgnoreCase ("failed");
        correcting = false;
        if (failed && lines.size() > 1) stage = lines[lines.size() - 1];
        if (showDiagnostics || showDetails) refreshReport();
        repaint();
    }

    void researchStage (const juce::String& message, const juce::String& counters, bool repair)
    {
        stage = message; metricsText = counters; correcting = repair; failed = false;
        // bounded history of the worker's real "Published" counter, one point per reported generation
        const int gen = counters.fromFirstOccurrenceOf ("Generation", false, false).trim().getIntValue();
        const float pub = (float) counters.fromFirstOccurrenceOf ("Published", false, false).trim().getIntValue();
        if (history.empty() || history.back().first != gen) history.push_back ({ gen, pub });
        else history.back().second = pub;
        while (history.size() > 240) history.pop_front();
        if (repair) diagnosticHistory = (diagnosticHistory + "\n" + message).getLastCharacters (120000);
        if (showDiagnostics) refreshReport();
        repaint (statusArea);
    }

    struct Checkpoint { juce::File file; juce::String id, error; bool duplicate = false, rejected = false; };

    struct Publication
    {
        juce::File directory;
        int format = 1;
        double similarity = 0.045;
        juce::Array<juce::File> folders;
    };
    static constexpr int maxDiscoveryFolders = 16;
    static juce::File moduleDestination() { return codelib::folder().getChildFile ("DSP Lab"); }
    static juce::File presetDestination()
    { return PresetLibrary::defaultUserDirectory().getChildFile ("DSP Lab"); }
    static juce::File publicationFile() { return folder().getChildFile ("Publication.xml"); }
    static Publication publication()
    {
        Publication p { folder() };
        if (const auto xml = juce::parseXML (publicationFile()))
        {
            const auto directory = xml->getStringAttribute ("directory");
            if (juce::File::isAbsolutePath (directory)) p.directory = juce::File (directory);
            p.format = juce::jlimit (1, 4, xml->getIntAttribute ("format", 1));
            const double tolerance = xml->getDoubleAttribute ("similarity", 0.045);
            if (std::isfinite (tolerance)) p.similarity = juce::jlimit (0.0, 0.15, tolerance);
            for (auto* item = xml->getFirstChildElement(); item && p.folders.size() < maxDiscoveryFolders;
                 item = item->getNextElement())
            {
                const auto path = item->getStringAttribute ("path");
                if (item->hasTagName ("Folder") && juce::File::isAbsolutePath (path))
                    p.folders.addIfNotAlreadyThere (juce::File (path));
            }
            if (p.directory != folder() && p.directory != moduleDestination() && p.directory != presetDestination()
                && p.folders.size() < maxDiscoveryFolders)
                p.folders.addIfNotAlreadyThere (p.directory);
        }
        return p;
    }

    static bool savePublication (const Publication& p)
    {
        juce::XmlElement xml ("OpenGridPublication");
        xml.setAttribute ("directory", p.directory.getFullPathName());
        xml.setAttribute ("format", p.format);
        xml.setAttribute ("similarity", p.similarity);
        for (const auto& directory : p.folders)
            xml.createNewChildElement ("Folder")->setAttribute ("path", directory.getFullPathName());
        return folder().createDirectory().wasOk() && publicationFile().replaceWithText (xml.toString());
    }

    void refreshDestination()
    {
        const auto p = publication();
        const std::array formats { "Checkpoint", "Open Grid patch", "Script source", "C++ source" };
        const auto location = p.directory == folder() ? juce::String ("Research Archive")
            : p.directory == moduleDestination() ? juce::String ("User Module Library")
            : p.directory == presetDestination() ? juce::String ("User Preset Library") : p.directory.getFileName();
        destination.setText (location + " - " + formats[size_t (p.format - 1)],
                             juce::dontSendNotification);
        destination.setTooltip (p.directory.getFullPathName());
        destination.setTitle ("Publication destination " + p.directory.getFullPathName());
    }

    void publicationMenu()
    {
        auto p = publication();
        juce::PopupMenu menu, formats, dedup, custom, remove;
        const std::array labels { "Research checkpoint", "Open Grid patch", "Open Grid Script", "C++ source" };
        for (int i = 0; i < int (labels.size()); ++i)
        {
            const bool compatible = (p.directory != moduleDestination() || i >= 2)
                && (p.directory != presetDestination() || i == 1);
            formats.addItem (10 + i, labels[i], compatible, p.format == i + 1);
        }
        const std::array tolerance { 0.0, 0.025, 0.045, 0.08 };
        const std::array sensitivity { "Exact only", "Tight", "Standard (default)", "Broad" };
        for (int i = 0; i < 4; ++i) dedup.addItem (20 + i, sensitivity[i], true, p.similarity == tolerance[i]);
        menu.addItem (3, "Shared Research Archive", true, p.directory == folder());
        menu.addItem (4, "User Module Library", true, p.directory == moduleDestination());
        menu.addItem (7, "User Preset Library", true, p.directory == presetDestination());
        custom.addItem (1, "Add folder...");
        for (int i = 0; i < p.folders.size(); ++i)
        {
            const auto path = p.folders[i].getFullPathName();
            custom.addItem (100 + i, path, p.folders[i].isDirectory(), p.directory == p.folders[i]);
            remove.addItem (200 + i, path);
        }
        custom.addSubMenu ("Remove from list", remove, ! p.folders.isEmpty());
        menu.addSubMenu ("User-specified locations", custom);
        menu.addItem (2, "Open selected folder", p.directory.isDirectory());
        menu.addSeparator();
        menu.addSubMenu ("Output format", formats);
        menu.addSubMenu ("Reject duplicate candidates", dedup);
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (outputSettings), [safe, p, tolerance] (int id) mutable
        {
            if (safe == nullptr || id == 0) return;
            if (id == 2) { p.directory.revealToUser(); return; }
            if (id == 1)
            {
                safe->chooser = std::make_unique<juce::FileChooser> ("Choose discovery output folder", p.directory);
                safe->chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                    [safe, p] (const auto& fc) mutable
                    {
                        if (safe == nullptr || ! fc.getResult().isDirectory()) return;
                        p.directory = fc.getResult();
                        p.folders.removeFirstMatchingValue (p.directory);
                        if (p.directory != folder() && p.directory != moduleDestination() && p.directory != presetDestination())
                            p.folders.insert (0, p.directory);
                        if (p.folders.size() > maxDiscoveryFolders) p.folders.remove (maxDiscoveryFolders);
                        if (p.directory == moduleDestination() && p.format < 3) p.format = 3;
                        if (p.directory == presetDestination()) p.format = 2;
                        if (savePublication (p)) safe->refreshDestination();
                        else safe->setResult ("Could not save publication settings.");
                    });
                return;
            }
            if (id == 3) { p.directory = folder(); p.format = 1; }
            if (id == 4) { p.directory = moduleDestination(); if (p.format < 3) p.format = 3; }
            if (id == 7) { p.directory = presetDestination(); p.format = 2; }
            if (id >= 100 && id < 100 + p.folders.size()) p.directory = p.folders[id - 100];
            if (id >= 200 && id < 200 + p.folders.size())
            {
                if (p.directory == p.folders[id - 200]) { p.directory = folder(); p.format = 1; }
                p.folders.remove (id - 200);
            }
            if (p.directory == moduleDestination() && p.format < 3) p.format = 3;
            if (p.directory == presetDestination()) p.format = 2;
            if (id >= 10 && id < 14) p.format = id - 9;
            if (id >= 20 && id < 24) p.similarity = tolerance[size_t (id - 20)];
            if (savePublication (p)) safe->refreshDestination();
            else safe->setResult ("Could not save publication settings.");
        });
    }

    void launchExperiment()
    {
        if (! research.isEnabled()) return;
        const int choice = experiment.getSelectedId();
        if (const auto saved = readResearch(); saved && saved->resumable())
        {
            namespace om = sg::discovery::graph::oscillator::modules;
            const int desired = (int) om::experimentForChoice (choice);
            if (saved->instrument != om::instrumentChoice (choice) || saved->profile != desired || saved->populationSize == 0)
                setResult ("Stop the saved session before switching experiments.");
            else runResearch (0, sg::research::Objective::dynamics, false, 0, false, 0,
                              static_cast<sg::vulkan::Backend> (backend.getSelectedId()));
            return;
        }
        int population=64;
        if(choice==6)
        {
            // Reserve room for parents, children, gradients and validation buffers.
            const auto budget=computeBudget();
            const auto capacity=std::min<uint64_t>(4096,budget.bytes/(64*1024));
            population=16;
            while(uint64_t(population)*2<=capacity) population*=2;
        }
        namespace om = sg::discovery::graph::oscillator::modules;
        runResearch (-1, sg::research::Objective::dynamics, false, population, om::instrumentChoice (choice),
                     (int) om::experimentForChoice (choice),
                     static_cast<sg::vulkan::Backend> (backend.getSelectedId()));
    }

    void auditionDiscovery()
    {
        if (! research.isEnabled())
        {
            setResult ("Pause research before auditioning a discovery.");
            return;
        }
        const int i = branches.getSelectedItemIndex();
        if (! juce::isPositiveAndBelow (i, files.size())) return;
        const auto source = files[i];
        setResult ("Rendering an isolated audition...");
        juce::Component::SafePointer<DspLab> safe (this);
        workQueue().addJob ([safe, source]
        {
            juce::File audio;
            sg::Patch patch;
            if (source.getSize() <= 128 * 1024 * 1024)
                if (const auto root = juce::parseXML (source))
                    if (labarchive::readValidated (root->getChildElementAllSubText ("Graph", {}), patch)
                        && labarchive::safePreview (patch))
                    {
                        std::vector<float> signal;
                        if (sg::product::render (patch, 48000, patch.settings.gridMode == sg::GridMode::AudioFX, 3, &signal).valid)
                        {
                            const auto path = folder().getChildFile ("Auditions");
                            if (path.createDirectory().wasOk())
                            {
                                const auto target = path.getNonexistentChildFile ("Discovery audition", ".wav");
                                std::unique_ptr<juce::OutputStream> stream (target.createOutputStream());
                                juce::WavAudioFormat wav;
                                const auto options = juce::AudioFormatWriterOptions().withSampleRate (48000).withNumChannels (1).withBitsPerSample (24);
                                if (stream)
                                    if (auto writer = wav.createWriterFor (stream, options))
                                    {
                                        juce::AudioBuffer<float> buffer (1, int (signal.size()));
                                        buffer.copyFrom (0, 0, signal.data(), int (signal.size()));
                                        if (writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples())) audio = target;
                                    }
                            }
                        }
                    }
            juce::MessageManager::callAsync ([safe, audio]
            {
                if (safe == nullptr) return;
                const bool opened = audio.existsAsFile() && audio.startAsProcess();
                safe->setResult (opened ? "Audition opened in the system audio player."
                    : audio.existsAsFile() ? audio.getFullPathName() : juce::String ("Could not audition this discovery."));
            });
        });
    }

    static Checkpoint writeCheckpoint (const juce::String& xml, const juce::String& label,
                                       const juce::String& parent, const juce::String& measurements = {},
                                       const juce::String& script = {}, const juce::String& cpp = {},
                                       const juce::String& researchKey = {}, const juce::String& description = {})
    {
        if (folder().createDirectory().failed())
            return { {}, {}, "Could not create the DSP Lab folder." };
        const auto id = researchKey.isEmpty() ? juce::Uuid().toString() : researchKey;
        const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H-%M-%S");
        const auto file = folder().getChildFile (researchKey.isNotEmpty() ? "Autonomous " + researchKey + ".sglab"
            : stamp + " " + juce::File::createLegalFileName (label.substring (0, 64)) + " " + id.substring (0, 8) + ".sglab");
        juce::XmlElement root ("OpenGridDSPLab");
        root.setAttribute ("version", 1);
        root.setAttribute ("id", id);
        root.setAttribute ("parent", parent);
        root.setAttribute ("name", label);
        root.createNewChildElement ("Graph")->addTextElement (xml);
        if (measurements.isNotEmpty()) root.createNewChildElement ("Measurements")->addTextElement (measurements);
        if (script.isNotEmpty()) root.createNewChildElement ("Script")->addTextElement (script);
        if (cpp.isNotEmpty()) root.createNewChildElement ("NativeCpp")->addTextElement (cpp);
        const bool automatic = measurements.isNotEmpty();
        const bool preset = parent.isNotEmpty() && (label.startsWith ("Preset bank ") || label.startsWith ("Discovery preset "));
        const bool oscillator = !preset && measurements.contains("\nOscillatorGenome ");
        const bool moduleOscillator = !preset && !oscillator && measurements.contains("\nModuleOscillator ");
        if (moduleOscillator)
        {
            const auto payload=measurements.fromFirstOccurrenceOf("\nModuleOscillator ",false,false).upToFirstOccurrenceOf("\n",false,false);
            const auto arch=sg::discovery::graph::oscillator::modules::decode(payload.toStdString());
            if(!arch) return {{}, {}, "The oscillator architecture could not be restored.",false,true};
            root.createNewChildElement("ModuleOscillator")->addTextElement(payload);
            root.setAttribute("oscillatorShape",juce::String(sg::discovery::graph::oscillator::modules::shape(*arch)));
            root.setAttribute("discoveryKind",arch->kind);           // typed metadata (0 voice, 1 effect, 2 filter)
        }
        if (oscillator)
        {
            const auto payload=measurements.fromFirstOccurrenceOf("\nOscillatorGenome ",false,false).upToFirstOccurrenceOf("\n",false,false);
            sg::discovery::graph::Individual invention;
            if(!sg::discovery::graph::decode(payload.toStdString(),invention))
                return {{}, {}, "The oscillator genome could not be restored.",false,true};
            root.createNewChildElement("OscillatorGenome")->addTextElement(payload);
            root.setAttribute("oscillatorShape",juce::String(typedFingerprint(invention.graph)));
        }
        const auto preferences = publication();
        if (automatic)
        {
            sg::Patch check;
            const auto parsed = juce::parseXML (xml);
            if (! parsed || ! labarchive::readValidated (xml, check, script) || ! labarchive::safePreview (check))
                return { {}, {}, "Publication rejected a graph that could not be restored losslessly.", false, true };
            const auto shape = labarchive::canonical (*parsed);
            const bool effect = check.settings.gridMode == sg::GridMode::AudioFX;
            std::vector<float> rendered;
            if (! sg::product::render (check, 48000, effect, 3, &rendered).valid)
                return { {}, {}, "Publication rejected the restored graph's audio.", false, true };
            const auto sound = sg::research::fingerprintAudio (rendered);
            if (! sg::research::similarAudio (sound, sound, 0))
                return { {}, {}, "Publication rejected an invalid audio fingerprint.", false, true };
            double peak = 0, power = 0;
            for (const double sample : rendered)
            {
                peak = std::max (peak, std::abs (sample));
                power += sample * sample;
            }
            const auto db = [](double x) { return juce::String (20 * std::log10 (std::max (x, 1e-9)), 1); };
            const auto summary = description.isNotEmpty() ? description : labarchive::describePatch (check);
            const auto has = [&](const char* type)
            {
                return std::any_of (check.nodes.begin(), check.nodes.end(), [&](const auto& node) { return node.type == type; });
            };
            const bool spectral = has ("fft_bins_in"), memory = has ("fft_frame_delay");
            const bool folding = summary.contains ("folds the waveform");
            const bool saturation = summary.contains ("smooth saturation");
            const auto family = spectral ? (memory ? "Spectral Frame Blend" : "Spectral Bin Shaper")
                : folding ? (effect ? "Wavefold Shaper" : "Wavefold Voice")
                : saturation ? (effect ? "Soft Saturation" : "Saturated Voice")
                : effect ? "Signal Processor" : "Synthesis Voice";
            const auto algorithm = (oscillator || moduleOscillator) ? label : juce::String (family) + " " + juce::String::toHexString (
                static_cast<juce::int64> (labarchive::hash (id.toStdString())));
            root.setAttribute ("AlgorithmName", algorithm);
            root.setAttribute ("displayName", readableName (preset ? label : algorithm));
            if (!preset) root.setAttribute ("name", algorithm);
            root.createNewChildElement ("Description")->addTextElement (labarchive::describePatch (check));
            root.createNewChildElement ("DSPPrinciple")->addTextElement (summary);
            const auto character = spectral ? "Frequency-dependent coloration."
                : folding ? "Harmonic enrichment from wavefolding."
                : saturation ? "Harmonic coloration from smooth waveform bending."
                : "Tone and dynamics depend on the input or note.";
            root.createNewChildElement ("SoundCharacter")->addTextElement (juce::String (character)
                + " Publication probe peak " + db (peak) + " dBFS, RMS "
                + db (std::sqrt (power / std::max<size_t> (1, rendered.size()))) + " dBFS.");
            root.createNewChildElement ("Parameters")->addTextElement (labarchive::parameterNotes (check));
            const auto applications = spectral ? "Try it on pads, sustained samples or textures."
                : (folding || saturation) && effect ? "Try it on bass, synths or parallel percussion for harmonic coloration."
                : effect ? "Try it as an insert or parallel effect and compare it with the dry signal."
                : "Try it for layered parts, melodic phrases or sound design.";
            root.createNewChildElement ("SuggestedApplications")->addTextElement (applications);
            root.createNewChildElement ("TechnicalSpecifications")->addTextElement (labarchive::technicalNotes (measurements));
            if (effect && ! preset)
            {
                sg::Patch dry;
                dry.settings.gridMode = sg::GridMode::AudioFX;
                auto* input = dry.add ("audio_in", 0, 0);
                auto* output = dry.add ("audio_out", 200, 0);
                if (input && output && dry.connect (input->id, 0, output->id, 0))
                {
                    if (sg::product::render (dry, 48000, true, 3, &rendered).valid
                        && sg::research::similarAudio (sound, sg::research::fingerprintAudio (rendered), preferences.similarity))
                        return { {}, {}, {}, true };
                }
            }
            if (! effect && ! preset)
            {
                sg::Patch initial;
                if (sgio::addInitSynth (initial))
                {
                    if (shape == labarchive::canonical (*sgio::patchToXml (initial)))
                        return { {}, {}, {}, true };
                    if (preferences.similarity > 0 && sg::product::render (initial, 48000, false, 3, &rendered).valid
                        && sg::research::similarAudio (sound, sg::research::fingerprintAudio (rendered), preferences.similarity))
                        return { {}, {}, {}, true };
                }
            }
            root.setAttribute ("shape", shape);
            root.setAttribute ("effect", effect);
            root.setAttribute ("preset", preset);
            root.setAttribute ("created", juce::Time::getCurrentTime().toISO8601 (true));
            root.createNewChildElement ("Fingerprint")->addTextElement (labarchive::encode (sound));
        }
        auto content = root.toString();
        if (content.getNumBytesAsUTF8() > 128 * 1024 * 1024)
            return { {}, {}, "Patch exceeds the 128 MiB checkpoint limit." };
        juce::InterProcessLock archiveLock ("OpenGrid DSP Lab publication");
        if (! archiveLock.enter (automatic ? 3000 : 0)) return { {}, {}, "Another instance is publishing a discovery." };
        struct Unlock { juce::InterProcessLock& lock; ~Unlock() { lock.exit(); } } unlock { archiveLock };
        if (automatic)
        {
            for (const auto& entry : folder().findChildFiles (juce::File::findFiles, false, "*.sglab"))
            {
                if (entry == file || entry.getSize() > 128 * 1024 * 1024) continue;
                const auto existing = juce::parseXML (entry);
                if (! existing || ! existing->hasTagName ("OpenGridDSPLab")) continue;
                if((oscillator || moduleOscillator) && existing->getStringAttribute("oscillatorShape")==root.getStringAttribute("oscillatorShape"))
                    return {entry,existing->getStringAttribute("id"),{},true};
                auto shape = existing->getStringAttribute ("shape");
                if (shape.isEmpty())
                    if (const auto old = juce::parseXML (existing->getChildElementAllSubText ("Graph", {})))
                        shape = labarchive::canonical (*old);
                if (shape == root.getStringAttribute ("shape"))
                    return { entry, existing->getStringAttribute ("id"), {}, true };
                if (existing->getBoolAttribute ("effect") != root.getBoolAttribute ("effect")
                    || existing->getBoolAttribute ("preset") != preset) continue;
                if (sg::research::similarAudio (labarchive::decode (root.getChildElementAllSubText ("Fingerprint", {})),
                        labarchive::decode (existing->getChildElementAllSubText ("Fingerprint", {})), (oscillator || moduleOscillator) ? std::max(0.02,double(preferences.similarity)) : preferences.similarity))
                    return { entry, existing->getStringAttribute ("id"), {}, true };
            }
        }
        if (automatic)
        {
            const auto base = root.getStringAttribute ("displayName", readableName (label));
            juce::StringArray used;
            for (const auto& entry : folder().findChildFiles (juce::File::findFiles, false, "*.sglab"))
                if (entry != file) used.add (discoveryName (entry));
            auto unique = base;
            for (int suffix = 2; used.contains (unique, true); ++suffix) unique = base + " " + juce::String (suffix);
            root.setAttribute ("displayName", unique);
            content = root.toString();
        }
        if (oscillator)
        {
            // Reserve all names under the shared publication lock. Existing
            // identical artifacts are safe to reuse after an interrupted write.
            std::vector<std::pair<juce::File,juce::String>> bundle;
            auto dir=moduleDestination();
            auto stem=juce::File::createLegalFileName(label);
            auto baseStem = juce::File::createLegalFileName (root.getStringAttribute ("displayName", readableName (label)));
            stem = baseStem;
            for (int suffix = 2; dir.getChildFile (stem + ".sgscript").exists() || dir.getChildFile (stem + ".cpp").exists(); ++suffix)
                stem = baseStem + " " + juce::String (suffix);
            bundle.emplace_back(dir.getChildFile(stem+".sgscript"),script);
            if (cpp.isNotEmpty())
            {
                bundle.emplace_back(dir.getChildFile(stem+".cpp"),cpp);
                if (sg::cpp::parse (cpp.toStdString()).ok())
                {
                    const auto nativeDir = codelib::folder().getChildFile ("Discovered Modules");
                    bundle.emplace_back (nativeDir.getNonexistentChildFile (stem, ".cpp", false),
                        juce::String ("// DSP Lab: graph/reference validated; native binary not independently certified.\n") + cpp);
                }
            }
            if(preferences.format!=1 || preferences.directory!=folder())
            {
                const auto extension=preferences.format==1?".sglab":preferences.format==2?".sgpatch":preferences.format==3?".sgscript":".cpp";
                const auto& data=preferences.format==1?content:preferences.format==2?xml:preferences.format==3?script:cpp;
                bundle.emplace_back(preferences.directory.getChildFile(file.getFileNameWithoutExtension()+extension),data);
            }
            bundle.emplace_back(file,content);
            std::vector<juce::File> created;
            for(const auto& [target,data]:bundle)
            {
                if(target.existsAsFile())
                {
                    if(target.loadFileAsString()==data) continue;
                    for(const auto& added:created) added.deleteFile();
                    return {{}, {}, "A file with this oscillator's name already exists and has different contents.",false,true};
                }
                if(target.getParentDirectory().createDirectory().failed() || !target.replaceWithText(data,false,false,nullptr))
                {
                    for(const auto& added:created) added.deleteFile();
                    return {{}, {}, "Could not save the oscillator publication."};
                }
                created.push_back(target);
            }
            return {file,id,{}};
        }
        juce::File product;
        if (automatic && (preferences.format != 1 || preferences.directory != folder()))
        {
            const auto extension = preferences.format == 1 ? ".sglab" : preferences.format == 2 ? ".sgpatch"
                : preferences.format == 3 ? ".sgscript" : ".cpp";
            // C++ selected and no code form: a native composition runs the exact patch (its registered modules) through
            // the Open Grid host - not an approximation and not a substituted patch file
            juce::String nativeCpp;
            if (preferences.format != 1 && preferences.format != 2 && preferences.format != 3 && cpp.isEmpty() && xml.isNotEmpty())
                if (const auto parsed = juce::parseXML (xml))
                {
                    bool instrument = true, input = false;
                    if (const auto* st = parsed->getChildByName ("Settings")) instrument = st->getIntAttribute ("gridMode", 0) == 0;
                    input = xml.contains ("\"audio_in\"");
                    std::string why;
                    nativeCpp = juce::String (sg::discovery::graph::oscillator::modules::nativeModule (
                        juce::File::createLegalFileName (label.substring (0, 48)).toStdString(), "OGPATCH\n" + xml.toStdString(), {}, instrument, input, why, false));
                }
            const auto payload = preferences.format == 1 ? content : preferences.format == 2 ? xml : preferences.format == 3 ? script : cpp.isNotEmpty() ? cpp : nativeCpp;
            const auto ext = juce::String (extension);
            // a live module oscillator without a faithful Script / C++ export is NOT substituted by its patch: the
            // checkpoint (with the reason in its documentation) is the publication, the selected file is skipped
            if (payload.isEmpty() && ! moduleOscillator) return { {}, {}, "The selected format is unavailable for this experiment." };
            if (payload.isNotEmpty())
            product = preferences.format == 1 ? preferences.directory.getChildFile (file.getFileNameWithoutExtension() + ext) : preferences.directory.getNonexistentChildFile (juce::File::createLegalFileName (root.getStringAttribute ("displayName", readableName (label))), ext);
            if (preferences.directory.createDirectory().failed())
                return { {}, {}, "Could not create the selected output directory." };
            const auto free = preferences.directory.getBytesFreeOnVolume();
            if (payload.isNotEmpty() && ((free > 0 && free < juce::int64 (payload.getNumBytesAsUTF8())) || ! product.replaceWithText (payload)))
                return { {}, {}, "Could not publish to the selected output directory." };
        }
        juce::File nativeModuleFile;
        if (automatic && ! preset && cpp.isNotEmpty() && sg::cpp::parse (cpp.toStdString()).ok())
        {
            const bool hostComposition = cpp.contains ("ctx.host") || cpp.contains ("v.host->");
            const auto dir = codelib::folder().getChildFile (hostComposition ? "Discovered Compositions" : "Discovered Modules");
            const auto stem = juce::File::createLegalFileName (root.getStringAttribute ("displayName", readableName (label)));
            nativeModuleFile = dir.getNonexistentChildFile (stem, ".cpp", false);
            const auto code = juce::String (hostComposition ? "// DSP Lab: host-dependent composition; graph validated, native binary not certified.\n" : "// DSP Lab: generated C++ source; graph validated, native binary not certified.\n") + cpp;
            if (dir.createDirectory().failed() || ! nativeModuleFile.replaceWithText (code))
            {
                if (product.existsAsFile() && product != file) product.deleteFile();
                return { {}, {}, "Could not publish discovered C++ source." };
            }
        }
        if (! file.replaceWithText (content))
        {
            if (nativeModuleFile.existsAsFile()) nativeModuleFile.deleteFile();
            return { {}, {}, "Could not write the checkpoint. Check the DSP Lab folder permissions." };
        }
        return { file, id, {} };
    }

    bool save (const juce::String& xml, const juce::String& label, const juce::String& parent, bool continueBranch = false)
    {
        const auto result = writeCheckpoint (xml, label, parent);
        if (result.error.isNotEmpty()) { setResult (result.error); return false; }
        if (continueBranch) activeBranch = result.id;
        reload (result.file);
        setResult ("Saved " + result.file.getFileNameWithoutExtension() + "\n" + folder().getFullPathName());
        return true;
    }

    static juce::ThreadPool& workQueue()
    {
        gpuResearch();
        static juce::ThreadPool pool (1);
        return pool;
    }

    void search (bool continuous = false)
    {
        cancel = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false);
        enableDiscovery (false);
        products.setEnabled (false);
        stop.setEnabled (true);
        const unsigned seed = static_cast<unsigned> (juce::Random::getSystemRandom().nextInt());
        const float rate = proc.getSampleRate() > 0 ? static_cast<float> (proc.getSampleRate()) : 48000.0f;
        setResult ("Searching typed audio chains. Seed " + juce::String (seed) + "...");
        juce::Component::SafePointer<DspLab> safe (this);
        const auto options = neuralOptions();
        workQueue().addJob ([safe, token = cancel, seed, rate, options, continuous]
        {
            const auto catalog = sg::lab::discover();
            auto learner = readNeural();
            if (options.enabled) learner.setCapacity (options.capacity);
            const bool rankGraphs = options.guidance && options.enabled && learner.ready() && learner.validatedRanking();
            juce::String neuralWriteError;
            juce::File best;
            double bestScore = std::numeric_limits<double>::infinity();
            int saved = 0, measured = 0;
            juce::String summary;
            sg::lab::evolve (catalog, seed, rate, [&] { return token->load(); }, [&] (const sg::lab::Candidate& c)
            {
                ++measured;
                if (options.enabled)
                {
                    learner.observe (c.graph, rate, c.report, options.steps);
                    if (! saveNeural (learner)) neuralWriteError = "\nLearning checkpoint write failed.";
                }
                juce::String chain;
                for (const auto& op : c.graph) { if (chain.isNotEmpty()) chain += " > "; chain += juce::String (op.type); }
                const auto settings = "Seed " + juce::String (seed) + ", generation " + juce::String (c.generation + 1)
                    + ", score " + juce::String (c.score, 2) + ", " + juce::String (rate, 0) + " Hz";
                summary += settings + "\n" + chain + "\n" + juce::String (c.report.headline) + "\n\n";
                if (c.report.fails == 0 && ! c.report.results.empty() && std::isfinite (c.score))
                {
                    auto patch = sg::lab::lower (c.graph, catalog);
                    const auto result = writeCheckpoint (sgio::patchToXml (patch)->toString(),
                        "Search " + juce::String (seed) + " candidate " + juce::String (measured), {},
                        settings + "\n" + chain + "\n" + juce::String (c.report.text()));
                    if (result.error.isEmpty() && ! result.duplicate)
                    {
                        ++saved;
                        if (c.score < bestScore) { bestScore = c.score; best = result.file; }
                    }
                    else summary += result.error + "\n";
                }
                juce::MessageManager::callAsync ([safe, measured, saved, summary]
                {
                    if (safe != nullptr) safe->setResult (juce::String (measured) + " measured, "
                        + juce::String (saved) + " saved\n\n" + summary);
                });
            }, [&] (const sg::lab::Graph& graph)
            {
                return rankGraphs ? learner.priority (graph, rate)
                    : std::numeric_limits<float>::quiet_NaN();
            }, options.exploreEvery, [&] (const sg::lab::Graph& graph)
            {
                return options.enabled && learner.seen (sg::lab::Neural::fingerprint (graph, rate));
            }, [&] (const sg::lab::Graph& graph)
            {
                return rankGraphs ? learner.information (sg::lab::Neural::encode (graph, rate), sg::lab::Neural::messagesFor (graph))
                    : std::numeric_limits<float>::quiet_NaN();
            });
            if (options.enabled) summary += describeNeural (learner) + neuralWriteError;
            juce::MessageManager::callAsync ([safe, best, saved, measured, summary, token, continuous]
            {
                if (safe == nullptr) return;
                safe->reload (best);
                safe->evolve.setEnabled (true);
                safe->enableDiscovery (true);
                safe->products.setEnabled (true);
                safe->stop.setEnabled (false);
                safe->setResult ((token->load() ? "Stopped. " : "Search finished. ") + juce::String (measured)
                    + " measured, " + juce::String (saved) + " saved.\n\n" + summary);
                if (continuous && measured > 0 && ! token->load()) safe->search (true);
            });
        });
    }

    struct NeuralOptions { bool enabled = true, guidance = false; int steps = 16, exploreEvery = 3, capacity = sg::lab::Neural::defaultCapacity; };

    static constexpr int neuralFileLimit = 16 * 1024 * 1024;

    static juce::File neuralFile() { return folder().getChildFile ("Neural Intelligence.oglabmodel"); }
    static juce::File neuralBackup() { return folder().getChildFile ("Neural Intelligence.previous.oglabmodel"); }

    static NeuralOptions neuralOptions()
    {
        NeuralOptions options;
        if (auto xml = juce::parseXML (folder().getChildFile ("Neural settings.xml")))
        {
            options.enabled = xml->getBoolAttribute ("enabled", true);
            options.guidance = xml->getBoolAttribute ("guidance", false);
            options.steps = juce::jlimit (4, 64, xml->getIntAttribute ("steps", 16));
            options.exploreEvery = juce::jlimit (2, 6, xml->getIntAttribute ("exploreEvery", 3));
            options.capacity = juce::jlimit (sg::lab::Neural::defaultCapacity, sg::lab::Neural::maximumCapacity,
                xml->getIntAttribute ("capacity", sg::lab::Neural::defaultCapacity));
        }
        return options;
    }

    static sg::lab::Neural readNeural()
    {
        sg::lab::Neural learner;
        for (const auto& file : { neuralFile(), neuralBackup() })
            if (file.existsAsFile() && file.getSize() <= neuralFileLimit && learner.restore (file.loadFileAsString().toStdString())) break;
        return learner;
    }

    static bool saveNeural (const sg::lab::Neural& learner)
    {
        if (folder().createDirectory().failed()) return false;
        const auto primary = neuralFile();
        if (primary.existsAsFile() && primary.getSize() <= neuralFileLimit)
        {
            sg::lab::Neural previous;
            const auto text = primary.loadFileAsString();
            if (previous.restore (text.toStdString()) && ! neuralBackup().replaceWithText (text)) return false;
        }
        return primary.replaceWithText (juce::String (learner.serialize()));
    }

    static juce::String describeNeural (const sg::lab::Neural& learner)
    {
        const auto [count, mae] = learner.validation();
        return "Neural Intelligence\nReplay examples: " + juce::String (static_cast<int> (learner.replay.size()))
            + " / " + juce::String (learner.capacity) + "\nTraining steps: " + juce::String (learner.updates)
            + "\nHeld-out examples: " + juce::String (count)
            + (count > 0 ? " / mean absolute error: " + juce::String (mae, 4) : juce::String {})
            + (learner.validatedRanking() ? "\nGraph ranking passed the replay gate." : "\nGraph search uses ordinary selection while ranking evidence is insufficient.")
            + (learner.validatedRanking (true) ? "\nEquation ranking passed the replay gate." : "\nEquation search uses its analytical objective.");
    }

    void neuralMenu()
    {
        const auto options = neuralOptions();
        juce::PopupMenu menu;
        menu.addItem (1, "Learning enabled", true, options.enabled);
        menu.addItem (17, "Allow experimental guidance after validation", true, options.guidance);
        for (int i = 0; i < 3; ++i)
        {
            const int steps = 4 << (2 * i);
            menu.addItem (2 + i, "Training steps per measurement: " + juce::String (steps), true, options.steps == steps);
        }
        menu.addItem (5, "Explore every second trial", true, options.exploreEvery == 2);
        menu.addItem (6, "Explore every third trial", true, options.exploreEvery == 3);
        menu.addItem (7, "Explore every sixth trial", true, options.exploreEvery == 6);
        menu.addSeparator();
        menu.addItem (8, "Model statistics");
        menu.addItem (9, "Recover last checkpoint");
        menu.addItem (10, "Reset learning (keep previous checkpoint)");
        menu.addItem (11, "Import model...");
        menu.addItem (12, "Export model...");
        menu.addItem (13, "Start continuous graph research", evolve.isEnabled());
        for (int i = 0; i < 3; ++i)
        {
            const int limit = i == 0 ? 512 : i == 1 ? 4096 : 16384;
            menu.addItem (14 + i, "Experience limit: " + juce::String (limit), true, options.capacity == limit);
        }
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (intelligence), [safe, options = NeuralOptions (options)] (int id) mutable
        {
            if (safe == nullptr || id == 0) return;
            if (id == 13) { if (safe->evolve.isEnabled()) safe->search (true); return; }
            if (id == 11 || id == 12) { safe->chooseModel (id == 12); return; }
            if (id <= 7 || id >= 14)
            {
                if (id == 17) options.guidance = ! options.guidance;
                else if (id >= 14) options.capacity = id == 14 ? 512 : id == 15 ? 4096 : 16384;
                else if (id == 1) options.enabled = ! options.enabled;
                else if (id <= 4) options.steps = 4 << (2 * (id - 2));
                else options.exploreEvery = id == 5 ? 2 : id == 6 ? 3 : 6;
                juce::XmlElement xml ("NeuralSettings");
                xml.setAttribute ("enabled", options.enabled);
                xml.setAttribute ("guidance", options.guidance);
                xml.setAttribute ("steps", options.steps);
                xml.setAttribute ("exploreEvery", options.exploreEvery);
                xml.setAttribute ("capacity", options.capacity);
                if (folder().createDirectory().failed() || ! folder().getChildFile ("Neural settings.xml").replaceWithText (xml.toString()))
                    safe->setResult ("Could not save learning settings.");
                else safe->setResult ("Learning settings saved for the next graph search.");
                return;
            }
            workQueue().addJob ([safe, id]
            {
                auto learner = readNeural();
                bool ok = true;
                if (id == 9)
                {
                    const auto backup = neuralBackup();
                    ok = backup.existsAsFile() && backup.getSize() <= neuralFileLimit
                        && learner.restore (backup.loadFileAsString().toStdString()) && saveNeural (learner);
                }
                if (id == 10) { learner = {}; ok = saveNeural (learner); }
                juce::MessageManager::callAsync ([safe, text = ok ? describeNeural (learner) : juce::String ("Learning checkpoint operation failed.") ]
                { if (safe != nullptr) safe->setResult (text); });
            });
        });
    }

    void chooseModel (bool exporting)
    {
        chooser = std::make_unique<juce::FileChooser> (exporting ? "Export Neural Intelligence" : "Import Neural Intelligence",
            exporting ? folder().getChildFile ("DSP Lab Learning.oglabmodel") : folder(), "*.oglabmodel");
        juce::Component::SafePointer<DspLab> safe (this);
        const int chooserFlags = juce::FileBrowserComponent::canSelectFiles | (exporting
            ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting : juce::FileBrowserComponent::openMode);
        chooser->launchAsync (chooserFlags, [safe, exporting] (const auto& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File()) return;
            const auto file = fc.getResult().withFileExtension (".oglabmodel");
            workQueue().addJob ([safe, file, exporting]
            {
                sg::lab::Neural model;
                const bool ok = exporting ? file.replaceWithText (juce::String (readNeural().serialize()))
                    : file.getSize() <= neuralFileLimit && model.restore (file.loadFileAsString().toStdString()) && saveNeural (model);
                juce::MessageManager::callAsync ([safe, ok, exporting]
                {
                    if (safe != nullptr) safe->setResult (ok ? (exporting ? "Model exported." : "Model imported.")
                                                            : "Model file is invalid or could not be written.");
                });
            });
        });
    }

    void discoveryMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Open-ended equation discovery");
        menu.addItem (2, "Match a soft response");
        menu.addItem (3, "Fit an effect and align recordings automatically...");
        menu.addItem (4, "Fit an effect from pre-aligned recordings...");
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (discover), [safe] (int id)
        {
            if (safe == nullptr || id == 0 || ! safe->discover.isEnabled()) return;
            if (id >= 3) safe->chooseReference (id == 3, false);
            else safe->startDiscovery (id == 1 ? sg::discovery::Objective::openEnded : sg::discovery::Objective::softResponse);
        });
    }

    void neuralDiscoveryMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (3, "Discover neural architectures");
        menu.addItem (4, "Discover spectral algorithms");
        menu.addSeparator();
        menu.addItem (1, "Discover a hybrid FX and align recordings automatically...");
        menu.addItem (2, "Discover a hybrid FX from pre-aligned recordings...");
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (neuralDiscovery), [safe] (int id)
        {
            if (safe == nullptr || id == 0 || ! safe->discover.isEnabled()) return;
            if (id <= 2) { safe->chooseReference (id == 1, true); return; }
            if (const auto session = readResearch(); session && session->resumable())
            {
                if (session->profile == id) safe->runResearch (0, sg::research::Objective::dynamics, false);
                else safe->setResult ("Stop the saved session before switching experiments.");
                return;
            }
            safe->runResearch (-1, id == 4 ? sg::research::Objective::spectralContrast : sg::research::Objective::dynamics,
                               false, 64, false, id);
        });
    }

    void enableDiscovery (bool enabled)
    {
        start.setEnabled (enabled);
        resume.setEnabled (enabled);
        outputSettings.setEnabled (enabled);
        backend.setEnabled (enabled);
        discover.setEnabled (enabled);
        neuralDiscovery.setEnabled (enabled);
        research.setEnabled (enabled);
        gpuCompute.setEnabled (enabled);
    }

    static juce::File computeSettings() { return folder().getChildFile ("GPU Compute.xml"); }
    static bool simpleResearchEnvelope()
    {
        const auto xml = juce::parseXML (folder().getChildFile ("Research Options.xml"));
        return xml != nullptr && xml->getIntAttribute ("simpleEnvelope", 0) != 0;
    }

    static sg::vulkan::Budget computeBudget()
    {
        sg::vulkan::Budget value;
        if (auto xml = juce::parseXML (computeSettings()))
        {
            value.backend = static_cast<sg::vulkan::Backend> (juce::jlimit (0, 3, xml->getIntAttribute ("backend")));
            value.bytes = uint64_t (juce::jlimit (1, 256, xml->getIntAttribute ("memoryMiB", 4))) * 1024 * 1024;
            value.maxBatch = static_cast<size_t> (juce::jlimit (16, 256, xml->getIntAttribute ("batch", 64)));
        }
        return value;
    }

    static sg::vulkan::Research& gpuResearch()
    {
        static sg::vulkan::Research gpu ([]() -> std::vector<uint8_t>
        {
            const auto file = folder().getChildFile ("Vulkan equation.vkcache");
            juce::MemoryBlock blob;
            if (file.getSize() <= 0 || file.getSize() > 8 * 1024 * 1024 || ! file.loadFileAsData (blob)) return {};
            const auto* begin = static_cast<const uint8_t*> (blob.getData());
            return std::vector<uint8_t> (begin, begin + blob.getSize());
        }, [](std::span<const uint8_t> bytes)
        {
            if (folder().createDirectory().wasOk())
                folder().getChildFile ("Vulkan equation.vkcache").replaceWithData (bytes.data(), bytes.size());
        });
        return gpu;
    }

    static juce::String gpuReport (const sg::vulkan::Research& gpu, const sg::vulkan::Budget& config, bool includeBatch)
    {
        constexpr double mib = 1024.0 * 1024.0;
        constexpr std::array modes { "Auto", "CPU", "Vulkan", "Hybrid" };
        const auto& hardware = gpu.info();
        const auto& batch = gpu.lastBatch();
        auto text = juce::String ("GPU Compute / ") + modes[static_cast<size_t> (config.backend)]
            + "\nDevice: " + (hardware.device.empty() ? juce::String ("Not detected") : juce::String (hardware.device))
            + "\nPipeline: " + juce::String (hardware.status.empty() ? "Not initialized" : hardware.status)
            + "\nPrecision: GPU FP32, CPU FP64 verification"
            + "\nVulkan capabilities: FP64 " + (hardware.fp64 ? "yes" : "not reported")
            + ", FP16 " + (hardware.fp16 ? "yes" : "not reported")
            + "\nLab pool: " + juce::String (double (hardware.poolBytes) / mib, 2)
            + " / " + juce::String (double (config.bytes) / mib, 0) + " MiB"
            + (hardware.poolBytes == 0 ? "" : hardware.dispatchOnDeviceLocal ? " (device-local)" : " (host memory)")
            + "\nDevice-local heap: " + juce::String (double (hardware.deviceHeapBytes) / mib, 0) + " MiB"
            + "\nCandidate budget per dispatch: " + juce::String (static_cast<int> (config.maxBatch));
        if (hardware.driverBudget > 0)
            text += "\nDriver-reported app usage / budget: " + juce::String (double (hardware.driverUsed) / mib, 1)
                + " / " + juce::String (double (hardware.driverBudget) / mib, 1) + " MiB";
        if (includeBatch && ! batch.status.empty())
        {
            text += "\n\nLast equation batch: " + juce::String (batch.status)
                + "\nGPU processed " + juce::String (static_cast<int> (batch.gpuCount))
                + ", CPU selected " + juce::String (static_cast<int> (batch.cpuCount));
            if (batch.cpuMs >= 0) text += "\nComparable FP64 CPU time: " + juce::String (batch.cpuMs, 3) + " ms";
            if (batch.gpuMs >= 0)
            {
                text += "\nVulkan work and transfer: " + juce::String (batch.gpuMs, 3) + " ms";
                if (batch.gpuMs > 0 && batch.gpuCount > 0)
                    text += " (" + juce::String (1000.0 * double (batch.gpuCount) / batch.gpuMs, 0) + " candidates/s)";
                text += "\nMaximum audited sample difference: " + juce::String (batch.maxError, 8);
            }
            if (batch.gpuCount > 0 && hardware.dispatchMs >= 0)
                text += "\nGPU timestamp interval: " + juce::String (hardware.dispatchMs, 3) + " ms";
        }
        return text;
    }

    void gpuComputeMenu()
    {
        auto config = computeBudget();
        juce::PopupMenu menu, backendMenu, memory, batch;
        constexpr std::array modes { "Auto", "CPU", "Vulkan", "Hybrid" };
        constexpr std::array memoryLimits { 1, 4, 16, 64, 256 };
        constexpr std::array batchLimits { 16, 64, 256 };
        for (int i = 0; i < 4; ++i) backendMenu.addItem (10 + i, modes[i], true, i == static_cast<int> (config.backend));
        for (int i = 0; i < int(memoryLimits.size()); ++i)
        {
            memory.addItem (20 + i, juce::String (memoryLimits[i]) + " MiB", true, config.bytes == uint64_t (memoryLimits[i]) * 1024 * 1024);
            if (i < int(batchLimits.size())) batch.addItem (30 + i, juce::String (batchLimits[i]) + " candidates", true, config.maxBatch == size_t (batchLimits[i]));
        }
        menu.addItem (1, "Device information");
        menu.addItem (2, "Benchmark equation workload");
        menu.addSubMenu ("Backend", backendMenu);
        menu.addSubMenu ("Compute buffer budget", memory);
        menu.addSubMenu ("Batch budget", batch);
        juce::PopupMenu envelope;                                  // research option: voice envelope of module graphs
        envelope.addItem (40, "Full ADHSR module", true, ! simpleResearchEnvelope());
        envelope.addItem (41, "Simple research envelope (3 ms)", true, simpleResearchEnvelope());
        menu.addSubMenu ("Graph voice envelope", envelope);
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (gpuCompute),
            [safe, config, memoryLimits, batchLimits] (int selection) mutable
        {
            if (safe == nullptr || ! safe->gpuCompute.isEnabled() || selection == 0) return;
            if (selection < 10) { safe->inspectGpu (config, selection == 2); return; }
            if (selection == 40 || selection == 41)
            {
                juce::XmlElement options ("OpenGridResearchOptions");
                options.setAttribute ("simpleEnvelope", selection == 41 ? 1 : 0);
                const bool ok = folder().createDirectory().wasOk() && folder().getChildFile ("Research Options.xml").replaceWithText (options.toString());
                safe->setResult (ok ? "Graph voice envelope saved." : "Could not save the research options.");
                return;
            }
            if (selection < 20) config.backend = static_cast<sg::vulkan::Backend> (selection - 10);
            else if (selection < 30) config.bytes = uint64_t (memoryLimits[selection - 20]) * 1024 * 1024;
            else config.maxBatch = static_cast<size_t> (batchLimits[selection - 30]);
            juce::XmlElement xml ("OpenGridGPUCompute");
            xml.setAttribute ("backend", static_cast<int> (config.backend));
            xml.setAttribute ("memoryMiB", static_cast<int> (config.bytes / (1024 * 1024)));
            xml.setAttribute ("batch", static_cast<int> (config.maxBatch));
            const bool saved = folder().createDirectory().wasOk() && computeSettings().replaceWithText (xml.toString());
            safe->setResult (saved ? "GPU Compute settings saved." : "Could not save GPU Compute settings.");
        });
    }

    void inspectGpu (sg::vulkan::Budget config, bool compare)
    {
        cancel = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false); enableDiscovery (false); products.setEnabled (false); stop.setEnabled (true);
        setResult (compare ? "Measuring CPU and Vulkan equation evaluation..." : "Detecting Vulkan Compute devices...");
        juce::Component::SafePointer<DspLab> safe (this);
        workQueue().addJob ([safe, config, compare, token = cancel]
        {
            auto& gpu = gpuResearch();
            if (! token->load()) gpu.detect();
            if (compare && ! token->load())
            {
                std::mt19937 rng (18347);
                std::vector<sg::discovery::Program> programs;
                for (size_t i = 0; i < config.maxBatch; ++i)
                {
                    auto program = sg::discovery::generate (rng);
                    for (auto& gene : program.graph)
                    {
                        if (gene.a == 1) gene.a = 0;
                        if (gene.b == 1) gene.b = 0;
                    }
                    programs.push_back (program);
                }
                const auto signals = sg::research::scoutSignals (48000, 951, sg::research::Objective::dynamics);
                gpu.rank (programs, signals, config, [&] { return token->load(); }, true);
            }
            const auto text = gpuReport (gpu, config, compare);
            juce::MessageManager::callAsync ([safe, token, text]
            {
                if (safe == nullptr) return;
                safe->evolve.setEnabled (true); safe->enableDiscovery (true); safe->products.setEnabled (true);
                safe->stop.setEnabled (false);
                safe->setResult (token->load() ? juce::String ("GPU inspection cancelled.") : text);
            });
        });
    }

    struct ResearchSession
    {
        juce::String id;
        unsigned seed = 0;
        float rate = 48000;
        sg::research::Objective objective = sg::research::Objective::dynamics;
        int rounds = 0, next = 0, measured = 0, saved = 0, duplicates = 0;
        int populationSize = 0;
        int profile = 0;
        bool instrument = false;
        std::set<std::string> attempted;
        std::vector<sg::discovery::graph::Individual> population;
        sg::neuroevolution::Policy policy;
        bool abandoned = false;
        std::array<double, sg::research::cellCount> best;
        ResearchSession() { best.fill (-1); }
        bool resumable() const { return ! abandoned && (rounds == -1 ? next < (2147483647 / std::max(16, populationSize) - 2) : next < rounds); }
    };

    static juce::File researchFile() { return folder().getChildFile ("Autonomous Research.xml"); }

    static std::string typedFingerprint (const sg::discovery::graph::Genome& graph)
    {
        sg::discovery::graph::Individual item { graph, 1 };
        sg::discovery::graph::prune (item.graph);
        return juce::String::toHexString (static_cast<juce::int64> (
            labarchive::hash (sg::discovery::graph::encode (item)))).toStdString();
    }

    static std::optional<ResearchSession> readResearch()
    {
        const auto file = researchFile();
        if (file.getSize() > 128 * 1024 * 1024) return {};
        auto xml = juce::parseXML (file);
        if (xml == nullptr || ! xml->hasTagName ("OpenGridResearch") || xml->getIntAttribute ("version") != 1) return {};
        ResearchSession s;
        s.id = xml->getStringAttribute ("id");
        const auto seedText = xml->getStringAttribute ("seed");
        const auto seed = seedText.getLargeIntValue();
        const double rate = xml->getDoubleAttribute ("rate");
        const int objective = xml->getIntAttribute ("objective", -1);
        s.rounds = xml->getIntAttribute ("rounds");
        s.next = xml->getIntAttribute ("next", -1);
        s.measured = xml->getIntAttribute ("measured");
        s.saved = xml->getIntAttribute ("saved");
        s.duplicates = xml->getIntAttribute ("duplicates");
        s.abandoned = xml->getBoolAttribute ("abandoned");
        s.populationSize = xml->getIntAttribute ("population");
        s.instrument = xml->getBoolAttribute ("instrument");
        s.profile = xml->getIntAttribute ("profile");
        if (s.profile < 0 || s.profile > 7 || (s.profile >= 3 && (s.populationSize == 0 || s.instrument != (s.profile == 6)))) return {};
        if (s.instrument && s.populationSize == 0) return {};
        if (s.populationSize != 0 && ! sg::neuroevolution::supportedPopulation (s.populationSize)) return {};
        if (s.id.removeCharacters ("-").length() != 32 || s.id.length() > 36
            || ! s.id.containsOnly ("0123456789abcdefABCDEF-")
            || seedText.isEmpty() || seedText.length() > 10 || ! seedText.containsOnly ("0123456789")
            || seed < 0 || seed > 0xffffffffLL || ! std::isfinite (rate) || rate < 8000 || rate > 384000
            || objective < 0 || objective > 1 || (s.rounds == -1 ? s.populationSize == 0 : (s.rounds < 1 || s.rounds > (s.populationSize ? 32768 : 12)))
            || s.next < 0 || (s.rounds != -1 && s.next > s.rounds) || s.next >= 2147483647 / std::max(16, s.populationSize) - 1
            || s.measured < 0 || s.measured > s.next * 11 || s.saved < 0 || s.saved > s.measured
            || s.duplicates < 0 || s.duplicates > s.measured - s.saved) return {};
        s.seed = static_cast<unsigned> (seed);
        s.rate = static_cast<float> (rate);
        s.objective = static_cast<sg::research::Objective> (objective);
        std::set<int> genomeIds;
        bool seenPolicy = false;
        for (auto* bin : xml->getChildIterator())
        {
            if (bin->hasTagName ("Attempted"))
            {
                const auto key = bin->getAllSubText();
                if (key.isEmpty() || key.length() > 16 || ! key.containsOnly ("0123456789abcdefABCDEF")
                    || s.attempted.size() >= 8192) return {};
                s.attempted.insert (key.toStdString());
                continue;
            }
            if (bin->hasTagName ("Policy"))
            {
                if (seenPolicy || ! s.policy.decode (bin->getAllSubText().toStdString())) return {};
                seenPolicy = true;
                continue;
            }
            if (bin->hasTagName ("Genome") || bin->hasTagName ("GraphGenome"))
            {
                sg::discovery::graph::Individual genome;
                const auto data = bin->getAllSubText().toStdString();
                if (bin->hasTagName ("Genome"))
                {
                    sg::neuroevolution::Genome old;
                    if (! sg::neuroevolution::decode (data, old)) return {};
                    genome = { sg::discovery::graph::seedGraph (old.program, s.instrument), old.id, old.parentA, old.parentB };
                }
                else if (! sg::discovery::graph::decode (data, genome)) return {};
                if (int (s.population.size()) >= s.populationSize
                    || ! genome.graph.valid() || genome.graph.outputs.size() != 1
                    || genome.graph.domain (genome.graph.outputs[0]) != sg::discovery::Domain::signal
                    || (s.instrument && s.profile != 6 ? (genome.graph.inputs.size() < 2 || genome.graph.inputs.size() > 8) : genome.graph.inputs.size() != 1)
                    || genome.id > (s.next + 1) * s.populationSize || ! genomeIds.insert (genome.id).second) return {};
                s.population.push_back (genome);
                continue;
            }
            const int index = bin->getIntAttribute ("index", -1);
            const double score = bin->getDoubleAttribute ("score", -1);
            if (! bin->hasTagName ("Cell") || index < 0 || index >= sg::research::cellCount
                || ! std::isfinite (score) || score < 0 || score > 24) return {};
            s.best[index] = score;
        }
        if (s.next > 0 && int (s.population.size()) != s.populationSize) return {};
        return s;
    }

    static bool saveResearch (const ResearchSession& s)
    {
        juce::XmlElement xml ("OpenGridResearch");
        xml.setAttribute ("version", 1);
        xml.setAttribute ("id", s.id);
        xml.setAttribute ("seed", juce::String (static_cast<juce::int64> (s.seed)));
        xml.setAttribute ("rate", static_cast<double> (s.rate));
        xml.setAttribute ("objective", static_cast<int> (s.objective));
        xml.setAttribute ("rounds", s.rounds);
        xml.setAttribute ("next", s.next);
        xml.setAttribute ("measured", s.measured);
        xml.setAttribute ("saved", s.saved);
        xml.setAttribute ("duplicates", s.duplicates);
        xml.setAttribute ("abandoned", s.abandoned);
        xml.setAttribute ("population", s.populationSize);
        xml.setAttribute ("instrument", s.instrument);
        xml.setAttribute ("profile", s.profile);
        for (const auto& key : s.attempted) xml.createNewChildElement ("Attempted")->addTextElement (juce::String (key));
        if (s.populationSize > 0) xml.createNewChildElement ("Policy")->addTextElement (juce::String (s.policy.encode()));
        for (const auto& genome : s.population)
            xml.createNewChildElement ("GraphGenome")->addTextElement (juce::String (sg::discovery::graph::encode (genome)));
        for (int i = 0; i < sg::research::cellCount; ++i)
            if (s.best[i] >= 0)
            {
                auto* bin = xml.createNewChildElement ("Cell");
                bin->setAttribute ("index", i);
                bin->setAttribute ("score", s.best[i]);
            }
        const auto content = xml.toString();
        return content.getNumBytesAsUTF8() <= 128 * 1024 * 1024
            && folder().createDirectory().wasOk() && researchFile().replaceWithText (content);
    }

    void researchMenu()
    {
        juce::PopupMenu menu, dynamics, spectral, explore, instruments;
        const auto previous = readResearch();
        const bool canResume = previous && previous->resumable();
        menu.addItem (1, "Resume saved session", canResume);
        menu.addItem (2, "End saved session", canResume);
        constexpr std::array budgets { 1, 4, 12 };
        for (int i = 0; i < int (budgets.size()); ++i)
        {
            const auto label = juce::String (budgets[i]) + (i == 0 ? " research round" : " research rounds");
            dynamics.addItem (10 + i, label);
            spectral.addItem (20 + i, label);
        }
        menu.addSubMenu ("Level-dependent processing", dynamics, ! canResume);
        menu.addSubMenu ("Spectral contrast", spectral, ! canResume);
        constexpr std::array populations { 16, 64, 256, 1024, 2048, 4096 };
        constexpr std::array durations { 1, 4, 12, -1 };
        for (int p = 0; p < int (populations.size()); ++p)
        {
            juce::PopupMenu duration, instrumentDuration;
            for (int d = 0; d < int (durations.size()); ++d)
            {
                const auto label = d == 3 ? juce::String ("Continuous") :
                    juce::String (durations[d]) + (d == 0 ? " generation" : " generations");
                duration.addItem (100 + 4 * p + d, label);
                instrumentDuration.addItem (200 + 4 * p + d, label);
            }
            explore.addSubMenu (juce::String (populations[p]) + " candidates", duration);
            instruments.addSubMenu (juce::String (populations[p]) + " candidates", instrumentDuration);
        }
        menu.addSubMenu ("Free Exploration", explore, ! canResume);
        menu.addSubMenu ("Instrument Discovery", instruments, ! canResume);
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (research), [safe, budgets, populations, durations] (int id)
        {
            if (safe == nullptr || ! safe->research.isEnabled() || id == 0) return;
            if (id >= 100)
            {
                const bool instrument = id >= 200;
                const int option = id - (instrument ? 200 : 100);
                if (option >= 0 && option < int(populations.size()) * 4)
                    safe->runResearch (durations[option % 4], sg::research::Objective::dynamics, false,
                                       populations[option / 4], instrument);
                return;
            }
            safe->runResearch (id >= 10 ? budgets[size_t (id % 10)] : 0,
                               id >= 20 ? sg::research::Objective::spectralContrast : sg::research::Objective::dynamics,
                               id == 2);
        });
    }

    void runResearch (int rounds, sg::research::Objective objective, bool abandon, int populationSize = 0,
                      bool instrument = false, int profile = 0,
                      std::optional<sg::vulkan::Backend> selectedBackend = {})
    {
        cancel = std::make_shared<std::atomic<bool>> (false);
        endResearch = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false); enableDiscovery (false); products.setEnabled (false);
        stop.setButtonText ("Pause"); stop.setEnabled (! abandon);
        const auto options = neuralOptions();
        auto compute = computeBudget();
        if (selectedBackend) compute.backend = *selectedBackend;
        const auto sr = proc.getSampleRate();
        const float rate = std::isfinite (sr) && sr >= 8000 && sr <= 384000 ? static_cast<float> (sr) : 48000.0f;
        const auto seed = static_cast<unsigned> (juce::Random::getSystemRandom().nextInt());
        juce::Component::SafePointer<DspLab> safe (this);
        metricsText.clear();
        setResult ("Opening the research session...");
        workQueue().addJob ([safe, token = cancel, end = endResearch, rounds, objective, abandon, options, compute, rate, seed, populationSize, instrument, profile]() mutable
        {
            const auto finish = [&] (const juce::String& result)
            {
                juce::MessageManager::callAsync ([safe, result]
                {
                    if (safe == nullptr) return;
                    safe->endResearch.reset();
                    safe->reload();
                    safe->evolve.setEnabled (true); safe->enableDiscovery (true); safe->products.setEnabled (true);
                    safe->stop.setEnabled (false); safe->stop.setButtonText ("Pause");
                    safe->setResult (result);
                });
            };
            struct SessionLock
            {
                juce::InterProcessLock lock { "OpenGrid Autonomous DSP Research" };
                const bool acquired = lock.enter (0);
                ~SessionLock() { if (acquired) lock.exit(); }
            } lock;
            if (! lock.acquired) { finish ("Another Open Grid instance is using the research session."); return; }
            auto previous = readResearch();
            if (researchFile().existsAsFile() && ! previous)
            {
                finish ("The saved research session is unreadable. Its file has been preserved.");
                return;
            }
            if (abandon)
            {
                if (! previous || ! previous->resumable()) { finish ("No paused session is available."); return; }
                previous->abandoned = true;
                finish (saveResearch (*previous) ? "Session ended. Saved discoveries are still available."
                                                 : "Could not update the saved session.");
                return;
            }
            ResearchSession state;
            if (rounds == 0 || (previous && previous->resumable()))
            {
                if (! previous || ! previous->resumable()) { finish ("No paused session is available."); return; }
                state = *previous;
            }
            else
            {
                state.id = juce::Uuid().toString();
                state.seed = seed; state.rate = rate; state.rounds = rounds; state.objective = objective;
                state.populationSize = populationSize;
                state.instrument = instrument;
                state.profile = profile;
                const auto oscillatorPolicy=folder().getChildFile("Oscillator Selection.txt");
                if(previous && previous->profile==6 && profile!=6 &&
                    !oscillatorPolicy.replaceWithText(juce::String(previous->policy.encode())))
                {
                    finish("Could not preserve oscillator learning before changing experiments.");
                    return;
                }
                if(previous && previous->instrument==instrument && ((previous->profile==6)==(profile==6)))
                    state.policy=previous->policy;
                else if(profile==6 && oscillatorPolicy.existsAsFile() &&
                    (oscillatorPolicy.getSize()>65536 || !state.policy.decode(oscillatorPolicy.loadFileAsString().toStdString())))
                {
                    finish("The saved oscillator selection data could not be read.");
                    return;
                }
                if (! saveResearch (state)) { finish ("Could not create the research checkpoint."); return; }
            }
            const auto status = [&state]
            {
                return (state.populationSize > 0
                        ? juce::String (state.profile == 6 ? "Oscillator Discovery, population " : state.instrument ? "Instrument Discovery, population " : "Free Exploration, population ")
                            + juce::String (state.populationSize)
                        : juce::String (sg::research::name (state.objective))) + ", seed " + juce::String (state.seed)
                    + "\nRounds " + juce::String (state.next) + "/" + (state.rounds == -1 ? juce::String("continuous") : juce::String (state.rounds))
                    + ", " + juce::String (state.measured) + " Bench evaluations, " + juce::String (state.saved) + " published"
                    + ", " + juce::String (state.duplicates) + " duplicates, "
                    + juce::String (state.measured - state.saved - state.duplicates) + " unpublished"
                    + ", " + juce::String (static_cast<int> (std::count_if (state.best.begin(), state.best.end(),
                                                [](double v) { return v >= 0; })))
                    + " occupied behavior cells.";
            };
            const auto catalog = sg::lab::discover();
            auto& gpu = gpuResearch();
            juce::String computeDetails;
            auto learner = readNeural();
            if (options.enabled) learner.setCapacity (options.capacity);
            bool learningWriteFailed = false;
            namespace osc = sg::discovery::graph::oscillator;
            const auto nativeSources = state.profile == 6 ? sg::product::sources() : std::vector<std::string>{};
            std::vector<sg::discovery::graph::Individual> inventions;
            if (state.profile == 6)
                for (const auto& entry : folder().findChildFiles (juce::File::findFiles, false, "*.sglab"))
                {
                    if (token->load()) break;
                    if (entry.getSize() > 128*1024*1024) continue;
                    const auto xml = juce::parseXML (entry);
                    sg::discovery::graph::Individual parent;
                    if (xml && sg::discovery::graph::decode (xml->getChildElementAllSubText ("OscillatorGenome", {}).toStdString(), parent)
                        && parent.graph.inputs.size()==1 && parent.graph.outputs.size()==1)
                        inventions.push_back (std::move (parent));
                }
            // live module architectures: the registry ecosystem, earlier discoveries as sources, persistent elites
            namespace om = osc::modules;
            om::Ecosystem eco;
            std::vector<om::Architecture> moduleElites;
            std::set<std::string> moduleTried;
            int moduleMaxNodes = 8;                    // adaptive graph size: grows with accepted, efficient discoveries
            // profiles: 6 Oscillator, 7 Filter; instrument sessions (Instrument) evolve voices; every other experiment
            // (DSP Algorithm 2, Effect 1, Free Exploration 0, Autonomous 5, neural 3, spectral 4) evolves effect graphs
            const auto graphKind = om::graphKindFor ((om::Experiment) std::clamp (state.profile, 0, 7), state.instrument);
            const bool filterResearch = graphKind == om::DiscoveryKind::filter;
            const bool graphResearch = graphKind == om::DiscoveryKind::voice;
            const bool effectResearch = graphKind == om::DiscoveryKind::effect;
            // V10 reference kernels are retained as a diagnostic, not as the search space.
            const auto referenceKind = graphResearch ? sg::nativeDiscovery::Kind::oscillator
                : filterResearch ? sg::nativeDiscovery::Kind::filter : sg::nativeDiscovery::Kind::effect;
            const double referenceScore = sg::nativeDiscovery::score ({ referenceKind, 0.5, 0.3 });
            const auto referenceNote = "\nV10 fixed-kernel reference (diagnostic only; not comparable to discovery fitness): "
                + juce::String (referenceScore, 6);

            std::vector<om::Architecture> filterElites;
            std::vector<sg::discovery::graph::Individual> filterGenomes;
            std::map<int, double> filterBest;
            om::Vocabulary vocabulary;                                  // module statistics + explored structures (persistent)
            const auto vocabularyFile = folder().getChildFile ("Graph Vocabulary.txt");
            if (vocabularyFile.existsAsFile()) vocabulary.load (vocabularyFile.loadFileAsString().toStdString());
            std::vector<om::Architecture> effectElites;
            std::set<std::string> effectTried;
            std::map<int, double> effectBest;
            om::Knowledge knowledge;                                    // persistent across sessions and experiments
            const auto knowledgeFile = folder().getChildFile ("Graph Knowledge.txt");
            if (knowledgeFile.existsAsFile()) knowledge.load (knowledgeFile.loadFileAsString().toStdString());
            if (graphResearch || effectResearch || filterResearch)
            {
                eco = om::scan();
                for (const auto& op : eco.processors) eco.weight[op.type] = vocabulary.weight (op.type);
                eco.envelope = simpleResearchEnvelope() ? om::Envelope::simple : om::Envelope::adhsr;
                for (const auto& file : codelib::list())
                {
                    if (token->load()) break;
                    if (! codelib::isScriptFile (file) || codelib::oscillatorNotes (file).isEmpty()) continue;
                    eco.scripts.push_back ({ "earlier discovery " + file.getFileNameWithoutExtension().toStdString(), file.loadFileAsString().toStdString() });
                }
                for (const auto& entry : folder().findChildFiles (juce::File::findFiles, false, "*.sglab"))
                {
                    if (token->load()) break;
                    if (entry.getSize() > 128*1024*1024) continue;
                    if (const auto xml = juce::parseXML (entry))
                        if (const auto arch = om::decode (xml->getChildElementAllSubText ("ModuleOscillator", {}).toStdString()))
                        {
                            auto typed = *arch;           // explicit kind; archives written before typed metadata are migrated once here
                            typed.kind = (int) om::migrateKind (arch->domain, xml->hasAttribute ("discoveryKind") ? xml->getIntAttribute ("discoveryKind", -1) : arch->kind,
                                                                xml->getStringAttribute ("name").toStdString() + " ");
                            (typed.kind == (int) om::DiscoveryKind::voice ? moduleElites : typed.kind == (int) om::DiscoveryKind::filter ? filterElites : effectElites).push_back (typed);
                            for (const auto& n : arch->nodes)                         // equations inside discoveries join the vocabulary
                                if (n.type == "equation" && eco.equations.size() < 512) eco.equations.push_back ({ "from " + xml->getStringAttribute ("name").toStdString(), n.script });
                            moduleTried.insert (om::encode (*arch));
                            eco.subsystems.push_back ({ xml->getStringAttribute ("name").toStdString(), om::encode (*arch) });   // hierarchical reuse
                        }
                    if (const auto xml = juce::parseXML (entry))
                    {
                        sg::discovery::graph::Individual genome;      // discovered equations become mathematical primitives
                        if (sg::discovery::graph::decode (xml->getChildElementAllSubText ("OscillatorGenome", {}).toStdString(), genome)
                            && genome.graph.inputs.size() == 1 && genome.graph.outputs.size() == 1 && eco.equations.size() < 256)
                            eco.equations.push_back ({ entry.getFileNameWithoutExtension().toStdString(), sg::discovery::graph::encode (genome) });
                    }
                }
                {
                    // operator distillation: recurring sub-expressions of the archive become new primitives
                    for (auto& op : om::distillOperators (eco.equations)) eco.equations.push_back (std::move (op));
                }
            }
            int recoveryAttempts = 0;
            int corrections = 0;
            const auto updateStage = [&] (const juce::String& message, bool repair = false)
            {
                const auto counters = "Generation " + juce::String (state.next + 1)
                    + "  |  Published " + juce::String (state.saved)
                    + "  |  Corrections " + juce::String (corrections);
                juce::MessageManager::callAsync ([safe, message, counters, repair]
                { if (safe != nullptr) safe->researchStage (message, counters, repair); });
            };
            // Research-worker only: repair a copy, never the active audio graph.
            // Every repaired candidate must pass the original evaluator again.
            std::array<std::array<unsigned, 3>, 3> repairSuccess {}, repairTrials {};
            const auto repairFile = folder().getChildFile ("Recovery Strategies.xml");
            if (auto xml = juce::parseXML (repairFile))
                for (int f = 0; f < 3; ++f) for (int k = 0; k < 3; ++k)
                {
                    const auto key = juce::String (f) + "_" + juce::String (k);
                    repairTrials[f][k] = (unsigned) juce::jlimit (0, 1000000, xml->getIntAttribute ("t" + key));
                    repairSuccess[f][k] = (unsigned) juce::jlimit (0, (int) repairTrials[f][k], xml->getIntAttribute ("s" + key));
                }
            std::array<unsigned, 3> invalidArchitecture {}, rejectedCorrection {};
            if (auto xml = juce::parseXML (repairFile))
                for (int f = 0; f < 3; ++f) { invalidArchitecture[f] = (unsigned) juce::jlimit (0, 1000000, xml->getIntAttribute ("invalid" + juce::String (f))); rejectedCorrection[f] = (unsigned) juce::jlimit (0, 1000000, xml->getIntAttribute ("rejected" + juce::String (f))); }
            const auto saveRepairs = [&]
            {
                juce::XmlElement xml ("RecoveryStrategies");
                for (int f = 0; f < 3; ++f) for (int k = 0; k < 3; ++k)
                {
                    const auto key = juce::String (f) + "_" + juce::String (k);
                    xml.setAttribute ("t" + key, (int) repairTrials[f][k]);
                    xml.setAttribute ("s" + key, (int) repairSuccess[f][k]);
                }
                for (int f = 0; f < 3; ++f)
                { xml.setAttribute ("invalid" + juce::String (f), (int) invalidArchitecture[f]); xml.setAttribute ("rejected" + juce::String (f), (int) rejectedCorrection[f]); }
                if (! repairFile.replaceWithText (xml.toString())) updateStage ("Recovery history could not be saved.");
            };
            const auto repairArchitecture = [&] (om::Architecture& arch, int family, auto&& validate)
            {
                const auto original = arch;
                std::array<int, 3> order { 0, 1, 2 };
                std::stable_sort (order.begin(), order.end(), [&] (int a, int b)
                {
                    return (1.0 + repairSuccess[family][a]) / (2.0 + repairTrials[family][a])
                         > (1.0 + repairSuccess[family][b]) / (2.0 + repairTrials[family][b]);
                });
                for (int strategy : order)
                {
                    if (token->load()) break;
                    auto candidate = original;
                    bool changed = false;
                    for (auto& edge : candidate.edges)
                    {
                        if (! std::isfinite (edge.amount)) { edge.amount = 0.0f; changed = true; }
                        if (edge.from < 0 || edge.from >= (int) candidate.nodes.size()) continue;
                        const auto role = candidate.nodes[(size_t) edge.from].role;
                        if (role == om::Role::feedback || (strategy == 1 && role == om::Role::modulator))
                        { edge.amount *= strategy == 2 ? 0.25f : 0.5f; changed = true; }
                    }
                    for (auto& node : candidate.nodes)
                        if (const auto* spec = om::specOf (node))
                            for (auto& setting : node.params)
                            {
                                if (setting.first < 0 || setting.first >= (int) spec->params.size()) continue;
                                const auto& param = spec->params[(size_t) setting.first];
                                const float old = setting.second;
                                float value = std::isfinite (old) ? std::clamp (old, param.minV, param.maxV) : param.defV;
                                if (! param.isChoice() && ! param.isInt && strategy != 0)
                                    value = param.defV + (value - param.defV) * (strategy == 1 ? 0.5f : 0.25f);
                                setting.second = value;
                                changed = changed || old != value;
                            }
                    if (! changed) continue;
                    if (! candidate.valid()) { ++invalidArchitecture[family]; continue; }
                    ++repairTrials[family][strategy]; ++corrections;
                    updateStage ("Correcting feedback, modulation and parameter stability...", true);
                    if (validate (candidate) && ! token->load())
                    {
                        ++repairSuccess[family][strategy];
                        saveRepairs();
                        arch = std::move (candidate);
                        updateStage ("Correction validated; resuming research...");
                        return true;
                    }
                    if (!token->load()) ++rejectedCorrection[family];
                }
                saveRepairs();
                updateStage ("Continuing research after rejected candidate...");
                return false;
            };
            while (state.resumable() && ! token->load())
            {
                updateStage (recoveryAttempts ? "Revalidating regenerated population on CPU..." : "Evolving and validating DSP candidates...", recoveryAttempts != 0);
                struct Discovery
                {
                    std::optional<sg::discovery::Candidate> equation;
                    std::optional<sg::lab::Candidate> topology;
                    std::optional<sg::bench::Report> graphReport;
                    juce::String graphDescription;
                    std::string graphScript, graphCpp, oscillatorTitle;
                    std::optional<sg::discovery::graph::Individual> invention;
                    std::vector<int> graphControls;
                    juce::String spectralPatchXml;
                    sg::research::Behavior selection, validation;
                    juce::String lineage;
                    std::optional<osc::modules::Architecture> moduleArch;
                    std::vector<std::pair<std::string, std::string>> standalone;   // host-independent C++ project
                };
                std::array<Discovery, sg::research::cellCount> winners;
                auto next = state;
                const auto consider = [&] (const auto& c, auto selection, auto validation, juce::String lineage = {},
                                          bool spectral = false)
                {
                    constexpr bool topology = std::is_same_v<std::decay_t<decltype (c)>, sg::lab::Candidate>;
                    ++next.measured;
                    if (options.enabled)
                    {
                        if constexpr (topology) learner.observe (c.graph, state.rate, c.report, options.steps);
                        else learner.observe (equationFingerprint (c.script, state.rate), equationFeatures (c.metrics),
                                              c.report, options.steps, true, equationMessages (c.program));
                    }
                    if (! sg::research::qualifies (selection, validation)) return false;
                    const int cell = sg::research::cellFor (selection, topology || spectral);
                    if (selection.contrast <= next.best[cell] + 0.25) return false;
                    double equivalence = 0;
                    juce::String extraBench;
                    if constexpr (! topology)
                    {
                        if (! sg::cpp::parse (c.cpp).ok()) return false;
                        const auto checked = sg::research::verifyExport (c.program, state.instrument, state.rate,
                            [&] { return token->load(); });
                        if (! checked.valid) return false;
                        equivalence = checked.maxError;
                        if (token->load()) return false;
                        const float alternateRate = state.rate < 75000 ? 96000.0f : 48000.0f;
                        const auto alternate = sg::bench::run (sg::research::scriptFactory (c.script), { alternateRate, true });
                        if (alternate.fails || alternate.results.empty() || token->load()) return false;
                        extraBench = "\nAdditional DSP Bench at " + juce::String (alternateRate, 0) + " Hz\n"
                            + juce::String (alternate.text());
                    }
                    next.best[cell] = selection.contrast;
                    auto& winner = winners[cell];
                    if constexpr (topology) winner.topology = c;
                    else winner.equation = c;
                    winner.selection = selection; winner.validation = validation;
                    winner.lineage = std::move (lineage);
                    if constexpr (! topology)
                        winner.lineage += "\nRaw Script versus FP64 genome, maximum sample error: "
                            + juce::String (equivalence, 9) + " (two rates, Trim at 0/1/2).\n" + extraBench;
                    return true;
                };
                const bool canRank = options.enabled && options.guidance && learner.ready();
                std::function<float (const sg::discovery::Program&, const sg::discovery::Metrics&)> rankEquation;
                std::function<float (const sg::lab::Graph&)> rankTopology, topologyInformation;
                if (canRank && learner.validatedRanking (true))
                    rankEquation = [&] (const auto& p, const auto& m)
                    {
                        const auto anchor = equationFeatures (m);
                        const auto messages = equationMessages (p);
                        return state.next % options.exploreEvery == 0 ? learner.information (anchor, messages)
                            : learner.priority (learner.embedding (anchor, messages));
                    };
                if (canRank && learner.validatedRanking())
                {
                    rankTopology = [&] (const auto& graph) { return learner.priority (graph, state.rate); };
                    topologyInformation = [&] (const auto& graph)
                    {
                        return learner.information (sg::lab::Neural::encode (graph, state.rate),
                                                     sg::lab::Neural::messagesFor (graph));
                    };
                }
                if (state.populationSize > 0)
                {
                    namespace ir = sg::discovery::graph;
                    const bool spectral = state.profile == 4 || (state.instrument || state.profile == 1
                        ? state.next % 2 != 0 : state.policy.spectral (state.next));
                    const auto researchObjective = spectral ? sg::research::Objective::spectralContrast : sg::research::Objective::dynamics;
                    const auto stopped = [&] { return token->load(); };
                    const auto features = [] (const ir::Genome& g, const ir::Fingerprint& m)
                    {
                        return sg::lab::Neural::Vector { float (g.instructions.size()) / 256.0f,
                            float (std::min (1.0, m.movement)), float (std::min (1.0, m.energy)), float (std::min (1.0, m.contrast / 24.0)) };
                    };
                    const auto messages = [&] (const ir::Genome& g)
                    {
                        using Model = sg::lab::Neural;
                        Model::Messages result;
                        for (const auto& n : g.instructions)
                        {
                            auto tag = Model::mixTag (Model::tag ("typed research graph"), int (n.kind));
                            tag = Model::mixTag (Model::mixTag (tag, int (n.op)), int (n.domain));
                            Model::message (result, Model::mixTag (Model::mixTag (tag, n.a), n.b));
                        }
                        if(state.profile==6)
                        {
                            const bool live=osc::recurrent(g);
                            const auto family=Model::tag(live?"oscillator recurrence":"harmonic projection");
                            Model::message(result,Model::mixTag(family,live?osc::substeps(g):1));
                            for(const auto& p:g.parameters)
                            {
                                const int span=int(std::clamp(std::log2(std::max(1e-8,p.maximum-p.minimum)),-16.0,16.0));
                                const int position=int(16*std::clamp((p.value-p.minimum)/std::max(1e-8,p.maximum-p.minimum),0.0,1.0));
                                Model::message(result,Model::mixTag(Model::mixTag(family,span+16),position));
                            }
                        }
                        return result;
                    };
                    const bool neuralGuide = canRank && learner.validatedRanking (true);
                    const auto seedFromScratch = [&](std::mt19937& rng)
                    {
                        const bool explore = rng() % 4 == 0;
                        const auto prior = [&] (sg::discovery::Op op)
                        { return sg::neuroevolution::Policy::estimate (state.policy.operators[size_t (op)]); };
                        auto candidate = ir::scratchSeed (rng, explore ? std::function<double(sg::discovery::Op)>{}
                            : std::function<double(sg::discovery::Op)> (prior));
                        if (! neuralGuide || explore) return candidate;
                        auto alternative = ir::neuralSeed (rng);
                        const auto probe = sg::research::scoutSignals (state.rate, state.seed, researchObjective);
                        const auto priority = [&](const ir::Genome& g)
                        {
                            const auto measured = ir::probe (g, probe);
                            return measured.valid ? learner.priority (learner.embedding (features (g, measured), messages (g))) : -1e6f;
                        };
                        return priority (alternative) > priority (candidate) ? std::move (alternative) : std::move (candidate);
                    };
                    const auto oscillatorSeed = [&](std::mt19937& rng, int id)
                    {
                        const auto foundation=rng()%6;
                        ir::Individual member { foundation==0 ? osc::resonantSeed(rng) : foundation==1 ? ir::neuralSeed(rng) : seedFromScratch(rng), id };
                        auto strategy = state.policy.oscillatorStrategy(rng);
                        if (strategy == 3) strategy = 0;          // live module architectures are bred separately (below)
                        if (strategy != 0)
                        {
                            std::set<std::string> modulesUsed;
                            auto modules = osc::moduleSeed(rng,nativeSources,catalog,modulesUsed);
                            if (modules.valid())
                            {
                                if (strategy==1) {member.graph=std::move(modules); member.dependencies=std::move(modulesUsed);}
                                else if(ir::crossover(member.graph,modules)) member.dependencies=std::move(modulesUsed);
                            }
                        }
                        member.dependencies.insert(member.dependencies.empty() ? "Strategy: equations" :
                            strategy==1 ? "Strategy: modules" : "Strategy: hybrid");
                        if (!inventions.empty() && rng()%4==0)
                        {
                            const auto& parent=inventions[rng()%inventions.size()];
                            if(ir::crossover(member.graph,parent.graph))
                            {
                                member.dependencies.insert(parent.dependencies.begin(),parent.dependencies.end());
                                member.dependencies.insert("Genome: "+typedFingerprint(parent.graph));
                            }
                        }
                        return member;
                    };
                    if (std::any_of (state.population.begin(), state.population.end(), [](const auto& member) { return ! member.graph.valid(); }))
                    {
                        ++corrections;
                        updateStage ("Replacing invalid typed genomes before evaluation...", true);
                        state.population.clear();
                    }
                    const auto generationStart = std::chrono::steady_clock::now();
                    auto generation = ir::evolve (state.population, state.populationSize, state.seed, state.next,
                        state.rate, researchObjective, state.instrument, stopped, [&] (const auto& g, const auto& m)
                        {
                            double prior=0; size_t count=0;
                            for(const auto& n:g.instructions) if(n.kind==ir::Kind::operation)
                            { prior+=sg::neuroevolution::Policy::estimate(state.policy.operators[size_t(n.op)]); ++count; }
                            const float learned=count?float(prior/count-0.5):0.0f;
                            if (! neuralGuide) return learned;
                            const auto x = features (g, m);
                            const auto edges = messages (g);
                            return learned + (state.next % options.exploreEvery == 0 ? learner.information (x, edges)
                                : learner.priority (learner.embedding (x, edges)));
                        }, [&](auto population, const auto& signal)
                        {
                            if(state.profile!=6) return sg::vulkan::scoreTyped(gpu.workerContext(),population,signal,compute,stopped);
                            sg::research::ScoutSignals phase;
                            for(size_t t=0;t<phase.size();++t) phase[t]=double(t)/phase.size();
                            sg::vulkan::NeuralCompute transforms(gpu.workerContext(),compute,stopped);
                            return sg::vulkan::scoreTyped(gpu.workerContext(),population,phase,compute,stopped,
                                [&](auto cycle){return osc::spectralFitness(osc::spectrumOf(std::move(cycle),
                                    [&](auto input,auto bins){return transforms.fft(input,bins);}));});
                        },
                        [&](const auto& graph)
                        {
                            return ! state.attempted.contains (typedFingerprint (graph));
                        }, state.profile == 2 ? 0.06 : 0.015,
                        state.profile == 5 ? std::function<ir::Genome(std::mt19937&)> (seedFromScratch)
                            : state.profile == 3 ? std::function<ir::Genome(std::mt19937&)> (ir::neuralSeed) : nullptr,
                        state.profile == 4 ? std::function<ir::Fingerprint(const ir::Genome&, const sg::research::ScoutSignals&)>
                            (ir::spectralFitness) : state.profile == 6 ? std::function<ir::Fingerprint(const ir::Genome&, const sg::research::ScoutSignals&)>(osc::fitness) : nullptr,
                        state.profile == 6 ? std::function<ir::Individual(std::mt19937&, int)>(oscillatorSeed) : nullptr);
                    if (stopped()) break;
                    if (generation.population.size() != size_t (state.populationSize))
                    {
                        if (++recoveryAttempts > 2)
                        {
                            finish (status() + "\nCould not advance the typed population after recovery. Last checkpoint preserved.");
                            return;
                        }
                        ++corrections;
                        updateStage ("Rebuilding incomplete population with fresh genomes on CPU...", true);
                        state.population.clear();
                        compute.backend = sg::vulkan::Backend::cpu;
                        continue;
                    }
                    const auto training = sg::research::scoutSignals (state.rate, state.seed ^ 0x4f38123bu, researchObjective);
                    const auto validationProbe = sg::research::scoutSignals (state.rate, state.seed ^ 0xab812b3fu,
                        spectral ? sg::research::Objective::dynamics : sg::research::Objective::spectralContrast);
                    for (const auto& item : generation.shortlist)
                    {
                        if (stopped()) break;
                        if (! next.attempted.insert (typedFingerprint (item.graph)).second) continue;
                        if (next.attempted.size() > 8192) next.attempted.erase (next.attempted.begin());
                        const auto simplified = ir::distill (item.graph, training, validationProbe, stopped);
                        const auto assess = [&] (const ir::Genome& graph)
                        {
                            if (stopped()) return false;
                            if (state.profile == 6)
                            {
                                auto candidate=graph;
                                ir::prune(candidate);
                                const bool live=osc::recurrent(candidate);
                                if(live && !candidate.parameters.empty())
                                    ir::refineNeural(candidate,training,stopped,[&](auto& g,auto input,auto target)
                                        {return sg::vulkan::refineRecurrent(gpu.workerContext(),g,input,target,compute,stopped);});
                                const auto signature=typedFingerprint(candidate);
                                auto product=live ? osc::liveProduct(candidate,signature,training,validationProbe)
                                                  : osc::harmonicProduct(candidate,signature);
                                if(!product || stopped() || !sg::cpp::parse(product->cpp).ok()) return false;
                                auto compiled=sg::script::compile(product->script);
                                if(!compiled->ok() || !sg::script::checkRuntime(*compiled,state.rate).issues.empty()) return false;
                                const auto factory=sg::research::scriptFactory(product->script);
                                const auto startTime=std::chrono::steady_clock::now();
                                const auto a=osc::measure(factory,state.rate,state.seed,!live,stopped);
                                const auto b=osc::measure(factory,state.rate<75000?96000.f:44100.f,state.seed+3,!live,stopped);
                                if(stopped()) return false;
                                ++next.measured;
                                const auto folding=live?osc::foldingPower(candidate,stopped):std::optional<double>(std::max(a.aliasFraction,b.aliasFraction));
                                bool pass=folding && *folding<0.0001 && a.behavior.valid && b.behavior.valid &&
                                    sg::research::verifyVoiceIsolation(factory,state.rate,stopped);
                                // Verify controls on the emitted voice, including joint corners.
                                for(size_t position=0;pass && position<product->controls.size()+2 && !product->controls.empty();++position)
                                {
                                    const auto sweep=[&]
                                    {
                                        auto n=factory();
                                        if(!n) return n;
                                        for(size_t j=0;j<product->controls.size();++j)
                                        {
                                            int index=product->controls[j];
                                            if(position>=product->controls.size() || j==position)
                                            {
                                                const auto& range=n->spec.params[size_t(index)];
                                                n->setParam(index,position==product->controls.size()?range.minV:range.maxV);
                                            }
                                        }
                                        n->snapSmoothing();
                                        return n;
                                    };
                                    pass=osc::measure(sweep,state.rate,state.seed+1,!live,stopped).behavior.valid;
                                }
                                if(pass) pass=osc::sustainedModulation(factory,state.rate,stopped);
                                sg::bench::Report report;
                                report.generator=true;
                                report.nsPerSample=float(std::max(a.nanosecondsPerSample,b.nanosecondsPerSample));
                                report.aliasDb=float(10*std::log10(std::max(1e-16,folding.value_or(1.0))));
                                report.add("Oscillator","CPU note, modulation and voice isolation probes",pass?"passed":"rejected",
                                           pass?sg::bench::Pass:sg::bench::Fail);
                                report.add("Performance","CPU validation wall time (ms)",std::to_string(
                                    std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-startTime).count()),sg::bench::Info);
                                if(options.enabled) learner.observe(equationFingerprint(product->script,state.rate),
                                    features(candidate,osc::fitness(candidate,training)),report,options.steps,true,messages(candidate));
                                if(!pass) return false;
                                const int cell=sg::research::cellFor(a.behavior,live);
                                const double quality=std::min(a.behavior.contrast,b.behavior.contrast);
                                // MAP-Elites: a cell is only replaced by a better oscillator (also across generations)
                                if(quality<=next.best[cell]) return false;
                                auto& w=winners[cell];
                                // English documentation from the genome, the generated code, the lineage and the measurements
                                osc::DocInputs doc;
                                doc.genome=&candidate; doc.product=&*product; doc.live=live; doc.a=a; doc.b=b;
                                doc.rateA=state.rate; doc.rateB=state.rate<75000?96000.f:44100.f; doc.folding=folding;
                                doc.nsPerSample=report.nsPerSample; doc.lineage=item.dependencies; doc.fingerprint=signature;
                                const auto inventedName=osc::inventName(doc);
                                for(auto* code:{&product->script,&product->cpp})
                                    for(size_t at=code->find(product->title);at!=std::string::npos;at=code->find(product->title,at+inventedName.size()))
                                        code->replace(at,product->title.size(),inventedName);
                                const std::string notes=osc::document(doc,inventedName);
                                w.graphReport=report; w.graphScript=product->script; w.graphCpp=product->cpp;
                                w.oscillatorTitle=inventedName; w.graphControls=product->controls;
                                w.selection=a.behavior; w.validation=b.behavior;
                                w.graphDescription=juce::String(notes).replace("\n//\n// ","\n\n").replace("\n// ","\n");
                                for(const auto& parent:item.dependencies) w.graphDescription+="\nResearch ancestor: "+juce::String(parent)+".";
                                w.graphScript+="\n// Oscillator Research: "+notes+"\n";
                                w.graphCpp+="\n// Oscillator Research: "+notes+"\n";
                                w.invention=item; w.invention->graph=candidate;
                                w.lineage="\nOscillatorGenome "+juce::String(ir::encode(*w.invention))+"\n";
                                for(auto& child:generation.population) if(child.id==item.id) child.graph=candidate;
                                next.best[cell]=quality;
                                return true;
                            }
                            const bool bins = state.profile == 4;
                            const bool scratch = state.profile == 5;
                            auto trainable = graph;
                            if (state.profile == 3 || (scratch && ! trainable.parameters.empty()))
                            {
                                ir::prune (trainable);
                                const bool hasActivation = std::any_of (trainable.instructions.begin(),
                                    trainable.instructions.end(), [](const auto& op)
                                    {
                                        return op.kind == ir::Kind::operation
                                            && (op.op == sg::discovery::Op::saturate || op.op == sg::discovery::Op::sine);
                                    });
                                if (state.profile == 3 && (trainable.parameters.empty() || ! hasActivation)) return false;
                                if (hasActivation) ir::refineNeural (trainable, training, stopped,
                                    [&](auto& candidate, auto input, auto target)
                                    { return sg::vulkan::refineRecurrent (gpu.workerContext(), candidate, input, target, compute, stopped); });
                            }
                            if (scratch)
                            {
                                const auto raw = ir::probe (trainable, validationProbe);
                                if (! raw.valid || raw.contrast < 0.1 || ! ir::safeScratch (trainable, stopped)) return false;
                            }
                            const auto programGraph = scratch ? ir::guardedScratch (trainable)
                                : bins ? ir::spectralMask (trainable, true) : std::optional<ir::Genome> (trainable);
                            if (! programGraph || stopped()) return false;
                            const auto script = ir::source (*programGraph, false, state.instrument, bins);
                            const auto cpp = ir::source (*programGraph, true, state.instrument, bins);
                            if (! script || ! cpp || ! sg::cpp::parse (*cpp).ok()) return false;
                            const auto compiled = sg::script::compile (*script);
                            if (! compiled->ok() || ! sg::script::checkRuntime (*compiled, state.rate).issues.empty()) return false;
                            sg::bench::Factory factory = sg::research::scriptFactory (*script);
                            juce::String spectralPatchXml;
                            if (bins)
                            {
                                const auto patch = ir::spectralPatch (*script, state.rate);
                                if (! patch) return false;
                                spectralPatchXml = sgio::patchToXml (*patch)->toString();
                                factory = [source = *script, rate = state.rate]() -> std::unique_ptr<sg::Node>
                                {
                                    auto fresh = ir::spectralPatch (source, rate);
                                    if (! fresh) return {};
                                    return std::make_unique<sg::lab::BenchGraph> (std::move (*fresh));
                                };
                            }
                            const auto report = sg::bench::run (factory, { state.rate, true });
                            ++next.measured;
                            if (options.enabled)
                                learner.observe (equationFingerprint (*script, state.rate), features (graph, ir::probe (graph, training)),
                                    report, options.steps, true, messages (graph));
                            if (report.fails || report.results.empty() || stopped()) return false;
                            const auto measure = [&](unsigned seed)
                            {
                                return state.instrument ? sg::research::measureInstrument (factory, state.rate, seed)
                                    : sg::research::measure (factory, state.rate, seed, researchObjective);
                            };
                            const auto selection = measure (state.seed);
                            const auto validation = measure (state.instrument ? (state.seed % 7 + 3) % 7
                                : sg::research::roundSeed (state.seed, state.next, true));
                            const auto qualifies = [bins](const auto& a, const auto& b)
                            {
                                return sg::research::qualifies (a, b)
                                    || (bins && a.valid && b.valid && std::min (a.difference, b.difference) >= 0.12);
                            };
                            if (! qualifies (selection, validation)) return false;
                            const double fitness = selection.contrast + (bins ? 6.0 * selection.difference : 0.0);
                            const int cell = sg::research::cellFor (selection, spectral && ! state.instrument);
                            if (winners[cell].graphReport && fitness <= next.best[cell]) return false;
                            const float secondRate = state.rate < 75000 ? 96000.0f : 48000.0f;
                            if (bins)
                            {
                                const auto alternate = sg::bench::run (factory, { secondRate, true });
                                if (alternate.fails || alternate.results.empty() || ! qualifies (
                                        selection, sg::research::measure (factory, secondRate, state.seed ^ 103u, researchObjective)))
                                    return false;
                            }
                            else if (! ir::verifyGenerated (*programGraph, factory, state.rate, state.instrument, stopped)
                                     || ! ir::verifyGenerated (*programGraph, factory, secondRate, state.instrument, stopped)
                                     || (state.instrument && ! sg::research::verifyVoiceIsolation (factory, state.rate, stopped))) return false;
                            if (state.profile == 3 || scratch)
                                for (auto& member : generation.population)
                                    if (member.id == item.id) member.graph = trainable;
                            auto& winner = winners[cell];
                            next.best[cell] = fitness;
                            winner.graphReport = report;
                            auto activeGraph = trainable;
                            ir::prune (activeGraph);
                            const auto has = [&](sg::discovery::Op op)
                            {
                                return std::any_of (activeGraph.instructions.begin(), activeGraph.instructions.end(),
                                    [&](const auto& step) { return step.kind == ir::Kind::operation && step.op == op; });
                            };
                            auto& description = winner.graphDescription;
                            description = bins ? "Spectral effect that changes the gain and phase of FFT bins and blends in earlier frames."
                                : state.instrument ? "MIDI instrument that generates tones from note-driven phase signals."
                                : "Audio processor that reshapes the incoming signal.";
                            if (has (sg::discovery::Op::fold)) description += " It folds the waveform back at its turning points.";
                            if (has (sg::discovery::Op::saturate)) description += " It uses smooth saturation to bend the waveform.";
                            if (has (sg::discovery::Op::sine) || has (sg::discovery::Op::phaseSine))
                                description += " Sine functions shape the signal.";
                            if (has (sg::discovery::Op::divide))
                                description += " Protected division regularizes the denominator near zero.";
                            if (has (sg::discovery::Op::leaky))
                                description += " A leaky integrator combines the current sample with stored state.";
                            if (has (sg::discovery::Op::differenceTime))
                                description += " A first difference subtracts the previous sample.";
                            if (std::any_of (activeGraph.instructions.begin(), activeGraph.instructions.end(), [](const auto& step)
                                { return step.kind == ir::Kind::history || (step.kind == ir::Kind::operation && sg::discovery::stateful (step.op)); }))
                                description += " Its response depends on earlier samples.";
                            if (scratch) description += " A DC blocker and a soft output ceiling protect the output.";
                            description += state.instrument ? " Across the test notes, the measured level contrast was "
                                : " Across the test signals, the measured gain contrast was ";
                            description += juce::String (std::min (selection.contrast, validation.contrast), 1) + " dB.";
                            winner.graphScript = *script;
                            winner.graphCpp = *cpp;
                            winner.spectralPatchXml = spectralPatchXml;
                            winner.graphControls = ir::salientParameters (trainable, training, validationProbe);
                            if (state.instrument)
                                for (auto& index : winner.graphControls) ++index;
                            winner.selection = selection;
                            winner.validation = validation;
                            winner.lineage = "\nTyped genome " + juce::String (item.id) + ", parents "
                                + juce::String (item.parentA) + " / " + juce::String (item.parentB)
                                + ", operators " + juce::String (int (graph.instructions.size()))
                                + ", parameters " + juce::String (int (graph.parameters.size()))
                                + (bins ? ". Full STFT patch measured at two rates.\n" : ". Script matched FP64 at two rates.\n");
                            if (graph.instructions.size() < item.graph.instructions.size())
                                winner.lineage += "Original genome: " + juce::String (ir::encode (item)) + "\n";
                            return true;
                        };
                        const bool accepted = (simplified && assess (*simplified)) || assess (item.graph);
                        if (! stopped())
                        {
                            if(state.profile==6)
                            {
                                constexpr std::array<const char*,3> strategies{"Strategy: equations","Strategy: modules","Strategy: hybrid"};
                                for(size_t i=0;i<strategies.size();++i)
                                    if(item.dependencies.contains(strategies[i])) next.policy.observeOscillatorStrategy(i,accepted);
                            }
                            next.policy.observeHypothesis (spectral, accepted);
                            std::array<bool,int(sg::discovery::Op::count)> seen{};
                            for(const auto& n:item.graph.instructions)
                                if(n.kind==ir::Kind::operation) seen[size_t(n.op)]=true;
                            next.policy.observeTypedOperators(seen,accepted);
                        }
                    }
                    next.policy.observeCost(spectral, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - generationStart).count() / std::max(1, generation.measured));
                    juce::String moduleSummary;
                    if (graphResearch && ! stopped())
                    {
                        // LIVE MODULE ARCHITECTURES: real modules with their own state, run sample by sample through the engine
                        for (const auto& w : winners)
                            if (! w.graphScript.empty() && ! w.oscillatorTitle.empty() && ! w.moduleArch)
                                eco.scripts.push_back ({ "this run: " + w.oscillatorTitle, w.graphScript });
                        std::mt19937 mrng (state.seed ^ unsigned (state.next * 2654435761u));
                        eco.motifs = om::distill (moduleElites);                                     // structural distillation
                        sg::hybrid::Spectra spectra (compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute, stopped);
                        const int trials = next.policy.oscillatorStrategy (mrng) == 3 ? 4 : 1;          // learned share of the compute
                        int moduleMeasured = 0, moduleAccepted = 0;
                        // proposals: adaptive mutation policy + learned ranking + structural novelty, then one batched
                        // Vulkan pass over the GPU regions (equation nodes) of all of them before any CPU rendering
                        // oscillator mathematics from scratch: fresh phase equations (harmonic phase products, recursive
                        // feedback, nonlinear shaping) join the vocabulary each generation
                        for (int k = 0; k < 2; ++k)
                        {
                            const auto g = om::randomOscillatorGenome (mrng);
                            if (g.valid()) eco.equations.push_back ({ "invented phase equation", om::encodeGenome (g) });
                        }
                        // neural architecture evolution: a recurrent network on phase features, topology / activations / recurrence
                        // mutated from the best earlier network, weights trained by an evolution strategy in batched evaluations
                        {
                            sg::research::ScoutSignals phaseRamp {};
                            for (size_t i = 0; i < phaseRamp.size(); ++i) phaseRamp[i] = std::fmod (i * 3.0 / phaseRamp.size(), 1.0);
                            om::NeuralSpec net = om::randomNeural (mrng, true);
                            for (auto it = eco.equations.rbegin(); it != eco.equations.rend(); ++it)
                                if (const auto earlier = om::NeuralSpec::decode (it->first); earlier && earlier->phaseInput) { net = om::mutateNeural (*earlier, mrng); break; }
                            size_t gpuRows = 0;
                            net = om::optimizeWeights (net, phaseRamp, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute,
                                                       [] (const sg::discovery::graph::Fingerprint& f) { return f.energy > 2.0 ? -1.0 : f.movement + 0.2 * std::min (f.energy, 0.5); },
                                                       mrng, stopped, 4, 15, &gpuRows);
                            const auto g = om::compileNeural (net);
                            if (g.valid()) eco.equations.push_back ({ net.encode(), om::encodeGenome (g) });
                        }
                        if (eco.equations.size() > 512) eco.equations.erase (eco.equations.begin(), eco.equations.begin() + (long) (eco.equations.size() - 512));
                        const auto proposals = om::propose (moduleElites, eco, mrng, trials, moduleMaxNodes, knowledge, 0);
                        std::vector<om::Architecture> proposed; for (const auto& p : proposals) proposed.push_back (p.arch);
                        const auto screened = om::gpu::prescreen (proposed, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute, stopped);
                        for (size_t t = 0; t < proposals.size() && ! stopped(); ++t)
                        {
                            om::Architecture arch = proposals[t].arch;
                            arch.kind = (int) om::DiscoveryKind::voice;
                            const auto embedded = om::embedding (arch);
                            if (! screened.keep[t]) { knowledge.ranker[0].learn (embedded, 0.0); knowledge.policy[0].reward (proposals[t].op, 0.0); continue; }
                            if (! arch.valid() || vocabulary.seen (arch) || ! moduleTried.insert (om::encode (arch)).second) continue;
                            if (moduleTried.size() > 65536) moduleTried.erase (moduleTried.begin());
                            bool accepted = false;
                            [&]
                            {
                                const auto factory = om::factory (arch, state.rate);
                                {
                                    auto probe = factory();
                                    auto* voice = probe ? dynamic_cast<om::PatchVoice*> (probe.get()) : nullptr;
                                    if (voice == nullptr) return;
                                    voice->prepare (state.rate);
                                    if (! voice->compiled()) return;
                                }
                                ++moduleMeasured; ++next.measured;
                                // sidebands / chaos / feedback are intentional: pitch-exact periodicity is only demanded of plain chains
                                const bool periodic = arch.count (om::Role::modulator) == 0 && arch.count (om::Role::source) == 1 && arch.count (om::Role::feedback) == 0;
                                const float rateB = state.rate < 75000 ? 96000.f : 44100.f;
                                const auto startTime = std::chrono::steady_clock::now();
                                auto a = osc::measure (factory, state.rate, state.seed, periodic, stopped);
                                auto b = osc::measure (factory, rateB, state.seed + 3, periodic, stopped);
                                if (! stopped() && (! a.behavior.valid || ! b.behavior.valid))
                                    repairArchitecture (arch, 0, [&] (const auto& candidate)
                                    {
                                        const auto repaired = om::factory (candidate, state.rate);
                                        auto first = osc::measure (repaired, state.rate, state.seed, periodic, stopped);
                                        auto second = osc::measure (repaired, rateB, state.seed + 3, periodic, stopped);
                                        if (! first.behavior.valid || ! second.behavior.valid) return false;
                                        a = std::move (first); b = std::move (second); return true;
                                    });
                                if (stopped() || ! a.behavior.valid || ! b.behavior.valid) return;
                                // real-time suitability: graphs grow only while they stay affordable
                                const double ns = std::max (a.nanosecondsPerSample, b.nanosecondsPerSample);
                                if (ns > 8000.0) { moduleMaxNodes = std::max (4, moduleMaxNodes - 1); return; }
                                auto alias = om::aliasing (arch, state.rate, stopped);
                                std::string aaStrategy;
                                if (! alias.ok || ! om::antiAlias (arch, state.rate, 0.002, stopped, alias, aaStrategy)) return;
                                const auto checked = om::factory (arch, state.rate);           // with the chosen anti-aliasing
                                double movement = 0;
                                if (! om::longTermStable (checked, state.rate, stopped, &movement)
                                    || ! osc::sustainedModulation (checked, state.rate, stopped)
                                    || ! sg::research::verifyVoiceIsolation (checked, state.rate, stopped)
                                    || ! om::noteDurations (checked, state.rate)) return;
                                const int cell = sg::research::cellFor (a.behavior, true);
                                const double quality = std::min (a.behavior.contrast, b.behavior.contrast);
                                if (quality <= next.best[cell]) return;
                                auto controls = om::discoverControls (arch, state.rate, stopped, 6, &spectra);
                                if (stopped()) return;
                                // only dimensions that stay continuous under audio-rate modulation are exposed
                                controls.erase (std::remove_if (controls.begin(), controls.end(), [&] (const om::Control& c)
                                                { return ! om::continuousUnderModulation (arch, c, state.rate); }), controls.end());
                                // the whole pitch range, audio-rate FM / PM and parameter modulation (bounded chaos allowed)
                                if (! om::voiceRanges (arch, {}, state.rate, periodic, stopped).empty()) return;
                                auto presets = om::presetsFor (arch, controls);
                                presets.erase (std::remove_if (presets.begin() + 1, presets.end(), [&] (const auto& p) { return ! om::validPreset (arch, controls, p, state.rate); }), presets.end());
                                const auto tag = juce::String::toHexString ((juce::int64) std::hash<std::string>{} (om::shape (arch))).substring (0, 6).toStdString();
                                const auto title = om::inventName (arch, std::max (a.spectralChange, b.spectralChange), a.behavior.contrast / 4, tag);
                                auto built = om::build (arch, state.rate, 8);
                                if (! built.ok) return;
                                built.patch.name = title;
                                // single-file code: composed Script (verified against the live graph), C++ from its register program
                                om::Export exported;
                                double exportError = 0;
                                for (const int delay : { 1, std::max (1, built.patch.settings.blockSize) })
                                {
                                    exported = om::compileScript (arch, built.patch, built.nodeIds, controls, title, delay);
                                    if (! exported.ok) break;
                                    if (om::exportMatches (checked, exported.script, state.rate, &exportError)) break;
                                    exported.ok = false;
                                    exported.why = "the composed Script differs from the live graph (max sample error " + std::to_string (exportError) + ")";
                                }
                                std::string cppWhy, nativeWhy;
                                if (exported.ok) exported.cpp = om::toCpp (exported.script, title, cppWhy);
                                auto native = om::nativeModule (arch, title, controls, nativeWhy);   // exact composition of the modules
                                std::string standaloneWhy;
                                auto standalone = om::standaloneProject (arch, title, controls, standaloneWhy);   // runs without the host
                                attachModulePanel (built, arch, controls, title, presets);
                                sg::bench::Report report;
                                report.generator = true;
                                report.nsPerSample = float (std::max (a.nanosecondsPerSample, b.nanosecondsPerSample));
                                report.aliasDb = float (10 * std::log10 (std::max (1e-16, alias.aliasing)));
                                report.add ("Oscillator", "Live graph: notes, FM, 6 s stability, voice isolation, alias probes at 3 pitches with and without FM", "passed", sg::bench::Pass);
                                report.add ("Oscillator", "Aliasing (folded content) / divergence (not aliasing)", std::to_string (alias.aliasing) + " / " + std::to_string (alias.divergence), sg::bench::Info);
                                report.add ("Oscillator", "Anti-aliasing", aaStrategy, sg::bench::Info);
                                report.add ("Code", "Script export", exported.ok ? std::string ("verified against the graph") : exported.why, exported.ok ? sg::bench::Pass : sg::bench::Info);
                                report.add ("Code", "C++ export", ! exported.cpp.empty() ? std::string ("self-contained, generated from the verified Script")
                                            : ! native.empty() ? std::string ("native composition of the registered modules (exact)") : nativeWhy, ! exported.cpp.empty() || ! native.empty() ? sg::bench::Pass : sg::bench::Info);
                                report.add ("Oscillator", "Aliasing uncertain / reference agreement", std::to_string (alias.uncertain) + " / " + std::to_string (alias.confidence), sg::bench::Info);
                                report.add ("Code", "Standalone C++ project", standalone.empty() ? standaloneWhy : std::string ("Open Grid engine sources, no host"), standalone.empty() ? sg::bench::Info : sg::bench::Pass);
                                report.add ("Compute", "Backends", om::capability (arch, &spectra).summary + "; GPU pre-screen " + std::to_string (screened.gpuNodes) + " equation nodes on Vulkan, "
                                            + std::to_string (screened.cpuNodes) + " nodes on CPU", sg::bench::Info);
                                report.add ("Performance", "CPU validation wall time (ms)", std::to_string (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - startTime).count()), sg::bench::Info);
                                const auto notes = om::document (arch, title, a, b, state.rate, rateB, alias, aaStrategy, movement, controls, report.nsPerSample, exported, cppWhy,
                                                                 native.empty() ? nativeWhy : std::string(), &spectra, standalone.empty() ? standaloneWhy : std::string());
                                if (! native.empty()) native = om::nativeModule (arch, title, controls, nativeWhy, notes);   // with its English description (SG_HELP)
                                auto& w = winners[size_t (cell)];
                                w = Discovery {};
                                w.graphReport = report;
                                w.spectralPatchXml = sgio::patchToXml (built.patch)->toString();
                                w.oscillatorTitle = title;
                                w.graphDescription = juce::String (notes).replace ("\n//\n// ", "\n\n").replace ("\n// ", "\n");
                                if (exported.ok) w.graphScript = exported.script + "\n// Oscillator Research: " + notes + "\n";
                                if (! exported.cpp.empty()) w.graphCpp = exported.cpp + "\n// Oscillator Research: " + notes + "\n";
                                else if (! native.empty()) w.graphCpp = native + "\n// Oscillator Research: " + notes + "\n";
                                w.lineage = "\nModuleOscillator " + juce::String (om::encode (arch)) + "\n";
                                w.moduleArch = arch;
                                w.standalone = std::move (standalone);
                                w.selection = a.behavior; w.validation = b.behavior;
                                next.best[cell] = quality;
                                accepted = true;
                                eco.subsystems.push_back ({ title, om::encode (arch) });
                                moduleMaxNodes += (int) arch.nodes.size() + 2 > moduleMaxNodes ? 2 : 0;   // successful large graphs widen the space
                            }();
                            if (! stopped())
                            {
                                vocabulary.record (arch, accepted);
                                next.policy.observeOscillatorStrategy (3, accepted);
                                knowledge.ranker[0].learn (embedded, accepted ? 1.0 : 0.0);
                                knowledge.policy[0].reward (proposals[t].op, accepted ? 1.0 : 0.0);
                            }
                            moduleAccepted += accepted;
                        }
                        knowledge.recordProgress ((int) om::DiscoveryKind::voice, moduleMeasured, moduleAccepted);
                        moduleSummary = "\nLive module architectures: " + juce::String (moduleMeasured) + " measured, " + juce::String (moduleAccepted)
                            + " accepted (ecosystem: " + juce::String ((int) eco.sources.size()) + " sources, " + juce::String ((int) eco.processors.size())
                            + " processors, " + juce::String ((int) eco.modulators.size()) + " modulators, " + juce::String ((int) eco.scripts.size()) + " Script sources, "
                            + juce::String ((int) eco.motifs.size()) + " distilled motifs; voices on CPU, analysis " + juce::String (spectra.report()) + "); "
                            + juce::String (knowledge.trend ((int) om::DiscoveryKind::voice)) + ".";
                    }
                    next.population = generation.population;
                    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - generationStart).count();
                    computeDetails = "\nLatest generation: " + juce::String (generation.measured)
                        + " typed graphs scored (" + juce::String (generation.gpuMeasured) + " Vulkan), "
                        + juce::String (generation.cells) + " occupied cells, " + juce::String (seconds, 1) + " s"
                        + (seconds > 0 ? ", " + juce::String (generation.measured / seconds, 1) + " candidates/s." : ".");
                    computeDetails += moduleSummary;
                }
                else sg::research::runRound (state.seed, state.next, state.rate, state.objective, catalog,
                    [&] { return token->load(); }, consider, consider, rankEquation, rankTopology,
                    options.exploreEvery, topologyInformation, [&] (auto programs, const auto& signals)
                    {
                        auto scores = gpu.rankAll (programs, signals, compute, [&] { return token->load(); });
                        computeDetails = "\n\n" + gpuReport (gpu, compute, true);
                        return scores;
                    });
                if (token->load()) break;
                // EFFECT GRAPHS: autonomous effect architectures evaluated with internally generated stimuli
                if (effectResearch && ! token->load())
                {
                    const auto stoppedFx = [&] { return token->load(); };
                    std::mt19937 erng (state.seed ^ unsigned (state.next * 40503u + 7u));
                    eco.motifs = om::distill (effectElites);
                    {
                        // a trained recurrent neural processor joins the vocabulary (usable by every experiment)
                        sg::research::ScoutSignals noise {};
                        for (size_t i = 0; i < noise.size(); ++i) noise[i] = 0.5 * om::noiseSample ((int64_t) i);
                        auto net = om::randomNeural (erng, false);
                        for (auto it = eco.equations.rbegin(); it != eco.equations.rend(); ++it)
                            if (const auto earlier = om::NeuralSpec::decode (it->first); earlier && ! earlier->phaseInput) { net = om::mutateNeural (*earlier, erng); break; }
                        net = om::optimizeWeights (net, noise, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute,
                                                   [] (const sg::discovery::graph::Fingerprint& f) { return f.energy > 2.0 ? -1.0 : std::min (f.contrast, 2.0) + f.movement; }, erng, stoppedFx);
                        if (const auto g = om::compileNeural (net); g.valid()) eco.equations.push_back ({ net.encode(), om::encodeGenome (g) });
                    }
                    const auto proposals = om::propose (effectElites, eco, erng, 3, moduleMaxNodes, knowledge, 1);
                    std::vector<om::Architecture> proposed; for (const auto& p : proposals) proposed.push_back (p.arch);
                    const auto screened = om::gpu::prescreen (proposed, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute, stoppedFx);
                    int fxMeasured = 0, fxAccepted = 0;
                    for (size_t t = 0; t < proposals.size() && ! token->load(); ++t)
                    {
                        auto arch = proposals[t].arch;
                        arch.kind = (int) om::DiscoveryKind::effect;
                        const auto embedded = om::embedding (arch);
                        bool ok = false;
                        if (screened.keep[t] && ! vocabulary.seen (arch) && effectTried.insert (om::encode (arch)).second)
                        {
                            ++fxMeasured; ++next.measured;
                            auto effectProfile = om::evaluateEffect (arch, state.rate, stoppedFx, knowledge.effectFingerprints);
                            if (! effectProfile.ok && (effectProfile.failure == "unbounded output" || effectProfile.failure == "runaway tail"))
                                repairArchitecture (arch, 1, [&] (const auto& candidate)
                                {
                                    auto result = om::evaluateEffect (candidate, state.rate, stoppedFx, knowledge.effectFingerprints);
                                    if (! result.ok) return false;
                                    effectProfile = std::move (result); return true;
                                });
                            const int slot = effectProfile.cell % sg::research::cellCount;
                            auto& w = winners[(size_t) slot];
                            if (effectProfile.ok && effectProfile.quality > effectBest[effectProfile.cell] && ! w.topology && ! w.equation && ! w.graphReport)
                            {
                                const auto tag = juce::String::toHexString ((juce::int64) std::hash<std::string>{} (om::shape (arch))).substring (0, 6).toStdString();
                                const auto title = om::inventEffectName (arch, effectProfile, tag);
                                auto built = om::build (arch, state.rate, 1);
                                if (built.ok)
                                {
                                    built.patch.name = title;
                                    std::string nativeWhy, standaloneWhy;
                                    const auto native = om::nativeModule (arch, title, {}, nativeWhy);
                                    auto standalone = om::standaloneProject (arch, title, {}, standaloneWhy);
                                    sg::bench::Report report;
                                    report.generator = true;
                                    report.nsPerSample = float (effectProfile.nsPerSample);
                                    report.add ("Effect", "Stimuli: impulse, bursts, multitone, sweep, synthetic chord; bounded output, no runaway tails", "passed", sg::bench::Pass);
                                    report.add ("Effect", "Decay / brightness shift / nonlinearity / motion / wet / novelty",
                                                std::to_string (effectProfile.decay) + " / " + std::to_string (effectProfile.brightnessShift) + " / " + std::to_string (effectProfile.nonlinearity) + " / "
                                                + std::to_string (effectProfile.motion) + " / " + std::to_string (effectProfile.wet) + " / " + std::to_string (effectProfile.novelty), sg::bench::Info);
                                    report.add ("Code", "C++ export", native.empty() ? nativeWhy : std::string ("native composition (stereo, exact)"), native.empty() ? sg::bench::Info : sg::bench::Pass);
                                    report.add ("Code", "Standalone C++ project", standalone.empty() ? standaloneWhy : std::string ("Open Grid engine sources, no host"), standalone.empty() ? sg::bench::Info : sg::bench::Pass);
                                    report.add ("Compute", "GPU pre-screen", std::to_string (screened.gpuNodes) + " equation nodes on Vulkan, " + std::to_string (screened.cpuNodes) + " nodes on CPU", sg::bench::Info);
                                    const auto notes = om::documentEffect (arch, title, effectProfile, native.empty() ? nativeWhy : std::string(), standalone.empty() ? standaloneWhy : std::string());
                                    const auto described = native.empty() ? native : om::nativeModule (arch, title, {}, nativeWhy, notes);
                                    w = Discovery {};
                                    w.graphReport = report;
                                    w.spectralPatchXml = sgio::patchToXml (built.patch)->toString();
                                    w.oscillatorTitle = title;
                                    w.graphDescription = juce::String (notes).replace ("\n//\n// ", "\n\n").replace ("\n// ", "\n");
                                    if (! described.empty()) w.graphCpp = described + "\n// Oscillator Research: " + notes + "\n";
                                    w.lineage = "\nModuleOscillator " + juce::String (om::encode (arch)) + "\n";
                                    w.moduleArch = arch;
                                    w.standalone = std::move (standalone);
                                    effectBest[effectProfile.cell] = effectProfile.quality;
                                    knowledge.effectFingerprints.push_back (effectProfile.fingerprint);
                                    if (knowledge.effectFingerprints.size() > 2048) knowledge.effectFingerprints.erase (knowledge.effectFingerprints.begin());
                                    eco.subsystems.push_back ({ title, om::encode (arch) });          // reusable by every experiment
                                    ok = true;
                                }
                            }
                        }
                        knowledge.ranker[1].learn (embedded, ok ? 1.0 : 0.0);
                        knowledge.policy[1].reward (proposals[t].op, ok ? 1.0 : 0.0);
                        vocabulary.record (arch, ok);
                        fxAccepted += ok;
                    }
                    knowledge.recordProgress ((int) om::DiscoveryKind::effect, fxMeasured, fxAccepted);
                    computeDetails += "\nEffect graphs (" + juce::String (knowledge.trend ((int) om::DiscoveryKind::effect)) + "): " + juce::String (fxMeasured) + " measured, " + juce::String (fxAccepted) + " accepted ("
                        + juce::String ((int) effectElites.size()) + " effect elites, " + juce::String ((int) eco.equations.size()) + " equation primitives, "
                        + juce::String ((int) screened.gpuNodes) + " GPU pre-screened nodes).";
                }
                // FILTER INVENTION: recursive equations from scratch (population on Vulkan / CPU reference) and filter graphs
                if (filterResearch && ! token->load())
                {
                    const auto stoppedF = [&] { return token->load(); };
                    std::mt19937 frng (state.seed ^ unsigned (state.next * 69069u + 3u));
                    namespace typedg = sg::discovery::graph;
                    // (1) mathematics: a population of recursive signal equations, evaluated in one batch
                    std::vector<typedg::Individual> population;
                    std::vector<std::string> origins;                       // neural specs keep their topology for evolution / docs
                    for (int k = 0; k < 48; ++k)
                    {
                        typedg::Individual ind; ind.id = 1; std::string origin = "invented recursive equation";
                        if (k % 3 == 2)
                        {
                            auto net = om::randomNeural (frng, false);
                            for (auto it = eco.equations.rbegin(); it != eco.equations.rend(); ++it)
                                if (const auto earlier = om::NeuralSpec::decode (it->first); earlier && ! earlier->phaseInput && frng() % 2) { net = om::mutateNeural (*earlier, frng); break; }
                            ind.graph = om::compileNeural (net); origin = net.encode();
                        }
                        else if (! filterGenomes.empty() && frng() % 2) { ind.graph = filterGenomes[frng() % filterGenomes.size()].graph; typedg::mutate (ind.graph, frng); }
                        else ind.graph = om::randomFilterGenome (frng);
                        if (ind.graph.valid()) { population.push_back (std::move (ind)); origins.push_back (origin); }
                    }
                    sg::research::ScoutSignals noise {};
                    for (size_t i = 0; i < noise.size(); ++i) noise[i] = 0.5 * om::noiseSample ((int64_t) i);
                    const auto scored = om::scorePopulation (population, noise, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute, stoppedF);
                    std::vector<std::pair<double, size_t>> ranked;
                    for (size_t k = 0; k < scored.scores.size(); ++k)
                        if (const auto& f = scored.scores[k]; f && f->valid && f->energy < 4.0 && f->contrast > 0.05) ranked.push_back ({ std::min (f->contrast, 2.0) + f->movement, k });
                    std::sort (ranked.rbegin(), ranked.rend());
                    std::vector<om::Architecture> candidates;
                    for (size_t r = 0; r < ranked.size() && candidates.size() < 2; ++r)
                    {
                        om::Architecture a; a.domain = 1; a.envelope = om::Envelope::none;
                        om::GNode n; n.type = "equation"; n.role = om::Role::processor; n.inPort = 0; n.outPort = 0; n.origin = origins[ranked[r].second];
                        n.script = om::encodeGenome (population[ranked[r].second].graph);
                        if (const auto net = om::NeuralSpec::decode (n.origin))          // neural candidates: weights trained before measuring
                        {
                            const auto trained = om::optimizeWeights (*net, noise, compute.backend == sg::vulkan::Backend::cpu ? nullptr : &gpu.workerContext(), compute,
                                [] (const sg::discovery::graph::Fingerprint& f) { return f.energy > 2.0 ? -1.0 : std::min (f.contrast, 2.0) + f.movement; }, frng, stoppedF);
                            n.origin = trained.encode(); n.script = om::encodeGenome (om::compileNeural (trained));
                        }
                        a.nodes.push_back (n); a.output = 0; a.entryNode = 0; a.entryPort = 0;
                        if (frng() % 2) om::addModulation (a, eco, frng);   // time-varying variant (a modulator on a coefficient)
                        candidates.push_back (std::move (a));
                    }
                    // (2) architectures: ranked proposals over modules, feedback, equations and earlier filters
                    for (auto& p : om::propose (filterElites, eco, frng, 2, moduleMaxNodes, knowledge, 1)) candidates.push_back (std::move (p.arch));
                    int fMeasured = 0, fAccepted = 0;
                    for (auto& arch : candidates)
                    {
                        if (token->load()) break;
                        arch.kind = (int) om::DiscoveryKind::filter;
                        if (! arch.valid() || vocabulary.seen (arch)) continue;
                        ++fMeasured; ++next.measured;
                        auto filterProfile = om::evaluateFilter (arch, state.rate, stoppedF, knowledge.filterFingerprints);
                        if (! filterProfile.ok && filterProfile.failure.find ("unstable") != std::string::npos)
                            repairArchitecture (arch, 2, [&] (const auto& candidate)
                            {
                                auto result = om::evaluateFilter (candidate, state.rate, stoppedF, knowledge.filterFingerprints);
                                if (! result.ok) return false;
                                filterProfile = std::move (result); return true;
                            });
                        bool ok = false;
                        const int slot = filterProfile.cell % sg::research::cellCount;
                        auto& w = winners[(size_t) slot];
                        if (filterProfile.ok && filterProfile.quality > filterBest[filterProfile.cell] && ! w.topology && ! w.equation && ! w.graphReport)
                        {
                            auto controls = om::discoverFilterControls (arch, state.rate, stoppedF);
                            controls.erase (std::remove_if (controls.begin(), controls.end(), [&] (const om::Control& c)
                                            { return ! om::continuousUnderModulation (arch, c, state.rate); }), controls.end());
                            const auto ranges = om::filterRanges (arch, controls, state.rate, stoppedF);
                            auto presets = om::presetsFor (arch, controls);
                            presets.erase (std::remove_if (presets.begin() + 1, presets.end(), [&] (const auto& p) { return ! om::validPreset (arch, controls, p, state.rate); }), presets.end());
                            const auto tag = juce::String::toHexString ((juce::int64) std::hash<std::string>{} (om::shape (arch))).substring (0, 6).toStdString();
                            const auto title = om::inventFilterName (arch, filterProfile, tag);
                            auto built = om::build (arch, state.rate, 1);
                            if (built.ok && ranges.empty())
                            {
                                built.patch.name = title;
                                std::string nativeWhy, standaloneWhy, lineage;
                                for (const auto& sub : arch.subsystems) lineage += (lineage.empty() ? "Reuses " : ", ") + sub;
                                for (const auto& n : arch.nodes) if (n.type == "equation" && ! n.origin.empty()) { lineage += (lineage.empty() ? "" : "; ") + om::originText (n.origin); break; }
                                auto standalone = om::standaloneProject (arch, title, controls, standaloneWhy);
                                auto native = om::nativeModule (arch, title, controls, nativeWhy);
                                const auto notes = om::documentFilter (arch, title, filterProfile, controls, native.empty() ? nativeWhy : std::string(),
                                                                       standalone.empty() ? standaloneWhy : std::string(), lineage);
                                if (! native.empty()) native = om::nativeModule (arch, title, controls, nativeWhy, notes);
                                attachFilterPanel (built, arch, controls, title, presets);
                                sg::bench::Report report;
                                report.generator = true;
                                report.nsPerSample = float (filterProfile.nsPerSample);
                                report.aliasDb = float (10 * std::log10 (std::max (1e-16, filterProfile.alias.aliasing)));
                                report.add ("Filter", "Impulse response, multitone at two levels, knob extremes, 7 Hz knob modulation, silence (DC), drive aliasing; control x level grid, feedback +-0.95, control modulation at 5 / 40 / 440 Hz; presets validated", "passed", sg::bench::Pass);
                                report.add ("Filter", "Shape / resonance dB / Q / decay s / latency samples", std::string (om::shapeName (filterProfile.shape)) + " / " + std::to_string (filterProfile.resonanceDb) + " / "
                                            + std::to_string (filterProfile.q) + " / " + std::to_string (filterProfile.decay) + " / " + std::to_string (filterProfile.latencySamples), sg::bench::Info);
                                report.add ("Filter", "Level dependence / new partials / self-oscillating", std::to_string (filterProfile.levelDependence) + " / " + std::to_string (filterProfile.newPartials)
                                            + " / " + (filterProfile.selfOscillating ? "yes (bounded)" : "no"), sg::bench::Info);
                                report.add ("Code", "C++ export", native.empty() ? nativeWhy : std::string ("native composition (stereo, exact, SG_HELP description)"), native.empty() ? sg::bench::Info : sg::bench::Pass);
                                report.add ("Code", "Standalone C++ project", standalone.empty() ? standaloneWhy : std::string ("Open Grid engine sources, no host"), standalone.empty() ? sg::bench::Info : sg::bench::Pass);
                                report.add ("Compute", "Equation population", std::to_string (scored.gpu) + " evaluated on Vulkan, " + std::to_string (scored.cpu) + " on CPU", sg::bench::Info);
                                w = Discovery {};
                                w.graphReport = report;
                                w.spectralPatchXml = sgio::patchToXml (built.patch)->toString();
                                w.oscillatorTitle = title;
                                w.graphDescription = juce::String (notes).replace ("\n//\n// ", "\n\n").replace ("\n// ", "\n");
                                if (! native.empty()) w.graphCpp = native + "\n// Oscillator Research: " + notes + "\n";
                                w.lineage = "\nModuleOscillator " + juce::String (om::encode (arch)) + "\n";
                                w.moduleArch = arch;
                                w.standalone = std::move (standalone);
                                filterBest[filterProfile.cell] = filterProfile.quality;
                                knowledge.filterFingerprints.push_back (filterProfile.fingerprint);
                                if (knowledge.filterFingerprints.size() > 2048) knowledge.filterFingerprints.erase (knowledge.filterFingerprints.begin());
                                for (const auto& n : arch.nodes)                      // the vocabulary grows with every accepted equation
                                    if (n.type == "equation")
                                    {
                                        typedg::Individual ind;
                                        if (typedg::decode (n.script, ind)) filterGenomes.push_back (ind);
                                        eco.equations.push_back ({ n.origin.rfind ("neural ", 0) == 0 ? n.origin : title, n.script });
                                    }
                                eco.subsystems.push_back ({ title, om::encode (arch) });
                                ok = true;
                            }
                        }
                        knowledge.ranker[1].learn (om::embedding (arch), ok ? 1.0 : 0.0);
                        vocabulary.record (arch, ok);
                        fAccepted += ok;
                    }
                    knowledge.recordProgress ((int) om::DiscoveryKind::filter, fMeasured, fAccepted);
                    computeDetails += "\nFilter invention (" + juce::String (knowledge.trend ((int) om::DiscoveryKind::filter)) + "): " + juce::String ((int) population.size()) + " equations scored (" + juce::String ((int) scored.gpu) + " Vulkan, "
                        + juce::String ((int) scored.cpu) + " CPU), " + juce::String (fMeasured) + " filters measured, " + juce::String (fAccepted) + " accepted.";
                }
                updateStage ("Validating publication and saving discoveries...");
                for (int cell = 0; cell < sg::research::cellCount; ++cell)
                {
                    auto& w = winners[cell];
                    if (! w.topology && ! w.equation && ! w.graphReport) continue;
                    const auto key = state.id + "-R" + juce::String (state.next + 1) + "-C" + juce::String (cell + 1);
                    const auto title = ! w.oscillatorTitle.empty() ? juce::String(w.oscillatorTitle) : juce::String (state.profile == 5 ? "Autonomous DSP " : state.profile == 3 ? "Neural Discovery " : state.profile == 4 ? "Spectral Discovery " :
                        state.instrument ? "Instrument Discovery " : state.populationSize ? "Free Exploration " :
                        w.equation ? "Research equation " : "Research topology ")
                        + juce::String (state.seed) + " R" + juce::String (state.next + 1) + " C" + juce::String (cell + 1);
                    const auto detail = ! w.oscillatorTitle.empty() ? w.graphDescription + w.lineage : (state.populationSize ? juce::String (state.instrument ? "Instrument Discovery" : "Free Exploration") :
                        juce::String (sg::research::name (state.objective))) + w.lineage
                        + (state.instrument ? "\nSelection / validation note-level contrast: " : "\nSelection / validation gain contrast: ")
                        + juce::String (w.selection.contrast, 2)
                        + " / " + juce::String (w.validation.contrast, 2) + " dB"
                        + (state.instrument ? "\nSelection / validation normalized nonfundamental component: "
                                            : "\nSelection / validation normalized residual after gain matching: ")
                        + juce::String (w.selection.difference, 3) + " / " + juce::String (w.validation.difference, 3) + "\n";
                    // Validate native source in the existing research worker, before publishing.
                    // Host compositions still require the Grid host and are not certified here.
                    juce::String nativeStatus;
                    if (!w.graphCpp.empty() && w.graphCpp.find ("ctx.host") == std::string::npos
                        && w.graphCpp.find ("v.host->") == std::string::npos)
                    {
                        updateStage ("Compiling and checking discovered C++...");
                        auto candidate = w.graphCpp;
                        bool passed = false;
                        std::vector<sg::cpp::Diag> diagnostics;
                        for (int attempt = 0; attempt < 4 && !token->load(); ++attempt)
                        {
                            diagnostics.clear();
                            if (NativeCompiler::get().validateDiscovery (candidate, diagnostics)) { passed = true; break; }
                            bool repaired = false;
                            for (const auto& d : diagnostics)
                                if (d.error && sg::discovery::sourceRepair::missingSemicolon (candidate, d.line, d.message)) { repaired = true; break; }
                            if (!repaired) break;
                            updateStage ("Repairing discovered C++ and retrying...");
                        }
                        if (passed)
                        {
                            nativeStatus = "\nNative C++ offline probe passed (not a binary equivalence test).";
                            w.graphCpp = std::move (candidate);
                        }
                        else
                        {
                            nativeStatus = "\nNative C++ not published: probe failed or cancelled.";
                            if (!diagnostics.empty()) nativeStatus += " " + juce::String (diagnostics.front().message);
                            computeDetails += nativeStatus;
                            next.best[cell] = state.best[cell];
                            continue;
                        }
                        computeDetails += nativeStatus;
                    }
                    Checkpoint result;
                    if (w.graphReport && w.spectralPatchXml.isNotEmpty())
                        result = writeCheckpoint (w.spectralPatchXml, title, {}, detail + nativeStatus + juce::String (w.graphReport->text()),
                                                  w.graphScript, w.graphCpp, key, w.graphDescription);
                    else if (w.graphReport)
                        result = saveEquation (title, detail + nativeStatus + juce::String (w.graphReport->text()), w.graphScript,
                                               w.graphCpp, state.rate, key, state.instrument, true, w.graphControls, w.graphDescription);
                    else if (w.equation)
                        result = saveEquation (title, detail + juce::String (w.equation->report.text()), w.equation->script,
                                               w.equation->cpp, state.rate, key, state.instrument, true);
                    else
                    {
                        auto patch = sg::lab::lower (w.topology->graph, catalog);
                        patch.name = title.toStdString();
                        result = writeCheckpoint (sgio::patchToXml (patch)->toString(), title, {},
                                                  detail + juce::String (w.topology->report.text()), {}, {}, key);
                    }
                    if (result.rejected) { next.best[cell] = state.best[cell]; computeDetails += "\n" + result.error; continue; }
                    if (result.error.isNotEmpty()) { finish (status() + "\n" + result.error); return; }
                    if (result.duplicate) { next.best[cell] = state.best[cell]; ++next.duplicates; continue; }
                    if(w.invention) inventions.push_back(*w.invention);
                    if(w.moduleArch) (w.moduleArch->kind == (int) om::DiscoveryKind::voice ? moduleElites : w.moduleArch->kind == (int) om::DiscoveryKind::filter ? filterElites : effectElites).push_back(*w.moduleArch);
                    // host-independent C++ project, written next to the publication when C++ output is selected
                    if (! w.standalone.empty() && publication().format == 4)
                    {
                        const auto dir = publication().directory.getChildFile (juce::File::createLegalFileName (title.substring (0, 64)) + " Standalone");
                        bool written = dir.createDirectory().wasOk();
                        for (const auto& [name, text] : w.standalone) written = written && dir.getChildFile (juce::String (name)).replaceWithText (juce::String (text));
                        if (! written) computeDetails += "\nCould not write the standalone C++ project of " + title + ".";
                    }
                    ++next.saved;
                }
                ++next.next;
                if (! saveResearch (next)) { finish (status() + "\nCould not advance the recovery checkpoint."); return; }
                state = next;
                recoveryAttempts = 0;
                if (options.enabled && ! saveNeural (learner)) learningWriteFailed = true;
                if (! knowledgeFile.replaceWithText (juce::String (knowledge.save()))) learningWriteFailed = true;
                if (! vocabularyFile.replaceWithText (juce::String (vocabulary.save()))) learningWriteFailed = true;
                juce::MessageManager::callAsync ([safe, text = status() + referenceNote + computeDetails]
                {
                    if (safe != nullptr) safe->setResult (text);
                });
            }
            if (end->load())
            {
                state.abandoned = true;
                finish (status() + (saveResearch (state) ? "\nStopped." : "\nCould not mark the session stopped."));
                return;
            }
            finish (status() + (state.resumable() ? "\nPaused. Start resumes the unfinished round."
                                                 : "\nResearch budget reached.")
                + (learningWriteFailed ? "\nCould not save an update to Neural Intelligence." : "") + referenceNote + computeDetails);
        });
    }

    // generated presets: panel snapshots spanning the discovered dimensions (slot 0 = the published setting)
    // knobs[k] = panel widget of control controlOf[k]; presets[slot][control] = normalized values (already validated)
    static void addDimensionSnapshots (PanelModel& panel, const std::vector<int>& knobs, const std::vector<int>& controlOf,
                                       const std::vector<std::vector<float>>& presets)
    {
        if (knobs.empty()) return;
        for (int slot = 0; slot < (int) presets.size() && slot < 8; ++slot)
            for (size_t k = 0; k < knobs.size() && k < controlOf.size(); ++k)
                if (controlOf[k] >= 0 && controlOf[k] < (int) presets[(size_t) slot].size())
                    panel.snapshots[slot][knobs[k]] = { juce::jlimit (0.0f, 1.0f, presets[(size_t) slot][(size_t) controlOf[k]]), 0.0f };
    }
    // filters: knobs, XY, snapshots and the Signal Analyzer in Doctor view (its Test output feeds the filter input, its
    // Return reads the filter output: choose a Signal to see the live frequency and phase response)
    static void attachFilterPanel (sg::discovery::graph::oscillator::modules::Built& b,
                                   const sg::discovery::graph::oscillator::modules::Architecture& arch,
                                   const std::vector<sg::discovery::graph::oscillator::modules::Control>& controls, const std::string& title,
                                   const std::vector<std::vector<float>>& presets)
    {
        int analyzerId = -1;
        if (auto* an = b.patch.add ("signal_analyzer", 400, 360))
        {
            analyzerId = an->id;
            for (int i = 0; i < an->node->numParams(); ++i) if (an->node->spec.params[(size_t) i].name == "View") an->node->setParam (i, 6.0f);   // Doctor
            const sg::Cable* toOut = nullptr;
            for (const auto& c : b.patch.cables) if (const auto* d = b.patch.find (c.dstNode); d && d->type == "audio_out") toOut = &c;
            if (toOut)
            {
                const auto cable = *toOut;
                b.patch.disconnect (cable);
                b.patch.connect (cable.srcNode, cable.srcPort, an->id, 0);          // In
                b.patch.connect (cable.srcNode, cable.srcPort, an->id, 1);          // Return (Doctor)
                b.patch.connect (an->id, 0, cable.dstNode, cable.dstPort);          // Thru -> Out
                if (arch.entryNode >= 0 && arch.entryNode < (int) b.nodeIds.size() && b.nodeIds[(size_t) arch.entryNode] >= 0)
                    b.patch.connect (an->id, 1, b.nodeIds[(size_t) arch.entryNode], arch.entryPort);   // Test -> filter input (silent until a Signal is chosen)
            }
        }
        PanelModel panel;
        panel.title = title;
        const auto add = [&] (WType type, juce::Rectangle<int> area, juce::String label)
        {
            PanelWidget widget; widget.id = panel.nextId++; widget.type = type; widget.r = area; widget.label = std::move (label);
            panel.widgets.push_back (std::move (widget));
            return panel.widgets.back().id;
        };
        add (WType::Label, { 24, 20, 600, 36 }, title);
        std::vector<int> knobs, controlOf;
        int slot = 0;
        for (size_t ci = 0; ci < controls.size(); ++ci)
        {
            const auto& c = controls[ci];
            const int id = c.node >= 0 && c.node < (int) b.nodeIds.size() ? b.nodeIds[(size_t) c.node] : -1;
            if (id < 0 || b.patch.find (id) == nullptr) continue;
            knobs.push_back (add (WType::Knob, { 24 + 104 * (slot % 6), 76 + 116 * (slot / 6), 96, 106 }, juce::String (c.name)));
            auto& binding = panel.widgets.back().b[0]; binding.kind = 2; binding.node = id; binding.param = c.param;
            controlOf.push_back ((int) ci);
            ++slot;
        }
        const int rows = 116 * ((std::max (slot, 1) + 5) / 6);
        if (knobs.size() >= 2)
        {
            add (WType::XYPad, { 24, 80 + rows, 184, 150 }, juce::String (controls[0].name + " / " + controls[1].name));
            for (int axis = 0; axis < 2; ++axis) { auto& bd = panel.widgets.back().b[axis]; bd = panel.find (knobs[(size_t) axis])->b[0]; }
        }
        if (! knobs.empty() && ! presets.empty()) { add (WType::Snapshot, { 24, 240 + rows, 336, 40 }, "Snapshots"); addDimensionSnapshots (panel, knobs, controlOf, presets); }
        if (analyzerId >= 0)
        {
            add (WType::ModuleView, { 216, 80 + rows, 420, 200 }, "Response (Signal Analyzer, Doctor: choose a Signal)");
            auto& bd = panel.widgets.back().b[0]; bd.kind = 2; bd.node = analyzerId; bd.param = 0;
        }
        panel.h = 300 + rows;
        b.patch.panelData = panel.toXml()->toString().toStdString();
    }

    // v2 oscillators: the generated panel of a live module architecture - the discovered controls bound to the real
    // module knobs, an XY pad for the two strongest, a morph macro over all of them, scope and keyboard
    static void attachModulePanel (sg::discovery::graph::oscillator::modules::Built& b,
                                   const sg::discovery::graph::oscillator::modules::Architecture& arch,
                                   const std::vector<sg::discovery::graph::oscillator::modules::Control>& controls, const std::string& title,
                                   const std::vector<std::vector<float>>& presets = {})
    {
        juce::ignoreUnused (arch);
        PanelModel panel;
        panel.title = title;
        panel.h = 560;
        const auto add = [&] (WType type, juce::Rectangle<int> area, juce::String label)
        {
            PanelWidget widget;
            widget.id = panel.nextId++;
            widget.type = type; widget.r = area; widget.label = std::move (label);
            panel.widgets.push_back (std::move (widget));
        };
        const auto nodeOf = [&] (const sg::discovery::graph::oscillator::modules::Control& c)
        {
            return c.node >= 0 && c.node < (int) b.nodeIds.size() ? b.nodeIds[(size_t) c.node] : -1;
        };
        add (WType::Label, { 24, 20, 600, 36 }, title);
        int slot = 0;
        for (const auto& c : controls)
        {
            const int id = nodeOf (c);
            if (id < 0 || b.patch.find (id) == nullptr) continue;
            add (WType::Knob, { 24 + 104 * (slot % 6), 76 + 116 * (slot / 6), 96, 106 }, juce::String (c.name));
            auto& binding = panel.widgets.back().b[0];
            binding.kind = 2; binding.node = id; binding.param = c.param;
            ++slot;
        }
        const int rows = 116 * ((std::max (slot, 1) + 5) / 6);
        if (controls.size() >= 2 && nodeOf (controls[0]) >= 0 && nodeOf (controls[1]) >= 0)
        {
            add (WType::XYPad, { 24, 80 + rows, 184, 130 }, juce::String (controls[0].name + " / " + controls[1].name));
            for (int axis = 0; axis < 2; ++axis)
            {
                auto& binding = panel.widgets.back().b[axis];
                binding.kind = 2; binding.node = nodeOf (controls[(size_t) axis]); binding.param = controls[(size_t) axis].param;
            }
            // one macro morphs every discovered dimension around the published setting
            for (const auto& c : controls)
                if (auto* n = b.patch.find (nodeOf (c)))
                {
                    const auto& spec = n->node->spec.params[(size_t) c.param];
                    const float centre = spec.toNorm (n->node->p (c.param));
                    b.patch.macroMaps.push_back ({ 0, nodeOf (c), c.param, std::max (0.0f, centre - 0.2f), std::min (1.0f, centre + 0.2f) });
                }
            add (WType::Knob, { 216, 80 + rows, 110, 130 }, "Architecture morph");
            panel.widgets.back().b[0].kind = 1; panel.widgets.back().b[0].macro = 0;
        }
        {
            // knob widgets were added in control order (controls without a patch node were skipped)
            std::vector<int> knobs, controlOf;
            for (const auto& w : panel.widgets)
                if (w.type == WType::Knob && w.b[0].kind == 2)
                    for (size_t ci = 0; ci < controls.size(); ++ci)
                        if (nodeOf (controls[ci]) == w.b[0].node && controls[ci].param == w.b[0].param) { knobs.push_back (w.id); controlOf.push_back ((int) ci); break; }
            if (! knobs.empty() && ! presets.empty()) { add (WType::Snapshot, { 340, 230 + rows + 100, 300, 40 }, "Snapshots"); addDimensionSnapshots (panel, knobs, controlOf, presets); }
        }
        add (WType::Scope, { 340, 80 + rows, 300, 130 }, "Output");
        add (WType::Keyboard, { 24, 230 + rows, 560, 96 }, "Keyboard");
        panel.widgets.back().style = 1;
        panel.h = 390 + rows;
        b.patch.panelData = panel.toXml()->toString().toStdString();
    }

    static Checkpoint saveEquation (const juce::String& title, const juce::String& report,
                                    const std::string& script, const std::string& cpp, float rate,
                                    const juce::String& researchKey = {}, bool instrument = false, bool generatePanel = false,
                                    const std::vector<int>& graphControls = {}, const juce::String& description = {})
    {
        sg::Patch patch;
        patch.name = title.toStdString();
        patch.settings.gridMode = instrument ? sg::GridMode::Instrument : sg::GridMode::AudioFX;
        const auto* in = instrument ? nullptr : patch.add ("audio_in", 0, 0);
        const auto* node = patch.add ("script", 240, 0);
        const auto* out = patch.add ("audio_out", 480, 0);
        if ((! instrument && in == nullptr) || node == nullptr || out == nullptr) return { {}, {}, "Could not create the discovery graph." };
        const int id = node->id;
        const auto program = sg::ScriptNode::replaceInPatch (patch, id, script, rate);
        if (! program || ! program->ok() || (in != nullptr && ! patch.connect (in->id, 0, id, 0)) || ! patch.connect (id, 0, out->id, 0))
            return { {}, {}, "Could not compile the discovery graph." };
        if (generatePanel)
        {
            PanelModel panel;
            panel.title = title;
            panel.h = 660;
            const auto add = [&] (WType type, juce::Rectangle<int> area, juce::String label)
            {
                PanelWidget widget;
                widget.id = panel.nextId++;
                widget.type = type; widget.r = area; widget.label = std::move (label);
                panel.widgets.push_back (std::move (widget));
            };
            add (WType::Label, { 24, 20, 600, 36 }, title);
            const auto trim = patch.find (id)->node.get();
            int columns = 0;
            const auto controlArea = [&] { const int slot=columns++; return juce::Rectangle<int>{24+104*(slot%5),76+116*(slot/5),96,106}; };
            std::array<int, 2> xy { -1, -1 };
            int drive = -1, feedback = -1;
            for (int i = 0; i < trim->numParams(); ++i)
            {
                const auto& spec = trim->spec.params[size_t (i)];
                if (spec.name.starts_with ("Edge")
                    || std::find (graphControls.begin(), graphControls.end(), i) != graphControls.end())
                {
                    if (xy[0] < 0) xy[0] = i;
                    else if (xy[1] < 0) xy[1] = i;
                    else { add(WType::Knob, controlArea(), juce::String(spec.name));
                        auto& b = panel.widgets.back().b[0]; b.kind=2; b.node=id; b.param=i; }
                    continue;
                }
                if (spec.name != "Trim" && spec.name != "Drive" && spec.name != "Feedback") continue;
                if (spec.name == "Drive") drive = i;
                if (spec.name == "Feedback") feedback = i;
                add (spec.name == "Feedback" ? WType::SliderV : WType::Knob,
                     controlArea(), juce::String (spec.name));
                auto& control = panel.widgets.back();
                control.b[0].kind = 2; control.b[0].node = id; control.b[0].param = i;
            }
            const int extraRows=116*std::max(0,(columns-1)/5);
            add (WType::Scope, { 248, 246+extraRows, 392, 144 }, "Output");
            if (xy[0] >= 0)
            {
                add (xy[1] >= 0 ? WType::XYPad : WType::Knob, { 24, 246+extraRows, 184, 130 },
                     xy[1] >= 0 ? "Graph weights XY" : juce::String(trim->spec.params[size_t(xy[0])].name));
                for (int axis = 0; axis < 2; ++axis)
                    if (xy[axis] >= 0)
                    {
                        auto& binding = panel.widgets.back().b[axis];
                        binding.kind = 2; binding.node = id; binding.param = xy[axis];
                    }
            }
            if (graphControls.size() >= 3)
            {
                for (int target : graphControls)
                {
                    const auto& spec = trim->spec.params[size_t(target)];
                    const float center = spec.toNorm(trim->p(target));
                    patch.macroMaps.push_back({1,id,target,std::max(0.0f,center-0.15f),std::min(1.0f,center+0.15f)});
                }
                add(WType::Knob,{164,390+extraRows,122,130},"Graph morph");
                panel.widgets.back().b[0].kind=1; panel.widgets.back().b[0].macro=1;
            }
            if (drive >= 0 && feedback >= 0)
            {
                for (int target : { drive, feedback })
                {
                    const auto& spec = trim->spec.params[size_t (target)];
                    patch.macroMaps.push_back ({ 0, id, target, spec.toNorm (trim->p (target)), 1.0f });
                }
                add (WType::Knob, { 24, 390+extraRows, 122, 130 }, "Drive + Feedback");
                panel.widgets.back().b[0].kind = 1;
                panel.widgets.back().b[0].macro = 0;
            }
            if (instrument)
            {
                add (WType::Keyboard, { 24, (graphControls.size() >= 3 || (drive >= 0 && feedback >= 0)) ? 540+extraRows : 410+extraRows, 560, 96 }, "Keyboard");
                panel.widgets.back().style = 1;
            }
            patch.panelData = panel.toXml()->toString().toStdString();
        }
        auto saved = writeCheckpoint (sgio::patchToXml (patch)->toString(), title, {}, report,
                                      juce::String (script), juce::String (cpp), researchKey, description);
        if (! instrument || ! generatePanel || ! saved.error.isEmpty() || saved.duplicate) return saved;

        auto* synth = patch.find (id)->node.get();
        const auto referenceFactory = sg::research::scriptFactory (script);
        const bool oscillator=report.contains("\nOscillatorGenome ");
        const bool periodic=title.contains("Lattice");
        const auto presetBehavior=[&](const sg::bench::Factory& factory,float sr,unsigned seed)
        {
            return oscillator ? sg::discovery::graph::oscillator::measure(factory,sr,seed,periodic,[]{return false;}).behavior
                              : sg::research::measureInstrument(factory,sr,seed);
        };
        const auto presetBench=[&](const sg::bench::Factory& factory,float sr)
        {
            if(!oscillator) return sg::bench::run(factory,{sr,true});
            sg::bench::Report result;
            const auto checked=presetBehavior(factory,sr,137);
            result.generator=true;
            result.add("Oscillator","Preset modulation and note validation",checked.valid?"passed":"rejected",
                       checked.valid?sg::bench::Pass:sg::bench::Fail);
            return result;
        };
        const auto baseline = presetBehavior (referenceFactory, rate, 79);
        if (! baseline.valid) return saved;
        const auto moduleParams = synth->spec.params;
        std::vector<double> timbres { baseline.difference };
        for (int i = 0; i < synth->numParams(); ++i)
        {
            const auto& parameter = moduleParams[size_t (i)];
            if (parameter.name != "Drive" && parameter.name != "Feedback" && ! parameter.name.starts_with ("Edge")
                && std::find (graphControls.begin(), graphControls.end(), i) == graphControls.end()) continue;
            const auto defaultValue = synth->p (i);
            for (int side = 0; side < 4; ++side)
            {
                const float value = parameter.minV + (parameter.maxV - parameter.minV) * (float(side)/3.0f);
                const auto factory = [&]
                {
                    auto node = referenceFactory();
                    if (node) node->setParam (i, value);
                    return node;
                };
                const auto sound = presetBehavior (factory, rate, 79);
                if (! sound.valid || !presetBehavior (factory, rate, 83).valid
                    || std::any_of (timbres.begin(), timbres.end(), [&] (double existing)
                    { return std::abs (existing - sound.difference) < 0.025; })) continue;
                const auto bench = presetBench(factory,rate);
                if (bench.fails || bench.results.empty() || presetBench(factory,rate<75000?96000.0f:48000.0f).fails) continue;
                synth->setParam (i, value);
                for (auto& mapping : patch.macroMaps)
                    if (mapping.node == id && mapping.param == i) mapping.lo = parameter.toNorm (value);
                const auto name = "Discovery preset " + title + " / " + juce::String (parameter.name) + (" / " + juce::String(side + 1));
                patch.name = name.toStdString();
                const auto preset = writeCheckpoint (sgio::patchToXml (patch)->toString(), name, saved.id,
                    juce::String (bench.text()), juce::String (script), juce::String (cpp),
                    researchKey + "-P" + juce::String (i) + "-" + juce::String (side));
                synth->setParam (i, defaultValue);
                for (auto& mapping : patch.macroMaps)
                    if (mapping.node == id && mapping.param == i) mapping.lo = parameter.toNorm (defaultValue);
                if (preset.rejected || preset.duplicate) continue;
                if (preset.error.isNotEmpty()) { saved.error = preset.error; return saved; }
                timbres.push_back (sound.difference);
            }
        }
        // Explore joint settings as well as single-parameter sweeps.
        for (size_t a = 0; a < graphControls.size(); ++a)
            for (size_t b = a + 1; b < graphControls.size(); ++b)
            {
                const int i = graphControls[a], j = graphControls[b];
                if (i < 0 || j < 0 || i >= synth->numParams() || j >= synth->numParams()) continue;
                const auto& x = moduleParams[size_t(i)]; const auto& y = moduleParams[size_t(j)];
                const float vx = x.minV + 0.25f*(x.maxV-x.minV), vy = y.minV + 0.75f*(y.maxV-y.minV);
                const auto factory = [&] { auto node=referenceFactory(); if(node) { node->setParam(i,vx); node->setParam(j,vy); } return node; };
                const auto sound = presetBehavior(factory, rate, 79);
                if (!sound.valid || !presetBehavior(factory, rate, 83).valid
                    || std::any_of(timbres.begin(),timbres.end(),[&](double v){return std::abs(v-sound.difference)<0.025;})) continue;
                const auto bench=presetBench(factory,rate);
                if(bench.fails || bench.results.empty() || presetBench(factory,rate<75000?96000.0f:48000.0f).fails) continue;
                const float oldX=synth->p(i), oldY=synth->p(j);
                const auto oldMaps=patch.macroMaps;
                synth->setParam(i,vx); synth->setParam(j,vy);
                for(auto& m:patch.macroMaps) if(m.node==id) { if(m.param==i) m.lo=x.toNorm(vx); if(m.param==j) m.lo=y.toNorm(vy); }
                const auto name="Discovery preset " + title + " / Joint " + juce::String(i) + "-" + juce::String(j);
                patch.name=name.toStdString();
                const auto preset=writeCheckpoint(sgio::patchToXml(patch)->toString(),name,saved.id,juce::String(bench.text()),juce::String(script),juce::String(cpp),researchKey+"-J"+juce::String(i)+"-"+juce::String(j));
                synth->setParam(i,oldX); synth->setParam(j,oldY); patch.macroMaps=oldMaps;
                if (preset.rejected || preset.duplicate) continue;
                if(preset.error.isNotEmpty()) { saved.error=preset.error; return saved; }
                timbres.push_back(sound.difference);
            }
        return saved;
    }

    void chooseReference (bool autoAlign, bool neural, const juce::File& input = {})
    {
        const bool choosingInput = input == juce::File();
        chooser = std::make_unique<juce::FileChooser> (choosingInput ? "Choose the dry input recording"
                                                                    : "Choose the processed recording",
                                                        input.getParentDirectory(), "*.wav;*.aif;*.aiff;*.flac");
        juce::Component::SafePointer<DspLab> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe, input, choosingInput, autoAlign, neural] (const auto& fc)
        {
            const auto chosen = fc.getResult();
            if (safe == nullptr || chosen == juce::File()) return;
            juce::MessageManager::callAsync ([safe, input, chosen, choosingInput, autoAlign, neural]
            {
                if (safe == nullptr || ! safe->discover.isEnabled()) return;
                if (choosingInput) safe->chooseReference (autoAlign, neural, chosen);
                else safe->fitReference (input, chosen, autoAlign, neural);
            });
        });
    }

    void fitReference (juce::File input, juce::File target, bool autoAlign, bool neural)
    {
        cancel = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false); enableDiscovery (false); products.setEnabled (false); stop.setEnabled (true);
        setResult (neural ? "Fitting DSP and training temporal residual networks on the DSP Lab worker..."
                          : "Fitting a stable filter on the DSP Lab worker...");
        juce::Component::SafePointer<DspLab> safe (this);
        const auto options = neuralOptions();
        const auto compute = computeBudget();
        workQueue().addJob ([safe, token = cancel, input, target, options, compute, autoAlign, neural]
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> in (formats.createReaderFor (input)), out (formats.createReaderFor (target));
            Checkpoint saved;
            juce::String details;
            constexpr int maximumFrames = 262144;
            const auto supported = [](const auto& reader)
            {
                return reader && reader->lengthInSamples >= 1024 && std::isfinite (reader->sampleRate)
                    && reader->sampleRate >= 8000 && reader->sampleRate <= 192000;
            };
            if (! supported (in) || ! supported (out))
                details = "Use readable recordings between 8 and 192 kHz with at least 1,024 frames.";
            else if (! autoAlign && (in->sampleRate != out->sampleRate || in->lengthInSamples != out->lengthInSamples))
                details = "Pre-aligned mode requires the same length and sample rate.";
            else if (! token->load())
            {
                const float rate = static_cast<float> (in->sampleRate);
                const int dryFrames = static_cast<int> (std::min<juce::int64> (maximumFrames, in->lengthInSamples));
                const int wetFrames = static_cast<int> (std::min<juce::int64> (maximumFrames, out->lengthInSamples));
                juce::AudioBuffer<float> dry (1, dryFrames), wet (1, wetFrames);
                if (! in->read (&dry, 0, dryFrames, 0, true, false) || ! out->read (&wet, 0, wetFrames, 0, true, false))
                    details = "Could not decode the reference audio.";
                else
                {
                    const std::span<const float> drySamples (dry.getReadPointer (0), static_cast<size_t> (dryFrames));
                    const std::span<const float> wetSamples (wet.getReadPointer (0), static_cast<size_t> (wetFrames));
                    const auto stopped = [&] { return token->load(); };
                    auto alignment = autoAlign ? sg::inverse::align (drySamples, wetSamples, in->sampleRate, out->sampleRate, stopped)
                                               : sg::inverse::Alignment {};
                    const auto x = autoAlign ? std::span<const float> (alignment.dry) : drySamples;
                    const auto y = autoAlign ? std::span<const float> (alignment.wet) : wetSamples;
                    const auto fit = sg::inverse::fit (x, y, stopped);
                    sg::neuraldiscovery::Model hybrid;
                    sg::vulkan::NeuralCompute gpu (gpuResearch().workerContext(), compute, stopped);
                    if (autoAlign && ! alignment.valid)
                        details = "No reliable alignment was found within 250 ms. Try a nonperiodic reference or pre-aligned mode.";
                    else if (fit.trainingFrames == 0)
                        details = "No residual was measured. The recordings must contain finite audio within the supported range.";
                    else
                    {
                        const auto family = fit.finite.taps > 0
                            ? juce::String (fit.finite.terms == 1 ? "FIR, " : "parallel Hammerstein, ")
                                + juce::String (fit.finite.taps) + " taps per branch"
                            : juce::String (fit.fir ? "two-tap FIR" : "one-pole IIR");
                        details = "Inverse DSP / " + family
                            + "\nLeft channel, " + juce::String (rate, 0) + " Hz"
                            + "\nHeld-out residual (relative to target): " + juce::String (fit.baselineDb, 2) + " dBr dry, "
                            + juce::String (fit.validationDb, 2) + " dBr fitted.";
                        if (autoAlign) details += "\nRemoved offset: " + juce::String (alignment.offset, 3)
                            + " dry-rate samples, correlation " + juce::String (alignment.correlation, 4)
                            + ". Exported model uses the aligned response.";
                        if (neural && ! stopped())
                        {
                            const auto learner = options.enabled && options.guidance ? readNeural() : sg::lab::Neural {};
                            const bool ranked = options.enabled && options.guidance
                                && learner.ready() && learner.validatedRanking (true);
                            sg::neuraldiscovery::Gradient gradient;
                            if (compute.backend != sg::vulkan::Backend::cpu)
                                gradient = [&gpu] (const auto& model, auto batch, auto& sum)
                                {
                                    return gpu.gradient (model, batch, sum);
                                };
                            hybrid = sg::neuraldiscovery::discover (x, y, fit, stopped, [&] (const auto& a)
                            {
                                return ranked ? learner.priority (hybridFeatures (a)) : 0.0f;
                            }, gradient, true);
                            details += "\nArchitecture search: 8 initial models and 4 evolved candidates.";
                            if (gpu.trainedSamples > 0 && gpu.trainingMs > 0)
                                details += "\nVulkan gradient samples: " + juce::String (static_cast<juce::int64> (gpu.trainedSamples))
                                    + " (" + juce::String (1000.0 * double (gpu.trainedSamples) / gpu.trainingMs, 0)
                                    + " samples/s for GPU gradient batches).";
                            else details += "\nGradient evaluation used FP64 CPU.";
                            details += ranked ? "\nShared neural surrogate prioritized training order."
                                              : "\nTraining used deterministic architecture order.";
                            if (hybrid.shape.units > 0)
                                details += "\nBest hybrid: " + juce::String (hybrid.shape.units)
                                    + (hybrid.shape.periodic ? " sine units" : " tanh units")
                                    + ", tap delay " + juce::String (hybrid.shape.dilation)
                                    + " samples. Train / selection / held-out residual: "
                                    + juce::String (hybrid.trainingDb, 2) + " / " + juce::String (hybrid.selectionDb, 2)
                                    + " / " + juce::String (hybrid.heldOutDb, 2) + " dBr.";
                            if (! hybrid.valid) details += "\nThe hybrid did not qualify; retaining the conventional fit if eligible.";
                        }
                    }
                    if ((hybrid.valid || fit.valid) && ! stopped())
                    {
                        const auto script = hybrid.valid ? sg::neuraldiscovery::source (hybrid, false) : sg::inverse::source (fit, false);
                        const auto cpp = hybrid.valid ? sg::neuraldiscovery::source (hybrid, true) : sg::inverse::source (fit, true);
                        const auto program = sg::script::compile (script);
                        if (! program->ok() || ! sg::script::checkRuntime (*program, rate).issues.empty())
                            details += "\nThe fitted Script failed runtime validation.";
                        else if (hybrid.valid && ! sg::cpp::parse (cpp).ok())
                            details += "\nThe C++ export declarations failed validation.";
                        else
                        {
                            const auto factory = [&]() -> std::unique_ptr<sg::Node>
                            {
                                auto node = sg::Registry::get().create ("script");
                                auto* scriptNode = dynamic_cast<sg::ScriptNode*> (node.get());
                                if (scriptNode == nullptr || ! scriptNode->applySource (script)->ok()) return {};
                                return node;
                            };
                            const auto report = sg::bench::run (factory, { rate, true });
                            details += "\n" + juce::String (report.text());
                            bool referenceVerified = ! hybrid.valid;
                            if (hybrid.valid && ! stopped())
                            {
                                if (auto node = factory())
                                {
                                    sg::bench::detail::Rig rig (std::move (node), rate);
                                    rig.render (static_cast<int> (x.size()), [&] (int64_t i) { return x[size_t (i)]; });
                                    sg::inverse::Evaluation measured;
                                    for (size_t i = x.size() * 4 / 5; i < x.size(); ++i)
                                    {
                                        const double targetSample = y[i];
                                        const double error = double (rig.L[i]) - targetSample;
                                        measured.error += error * error;
                                        measured.targetEnergy += targetSample * targetSample;
                                    }
                                    const double residualDb = measured.residualDb();
                                    referenceVerified = std::isfinite (measured.error)
                                        && residualDb < hybrid.mathDb - 0.45
                                        && residualDb <= std::max (-115.0, hybrid.heldOutDb + 0.1);
                                    details += "\nHeld-out Script render: " + juce::String (residualDb, 2) + " dBr.";
                                    if (referenceVerified && ! stopped())
                                        details += neuralSpectrum (gpu, hybrid, x, y, rig.L, rate);
                                }
                                if (! referenceVerified) details += "\nThe exported Script did not reproduce the required fit.";
                            }
                            if (options.enabled && ! report.results.empty() && ! token->load())
                            {
                                auto learner = readNeural();
                                learner.setCapacity (options.capacity);
                                double change = 0, energy = 0, previous = 0, previousInput = 0;
                                std::array<float, 128> probe;
                                for (int i = 0; i < 128; ++i)
                                    probe[i] = float (((i * 53) % 128 + 0.5) / 64.0 - 1.0);
                                for (int i = 0; i < 128; ++i)
                                {
                                    const double probeInput = probe[i];
                                    const double probeOutput = fit.finite.taps > 0 ? sg::inverse::sample (fit.finite, probe, size_t (i))
                                        : fit.coeff[0] * probeInput + fit.coeff[1] * previousInput + fit.coeff[2] * previous;
                                    change += std::abs (probeOutput - previous);
                                    energy += probeOutput * probeOutput;
                                    previous = probeOutput; previousInput = probeInput;
                                }
                                learner.observe (equationFingerprint (script, rate),
                                    hybrid.valid ? hybridFeatures (hybrid.shape) : sg::lab::Neural::Vector {
                                      fit.finite.taps > 0 ? std::min (1.0f, float (fit.finite.weights.size()) / 10.0f)
                                                           : fit.fir ? 0.3f : 0.5f,
                                      float (std::min (1.0, change / 128.0)),
                                      float (std::min (1.0, energy / 128.0)), fit.fir ? -0.7f : -0.9f },
                                    report, options.steps);
                                if (! saveNeural (learner)) details += "\nLearning checkpoint write failed.";
                            }
                            if (report.fails == 0 && ! report.results.empty() && referenceVerified && ! stopped())
                                saved = saveEquation (hybrid.valid ? "Neural residual FX" : "Inverse DSP fit", details, script, cpp, rate);
                        }
                    }
                    else if (! token->load()) details += "\nNo candidate met the held-out improvement threshold.";
                }
            }
            juce::MessageManager::callAsync ([safe, saved, details, token]
            {
                if (safe == nullptr) return;
                safe->reload (saved.file);
                safe->evolve.setEnabled (true); safe->enableDiscovery (true);
                safe->products.setEnabled (true); safe->stop.setEnabled (false);
                safe->setResult (token->load() ? juce::String ("Inverse DSP cancelled.")
                    : details + (saved.error.isNotEmpty() ? "\n" + saved.error
                        : saved.file != juce::File() ? juce::String ("\nSaved as an editable checkpoint.") : juce::String ()));
            });
        });
    }

    static sg::lab::Neural::Vector hybridFeatures (const sg::neuraldiscovery::Architecture& shape)
    {
        return { float (shape.units) / 4.0f, float (shape.dilation) / 4.0f,
                 shape.periodic ? 1.0f : 0.0f, -0.98f };
    }

    static juce::String neuralSpectrum (sg::vulkan::NeuralCompute& gpu, const sg::neuraldiscovery::Model& model,
                                         std::span<const float> input, std::span<const float> target,
                                         std::span<const float> rendered, float rate)
    {
        constexpr int n = int (sg::vulkan::samples);
        const size_t start = input.size() * 4 / 5;
        if (input.size() - start < n) return {};
        std::array<sg::neuraldiscovery::TrainingSample, n> probes;
        std::array<double, n> prediction, errors;
        for (size_t j = 0; j < probes.size(); ++j)
        {
            const size_t i = start + j;
            probes[j] = { input[i], input[i - size_t (model.shape.dilation)], 0 };
            errors[j] = (double (rendered[i]) - target[i]) * sg::bench::detail::bh (int (j), n);
        }
        juce::String text;
        if (gpu.infer (model, probes, prediction))
        {
            double rms = 0;
            for (double s : prediction) rms += s * s;
            text = "\nVulkan held-out inference: " + juce::String (n)
                + " samples, residual-network output RMS " + juce::String (std::sqrt (rms / n), 6) + ".";
        }
        std::array<std::complex<double>, n> bins;
        const bool onGpu = gpu.fft (errors, bins);
        if (! onGpu)
        {
            std::array<std::complex<float>, n> data;
            for (int i = 0; i < n; ++i) data[i] = { static_cast<float> (errors[i]), 0 };
            sg::FFT fft (n);
            fft.perform (data.data(), false);
            for (int i = 0; i < n; ++i) bins[i] = data[i];
        }
        int peak = 0;
        for (int i = 1; i <= n / 2; ++i)
            if (std::norm (bins[i]) > std::norm (bins[peak])) peak = i;
        if (std::norm (bins[peak]) > 1e-20)
            text += "\nHeld-out error spectrum (" + juce::String (onGpu ? "Vulkan FFT" : "CPU FFT")
                + "), peak bin " + juce::String (double (peak) * rate / n, 1) + " Hz.";
        return text;
    }

    static sg::lab::Neural::Vector equationFeatures (const sg::discovery::Metrics& m)
    {
        // A negative domain coordinate distinguishes equation records from
        // the existing graph feature ranges, preserving v1 graph weights.
        return { float (m.operations) / sg::discovery::Program::size,
                 float (std::clamp (m.change, 0.0, 1.0)),
                 float (std::clamp (m.energy, 0.0, 1.0)),
                 m.recursive ? -0.9f : -0.7f };
    }

    static sg::lab::Neural::Messages equationMessages (const sg::discovery::Program& p)
    {
        using sg::lab::Neural;
        Neural::Messages result;
        const auto used = sg::discovery::active (p);
        const auto operation = [&] (int port)
        {
            return port < 4 ? Neural::mixTag (Neural::tag ("equation input"), port)
                            : Neural::mixTag (Neural::tag ("equation operation"), int (p.graph[port - 4].op));
        };
        for (int i = 0; i < sg::discovery::Program::size; ++i)
            if (used[i + 4])
            {
                const auto& g = p.graph[i];
                const auto target = operation (i + 4);
                Neural::message (result, target);
                Neural::message (result, Neural::edgeTag (operation (g.a), target, 0, 0, sg::SigType::Mod, sg::SigType::Mod));
                if (sg::discovery::binary (g.op))
                    Neural::message (result, Neural::edgeTag (operation (g.b), target, 0, 1, sg::SigType::Mod, sg::SigType::Mod));
            }
        return result;
    }

    static uint64_t equationFingerprint (const std::string& source, float rate)
    {
        // Separate source namespace from native registry signatures.
        sg::lab::Operation op;
        op.type = "equation::" + source;
        return sg::lab::Neural::fingerprint ({ op }, rate);
    }

    void startDiscovery (sg::discovery::Objective objective)
    {
        cancel = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false);
        enableDiscovery (false);
        products.setEnabled (false);
        stop.setEnabled (true);
        const unsigned seed = static_cast<unsigned> (juce::Random::getSystemRandom().nextInt());
        const float rate = proc.getSampleRate() > 0 ? static_cast<float> (proc.getSampleRate()) : 48000.0f;
        setResult ("Synthesizing mathematical programs. Seed " + juce::String (seed) + "...");
        juce::Component::SafePointer<DspLab> safe (this);
        const auto options = neuralOptions();
        workQueue().addJob ([safe, token = cancel, seed, rate, objective, options]
        {
            auto learner = readNeural();
            if (options.enabled) learner.setCapacity (options.capacity);
            const bool rankEquations = options.guidance && options.enabled && learner.ready() && learner.validatedRanking (true);
            bool checkpointFailed = false;
            int measured = 0, accepted = 0;
            juce::File selected;
            juce::String summary;
            sg::discovery::run (seed, rate, objective, [&] { return token->load(); }, [&] (const sg::discovery::Candidate& c)
            {
                ++measured;
                if (options.enabled)
                {
                    learner.observe (equationFingerprint (c.script, rate), equationFeatures (c.metrics), c.report, options.steps, true, equationMessages (c.program));
                    if (! saveNeural (learner)) checkpointFailed = true;
                }
                const auto detail = "Seed " + juce::String (seed)
                    + (objective == sg::discovery::Objective::softResponse ? " / soft response" : " / open-ended")
                    + "\nReference RMS residual: " + juce::String (c.metrics.residual, 8)
                    + "\nActive operations: " + juce::String (c.metrics.operations)
                    + (c.metrics.recursive ? " / with feedback" : " / memoryless")
                    + "\n" + juce::String (c.report.text());
                summary += detail + "\n";
                if (c.report.fails == 0 && ! c.report.results.empty())
                {
                    const auto checked = sg::research::verifyExport (c.program, false, rate, [&] { return token->load(); });
                    if (! checked.valid || ! sg::cpp::parse (c.cpp).ok())
                    {
                        summary += "Export equivalence or C++ declaration check failed.\n";
                        return;
                    }
                    const auto saved = saveEquation ("Discovery " + juce::String (seed) + " " + juce::String (measured),
                        detail + "\nRaw Script maximum error: " + juce::String (checked.maxError, 9),
                        c.script, c.cpp, rate, {}, false, true);
                    if (saved.error.isEmpty() && ! saved.duplicate) { ++accepted; if (selected == juce::File()) selected = saved.file; }
                    else summary += saved.error + "\n";
                }
            }, rankEquations ? std::function<float (const sg::discovery::Program&, const sg::discovery::Metrics&)> ([&] (const auto& p, const auto& m)
            {
                const auto anchor = equationFeatures (m);
                const auto messages = equationMessages (p);
                return seed % static_cast<unsigned> (options.exploreEvery) == 0 ? learner.information (anchor, messages)
                    : learner.priority (learner.embedding (anchor, messages));
            }) : std::function<float (const sg::discovery::Program&, const sg::discovery::Metrics&)> {});
            if (options.enabled) summary += describeNeural (learner);
            if (checkpointFailed) summary += "\nLearning checkpoint write failed.";
            juce::MessageManager::callAsync ([safe, selected, measured, accepted, summary, stopped = token->load()]
            {
                if (safe == nullptr) return;
                safe->reload (selected);
                safe->evolve.setEnabled (true);
                safe->enableDiscovery (true);
                safe->products.setEnabled (true);
                safe->stop.setEnabled (false);
                safe->setResult ((stopped ? "Stopped. " : "Discovery finished. ") + juce::String (measured)
                    + " measured, " + juce::String (accepted) + " saved.\n\n" + summary);
            });
        });
    }

    void discoverySourceMenu()
    {
        const int row = branches.getSelectedItemIndex();
        if (!juce::isPositiveAndBelow (row, files.size()) || files[row].getSize() > 128 * 1024 * 1024) return;
        const auto root = juce::parseXML (files[row]);
        if (!root || !root->hasTagName ("OpenGridDSPLab")) return;
        const auto script = root->getChildElementAllSubText ("Script", {});
        const auto cpp = root->getChildElementAllSubText ("NativeCpp", {});
        juce::PopupMenu menu;
        menu.addItem (1, "View Script source", script.isNotEmpty());
        menu.addItem (2, "View C++ source", cpp.isNotEmpty());
        menu.addItem (3, "Export editable source to My Code", script.isNotEmpty() || cpp.isNotEmpty());
        juce::Component::SafePointer<DspLab> safe (this);
        const auto file = files[row];
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (discoverySource), [safe, file, script, cpp](int item)
        {
            if (safe == nullptr || item == 0) return;
            if (item == 3) { safe->exportDiscovery (file); return; }
            auto* view = new juce::TextEditor();
            view->setMultiLine (true, false);
            view->setReadOnly (true);
            view->setFont (monoFont (14));
            view->setText (item == 1 ? script : cpp, false);
            view->setSize (760, 500);
            juce::DialogWindow::LaunchOptions options;
            options.content.setOwned (view);
            options.dialogTitle = item == 1 ? "Open Grid Script source" : "C++ DSP source";
            options.dialogBackgroundColour = col::panel;
            options.componentToCentreAround = safe.getComponent();
            options.escapeKeyTriggersCloseButton = true;
            options.resizable = true;
            options.launchAsync();
        });
    }

    void exportDiscovery (juce::File file = {})
    {
        const int i = branches.getSelectedItemIndex();
        if (file == juce::File() && juce::isPositiveAndBelow (i, files.size())) file = files[i];
        if (!file.existsAsFile() || file.getSize() > 128 * 1024 * 1024) return;
        auto root = juce::parseXML (file);
        if (root == nullptr || ! root->hasTagName ("OpenGridDSPLab")) return;
        auto script = root->getChildElementAllSubText ("Script", {});
        auto cpp = root->getChildElementAllSubText ("NativeCpp", {});
        if (script.isEmpty() && cpp.isEmpty()) { setResult ("This discovery has no standalone source stored in its checkpoint."); return; }
        const auto dir = codelib::folder().getChildFile ("DSP Lab");
        if (dir.createDirectory().failed()) { setResult ("Could not create the My Code export folder."); return; }
        auto stem = juce::File::createLegalFileName (discoveryName (file));
        if (stem.isEmpty()) stem = "DSP Discovery";
        const auto base = stem;
        for (int suffix = 2; dir.getChildFile (stem + ".sgscript").exists() || dir.getChildFile (stem + ".cpp").exists(); ++suffix)
            stem = base + " " + juce::String (suffix);
        const auto sf = dir.getChildFile (stem + ".sgscript");
        const auto cf = dir.getChildFile (stem + ".cpp");
        if ((script.isNotEmpty() && ! sf.replaceWithText (script)) || (cpp.isNotEmpty() && ! cf.replaceWithText (cpp)))
        {
            setResult ("Export was incomplete. The sources remain in the checkpoint.");
            return;
        }
        setResult ("Published " + stem + " to My Code.\n" + dir.getFullPathName());
    }

    void productMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Generate warm instruments");
        menu.addItem (2, "Generate bright instruments");
        menu.addItem (3, "Generate hybrid instruments from selected equation");
        menu.addItem (4, "Generate an instrument or FX preset bank from the current grid");
        menu.addItem (5, "Generate audio effects (graph search)");
        menu.addItem (6, "Generate reusable DSP (equation discovery)");
        menu.addSeparator();
        menu.addItem (7, "Export selected checkpoint or preset bank...");
        juce::Component::SafePointer<DspLab> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (products), [safe] (int id)
        {
            if (safe == nullptr || id == 0 || ! safe->products.isEnabled()) return;
            if (id == 5) safe->search();
            else if (id == 6) safe->discoveryMenu();
            else if (id == 7) safe->exportPackage();
            else safe->generateProducts (id);
        });
    }

    void generateProducts (int mode)
    {
        std::string equation;
        juce::String parent;
        if (mode == 3)
        {
            const int i = branches.getSelectedItemIndex();
            if (juce::isPositiveAndBelow (i, files.size()) && files[i].getSize() <= 128 * 1024 * 1024)
                if (auto root = juce::parseXML (files[i]))
                {
                    equation = root->getChildElementAllSubText ("Script", {}).toStdString();
                    parent = root->getStringAttribute ("id");
                }
            if (equation.empty()) { setResult ("Select a saved equation discovery to build a hybrid instrument."); return; }
        }
        const bool bank = mode == 4;
        const auto base = bank ? proc.patchToString() : juce::String();
        cancel = std::make_shared<std::atomic<bool>> (false);
        evolve.setEnabled (false); enableDiscovery (false); products.setEnabled (false); stop.setEnabled (true);
        const unsigned seed = static_cast<unsigned> (juce::Random::getSystemRandom().nextInt());
        const float rate = proc.getSampleRate() > 0 ? static_cast<float> (proc.getSampleRate()) : 48000.0f;
        setResult ("Rendering candidates on a background worker...");
        juce::Component::SafePointer<DspLab> safe (this);
        workQueue().addJob ([safe, bank, base, parent, equation, mode, seed, rate, token = cancel]
        {
            juce::File selected;
            juce::String result;
            double best = std::numeric_limits<double>::infinity();
            int saved = 0;
            auto saveProduct = [&] (sg::Patch patch, const sg::product::Sound& sound, int i, double score, const juce::String& root)
            {
                const auto name = (bank ? "Preset bank " : "Instrument ") + juce::String (seed) + " / " + juce::String (i + 1);
                const auto reportText = "Seed " + juce::String (seed) + " / candidate " + juce::String (i + 1)
                    + "\nRMS " + juce::String (sound.rms, 5) + "  Peak " + juce::String (sound.peak, 5)
                    + "\nBrightness " + juce::String (sound.brightness, 5) + "  Release energy " + juce::String (sound.release, 5)
                    + "\n" + juce::String (sound.cpu, 1) + " ns/frame at " + juce::String (rate, 0) + " Hz";
                patch.name = name.toStdString();
                const auto cp = writeCheckpoint (sgio::patchToXml (patch)->toString(), name, root, reportText);
                if (cp.error.isEmpty() && ! cp.duplicate)
                {
                    ++saved;
                    if (score < best) { best = score; selected = cp.file; }
                }
                else result += cp.error + "\n";
            };
            if (bank)
            {
                auto xml = juce::parseXML (base);
                const auto external = [] (const juce::XmlElement& element, const auto& self) -> bool
                {
                    if (element.hasTagName ("Node"))
                    {
                        const auto type = element.getStringAttribute ("type");
                        const auto* entry = sg::Registry::get().find (type.toStdString());
                        if (type == "script" || type == "cpp_code" || (entry != nullptr && entry->spec.cat == sg::Category::Plugin)) return true;
                    }
                    for (auto* child : element.getChildIterator()) if (self (*child, self)) return true;
                    return false;
                };
                sg::Patch original;
                if (xml == nullptr || external (*xml, external) || ! sgio::patchFromXml (*xml, original)
                    || ! sg::product::canMeasurePreset (original) || original.settings.gridMode == sg::GridMode::NoteFX)
                    result = "Preset bank search requires an instrument or audio effect made from built-in modules.";
                else if (! token->load())
                {
                    const auto root = writeCheckpoint (base, "Bank source " + juce::String (seed), {});
                    if (root.error.isNotEmpty()) result += root.error + "\n";
                    else
                    {
                        std::mt19937 rng (seed);
                        std::map<std::pair<int, int>, double> archive;
                        for (int i = 0; i < 12 && ! token->load(); ++i)
                        {
                            sg::Patch patch;
                            if (! sgio::patchFromXml (*xml, patch)) break;
                            sg::product::vary (patch, rng, i);
                            const auto sound = sg::product::render (patch, rate, patch.settings.gridMode == sg::GridMode::AudioFX, 3);
                            if (! sound.valid || sound.cpu * rate > 0.65e9) continue;
                            const auto key = std::pair (int (sound.brightness * 30), int (sound.release * 20));
                            const auto score = sg::product::fitness (sound, sg::product::Character::balanced);
                            if (const auto old = archive.find (key); old != archive.end() && old->second <= score) continue;
                            archive[key] = score;
                            saveProduct (std::move (patch), sound, i, score, root.id);
                        }
                    }
                }
            }
            else
            {
                // Imported checkpoint code must clear the normal Script compiler and offline checks before evaluation.
                const auto compiled = equation.empty() ? nullptr : sg::script::compile (equation);
                if (compiled && (! compiled->ok() || ! sg::script::checkRuntime (*compiled, rate).issues.empty()))
                    result = "The selected equation failed offline Script validation.";
                else
                    sg::product::generate (seed, rate, mode == 1 ? sg::product::Character::warm :
                        mode == 2 ? sg::product::Character::bright : sg::product::Character::balanced, 12, equation,
                        [&] { return token->load(); }, [&] (sg::Patch patch, const sg::product::Sound& sound, int i, double score)
                        { saveProduct (std::move (patch), sound, i, score, parent); });
            }
            juce::MessageManager::callAsync ([safe, selected, saved, result, stopped = token->load()]
            {
                if (safe == nullptr) return;
                safe->reload (selected);
                safe->evolve.setEnabled (true); safe->enableDiscovery (true);
                safe->products.setEnabled (true); safe->stop.setEnabled (false);
                safe->setResult ((stopped ? "Stopped. " : "Product search finished. ") + juce::String (saved)
                    + " saved.\n" + result);
            });
        });
    }

    void exportPackage()
    {
        const int index = branches.getSelectedItemIndex();
        if (! juce::isPositiveAndBelow (index, files.size()) || files[index].getSize() > 128 * 1024 * 1024) return;
        auto chosen = juce::parseXML (files[index]);
        if (chosen == nullptr || ! chosen->hasTagName ("OpenGridDSPLab")) return;
        auto package = std::make_unique<juce::XmlElement> ("OpenGridDSPPackage");
        package->setAttribute ("version", 1);
        const auto id = chosen->getStringAttribute ("id");
        const auto parent = chosen->getStringAttribute ("parent");
        const bool source = chosen->getStringAttribute ("name").startsWith ("Bank source ")
            || chosen->getStringAttribute ("name").startsWith ("Instrument Discovery ");
        const bool member = chosen->getStringAttribute ("name").startsWith ("Preset bank ")
            || chosen->getStringAttribute ("name").startsWith ("Discovery preset ");
        const auto bank = source ? id : member ? parent : juce::String {};
        auto bytes = files[index].getSize();
        package->addChildElement (chosen.release());
        if (bank.isNotEmpty())
            for (const auto& file : files)
            {
                if (file == files[index] || file.getSize() > 128 * 1024 * 1024) continue;
                auto item = juce::parseXML (file);
                if (item == nullptr || ! item->hasTagName ("OpenGridDSPLab")) continue;
                const auto itemName = item->getStringAttribute ("name");
                const bool root = item->getStringAttribute ("id") == bank
                    && (itemName.startsWith ("Bank source ") || itemName.startsWith ("Instrument Discovery "));
                const bool child = item->getStringAttribute ("parent") == bank
                    && (itemName.startsWith ("Preset bank ") || itemName.startsWith ("Discovery preset "));
                if (! root && ! child) continue;
                bytes += file.getSize();
                if (bytes > 128 * 1024 * 1024) { setResult ("Package exceeds the 128 MiB limit."); return; }
                package->addChildElement (item.release());
            }
        const auto content = package->toString();
        if (content.getNumBytesAsUTF8() > 128 * 1024 * 1024) { setResult ("Package exceeds the 128 MiB limit."); return; }
        chooser = std::make_unique<juce::FileChooser> ("Export DSP Lab package",
            folder().getChildFile ("DSP Lab export.sglabpack"), "*.sglabpack");
        juce::Component::SafePointer<DspLab> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting, [safe, content] (const auto& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File()) return;
            const auto file = fc.getResult().withFileExtension (".sglabpack");
            safe->setResult (file.replaceWithText (content) ? "Exported " + file.getFullPathName() : "Package write failed.");
        });
    }

    void importPackage (const juce::XmlElement& root)
    {
        if (root.getIntAttribute ("version") != 1 || root.getNumChildElements() == 0)
        {
            setResult ("Unsupported or empty DSP Lab package.");
            return;
        }
        std::map<juce::String, juce::String> ids;
        for (const auto* item : root.getChildIterator())
        {
            const auto id = item->getStringAttribute ("id");
            auto graph = juce::parseXML (item->getChildElementAllSubText ("Graph", {}));
            if (! item->hasTagName ("OpenGridDSPLab") || item->getIntAttribute ("version") != 1 || id.isEmpty()
                || graph == nullptr || ! graph->hasTagName ("SpectraGridPatch")
                || ! ids.emplace (id, juce::Uuid().toString()).second)
            {
                setResult ("Package contains a malformed or duplicate checkpoint.");
                return;
            }
        }
        if (folder().createDirectory().failed()) { setResult ("Could not create the DSP Lab folder."); return; }
        juce::File last;
        int imported = 0;
        for (const auto* item : root.getChildIterator())
        {
            juce::XmlElement clone (*item);
            const auto id = ids.at (item->getStringAttribute ("id"));
            const auto parent = ids.find (item->getStringAttribute ("parent"));
            clone.setAttribute ("id", id);
            clone.setAttribute ("parent", parent != ids.end() ? parent->second : juce::String {});
            const auto file = folder().getChildFile (juce::File::createLegalFileName (item->getStringAttribute ("name").substring (0, 64))
                                                   + " " + id + ".sglab");
            if (! file.replaceWithText (clone.toString())) break;
            last = file;
            ++imported;
        }
        reload (last);
        setResult ("Imported " + juce::String (imported) + " of " + juce::String (root.getNumChildElements()) + " checkpoints.");
    }

    void choosePatch()
    {
        chooser = std::make_unique<juce::FileChooser> ("Import an Open Grid patch or DSP Lab checkpoint",
                                                        folder(), "*.sgpatch;*.sglab;*.sglabpack");
        juce::Component::SafePointer<DspLab> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safe] (const juce::FileChooser& fc)
            {
                if (safe == nullptr) return;
                const auto file = fc.getResult();
                if (file == juce::File()) return;
                if (file.getSize() > 128 * 1024 * 1024)
                {
                    safe->setResult ("Import exceeds the 128 MiB checkpoint limit.");
                    return;
                }
                auto parsed = juce::parseXML (file);
                if (parsed != nullptr && parsed->hasTagName ("OpenGridDSPPackage"))
                {
                    safe->importPackage (*parsed);
                    return;
                }
                if (parsed != nullptr && parsed->hasTagName ("OpenGridDSPLab") && parsed->getIntAttribute ("version") == 1)
                {
                    const auto id = parsed->getStringAttribute ("id");
                    const auto graph = parsed->getChildElementAllSubText ("Graph", {});
                    safe->importGraph (graph, file.getFileNameWithoutExtension(), id);
                }
                else if (parsed != nullptr)
                    safe->importGraph (parsed->toString(), file.getFileNameWithoutExtension(), {});
                else
                    safe->setResult ("Could not read an Open Grid patch from this file.");
            });
    }

    void importGraph (const juce::String& xml, const juce::String& label, const juce::String& parent)
    {
        auto parsed = juce::parseXML (xml);
        if (parsed == nullptr || ! parsed->hasTagName ("SpectraGridPatch"))
        {
            setResult ("This file does not contain a recognized Open Grid patch.");
            return;
        }
        save (xml, label, parent);
    }

    void checkout (bool fromSelection = false)
    {
        if (const int i = branches.getSelectedItemIndex(); juce::isPositiveAndBelow (i, files.size()))
        {
            if (files[i].getSize() > 128 * 1024 * 1024)
            {
                setResult ("Checkpoint exceeds the 128 MiB load limit.");
                return;
            }
            auto root = juce::parseXML (files[i]);
            if (root == nullptr || ! root->hasTagName ("OpenGridDSPLab") || root->getIntAttribute ("version") != 1)
            {
                setResult ("Checkpoint is damaged or uses an unsupported format.");
                return;
            }
            const auto graph = root->getChildElementAllSubText ("Graph", {});
            const auto measurements = root->getChildElementAllSubText ("Measurements", {});
            if (fromSelection && measurements.isEmpty())
            {
                setResult ("Select Load to Grid to open this saved checkpoint.");
                return;
            }
            sg::Patch restored;
            if (root->hasAttribute ("shape") && ! labarchive::readValidated (graph, restored,
                    root->getChildElementAllSubText ("Script", {})))
            {
                setResult ("This discovery cannot be restored as published.");
                return;
            }
            auto description = root->getChildElementAllSubText ("Description", {});
            if (description.isEmpty() && restored.nodes.empty())
                if (const auto xml = juce::parseXML (graph)) sgio::patchFromXml (*xml, restored);
            if (description.isEmpty() && ! restored.nodes.empty()) description = labarchive::describePatch (restored);
            const auto field = [&](const char* title, const juce::String& value)
            { return value.isEmpty() ? juce::String() : "\n\n" + juce::String (title) + "\n" + value; };
            const auto parameterText = root->getChildElementAllSubText ("Parameters", {});
            const auto technical = root->getChildElementAllSubText ("TechnicalSpecifications", {});
            const bool hasScript = root->getChildElementAllSubText ("Script", {}).isNotEmpty();
            const bool hasCpp = root->getChildElementAllSubText ("NativeCpp", {}).isNotEmpty();
            const auto reportText = field ("Algorithm Name", root->getStringAttribute ("AlgorithmName", root->getStringAttribute ("name")))
                + field ("Description", description)
                + field ("DSP Principle", root->getChildElementAllSubText ("DSPPrinciple", {}))
                + field ("Sound Character", root->getChildElementAllSubText ("SoundCharacter", {}))
                + field ("Parameters", parameterText.isEmpty() && !restored.nodes.empty() ? labarchive::parameterNotes (restored) : parameterText)
                + field ("Suggested Applications", root->getChildElementAllSubText ("SuggestedApplications", {}))
                + field ("Technical Specifications", technical.isEmpty() ? labarchive::technicalNotes (measurements) : technical)
                + field ("Source Code", hasScript && hasCpp ? "Open Grid Script and C++ are available from Source Code."
                    : hasScript ? "Open Grid Script is available from Source Code."
                    : hasCpp ? "C++ is available from Source Code."
                    : "This discovery is an editable patch with no standalone Script or C++ source saved.")
                + (measurements.isNotEmpty() ? "\n\nMeasurements\n" + measurements : juce::String());
            const auto before = proc.patchToString();
            if (graph == before)
            {
                setResult ("Already loaded in this instance." + reportText);
                return;
            }
            const auto target = files[i];
            if (! fromSelection && ! save (before, "Before checkout", activeBranch)) return;
            proc.pushUndo ("Load DSP Lab discovery");
            if (! proc.patchFromString (graph))
            {
                if (! fromSelection) reload (target);
                setResult ("Could not load this graph. The current patch is unchanged.");
                return;
            }
            proc.finishUndoEdit();
            activeBranch = root->getStringAttribute ("id");
            if (! fromSelection) reload (target);
            if (onCheckout) onCheckout();
            setResult ("Loaded " + root->getStringAttribute ("name") + " into this instance." + reportText);
        }
    }

    void analyze()
    {
        const int id = selectedNode ? selectedNode() : -1;
        std::string type, title;
        std::vector<float> knobs;
        {
            const juce::ScopedLock lock (proc.patchLock);
            if (const auto* n = proc.patch.find (id))
            {
                type = n->type;
                title = n->node->spec.name;
                for (int i = 0; i < n->node->numParams(); ++i) knobs.push_back (n->node->p (i));
            }
        }
        if (type.empty() || type == "cpp_code" || type == "script" || type == "vst_plugin")
        {
            setResult ("Select a built-in DSP module. Use the code editor's Bench for your own code.");
            return;
        }
        bench.setEnabled (false);
        setResult ("Measuring " + juce::String (title) + "...");
        const float rate = proc.getSampleRate() > 0 ? static_cast<float> (proc.getSampleRate()) : 48000.0f;
        juce::Component::SafePointer<DspLab> safe (this);
        workQueue().addJob ([safe, type, title, knobs, rate]
        {
            const auto result = sg::bench::run ([&]
            {
                auto node = sg::Registry::get().create (type);
                if (node != nullptr)
                    for (int i = 0; i < node->numParams() && i < static_cast<int> (knobs.size()); ++i)
                        node->setParam (i, knobs[static_cast<size_t> (i)]);
                return node;
            }, { rate, true });
            juce::MessageManager::callAsync ([safe, text = juce::String (title + " / isolated module at "
                                                                       + std::to_string (static_cast<int> (rate)) + " Hz\n"
                                                                       + result.text())]
            {
                if (safe != nullptr)
                {
                    safe->bench.setEnabled (true);
                    safe->setResult (text);
                }
            });
        });
    }

    SpectraGridProcessor& proc;
    juce::TextButton patchMutator { "Preset Mutator" };
    juce::ComboBox mutatorFamily;
    juce::TextButton capture { "Capture" }, load { "Load to Grid" }, importPatch { "Import..." }, bench { "DSP Bench" };
    juce::TextButton evolve { "Evolve audio graph" }, stop { "Pause" };
    juce::TextButton intelligence { "Neural Intelligence" };
    juce::TextButton neuralDiscovery { "Neural Discovery" };
    juce::TextButton research { "Autonomous Research" };
    juce::TextButton gpuCompute { "GPU Compute" };
    juce::TextButton products { "Generate instruments, FX & presets" };
    juce::TextButton discover { "Discover equations" }, exportCode { "Export code" };
    juce::TextButton start { "Start" }, resume { "Resume" }, outputSettings { "Discovery Location" };
    juce::TextButton advanced { "Advanced" }, audition { "Audition" };
    juce::ComboBox experiment;
    juce::ComboBox backend;
    juce::TextButton endSession { "Stop" };
    std::shared_ptr<std::atomic<bool>> endResearch;
    juce::Label destination;
    juce::String lastResult;
    bool showAdvanced = false, showDiagnostics = false, showDetails = false;
    bool correcting = false, failed = false;
    juce::Rectangle<int> statusArea;
    juce::Rectangle<float> headArea, objectiveLabel, backendLabel;
    juce::TextButton segAuto { "Auto" }, segCpu { "CPU" }, segGpu { "GPU" }, segHybrid { "Hybrid" };
    juce::TextButton* backendSeg[4] { &segAuto, &segCpu, &segGpu, &segHybrid };
    juce::TextButton diagSection { "Diagnostics & Details" };
    bool showDiagSection = false;
    juce::String lastState;
    std::deque<std::pair<int, float>> history;
    juce::String stage, metricsText, diagnosticHistory;
    juce::TextButton diagnostics { "Diagnostics" }, details { "Details" };
    std::shared_ptr<std::atomic<bool>> cancel;
    juce::TextEditor name, report;
    juce::ComboBox branches;
    juce::TextButton manageDiscoveries { "Browse Discoveries..." };
    juce::TextButton discoverySource { "Source Code" };
    juce::TextButton manageDiscoveryCode { "Manage Exported Code..." };
    juce::Array<juce::File> files;
    juce::String activeBranch;
    std::unique_ptr<juce::FileChooser> chooser;
};
}
