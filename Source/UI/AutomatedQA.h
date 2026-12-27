#pragma once
#include "Theme.h"
#include <future>
#include <set>
#include <thread>
#include <atomic>
#include <memory>
#include <cstring>
#include <mutex>
#include <vector>
#include "../Core/SGQA2.h"
#include "QAGraphFixtures.h"
#include "QAWorkers.h"
#include "ModuleStructureQA.h"
#include "QAReportExport.h"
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
    explicit AutomatedQA(bool workerMode = false) : headless(workerMode)
    {
        if (headless) return;
        for (auto* b : { &run, &increment, &parallelDeep, &deep, &structure, &stress, &resume, &stop, &copy, &save }) addAndMakeVisible (*b);
        addAndMakeVisible (status); addAndMakeVisible (report);
        report.setMultiLine (true); report.setReadOnly (true); report.setPopupMenuEnabled (true);
        report.setFont (uiFont (12.f));
        report.setColour(juce::TextEditor::backgroundColourId, col::panel2);
        report.setColour(juce::TextEditor::outlineColourId, col::outline);
        report.setColour(juce::TextEditor::textColourId, col::text);
        report.setVisible(false);
        report.onTextChange = [this] { refreshPresentation(); };
        addAndMakeVisible(isolate);
        isolate.setTooltip("Full QA and Stress QA. Run timing tests one at a time for comparable CPU and deadline measurements.");
        run.onClick = [this] { start (false, false); };
        increment.onClick = [this] { start(false, false, true); };
        parallelDeep.onClick = [this] { start(false, false, false, true); };
        stress.onClick = [this] { start(true, false, false, false, true); };
        stress.setTooltip("Full suite with 256 measured callbacks for every rate and buffer size.");
        deep.setTooltip("Adaptive QA. Extends risky rate/buffer pairs to 256 callbacks.");
        deep.onClick = [this] { start (true, false); };
        structure.onClick = [this] { start(false, true); };
        resume.onClick = [this] { restore(); };
        stop.onClick = [this] { finish (true); };
        copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(qareport::repairText(diagnostics) + "\nQA LOG\n" + fullLog()); };
        save.onClick = [this] { chooseReportLocation(); };
        stop.setEnabled (false);
        status.setText ("QA Suite 2.0 - isolated from the current patch", juce::dontSendNotification);
    }
    ~AutomatedQA() override { stopTimer(); cancelChild(); }
    // Called only by the standalone helper, before opening any audio device.
    static int runChild(const juce::StringArray& args, SpectraGridProcessor& processor)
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
            AutomatedQA qa(true);
            const auto testStart = juce::Time::getMillisecondCounterHiRes();
            qa.adaptive = request->getBoolAttribute("adaptive");
            qa.full = request->getBoolAttribute("full");
            qa.timingOnly = request->getBoolAttribute("timingOnly");
            qa.deepDSP = request->getBoolAttribute("deepDSP");
            if (request->getBoolAttribute("graph")) qa.fixture = request->getIntAttribute("fixture");
            else qa.ids.push_back(request->getStringAttribute("id").toStdString());
            juce::XmlElement result("OGQA"); result.setAttribute("deepDSP", qa.deepDSP); result.setAttribute("splitQA", true); result.setAttribute("adaptive",qa.adaptive);
            if (request->getBoolAttribute("structure"))
            {
                structureqa::Result measured;
                try { structureqa::run(processor, request->getStringAttribute("id").toStdString(), measured); }
                catch (const std::exception& e) { measured.status = "TEST_ERROR"; measured.summary = juce::String(e.what()); }
                catch (...) { measured.status = "TEST_ERROR"; measured.summary = "Unknown UI fixture exception"; }
                qa.passed = measured.status == "PASS"; qa.warned = measured.status == "WARN";
                qa.incomplete = measured.status == "INCOMPLETE"; qa.errors = measured.status == "TEST_ERROR";
                qa.failed = measured.status == "FAIL"; qa.skipped = measured.status == "SKIP";
                qa.append(measured.status + " STRUCTURE " + request->getStringAttribute("id") + ": " + measured.summary);
                measured.details.setAttribute("module", request->getStringAttribute("id"));
                measured.details.setAttribute("result", measured.status);
                measured.details.setAttribute("summary", measured.summary);
                result.addChildElement(new juce::XmlElement(measured.details));
            }
            else qa.runLocalTest();
            result.setAttribute("elapsedMs", juce::Time::getMillisecondCounterHiRes() - testStart);
            result.setAttribute("qaVersion", 4); result.setAttribute("pass", qa.passed); result.setAttribute("fail", qa.failed);
            result.setAttribute("warn", qa.warned); result.setAttribute("skip", qa.skipped); result.setAttribute("errors", qa.errors); result.setAttribute("review", qa.review); result.setAttribute("incomplete", qa.incomplete);
            {
                auto* score=result.createNewChildElement("score");
                score->setAttribute("module",request->getBoolAttribute("graph") ? "graph_fixture_" + request->getStringAttribute("id") : request->getStringAttribute("id"));
                score->setAttribute("summary",qa.fullLog().getLastCharacters(1600));
                for(auto* item:qa.diagnostics.getChildIterator()) if(item->hasTagName("finding")) score->addChildElement(new juce::XmlElement(*item));
                score->setAttribute("phase",request->getBoolAttribute("graph")?"GRAPH":request->getBoolAttribute("structure")?"UI":qa.timingOnly?"TIMING":qa.deepDSP?"ANALYSIS":"SMOKE");
                score->setAttribute("result",qa.failed?"FAIL":qa.errors?"TEST_ERROR":qa.review?"REVIEW":qa.incomplete?"INCOMPLETE":qa.warned?"WARN":qa.skipped?"SKIP":"PASS");
            }
            result.createNewChildElement("report")->addTextElement(qa.fullLog());
            auto payload = result.toString();
            auto length = (int)payload.getNumBytesAsUTF8();
            if (length <= 0 || length > 16 * 1024 * 1024) return 6;
            if (request->hasAttribute("mapping")) {
                auto file = juce::File(request->getStringAttribute("mapping"));
                if (file.getSize() == 1024 * 1024 && length <= 1024 * 1024) {
                    juce::MemoryMappedFile mapped(file, juce::MemoryMappedFile::readWrite);
                    if (mapped.getData()) {
                        std::memcpy(mapped.getData(), payload.toRawUTF8(), (size_t)length);
                        int signal = -length;
                        if (pipe.write(&signal, sizeof(signal), 5000) != sizeof(signal)) return 7;
                        continue;
                    }
                }
            }
            if (pipe.write(&length, sizeof(length), 5000) != sizeof(length) ||
                pipe.write(payload.toRawUTF8(), length, 5000) != length) return 7;
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(8);
        const int rowHeight = juce::jmax(30, juce::roundToInt(30.f * textScaleRef()));
        auto first = r.removeFromTop(rowHeight); int remaining = 5;
        for (auto* b : { &run, &increment, &parallelDeep, &deep, &structure }) b->setBounds(first.removeFromLeft(first.getWidth()/remaining--).reduced(2));
        auto second = r.removeFromTop(rowHeight); remaining = 5;
        for (auto* b : { &stress, &resume, &stop, &copy, &save }) b->setBounds(second.removeFromLeft(second.getWidth()/remaining--).reduced(2));
        auto info = r.removeFromTop(juce::roundToInt(28.f * textScaleRef()));
        isolate.setBounds(info.removeFromRight(juce::jmin(info.getWidth()/2,juce::roundToInt(188.f*textScaleRef()))));
        status.setBounds(info);
        summaryBounds = r.removeFromTop(juce::jmin(r.getHeight()/2, juce::roundToInt((r.getWidth()<1300.f*textScaleRef()?78.f:48.f) * textScaleRef())));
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
        const int completed = passed + failed + warned + skipped + incomplete + review + errors;
        const int planned = ids.empty() ? 0 : plannedTests();
        const juce::String names[] = { "Processed", "Passed", "Warnings", "Failed", "Skipped", "Incomplete", "Review", "Test error" };
        const int values[] = { completed, passed, warned, failed, skipped, incomplete, review, errors };
        const juce::Colour colours[] = { col::text, col::accent, col::warn, col::error, col::textDim, col::textDim, col::warn, col::error };
        const int cols = cards.getWidth() < 1300.f*textScaleRef() ? 4 : 8;
        for (int i=0; i<8; ++i) {
            const int cw=cards.getWidth()/cols, ch=cards.getHeight()/(8/cols);
            auto card = juce::Rectangle<int>(cards.getX()+cw*(i%cols),cards.getY()+ch*(i/cols),cw,ch).reduced(3,1);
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
    juce::ToggleButton isolate { "Isolate CPU timing" };
    bool isolatedTiming = false, adaptive = false;
    juce::TextButton stress { "Stress QA" }, increment { "Incremental QA" }, parallelDeep { "Parallel Deep DSP QA" }, run { "Run QA" }, deep { "Full QA 2.0" }, structure { "Module Structure Test" }, resume { "Resume QA" }, stop { "Stop" }, copy { "Copy AI repair instructions" }, save { "Save QA Results" };
    juce::Label status; juce::TextEditor report;
    juce::StringArray logLines;
    bool headless = false;
    juce::uint32 lastPreview = 0, lastCheckpoint = 0;
    juce::String fullLog() const { return logLines.joinIntoString("\n"); }
    void updatePreview(bool force = false)
    {
        if (headless) return;
        const auto now = juce::Time::getMillisecondCounter();
        if (!force && now - lastPreview < 200) return;
        lastPreview = now;
        juce::StringArray tail;
        const int first = juce::jmax(0, logLines.size() - 80);
        if (first > 0) tail.add("Recent results (complete log in TXT/JSON export)");
        for (int i = first; i < logLines.size(); ++i) tail.add(logLines[i]);
        report.setText(tail.joinIntoString("\n"), false);
        report.moveCaretToEnd(); refreshPresentation();
    }
    juce::Rectangle<int> summaryBounds, reportBounds;
    void refreshPresentation() { report.setVisible(report.getTotalNumChars() > 0); repaint(); }
    std::vector<std::string> ids;
    size_t cursor = 0; int fixture = 0; int passed = 0, failed = 0, warned = 0, skipped = 0, incomplete = 0, review = 0, errors = 0;
    bool timingOnly = false, full = false, structureOnly = false, deepDSP = false, incremental = false;
    struct SmokeCache {
        juce::String build;
        std::set<std::string> passes;
    } previousSmoke, currentSmoke;

    // Fingerprint the entire helper including statically linked DSP dependencies.
    static juce::String workerKey(const juce::File& exe) {
        juce::FileInputStream input(exe);
        const auto size = input.getTotalLength();
        if (!input.openedOk() || size <= 0) return {};
        uint64_t hash = 14695981039346656037ull;
        std::vector<unsigned char> data(256 * 1024);
        for (auto left = size; left > 0;) {
            const int n = input.read(data.data(), (int)data.size());
            if (n <= 0 || n > left) return {};
            for (int i = 0; i < n; ++i) hash = (hash ^ data[(size_t)i]) * 1099511628211ull;
            left -= n;
        }
        return exe.getFullPathName() + "|" + juce::String(size) + "|" + juce::String::toHexString((juce::int64)hash);
    }
    juce::XmlElement diagnostics { "diagnostics" };
    juce::String lastPhase = "not started";
    size_t moduleTests() const { return ids.size() * (full && !structureOnly ? 3u : 1u); }
    int graphTests() const { return structureOnly ? 0 : 5; }
    int plannedTests() const { return (int)moduleTests() + graphTests(); }
    std::unique_ptr<juce::FileChooser> reportChooser;
    bool exportBusy = false;
    void chooseReportLocation()
    {
        if (exportBusy || reportChooser) return;
        if (logLines.isEmpty()) { status.setText("Run QA before saving", juce::dontSendNotification); return; }
        const auto preference = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Open Grid").getChildFile("qa-export-folder.txt");
        auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        if (preference.existsAsFile()) {
            auto path = preference.loadFileAsString().trim();
            if (juce::File::isAbsolutePath(path) && juce::File(path).isDirectory()) dir = juce::File(path);
        }
        auto name = "Open_Grid_QA_Report_" + juce::Time::getCurrentTime().formatted("%Y-%m-%d_%H-%M-%S") + ".zip";
        reportChooser = std::make_unique<juce::FileChooser>("Save QA Results", dir.getChildFile(name), "*.zip;*.json;*.txt;*.csv", true);
        juce::Component::SafePointer<AutomatedQA> safe(this);
        reportChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting, [safe, preference](const juce::FileChooser& chooser) {
            if (!safe) return;
            auto file = chooser.getResult();
            juce::MessageManager::callAsync([safe, file, preference] {
                if (!safe) return;
                safe->reportChooser.reset();
                if (file == juce::File()) return;
                auto ext = file.getFileExtension().toLowerCase();
                if (ext != ".txt" && ext != ".json" && ext != ".zip" && ext != ".csv") {
                    safe->status.setText("Choose a .txt, .json, .csv or .zip filename", juce::dontSendNotification); return;
                }
                auto snapshot = std::make_shared<juce::XmlElement>(safe->diagnostics);
                auto lines = safe->logLines;
                auto phase = safe->stop.isEnabled() ? juce::String("running") : safe->lastPhase;
                auto worker = safe->workerExe;
                int p = safe->passed, w = safe->warned, f = safe->failed, k = safe->skipped, n = safe->plannedTests(), inc=safe->incomplete, rev=safe->review, err=safe->errors;
                safe->exportBusy = true; safe->save.setEnabled(false);
                std::thread([safe, file, preference, snapshot, lines, phase, worker, p, w, f, k, n, inc, rev, err, ext] {
                    bool ok = false;
                    try {
                        auto log = lines.joinIntoString("\n");
                        auto txt = log + "\n" + qareport::repairText(*snapshot);
                        auto csv = qareport::issueTable(*snapshot,true);
                        auto json = qareport::json(*snapshot, log, p, w, f, k, n, phase, worker, inc, rev, err);
                        juce::TemporaryFile temp(file);
                        if (ext == ".zip") {
                            juce::ZipFile::Builder zip;
                            zip.addEntry(new juce::MemoryInputStream(txt.toRawUTF8(), txt.getNumBytesAsUTF8(), true), 1, "QA_Report.txt", juce::Time::getCurrentTime());
                            zip.addEntry(new juce::MemoryInputStream(json.toRawUTF8(), json.getNumBytesAsUTF8(), true), 1, "QA_Report.json", juce::Time::getCurrentTime());
                            zip.addEntry(new juce::MemoryInputStream(csv.toRawUTF8(), csv.getNumBytesAsUTF8(), true), 1, "QA_Issues.csv", juce::Time::getCurrentTime());
                            { juce::FileOutputStream out(temp.getFile(), 1024 * 1024); ok = out.openedOk() && zip.writeToStream(out, nullptr); out.flush(); ok = ok && out.getStatus().wasOk(); }
                        } else ok = temp.getFile().replaceWithText(ext == ".json" ? json : ext == ".csv" ? csv : txt);
                        if (ok) ok = temp.overwriteTargetFileWithTemporary();
                        if (ok && preference.getParentDirectory().createDirectory().wasOk())
                            preference.replaceWithText(file.getParentDirectory().getFullPathName());
                    } catch (...) { ok = false; }
                    juce::MessageManager::callAsync([safe, file, ok] {
                        if (!safe) return;
                        safe->exportBusy = false; safe->save.setEnabled(true);
                        safe->status.setText(ok ? "QA results saved: " + file.getFullPathName() : "QA export failed", juce::dontSendNotification);
                    });
                }).detach();
            });
        });
    }
    void saveReports(const juce::String& phase)
    {
        if (fullLog().isEmpty()) { status.setText("Run QA before saving", juce::dontSendNotification); return; }
        auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Open Grid QA");
        if (!dir.createDirectory().wasOk()) { status.setText("Could not create QA report folder", juce::dontSendNotification); return; }
        auto txt = dir.getNonexistentChildFile("QA report", ".txt");
        auto json = txt.withFileExtension(".json");
        if (json.existsAsFile()) { txt = dir.getNonexistentChildFile("QA " + juce::Uuid().toString(), ".txt"); json = txt.withFileExtension(".json"); }
        const bool c = txt.withFileExtension(".csv").replaceWithText(qareport::issueTable(diagnostics,true));
        const bool a = txt.replaceWithText(fullLog() + "\n" + qareport::repairText(diagnostics));
        const bool b = json.replaceWithText(qareport::json(diagnostics, fullLog(), passed, warned, failed, skipped, plannedTests(), phase, workerExe, incomplete, review, errors));
        status.setText(a && b && c ? "Reports saved: " + txt.getFullPathName() + " + JSON + CSV" :
                       "Report export incomplete (TXT: " + juce::String(a ? "OK" : "failed") + ", JSON: " + juce::String(b ? "OK" : "failed") + ")", juce::dontSendNotification);
    }
    std::unique_ptr<QAChildProcess> child;
    std::shared_ptr<QAOverlappedPipe> completionPipe, heartbeatPipe;
    std::shared_ptr<std::atomic<bool>> cancelled;
    struct ParallelSlot {
        std::unique_ptr<juce::MemoryMappedFile> mapping;
        juce::File mappingFile;
        ~ParallelSlot() { mapping.reset(); if (mappingFile != juce::File()) mappingFile.deleteFile(); }
        std::unique_ptr<QAChildProcess> process;
        std::shared_ptr<QAOverlappedPipe> pipe, heartbeat;
    };
    struct ParallelSession {
        std::atomic<bool> stop{false};
        bool deepDSP = false, analysis = false, timing = false, adaptive = false;
        juce::File helper;
        std::once_flag keyed;
        SmokeCache prior;
        juce::String build;
        std::atomic<size_t> next{0};
        qaworkers::PendingOrder pending;
        std::atomic<unsigned> running{0};
        std::mutex mutex;
        struct Result { bool ready = false, cached = false; juce::String xml; juce::uint32 elapsed = 0; };
        std::vector<Result> results;
        std::vector<std::string> modules;
        std::vector<std::shared_ptr<ParallelSlot>> slots;
        size_t base = 0;
        bool structure = true;
    };
    std::shared_ptr<ParallelSession> parallel;
    void stopParallel() {
        if (!parallel) return;
        parallel->stop.store(true);
        for (auto& slot : parallel->slots) {
            slot->pipe->cancel(); slot->heartbeat->cancel(); slot->process->kill();
        }
        parallel.reset();
    }
    bool launchParallel() {
        auto session = std::make_shared<ParallelSession>();
        session->base = cursor;
        const auto phase = qaworkers::phase(cursor, ids.size(), full, structureOnly);
        session->structure = phase.structure;
        session->adaptive = adaptive; session->analysis = phase.analysis;
        session->timing = phase.timing;
        const size_t end = phase.end;
        for (size_t i = cursor; i < end; ++i) session->modules.push_back(ids[i % ids.size()]);
        session->deepDSP = deepDSP || session->analysis;
        if (!session->structure && !session->timing && !session->deepDSP) {
            session->helper = workerExe;
            if (incremental) session->prior = std::move(previousSmoke);
            previousSmoke = {};
        }
        session->results.resize(session->modules.size());
        session->pending.reset(session->modules.size());
        std::uint64_t availableMiB = 4096;
#if JUCE_WINDOWS
        MEMORYSTATUSEX memory{}; memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory))
            availableMiB = std::min(memory.ullAvailPhys, memory.ullAvailPageFile) / (1024ull * 1024);
#endif
        const auto count = qaworkers::budget(std::thread::hardware_concurrency(), availableMiB, session->modules.size());
        append("QA memory budget input: " + juce::String((juce::int64)availableMiB) + " MiB available");
        for (unsigned i = 0; i < count; ++i) {
            auto slot = std::make_shared<ParallelSlot>();
            slot->pipe = std::make_shared<QAOverlappedPipe>(); slot->heartbeat = std::make_shared<QAOverlappedPipe>();
            slot->process = std::make_unique<QAChildProcess>();
            auto name = "ogqa-" + juce::Uuid().toString();
            if (!slot->pipe->createNewPipe(name, true) || !slot->heartbeat->createNewPipe(name + "-heartbeat", true) || !slot->process->start({workerExe.getFullPathName(), "--sg-qa", name}, 0)) continue;
            // Private temporary backing file; the pipe remains the control channel.
            slot->mappingFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("ogqa-" + juce::Uuid().toString(), ".map");
            { juce::FileOutputStream out(slot->mappingFile); if (out.openedOk()) { out.writeRepeatedByte(0, 1024 * 1024); out.flush(); } }
            // setPosition beyond EOF is not supported on all platforms; fall back to pipe.
            if (slot->mappingFile.getSize() == 1024 * 1024) {
                slot->mapping = std::make_unique<juce::MemoryMappedFile>(slot->mappingFile, juce::MemoryMappedFile::readWrite);
                if (!slot->mapping->getData()) slot->mapping.reset();
            }
            session->slots.push_back(slot);
        }
        if (session->slots.empty()) return false;
        session->running.store((unsigned)session->slots.size());
        parallel = session;
        append(juce::String(session->structure ? "Parallel structure QA: " : session->timing ? "Parallel timing under load: " : session->deepDSP ? "Parallel Deep DSP QA: " : "Parallel DSP smoke QA: ") + juce::String((int)session->slots.size()) + " persistent isolated workers; RAM-budgeted; parallel callback timing is load-dependent, not an isolated benchmark.");
        for (auto slot : session->slots) {
            std::thread([session, slot] {
                while (!session->stop.load()) {
                    char tick = 0;
                    if (slot->heartbeat->read(&tick, 1, 3000) != 1 || tick != 1) { slot->pipe->cancel(); break; }
                }
            }).detach();
            std::thread([session, slot] {
                while (!session->stop.load()) {
                    std::call_once(session->keyed, [&] {
                        if (session->helper != juce::File()) {
                            try { session->build = workerKey(session->helper); }
                            catch (...) { session->build.clear(); }
                        }
                    });
                    auto i = session->next.fetch_add(1);
                    if (i >= session->modules.size()) break;
                    if (session->build.isNotEmpty() && session->prior.build == session->build
                        && session->prior.passes.count(session->modules[i])) {
                        std::lock_guard<std::mutex> lock(session->mutex);
                        session->results[i].cached = session->results[i].ready = true;
                        continue;
                    }
                    auto begin = juce::Time::getMillisecondCounter();
                    juce::String xml;
                    try {
                        juce::XmlElement request("TEST"); request.setAttribute("adaptive",session->adaptive); request.setAttribute("full", session->analysis || session->timing); request.setAttribute("timingOnly",session->timing); request.setAttribute("deepDSP", session->deepDSP); request.setAttribute("structure", session->structure); request.setAttribute("id", juce::String(session->modules[i]));
                        if (slot->mapping) request.setAttribute("mapping", slot->mappingFile.getFullPathName());
                        auto payload = request.toString(); char command[4096]{};
                        if (payload.getNumBytesAsUTF8() < sizeof(command)) {
                            std::memcpy(command, payload.toRawUTF8(), payload.getNumBytesAsUTF8());
                            int length = 0;
                            if (slot->pipe->write(command, sizeof(command), 1000) == sizeof(command) && slot->pipe->read(&length, sizeof(length), 300000) == sizeof(length) && length != 0 && length >= -1024 * 1024 && length <= 16 * 1024 * 1024) {
                                if (length < 0 && slot->mapping) xml = juce::String::fromUTF8(static_cast<const char*>(slot->mapping->getData()), -length);
                                else if (length > 0) {
                                juce::MemoryBlock data((size_t)length);
                                if (slot->pipe->read(data.getData(), length, 5000) == length) xml = juce::String::fromUTF8(static_cast<const char*>(data.getData()), length);
                                }
                            }
                        }
                    } catch (...) {}
                    { std::lock_guard<std::mutex> lock(session->mutex); auto& r = session->results[i]; r.xml = xml; r.elapsed = juce::Time::getMillisecondCounter() - begin; r.ready = true; }
                    // A broken slot must not consume further jobs. Remaining slots continue.
                    if (xml.isEmpty()) break;
                }
                // Last exiting worker marks unclaimed work for serial retry.
                // No UI objects are accessed by these threads.
                --session->running;
            }).detach();
        }
        startTimer(16);
        return true;
    }
    unsigned generation = 0;
    juce::File checkpoint;
    std::future<bool> pendingWrite;
    void persist(const juce::String& phase)
    {
        if (checkpoint == juce::File()) return;
        const auto now = juce::Time::getMillisecondCounter();
        if (phase == "completed-test" && now - lastCheckpoint < 5000) return;
        if (pendingWrite.valid()) {
            if (phase == "completed-test" && pendingWrite.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (!pendingWrite.get()) append("WARN checkpoint write failed");
        }
        lastCheckpoint = now;
        auto snapshot = std::make_shared<juce::XmlElement>("OGQA_CHECKPOINT");
        auto& state = *snapshot;
        state.setAttribute("phase", phase); state.setAttribute("test", currentTest);
        state.setAttribute("cursor", (int)cursor); state.setAttribute("fixture", fixture);
        state.setAttribute("pass", passed); state.setAttribute("fail", failed);
        state.setAttribute("warn", warned); state.setAttribute("skip", skipped); state.setAttribute("errors", errors); state.setAttribute("review", review); state.setAttribute("incomplete", incomplete);
        state.setAttribute("deepDSP", deepDSP); state.setAttribute("incremental", incremental); state.setAttribute("full", full); state.setAttribute("structureOnly", structureOnly);
        state.setAttribute("schema", 8); state.setAttribute("adaptive", adaptive); state.setAttribute("isolatedTiming", isolatedTiming);
        state.addChildElement(new juce::XmlElement(diagnostics));
        auto* list = state.createNewChildElement("modules");
        for (const auto& id : ids) list->createNewChildElement("module")->setAttribute("id", juce::String(id));
        state.createNewChildElement("report")->addTextElement(fullLog());
        auto write = [snapshot, target = checkpoint]() noexcept {
            try {
                juce::TemporaryFile temp(target);
                return snapshot->writeTo(temp.getFile()) && temp.overwriteTargetFileWithTemporary();
            } catch (...) { return false; }
        };
        if (phase == "completed-test") {
            try { pendingWrite = std::async(std::launch::async, write); return; }
            catch (...) {} // Write synchronously if no thread can be started.
        }
        if (!write())
            status.setText("QA checkpoint write failed", juce::dontSendNotification);
    }
    juce::File workerExe;
    juce::String completedPayload;
    bool parallelDisabled = false, retryOne = false;
    bool resultReady = false;
    bool activeTest = false, activeStructure = false;
    juce::String activeModule;

    juce::String currentTest;
    juce::uint32 started = 0;
    void cancelChild()
    {
        stopParallel();
        ++generation; scheduled = false;
        if (cancelled) cancelled->store(true);
        if (completionPipe) completionPipe->cancel();
        if (heartbeatPipe) heartbeatPipe->cancel();
        if (child && child->isRunning()) child->kill();
        child.reset(); completionPipe.reset(); heartbeatPipe.reset();
        activeTest = false; resultReady = false;
    }

    void append (const juce::String& s) { logLines.addLines(s); updatePreview(); }
    void restore()
    {
        if (stop.isEnabled()) return;
        auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("OpenGrid").getChildFile("QA");
        auto files = dir.findChildFiles(juce::File::findFiles, false, "session*.xml");
        juce::File candidate; juce::Time newest;
        for (const auto& file : files) {
            auto state = juce::parseXML(file);
            if (state && state->getIntAttribute("schema")==8 && state->hasTagName("OGQA_CHECKPOINT") && state->getStringAttribute("phase") != "finished" && state->getChildByName("modules") && file.getLastModificationTime() > newest) { candidate = file; newest = file.getLastModificationTime(); }
        }
        auto state = juce::parseXML(candidate);
        if (!state) { append("No resumable QA checkpoint"); return; }
        std::vector<std::string> saved;
        for (auto* entry : state->getChildByName("modules")->getChildIterator()) saved.push_back(entry->getStringAttribute("id").toStdString());
        std::vector<std::string> current;
        for (const auto& t : sg::Registry::get().all()) current.push_back(t->spec.id);
        if (saved.size() != current.size() || !std::is_permutation(saved.begin(),saved.end(),current.begin())) { append("Checkpoint module registry changed; start a fresh QA session"); return; }
        workerExe = sghost::PluginHost::get().scannerExecutable();
        if (!workerExe.existsAsFile()) { append("QA helper unavailable"); return; }
        parallelDisabled = retryOne = false;
        ids = std::move(saved); checkpoint = candidate;
        full = state->getBoolAttribute("full"); structureOnly = state->getBoolAttribute("structureOnly");
        adaptive = state->getBoolAttribute("adaptive", false);
        isolatedTiming = state->getBoolAttribute("isolatedTiming", true);
        isolate.setToggleState(isolatedTiming, juce::dontSendNotification);
        deepDSP = !full && !structureOnly && state->getBoolAttribute("deepDSP");
        incremental = !full && !structureOnly && !deepDSP && state->getBoolAttribute("incremental");
        previousSmoke = {}; currentSmoke = {};
        // Legacy full-QA checkpoints did not include layout tests or their progress.
        if (state->getIntAttribute("schema") < 3 && full) { append("Legacy full-QA checkpoint: start a new Full QA session for separate analysis and timing phases"); return; }
        lastPhase = "running";
        cursor = (size_t)juce::jlimit(0, (int)moduleTests(), state->getIntAttribute("cursor"));
        fixture = juce::jlimit(0, graphTests(), state->getIntAttribute("fixture"));
        diagnostics.deleteAllChildElements();
        if (auto* d = state->getChildByName("diagnostics"))
            for (auto* childElement : d->getChildIterator()) diagnostics.addChildElement(new juce::XmlElement(*childElement));
        passed = state->getIntAttribute("pass"); failed = state->getIntAttribute("fail"); warned = state->getIntAttribute("warn"); skipped = state->getIntAttribute("skip"); errors = state->getIntAttribute("errors"); review = state->getIntAttribute("review"); incomplete = state->getIntAttribute("incomplete"); full = state->getBoolAttribute("full");
        logLines.clear();
        if (auto* text = state->getChildByName("report")) logLines.addLines(text->getAllSubText());
        updatePreview(true);
        if (state->getStringAttribute("phase") == "running-test") { ++errors; append("TEST_ERROR INTERRUPTED " + state->getStringAttribute("test")); }
        append("Resumed QA checkpoint"); persist("resumed");
        run.setEnabled(false); deep.setEnabled(false); structure.setEnabled(false); increment.setEnabled(false); stress.setEnabled(false); isolate.setEnabled(false); parallelDeep.setEnabled(false); resume.setEnabled(false); stop.setEnabled(true); scheduleNext();
    }
    void start (bool detailed, bool layoutOnly, bool reuse = false, bool analyse = false, bool stressRun = false)
    {
        parallelDisabled = retryOne = false;
        ids.clear(); for (const auto& t : sg::Registry::get().all()) ids.push_back (t->spec.id);
        cursor = 0; fixture = 0; passed = failed = warned = skipped = incomplete = review = errors = 0; full = detailed; structureOnly = layoutOnly;
        adaptive = (detailed || analyse) && !stressRun; incremental = reuse; deepDSP = analyse; isolatedTiming = isolate.getToggleState();
        currentSmoke = {};
        if (!reuse && !layoutOnly) previousSmoke = {};
        diagnostics.deleteAllChildElements(); lastPhase = "running";
        logLines.clear(); lastPreview = lastCheckpoint = 0;
        logLines.add("Open Grid QA Suite 2.0"); logLines.add(juce::Time::getCurrentTime().toString(true, true));
        updatePreview(true);
        append("Scores are per test. Raw BENCH thresholds are evidence only. REVIEW: confirm residual or DC independently. INCOMPLETE: missing functional or UI coverage. TEST_ERROR: worker or fixture failure.");
        append ("NOT RUN: actual DAW/product binary execution, complete custom interaction coverage, hosted plugins, GPU, script/C++ fixtures, sampler-specific validation, distribution, auto repair and rollback.");
        if (full || deepDSP) append(adaptive
            ? "Adaptive QA: 256/256/128/32/16 blocks. Extend to 256 for nonfinite samples or measured peaks at 80% of deadline."
            : "Fixed stress profile: 256 blocks per rate/buffer pair.");
        if (full) append(isolatedTiming ? "Full QA: isolated timing, 20 buffer/rate tests per eligible module."
            : "Full QA: parallel timing under load, 20 buffer/rate tests per eligible module. Confirm CPU, denormal and deadline warnings using Isolate CPU timing.");
        if (incremental) append("Incremental QA: reuse passed smoke checks in this editor for identical worker builds. Graphs always run.");
        if (deepDSP) append("Deep DSP correctness. Use Full QA 2.0 with Isolate CPU timing for isolated callback, CPU and denormal measurements.");
        if (structureOnly || full) append("Module Structure: real native Grid and fullscreen layout geometry; 100%, 150%, 200% text; FM or representative modulation cable attach/detach when supported. External and unsupported views are skipped. Shared parameter-panel interactions are also probed and restored. Grid hit targets and parameter writes, Step selectors and sampled fullscreen pixels are checked. Other custom actions require dedicated fixtures.");
        if (structureOnly) append("DSP and graph tests not selected.");
        workerExe = sghost::PluginHost::get().scannerExecutable();
        if (!workerExe.existsAsFile()) { append("NOT RUN: standalone QA helper not installed. Start the matching Open Grid standalone first."); lastPhase="not run"; return; }
        auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("OpenGrid").getChildFile("QA");
        if (dir.createDirectory().wasOk()) checkpoint = dir.getNonexistentChildFile("session", ".xml");
        else { append("WARN checkpoint directory unavailable"); checkpoint = {}; }
        append ("Isolated standalone helper; persistent worker; framed IPC. No audio device is opened.");
        persist("started");
        run.setEnabled (false); deep.setEnabled (false); structure.setEnabled(false); increment.setEnabled(false); stress.setEnabled(false); isolate.setEnabled(false); parallelDeep.setEnabled(false); resume.setEnabled(false); stop.setEnabled (true); scheduleNext();
    }
    void finish(bool wasCancelled)
    {
        stopTimer();
        if (wasCancelled && activeTest) {
            if (cursor >= moduleTests() && currentTest.startsWith("GRAPH ")) { if (fixture > 0) --fixture; }
            else if (cursor > 0) --cursor;
            append("CANCELLED (will retry on resume) " + currentTest);
        }
        if (!wasCancelled && !full && !structureOnly && !deepDSP && !parallelDisabled)
            previousSmoke = std::move(currentSmoke);
        cancelChild(); run.setEnabled (true); deep.setEnabled (true); structure.setEnabled(true); increment.setEnabled(true); stress.setEnabled(true); isolate.setEnabled(true); parallelDeep.setEnabled(true); resume.setEnabled(true); stop.setEnabled (false);
        if (full && !wasCancelled) {
            std::map<juce::String,std::map<juce::String,juce::String>> phases;
            for (auto* item:diagnostics.getChildIterator())
                if (item->hasTagName("score"))
                    phases[item->getStringAttribute("module")][item->getStringAttribute("phase")]=item->getStringAttribute("result");
            std::set<std::string> engines, failedEngines;
            for (const auto& id:ids) {
                const auto* type=sg::Registry::get().find(id);
                const auto engine=type && !type->nativeEngine.empty()?type->nativeEngine:id;
                engines.insert(engine);
                auto& tests=phases[juce::String(id)];
                const auto a=tests["ANALYSIS"], t=tests["TIMING"], u=tests["UI"];
                const auto has=[&](const char* v){return a==v || t==v || u==v;};
                const juce::String verdict=has("FAIL")?"FAIL":has("TEST_ERROR")||has("")?"TEST_ERROR":
                    has("REVIEW")?"REVIEW":a=="SKIP"&&t=="SKIP"&&u=="SKIP"?"SKIP":
                    has("SKIP")||has("INCOMPLETE")?"INCOMPLETE":has("WARN")?"WARN":"PASS";
                if(a=="FAIL" || t=="FAIL") failedEngines.insert(engine);
                auto* summary=diagnostics.createNewChildElement("moduleSummary");
                summary->setAttribute("module",juce::String(id));
                summary->setAttribute("engine",juce::String(engine));
                summary->setAttribute("result",verdict);
                append("MODULE "+juce::String(id)+" "+verdict+" | analysis="+a+" timing="+t+" UI="+u+" engine="+juce::String(engine));
            }
            append("Unique native engines: "+juce::String((int)engines.size())+" | engines with DSP failures: "+juce::String((int)failedEngines.size()));
        }
        append (juce::String (wasCancelled ? "CANCELLED" : "FINISHED") + ": pass " + juce::String (passed) + ", warn " + juce::String (warned) + ", fail " + juce::String (failed) + ", skipped " + juce::String (skipped) + ", incomplete " + juce::String(incomplete) + ", review " + juce::String(review) + ", test errors " + juce::String(errors) + ", not run " + juce::String(juce::jmax(0, plannedTests()-passed-warned-failed-skipped-incomplete-review-errors)));
        persist(wasCancelled ? "cancelled" : "finished");
        lastPhase = wasCancelled ? "cancelled" : "finished";
        saveReports(lastPhase);
        updatePreview(true);
    }
    bool scheduled = false;
    void scheduleNext()
    {
        if (scheduled) return;
        scheduled = true;
        juce::Component::SafePointer<AutomatedQA> safe(this);
        const auto token = generation;
        if (!juce::MessageManager::callAsync([safe, token] {
            if (!safe || safe->generation != token) return;
            safe->scheduled = false;
            if (safe->stop.isEnabled()) safe->timerCallback();
        })) { scheduled = false; startTimer(16); }
    }
    void timerCallback() override
    {
        if (!stop.isEnabled()) return;
        if (parallel) {
            auto session = parallel;
            if (ids.empty() || cursor >= session->base + session->modules.size()) { stopTimer(); stopParallel(); scheduleNext(); return; }
            ParallelSession::Result r;
            // Observe worker exit before locking, so the last publication cannot
            // race an empty queue check.
            const bool drained = session->running.load() == 0;
            {
                std::lock_guard<std::mutex> lock(session->mutex);
                const auto i = session->pending.take(session->base,cursor,ids,session->results);
                if (i < session->results.size()) r = std::move(session->results[i]);
            }
            const auto& module = ids.at(cursor % ids.size());
            if (!r.ready) {
                const auto message = juce::String(session->timing ? "Timing " : session->structure ? "Structure " : "DSP ")
                    + juce::String((int)cursor) + "/" + juce::String(plannedTests())
                    + " | Pending: " + juce::String(module);
                if (status.getText() != message) status.setText(message, juce::dontSendNotification);
                if (drained) { stopTimer(); stopParallel(); retryOne = true; append("Parallel workers exhausted; serial retry: " + juce::String(module)); scheduleNext(); }
                return;
            }
            if (r.cached) {
                currentSmoke.build = session->build;
                currentSmoke.passes.insert(module);
                append("CACHED PASS " + juce::String(module) + " (finite output only, timing not repeated)");
                ++passed; ++cursor;
                status.setText("Incremental QA " + juce::String((int)cursor) + "/" + juce::String(plannedTests()), juce::dontSendNotification);
                persist("completed-test"); scheduleNext(); return;
            }
            auto result = juce::parseXML(r.xml);
            if (result && result->hasTagName("OGQA") && adaptive != result->getBoolAttribute("adaptive")) {
                append("STOP: adaptive QA requires the matching QA 2.0 standalone helper.");
                finish(true); return;
            }
            if (!result || !result->hasTagName("OGQA") || result->getIntAttribute("qaVersion")!=4 || (session->deepDSP && !result->getBoolAttribute("deepDSP")) || ((session->analysis || session->timing) && !result->getBoolAttribute("splitQA")) || (session->structure && !result->getChildByName("details")) || result->getIntAttribute("pass") + result->getIntAttribute("fail") + result->getIntAttribute("warn") + result->getIntAttribute("skip") + result->getIntAttribute("incomplete") + result->getIntAttribute("review") + result->getIntAttribute("errors") != 1) {
                stopTimer(); stopParallel(); retryOne = true; append("Parallel IPC interrupted; serial retry: " + juce::String(ids[cursor % ids.size()])); scheduleNext(); return;
            }
            if (!session->structure && !session->timing && !session->deepDSP && result->getIntAttribute("pass") == 1
                && result->getChildByName("report") && session->build.isNotEmpty()) {
                currentSmoke.build = session->build;
                currentSmoke.passes.insert(module);
            }
            currentTest = juce::String(session->structure ? "STRUCTURE " : session->analysis ? "ANALYSIS " : session->timing ? "TIMING " : "DSP ") + juce::String(module);
            if (session->analysis || session->timing || session->deepDSP) append("Timing " + currentTest + ": worker " + juce::String(result->getDoubleAttribute("elapsedMs"),2) + " ms");
            ++cursor;
            passed += result->getIntAttribute("pass"); failed += result->getIntAttribute("fail"); warned += result->getIntAttribute("warn"); skipped += result->getIntAttribute("skip"); errors += result->getIntAttribute("errors"); review += result->getIntAttribute("review"); incomplete += result->getIntAttribute("incomplete");
            if (auto* score=result->getChildByName("score")) diagnostics.addChildElement(new juce::XmlElement(*score));
                if (auto* reportText = result->getChildByName("report")) append(reportText->getAllSubText());
            if (auto* details = result->getChildByName("details")) { auto* measured = new juce::XmlElement(*details); measured->setAttribute("elapsedMs", result->getDoubleAttribute("elapsedMs")); diagnostics.addChildElement(measured); }
            status.setText("Parallel QA " + juce::String(passed + failed + warned + skipped + incomplete + review + errors) + "/" + juce::String(plannedTests()), juce::dontSendNotification);
            persist("completed-test"); scheduleNext(); return;
        }
        if (!activeTest && !retryOne && !parallelDisabled && cursor < moduleTests() && (!isolatedTiming || !qaworkers::phase(cursor, ids.size(), full, structureOnly).timing)) {
            cancelChild();
            if (launchParallel()) return;
            parallelDisabled = true; append("Parallel worker launch unavailable; serial fallback");
        }
        if (activeTest) {
            if (!resultReady) return;
            auto result = juce::parseXML(completedPayload); activeTest = false; resultReady = false;
            if (result && result->hasTagName("OGQA") && (result->getIntAttribute("qaVersion")!=4 || (full && !result->getBoolAttribute("splitQA")) || adaptive != result->getBoolAttribute("adaptive"))) {
                if (currentTest.startsWith("GRAPH ")) --fixture;
                else --cursor;
                append("STOP: Full QA requires the matching standalone helper. Rebuild and start the matching standalone.");
                finish(true); return;
            }
            const bool outdatedWorker = activeStructure && result && result->hasTagName("OGQA") &&
                                        result->getChildByName("details") == nullptr;
            if (result && result->hasTagName("OGQA") && result->getIntAttribute("pass") + result->getIntAttribute("fail") + result->getIntAttribute("warn") + result->getIntAttribute("skip") + result->getIntAttribute("incomplete") + result->getIntAttribute("review") + result->getIntAttribute("errors") == 1 && (!full || result->getBoolAttribute("splitQA")) && (!deepDSP || result->getBoolAttribute("deepDSP")) && (!activeStructure || result->getChildByName("details") != nullptr)) {
                passed += result->getIntAttribute("pass"); failed += result->getIntAttribute("fail");
                warned += result->getIntAttribute("warn"); skipped += result->getIntAttribute("skip"); errors += result->getIntAttribute("errors"); review += result->getIntAttribute("review"); incomplete += result->getIntAttribute("incomplete");
                if (auto* score=result->getChildByName("score")) diagnostics.addChildElement(new juce::XmlElement(*score));
                if (auto* text = result->getChildByName("report")) append(text->getAllSubText());
                if (auto* d = result->getChildByName("details")) {
                    auto* measured = new juce::XmlElement(*d);
                    measured->setAttribute("elapsedMs", result->getDoubleAttribute("elapsedMs"));
                    diagnostics.addChildElement(measured);
                }
                append("Timing " + currentTest + ": worker " + juce::String(result->getDoubleAttribute("elapsedMs"), 2)
                    + " ms; end-to-end " + juce::String(juce::Time::getMillisecondCounter() - started) + " ms");
            } else {
                ++errors; append("TEST_ERROR IPC " + currentTest);
                auto* score=diagnostics.createNewChildElement("score"); score->setAttribute("module",activeModule); score->setAttribute("phase",activeStructure?"UI":currentTest.startsWith("TIMING ")?"TIMING":currentTest.startsWith("GRAPH ")?"GRAPH":"ANALYSIS"); score->setAttribute("result","TEST_ERROR"); score->setAttribute("summary","IPC failure; module not verified");
                cancelChild();
            }
            persist("completed-test");
            if (outdatedWorker)
            {
                append("STOP: standalone helper does not support Module Structure Test. Rebuild and start the matching Open Grid standalone.");
                finish(true); return;
            }
            scheduleNext(); return;
        }
        if (cursor >= moduleTests() && fixture >= graphTests()) { finish(false); return; }
        if (!child || !child->isRunning()) {
            cancelChild();
            auto name = "ogqa-" + juce::Uuid().toString();
            completionPipe = std::make_shared<QAOverlappedPipe>();
            heartbeatPipe = std::make_shared<QAOverlappedPipe>();
            child = std::make_unique<QAChildProcess>();
            if (!completionPipe->createNewPipe(name, true) || !heartbeatPipe->createNewPipe(name + "-heartbeat", true) || !child->start({workerExe.getFullPathName(), "--sg-qa", name}, 0)) {
                append("FAIL worker launch"); finish(true); return;
            }
            cancelled = std::make_shared<std::atomic<bool>>(false);
            auto session = cancelled;
            auto hp = heartbeatPipe; auto cp = completionPipe;
            std::thread([session, hp, cp] {
                while (!session->load()) {
                    char tick = 0;
                    if (hp->read(&tick, 1, 3000) != 1 || tick != 1) {
                        if (!session->load()) cp->cancel();
                        break;
                    }
                }
            }).detach();
        }
        retryOne = false;
        const bool graph = cursor >= moduleTests();
        const bool uiTest = !graph && (structureOnly || (full && cursor >= 2 * ids.size()));
        const bool analysis = full && cursor < ids.size();
        const bool timing = full && !analysis && !uiTest && !graph;
        const auto id = graph ? juce::String(fixture++) : juce::String(ids[cursor++ % ids.size()]);
        activeStructure = uiTest; activeModule = id;
        currentTest = (uiTest ? "STRUCTURE " : graph ? "GRAPH " : timing ? "TIMING " : analysis ? "ANALYSIS " : "DSP ") + id;
        status.setText("QA " + juce::String(passed + failed + warned + skipped + incomplete + review + errors + 1) + "/"
                       + juce::String(plannedTests()) + " | " + currentTest, juce::dontSendNotification);
        juce::XmlElement request("TEST"); request.setAttribute("adaptive",adaptive); request.setAttribute("timingOnly", timing); request.setAttribute("deepDSP", deepDSP || analysis); request.setAttribute("full", full); request.setAttribute("graph", graph);
        request.setAttribute("structure", uiTest); request.setAttribute("id", id); request.setAttribute("fixture", id.getIntValue());
        auto payload = request.toString(); auto pipe = completionPipe;
        started = juce::Time::getMillisecondCounter(); activeTest = true;
        auto cancel = cancelled;
        juce::Component::SafePointer<AutomatedQA> safe(this);
        const auto token = generation;
        std::thread([pipe, payload, cancel, safe, token, timeout = (full || deepDSP || uiTest) ? 300000u : 60000u] {
            auto readResult = [&]() -> juce::String {
                char command[4096]{};
                if (payload.getNumBytesAsUTF8() >= sizeof(command)) return {};
                std::memcpy(command, payload.toRawUTF8(), payload.getNumBytesAsUTF8());
                if (pipe->write(command, sizeof(command), 1000) != sizeof(command)) return {};
                int length = 0;
                if (pipe->read(&length, sizeof(length), (int)timeout) != sizeof(length) || length <= 0 || length > 16 * 1024 * 1024 || cancel->load()) return {};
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
            } catch (...) { ++errors; append("TEST_ERROR graph " + name); return; }
            if (ok) ++passed; else ++failed;
            append(juce::String(ok ? "PASS " : "FAIL ") + name + " " + details);
            return;
        }
        const auto id = ids[cursor++]; const auto* type = sg::Registry::get().find (id);
        if (!headless) status.setText (juce::String ((int)cursor) + "/" + juce::String ((int)ids.size()) + " - " + juce::String (id), juce::dontSendNotification);
        if (deepDSP && !timingOnly && (id=="fft_bins_in" || id=="fft_bins_out")) {
            try {
                const auto issue=sg::qa2::bins(id=="fft_bins_in");
                if(issue.empty()) { ++passed; append("PASS FUNCTION "+juce::String(id)+" stereo spectral frame"); }
                else { ++failed; append("FAIL FUNCTION "+juce::String(id)+" "+juce::String(issue)); }
            } catch (...) { ++errors; append("TEST_ERROR FFT fixture "+juce::String(id)); }
            return;
        }
        if (timingOnly && (id=="fft_bins_in" || id=="fft_bins_out" || id=="fft_frame_delay")) {
            ++incomplete; append("INCOMPLETE "+juce::String(id)+" requires spectral timing fixture"); return;
        }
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
            if (rig.blockUs.empty()) { ++errors; append("TEST_ERROR missing callback measurements "+juce::String(id)); return; }
            auto peak = *std::max_element (rig.blockUs.begin(), rig.blockUs.end());
            bool slow = !deepDSP && peak > 1e6 * 64 / 48000;
            if (full || deepDSP)
            {
                sg::bench::Options opt; opt.adaptiveQA = adaptive; opt.correctnessOnly = deepDSP; opt.timingOnly = timingOnly; opt.qa = !(full && deepDSP); opt.quick = false;
                auto result = sg::bench::run ([id] { return sg::Registry::get().create (id); }, opt);
                append (juce::String (timingOnly ? "TIMING " : "ANALYSIS ") + juce::String (id) + "\n" + juce::String (result.text()));
                const bool functional = !timingOnly && (id=="sequencer" || id=="step_seq");
                if (functional) {
                    const auto issue = sg::qa2::sequence(id);
                    if (!issue.empty()) { ++failed; append("FAIL FUNCTION " + juce::String(id) + " " + juce::String(issue)); return; }
                    append("PASS FUNCTION " + juce::String(id) + " clock / reset / Run / disconnect");
                }
                const juce::String verdict(sg::qa2::evaluate(result,timingOnly,functional,slow));
                for(const auto& item:result.results) if(item.verdict==sg::bench::Warn || item.verdict==sg::bench::Fail) {
                    auto* f=diagnostics.createNewChildElement("finding");
                    f->setAttribute("severity",item.verdict==sg::bench::Warn?"WARN":(!timingOnly && sg::qa2::uncertain(item.name)?"REVIEW":"FAIL"));
                    f->setAttribute("code","BENCH_MEASUREMENT"); f->setAttribute("control",juce::String(item.name));
                    f->setAttribute("actual",juce::String(item.value)); f->setAttribute("repair",juce::String(item.hint));
                    if(item.line>0) f->setAttribute("line",item.line);
                }
                if(slow) append("WARN callback peak " + juce::String(peak,2) + " us at 64 / 48000");
                if (verdict=="FAIL") ++failed;
                else if (verdict=="REVIEW") ++review;
                else if (verdict=="INCOMPLETE") ++incomplete;
                else if (verdict=="WARN") ++warned;
                else ++passed;
                append("VERDICT " + juce::String(timingOnly ? "TIMING " : "ANALYSIS ") + juce::String(id) + " " + verdict);
                return;
            }
            if (slow) ++warned; else ++passed;
            append (juce::String (slow ? "WARN " : "PASS ") + juce::String (id) + (deepDSP ? juce::String(" deep DSP; finite output") : " finite output; peak callback " + juce::String (peak, 2) + " us"));
        }
        catch (const std::exception& e) { ++errors; append ("TEST_ERROR " + juce::String (id) + " " + juce::String (e.what())); }
        catch (...) { ++errors; append ("TEST_ERROR " + juce::String (id) + " unknown exception"); }
    }
};
}
