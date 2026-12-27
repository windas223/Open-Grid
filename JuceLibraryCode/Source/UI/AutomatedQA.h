#pragma once
#include "Theme.h"
#include <future>
#include <thread>
#include <atomic>
#include <memory>
#include <cstring>
#include "../Core/SGBench.h"
#include "QAGraphFixtures.h"
#include "../Plugin/HostedPlugin.h"
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

#include "QAOverlappedPipe.h"

namespace sgui
{
// Own the Windows process tree; assignment occurs before the child executes.
class QAChildProcess
{
public:
#if JUCE_WINDOWS
    ~QAChildProcess() { kill(); if (process) CloseHandle(process); if (job) CloseHandle(job); }
    bool start(const juce::StringArray& args, int)
    {
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_JOB_MEMORY;
        limits.JobMemoryLimit = (SIZE_T) 2 * 1024 * 1024 * 1024;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
        juce::String command;
        for (const auto& arg : args) { if (command.isNotEmpty()) command += " "; command += arg.quoted(); }
        std::wstring wide(command.toWideCharPointer());
        STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, &wide[0], nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) return false;
        process = pi.hProcess;
        if (!AssignProcessToJobObject(job, process) || ResumeThread(pi.hThread) == DWORD(-1))
        { TerminateProcess(process, 1); CloseHandle(pi.hThread); return false; }
        CloseHandle(pi.hThread); return true;
    }
    bool isRunning() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
    void kill() { if (job) TerminateJobObject(job, 1); }
    unsigned getExitCode() const { DWORD code = 1; if (process) GetExitCodeProcess(process, &code); return code; }
private:
    HANDLE process = nullptr, job = nullptr;
#else
public:
    bool start(const juce::StringArray& args, int flags) { return child.start(args, flags); }
    bool isRunning() { return child.isRunning(); }
    void kill() { child.kill(); }
    unsigned getExitCode() { return child.getExitCode(); }
private:
    juce::ChildProcess child;
#endif
};

// Run one fresh native module per message-loop tick. Node::prepare requires
// the message thread. Never use the live patch or route test audio to a device.
class AutomatedQA : public juce::Component, private juce::Timer
{
public:
    AutomatedQA()
    {
        for (auto* b : { &run, &deep, &resume, &stop, &copy, &save }) addAndMakeVisible (*b);
        addAndMakeVisible (status); addAndMakeVisible (report);
        report.setMultiLine (true); report.setReadOnly (true); report.setPopupMenuEnabled (true);
        report.setFont (uiFont (12.f));
        report.setColour(juce::TextEditor::backgroundColourId, col::panel2);
        report.setColour(juce::TextEditor::outlineColourId, col::outline);
        report.setColour(juce::TextEditor::textColourId, col::text);
        report.setVisible(false);
        report.onTextChange = [this] { refreshPresentation(); };
        run.onClick = [this] { start (false); };
        deep.onClick = [this] { start (true); };
        resume.onClick = [this] { restore(); };
        stop.onClick = [this] { finish (true); };
        copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (report.getText()); };
        save.onClick = [this] {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Open Grid QA");
            auto file = dir.getNonexistentChildFile ("QA report", ".txt");
            if (dir.createDirectory().wasOk() && file.replaceWithText (report.getText())) status.setText (file.getFullPathName(), juce::dontSendNotification);
            else status.setText ("Could not save report", juce::dontSendNotification);
        };
        stop.setEnabled (false);
        status.setText ("Native module QA - silent, isolated from the current patch", juce::dontSendNotification);
    }
    ~AutomatedQA() override { stopTimer(); cancelChild(); }
    // Called only by the standalone helper, before opening any audio device.
    static int runChild(const juce::StringArray& args)
    {
        const int i = args.indexOf("--sg-qa");
        if (i < 0 || i + 1 >= args.size()) return 3;
        QAOverlappedPipe pipe;
        if (!pipe.openExisting(args[i+1])) return 4;
        QAOverlappedPipe heartbeat;
        if (!heartbeat.openExisting(args[i+1] + "-heartbeat")) return 8;
        std::atomic<bool> done{false};
        std::thread pulse([&] {
            while (!done.load()) {
                const char tick = 1;
                if (heartbeat.write(&tick, 1, 500) != 1) break;
                for (int n = 0; n < 10 && !done.load(); ++n) juce::Thread::sleep(25);
            }
        });
        struct JoinPulse { std::atomic<bool>& done; std::thread& thread;
            ~JoinPulse() { done.store(true); thread.join(); } } join{done, pulse};
        for (;;) {
            char command[4096]{};
            if (pipe.read(command, sizeof(command), -1) != sizeof(command)) return 0;
            auto request = juce::parseXML(juce::String::fromUTF8(command));
            if (!request || !request->hasTagName("TEST")) return 5;
            AutomatedQA qa;
            qa.full = request->getBoolAttribute("full");
            if (request->getBoolAttribute("graph")) qa.fixture = request->getIntAttribute("fixture");
            else qa.ids.push_back(request->getStringAttribute("id").toStdString());
            qa.runLocalTest();
            juce::XmlElement result("OGQA");
            result.setAttribute("pass", qa.passed); result.setAttribute("fail", qa.failed);
            result.setAttribute("warn", qa.warned); result.setAttribute("skip", qa.skipped);
            result.createNewChildElement("report")->addTextElement(qa.report.getText());
            auto payload = result.toString();
            auto length = (int)payload.getNumBytesAsUTF8();
            if (length <= 0 || length > 16 * 1024 * 1024) return 6;
            if (pipe.write(&length, sizeof(length), 5000) != sizeof(length) ||
                pipe.write(payload.toRawUTF8(), length, 5000) != length) return 7;
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8); auto bar = r.removeFromTop (30); int remaining = 6;
        for (auto* b : { &run, &deep, &resume, &stop, &copy, &save }) b->setBounds (bar.removeFromLeft (bar.getWidth() / remaining--).reduced (2));
        status.setBounds (r.removeFromTop (juce::roundToInt(24.f * textScaleRef())));
        summaryBounds = r.removeFromTop(juce::jmin(r.getHeight()/2, juce::roundToInt(48.f * textScaleRef())));
        r.removeFromTop(4);
        reportBounds = r;
        report.setBounds(r);
        report.setFont(uiFont(12.f));
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(col::panel);
        auto r = summaryBounds;
        auto cards = r.removeFromTop(juce::jmax(0, r.getHeight()-9));
        const int completed = passed + failed + warned + skipped;
        const int planned = ids.empty() ? 0 : (int)ids.size()+5;
        const juce::String names[] = { "Completed", "Passed", "Warnings", "Failed", "Skipped" };
        const int values[] = { completed, passed, warned, failed, skipped };
        const juce::Colour colours[] = { col::text, col::accent, col::warn, col::error, col::textDim };
        for (int i=0; i<5; ++i) {
            auto card = cards.removeFromLeft(cards.getWidth()/(5-i)).reduced(3,1);
            g.setColour(col::panel2); g.fillRoundedRectangle(card.toFloat(),5.f);
            auto inner = card.reduced(7,2);
            g.setFont(uiFont(11.f)); g.setColour(col::textDim);
            g.drawFittedText(names[i],inner.removeFromLeft(inner.getWidth()/2),juce::Justification::centredLeft,1);
            g.setFont(uiFont(14.f,true)); g.setColour(colours[i]);
            g.drawFittedText(planned == 0 ? juce::String("--") : juce::String(values[i]) + (i==0 ? "/"+juce::String(planned) : juce::String()),inner,juce::Justification::centredRight,1);
        }
        auto track = r.reduced(3,2).toFloat(); track.setWidth(juce::jmin(track.getWidth(),180.f*textScaleRef()));
        g.setColour(col::outline); g.fillRoundedRectangle(track,3.f);
        if (planned > 0) { g.setColour(col::accent); g.fillRoundedRectangle(track.withWidth(track.getWidth()*juce::jlimit(0.f,1.f,(float)completed/planned)),3.f); }
        if (!report.isVisible()) {
            g.setColour(col::panel2); g.fillRoundedRectangle(reportBounds.toFloat(),6.f);
            g.setColour(col::textDim); g.setFont(uiFont(13.f,true));
            g.drawFittedText("Ready to run diagnostics",reportBounds.reduced(8),juce::Justification::centred,1);
        }
    }

private:
    juce::TextButton run { "Run QA" }, deep { "Run Full QA" }, resume { "Resume QA" }, stop { "Stop" }, copy { "Copy" }, save { "Save report" };
    juce::Label status; juce::TextEditor report;
    juce::Rectangle<int> summaryBounds, reportBounds;
    void refreshPresentation() { report.setVisible(report.getTotalNumChars() > 0); repaint(); }
    std::vector<std::string> ids;
    size_t cursor = 0; int fixture = 0; int passed = 0, failed = 0, warned = 0, skipped = 0;
    bool full = false;
    std::unique_ptr<QAChildProcess> child;
    std::shared_ptr<QAOverlappedPipe> completionPipe, heartbeatPipe;
    std::shared_ptr<std::atomic<bool>> cancelled;
    unsigned generation = 0;
    juce::File checkpoint;
    void persist(const juce::String& phase)
    {
        if (checkpoint == juce::File()) return;
        juce::XmlElement state("OGQA_CHECKPOINT");
        state.setAttribute("phase", phase); state.setAttribute("test", currentTest);
        state.setAttribute("cursor", (int)cursor); state.setAttribute("fixture", fixture);
        state.setAttribute("pass", passed); state.setAttribute("fail", failed);
        state.setAttribute("warn", warned); state.setAttribute("skip", skipped);
        state.setAttribute("full", full);
        auto* list = state.createNewChildElement("modules");
        for (const auto& id : ids) list->createNewChildElement("module")->setAttribute("id", juce::String(id));
        state.createNewChildElement("report")->addTextElement(report.getText());
        juce::TemporaryFile temp(checkpoint);
        if (!state.writeTo(temp.getFile()) || !temp.overwriteTargetFileWithTemporary())
            status.setText("QA checkpoint write failed", juce::dontSendNotification);
    }
    juce::File workerExe;
    juce::String completedPayload;
    bool resultReady = false;
    bool activeTest = false;

    juce::String currentTest;
    juce::uint32 started = 0;
    void cancelChild()
    {
        ++generation;
        if (cancelled) cancelled->store(true);
        if (completionPipe) completionPipe->cancel();
        if (heartbeatPipe) heartbeatPipe->cancel();
        if (child && child->isRunning()) child->kill();
        child.reset(); completionPipe.reset(); heartbeatPipe.reset();
        activeTest = false; resultReady = false;
    }

    void append (const juce::String& s) { report.setText (report.getText() + s + "\n", false); report.moveCaretToEnd(); refreshPresentation(); }
    void restore()
    {
        if (stop.isEnabled()) return;
        auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("OpenGrid").getChildFile("QA");
        auto files = dir.findChildFiles(juce::File::findFiles, false, "session*.xml");
        juce::File candidate; juce::Time newest;
        for (const auto& file : files) {
            auto state = juce::parseXML(file);
            if (state && state->hasTagName("OGQA_CHECKPOINT") && state->getStringAttribute("phase") != "finished" && state->getChildByName("modules") && file.getLastModificationTime() > newest) { candidate = file; newest = file.getLastModificationTime(); }
        }
        auto state = juce::parseXML(candidate);
        if (!state) { append("No resumable QA checkpoint"); return; }
        std::vector<std::string> saved;
        for (auto* entry : state->getChildByName("modules")->getChildIterator()) saved.push_back(entry->getStringAttribute("id").toStdString());
        std::vector<std::string> current;
        for (const auto& t : sg::Registry::get().all()) current.push_back(t->spec.id);
        if (saved != current) { append("Checkpoint module registry changed; start a fresh QA session"); return; }
        workerExe = sghost::PluginHost::get().scannerExecutable();
        if (!workerExe.existsAsFile()) { append("QA helper unavailable"); return; }
        ids = std::move(saved); checkpoint = candidate;
        cursor = (size_t) juce::jlimit(0, (int)ids.size(), state->getIntAttribute("cursor"));
        fixture = juce::jlimit(0, 5, state->getIntAttribute("fixture"));
        passed = state->getIntAttribute("pass"); failed = state->getIntAttribute("fail"); warned = state->getIntAttribute("warn"); skipped = state->getIntAttribute("skip"); full = state->getBoolAttribute("full");
        if (auto* text = state->getChildByName("report")) report.setText(text->getAllSubText(), false);
        if (state->getStringAttribute("phase") == "running-test") { ++failed; append("FAIL INTERRUPTED " + state->getStringAttribute("test")); }
        append("Resumed QA checkpoint"); persist("resumed");
        run.setEnabled(false); deep.setEnabled(false); resume.setEnabled(false); stop.setEnabled(true); scheduleNext();
    }
    void start (bool detailed)
    {
        ids.clear(); for (const auto& t : sg::Registry::get().all()) ids.push_back (t->spec.id);
        cursor = 0; fixture = 0; passed = failed = warned = skipped = 0; full = detailed;
        report.setText ("Open Grid Automated QA\n" + juce::Time::getCurrentTime().toString (true, true) + "\n", false);
        append ("NOT RUN: product export, GUI interaction, hosted plugins, GPU, script/C++ fixtures, sampler-specific validation, baseline comparison, distribution, auto repair and rollback.");
        workerExe = sghost::PluginHost::get().scannerExecutable();
        if (!workerExe.existsAsFile()) { append("NOT RUN: standalone QA helper not installed. Start the matching Open Grid standalone first."); return; }
        auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("OpenGrid").getChildFile("QA");
        if (dir.createDirectory().wasOk()) checkpoint = dir.getNonexistentChildFile("session", ".xml");
        else { append("WARN checkpoint directory unavailable"); checkpoint = {}; }
        append ("Isolated standalone helper; persistent worker; framed IPC. No audio device is opened.");
        persist("started");
        run.setEnabled (false); deep.setEnabled (false); resume.setEnabled(false); stop.setEnabled (true); scheduleNext();
    }
    void finish (bool cancelled)
    {
        stopTimer();
        if (cancelled && activeTest) { ++skipped; append("SKIP cancelled " + currentTest); }
        cancelChild(); run.setEnabled (true); deep.setEnabled (true); resume.setEnabled(true); stop.setEnabled (false);
        append (juce::String (cancelled ? "CANCELLED" : "FINISHED") + ": pass " + juce::String (passed) + ", warn " + juce::String (warned) + ", fail " + juce::String (failed) + ", skipped " + juce::String (skipped) + ", not run " + juce::String ((int)(ids.size()-cursor) + 5 - fixture));
        persist(cancelled ? "cancelled" : "finished");
        status.setText (cancelled ? "Cancelled" : "Module and graph QA finished", juce::dontSendNotification);
        refreshPresentation();
    }
    void scheduleNext()
    {
        juce::Component::SafePointer<AutomatedQA> safe(this);
        const auto token = generation;
        juce::MessageManager::callAsync([safe, token] {
            if (safe && safe->generation == token && safe->stop.isEnabled()) safe->timerCallback();
        });
    }
    void timerCallback() override
    {
        if (activeTest) {
            if (!resultReady) return;
            auto result = juce::parseXML(completedPayload); activeTest = false; resultReady = false;
            if (result && result->hasTagName("OGQA") && result->getIntAttribute("pass") + result->getIntAttribute("fail") + result->getIntAttribute("warn") + result->getIntAttribute("skip") == 1) {
                passed += result->getIntAttribute("pass"); failed += result->getIntAttribute("fail");
                warned += result->getIntAttribute("warn"); skipped += result->getIntAttribute("skip");
                if (auto* text = result->getChildByName("report")) append(text->getAllSubText());
            } else { ++failed; append("FAIL IPC " + currentTest); cancelChild(); }
            persist("completed-test"); scheduleNext(); return;
        }
        if (cursor >= ids.size() && fixture >= 5) { finish(false); return; }
        if (!child || !child->isRunning()) {
            cancelChild();
            auto name = "ogqa-" + juce::Uuid().toString();
            completionPipe = std::make_shared<QAOverlappedPipe>();
            heartbeatPipe = std::make_shared<QAOverlappedPipe>();
            child = std::make_unique<QAChildProcess>();
            if (!completionPipe->createNewPipe(name, true) || !heartbeatPipe->createNewPipe(name + "-heartbeat", true) || !child->start({workerExe.getFullPathName(), "--sg-qa", name}, 0)) {
                append("FAIL worker launch"); finish(true); return;
            }
        }
        const bool graph = cursor >= ids.size();
        currentTest = graph ? juce::String(fixture++) : juce::String(ids[cursor++]);
        status.setText("QA worker: " + currentTest, juce::dontSendNotification);
        persist("running-test");
        juce::XmlElement request("TEST"); request.setAttribute("full", full); request.setAttribute("graph", graph);
        request.setAttribute("id", currentTest); request.setAttribute("fixture", currentTest.getIntValue());
        auto payload = request.toString(); auto pipe = completionPipe; auto heartbeat = heartbeatPipe;
        started = juce::Time::getMillisecondCounter(); activeTest = true;
        cancelled = std::make_shared<std::atomic<bool>>(false);
        auto cancel = cancelled;
        juce::Component::SafePointer<AutomatedQA> safe(this);
        const auto token = generation;
        std::thread([pipe, heartbeat, payload, cancel, safe, token, timeout = full ? 300000u : 60000u] {
            auto readResult = [&]() -> juce::String {
                char command[4096]{};
                if (payload.getNumBytesAsUTF8() >= sizeof(command)) return {};
                std::memcpy(command, payload.toRawUTF8(), payload.getNumBytesAsUTF8());
                if (pipe->write(command, sizeof(command), 1000) != sizeof(command)) return {};
                // Separate heartbeat reader; bounded waits permit cancellation.
                std::atomic<bool> finished{false}, alive{true};
                std::thread monitor([&] {
                    while (!finished.load() && !cancel->load()) {
                        char tick = 0;
                        if (heartbeat->read(&tick, 1, 3000) != 1 || tick != 1) { alive.store(false); pipe->cancel(); break; }
                    }
                });
                struct JoinMonitor { std::atomic<bool>& done; std::thread& thread;
                    ~JoinMonitor() { done.store(true); thread.join(); } } join{finished, monitor};
                int length = 0;
                if (pipe->read(&length, sizeof(length), (int)timeout) != sizeof(length) || length <= 0 || length > 16 * 1024 * 1024 || cancel->load() || !alive.load()) return {};
                juce::MemoryBlock data((size_t)length);
                if (pipe->read(data.getData(), length, 5000) != length) return {};
                return juce::String::fromUTF8(static_cast<const char*>(data.getData()), length);
            };
            juce::String result;
            try { result = readResult(); } catch (...) {}
            if (!cancel->load()) juce::MessageManager::callAsync([safe, token, result] {
                if (safe && safe->generation == token && safe->activeTest) {
                    safe->completedPayload = result; safe->resultReady = true; safe->timerCallback();
                }
            });
        }).detach();
    }

    void runLocalTest()
    {
        if (cursor >= ids.size()) {
            if (fixture >= 5) { finish (false); return; }
            const int f = fixture++;
            juce::String name, details;
            bool ok = false;
            try {
                if (f == 0) { name = "Init synth XML state roundtrip"; ok = qa::roundTrip(); }
                else {
                    name = f == 1 ? "Poly graph" : f == 2 ? "Mono graph" : f == 3 ? "Legato graph" : "MPE graph";
                    ok = qa::renderGraph(f == 2 ? sg::VoiceMode::Mono : f == 3 ? sg::VoiceMode::Legato : sg::VoiceMode::Poly, f == 4, f == 4 ? 96000.f : 48000.f, f == 4 ? 128 : 64, details);
                }
            } catch (...) { details = "exception"; }
            if (ok) ++passed; else ++failed;
            append(juce::String(ok ? "PASS " : "FAIL ") + name + " " + details);
            return;
        }
        const auto id = ids[cursor++]; const auto* type = sg::Registry::get().find (id);
        status.setText (juce::String ((int)cursor) + "/" + juce::String ((int)ids.size()) + " - " + juce::String (id), juce::dontSendNotification);
        if (!type || type->spec.cat == sg::Category::Plugin || type->spec.outs.empty() || id == "cpp_code" || id == "script" || id == "graph_region")
        { ++skipped; append ("SKIP " + juce::String (id) + " (requires dedicated fixture)"); return; }
        try
        {
            auto node = sg::Registry::get().create (id);
            if (!node) { ++failed; append ("FAIL " + juce::String (id) + " factory returned null"); return; }
            sg::bench::detail::Rig rig (std::move (node), 48000.f);
            rig.noteOn (60); rig.measure = true;
            rig.render (4096, [] (int64_t t) { return 0.25f * (float)std::sin (6.283185307179586 * 440.0 * t / 48000.0); });
            if (rig.invalid) { ++failed; append ("FAIL " + juce::String (id) + " nonfinite samples: " + juce::String ((int)rig.invalid)); return; }
            auto peak = *std::max_element (rig.blockUs.begin(), rig.blockUs.end());
            bool slow = peak > 1e6 * 64 / 48000;
            if (full)
            {
                sg::bench::Options opt; opt.qa = true; opt.quick = false;
                auto result = sg::bench::run ([id] { return sg::Registry::get().create (id); }, opt);
                append (juce::String (id) + "\n" + juce::String (result.text()));
                if (result.fails) { ++failed; return; }
                if (result.results.empty()) { ++skipped; return; }
                slow = slow || result.warns > 0;
            }
            if (slow) ++warned; else ++passed;
            append (juce::String (slow ? "WARN " : "PASS ") + juce::String (id) + " finite output; peak callback " + juce::String (peak, 2) + " us");
        }
        catch (const std::exception& e) { ++failed; append ("FAIL " + juce::String (id) + " " + juce::String (e.what())); }
        catch (...) { ++failed; append ("FAIL " + juce::String (id) + " unknown exception"); }
    }
};
}
