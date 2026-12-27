// =============================================================================
//  Spectra Grid - debugger panel
// =============================================================================
#include "DebugPanel.h"
#include "BuildSystem.h"

namespace sgui
{
//==============================================================================
void ProbeScope::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    auto r = getLocalBounds().reduced (6);
    auto info = r.removeFromTop (18);
    juce::String name = "No probe - right-click a port or cable to probe it";
    {
        const juce::ScopedLock sl (proc.patchLock);
        if (auto* n = proc.patch.find (tNode))
        {
            const auto& sp = n->node->spec;
            name = juce::String (sp.name) + "." + (tPort >= 0 ? (tPort < (int) sp.outs.size() ? juce::String (sp.outs[(size_t) tPort].name) : juce::String ("?"))
                                                              : (-1 - tPort < (int) sp.ins.size() ? juce::String (sp.ins[(size_t) (-1 - tPort)].name) + " (input)" : juce::String ("?")));
        }
    }
    g.setColour (col::text); g.setFont (uiFont (12.0f, true));
    g.drawText ("PROBE  " + name, info, juce::Justification::centredLeft);
    g.setFont (monoFont (12.0f));
    g.setColour (col::accent);
    g.drawText ("value " + juce::String (proc.engine.probeValue.load(), 5), info, juce::Justification::centredRight);

    if (! freeze) proc.engine.probeRingL.readLatest (buf.data(), (int) buf.size());

    auto wave = r.removeFromLeft (r.getWidth() * 55 / 100).toFloat().reduced (2.0f);
    auto specR = r.toFloat().reduced (2.0f);
    g.setColour (col::panel); g.fillRect (wave); g.fillRect (specR);
    g.setColour (col::grid); g.drawHorizontalLine ((int) wave.getCentreY(), wave.getX(), wave.getRight());

    // waveform with rising-edge trigger
    const int N = 1024;
    int start = (int) buf.size() - N - 1;
    for (int i = (int) buf.size() - N - 1; i > (int) buf.size() - 2 * N - 1 && i > 1; --i)
        if (buf[(size_t) i - 1] <= 0.0f && buf[(size_t) i] > 0.0f) { start = i; break; }
    float mn = 1e9f, mx = -1e9f;
    for (int i = 0; i < N; ++i) { mn = std::min (mn, buf[(size_t) (start + i)]); mx = std::max (mx, buf[(size_t) (start + i)]); }
    const bool bipolar = mn < -1e-4f;
    const float span = std::max (1e-3f, std::max (std::abs (mn), std::abs (mx)));
    juce::Path p;
    for (int i = 0; i < N; ++i)
    {
        const float v = buf[(size_t) (start + i)];
        const float x = wave.getX() + wave.getWidth() * (float) i / (float) (N - 1);
        const float y = bipolar ? wave.getCentreY() - v / span * wave.getHeight() * 0.45f
                                : wave.getBottom() - (v - std::min (0.0f, mn)) / std::max (1e-3f, mx - std::min (0.0f, mn)) * wave.getHeight() * 0.9f;
        if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
    }
    g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.3f));
    g.setColour (col::textDim); g.setFont (uiFont (10.0f));
    g.drawText ("min " + juce::String (mn, 3) + "  max " + juce::String (mx, 3), wave.reduced (4.0f), juce::Justification::bottomLeft);

    // spectrum
    std::vector<std::complex<float>> c (2048);
    for (int i = 0; i < 2048; ++i)
    {
        const float w = 0.5f - 0.5f * std::cos (sg::kTwoPi * (float) i / 2047.0f);
        c[(size_t) i] = { buf[buf.size() - 2048 + (size_t) i] * w, 0.0f };
    }
    sg::FFT::get (2048).perform (c.data(), false);
    const double sr = std::max (1.0, proc.getSampleRate());
    juce::Path sp;
    bool started = false;
    for (int px = 0; px < (int) specR.getWidth(); px += 2)
    {
        const float fr = 20.0f * std::pow (1000.0f, (float) px / specR.getWidth());
        const int bin = juce::jlimit (1, 1023, (int) (fr / sr * 2048.0));
        const float mag = std::abs (c[(size_t) bin]) / 512.0f;
        const float db = juce::jlimit (-96.0f, 6.0f, sg::gainToDb (mag));
        const float y = specR.getBottom() - (db + 96.0f) / 102.0f * specR.getHeight();
        const float x = specR.getX() + (float) px;
        if (! started) { sp.startNewSubPath (x, y); started = true; } else sp.lineTo (x, y);
    }
    g.setColour (col::accent2.withAlpha (0.9f)); g.strokePath (sp, juce::PathStrokeType (1.2f));
    g.setColour (col::textDim);
    for (float f : { 100.0f, 1000.0f, 10000.0f })
    {
        const float x = specR.getX() + specR.getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
        g.drawVerticalLine ((int) x, specR.getY(), specR.getBottom());
        g.drawText (f >= 1000 ? juce::String ((int) (f / 1000)) + "k" : juce::String ((int) f), (int) x + 2, (int) specR.getY() + 2, 30, 12, juce::Justification::left);
    }
}

//==============================================================================
//  shared helpers for the adaptive debugger (theme tokens only, sizes follow the text scale)
namespace
{
    float ts() noexcept { return juce::jmax (0.5f, sgui::textScaleRef()); }
    int sc (float v) noexcept { return juce::roundToInt (v * ts()); }

    // metric cards laid out left to right, wrapping on narrow widths; returns the used height
    struct Metric { juce::String name, value; juce::Colour c; };
    int drawMetrics (juce::Graphics& g, juce::Rectangle<int> r, const std::vector<Metric>& ms, int minW = 125)
    {
        if (ms.empty()) return 0;
        const int gap = 8, h = sc (46.0f), mw = sc ((float) minW);
        const int perRow = juce::jmax (1, juce::jmin ((int) ms.size(), (r.getWidth() + gap) / (mw + gap)));
        const int w = (r.getWidth() - gap * (perRow - 1)) / perRow;
        int y = r.getY();
        for (size_t i = 0; i < ms.size(); ++i)
        {
            const int col_ = (int) i % perRow;
            if (i > 0 && col_ == 0) y += h + gap;
            auto card = juce::Rectangle<int> (r.getX() + col_ * (w + gap), y, w, h).toFloat();
            g.setColour (col::panel2); g.fillRoundedRectangle (card, 5.0f);
            g.setColour (col::outline); g.drawRoundedRectangle (card.reduced (0.5f), 5.0f, 1.0f);
            auto in = card.reduced (10.0f, 5.0f);
            g.setColour (col::textDim); g.setFont (sgui::uiFont (11.0f));
            g.drawText (ms[i].name, in.removeFromTop (in.getHeight() * 0.4f), juce::Justification::centredLeft, true);
            g.setColour (ms[i].c); g.setFont (sgui::uiFont (18.0f, true));
            g.drawFittedText (ms[i].value, in.toNearestInt(), juce::Justification::centredLeft, 1, 0.8f);
        }
        return y + h - r.getY();
    }
    const juce::String dash = juce::String::fromUTF8 ("\xe2\x80\x94");
    juce::String kHz (double sr) { return sr <= 0 ? dash : (std::fmod (sr, 1000.0) == 0.0 ? juce::String ((int) (sr / 1000)) : juce::String (sr / 1000.0, 1)) + " kHz"; }
}

//==============================================================================
void CompilerView::setSnapshot (const CompileSnapshot& s, const CompileSnapshot* lastGood)
{
    snap = s;
    hasGood = lastGood != nullptr && lastGood->valid;
    if (hasGood) good = *lastGood;
    repaint();
}

void CompilerView::mouseUp (const juce::MouseEvent& e)
{
    if (moreLink.contains (e.getPosition()) && onOpenTerminal) onOpenTerminal();
}

void CompilerView::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    moreLink = {};
    auto r = getLocalBounds().reduced (12, 10);
    if (! snap.valid)
    {
        g.setColour (col::textDim); g.setFont (sgui::uiFont (12.5f));
        details.setBounds({});
        g.drawText ("No compilation yet", r.removeFromTop (sc (20.0f)), juce::Justification::centredLeft);
        return;
    }
    const bool failed = ! snap.ok;
    const int nw = (int) snap.warnings.size(), ne = failed ? 1 : 0;
    const juce::Colour sc_ = failed ? col::error : (nw > 0 ? col::warn : col::accent);
    // status row
    {
        auto row = r.removeFromTop (sc (22.0f));
        g.setColour (sc_); g.setFont (sgui::uiFont (14.0f, true));
        const juce::String title = failed ? juce::String::fromUTF8 ("\xe2\x9c\x95  Compilation failed")
                                 : nw > 0 ? juce::String::fromUTF8 ("\xe2\x9a\xa0  Compiled with warnings")
                                          : juce::String::fromUTF8 ("\xe2\x9c\x93  DSP Ready");
        g.drawText (title, row, juce::Justification::centredLeft);
        g.setColour (col::textDim); g.setFont (sgui::uiFont (11.5f));
        g.drawText (juce::String (nw) + (nw == 1 ? " warning" : " warnings") + juce::String::fromUTF8 (" \xc2\xb7 ")
                    + juce::String (ne) + (ne == 1 ? " error" : " errors"), row, juce::Justification::centredRight);
        r.removeFromTop (8);
    }
    // a failed candidate never shows its numbers as current; the last valid graph is named separately
    const auto& m = snap;
    std::vector<Metric> ms {
        { "Compile time", failed ? dash : juce::String (m.compileMs, 2) + " ms", col::text },
        { "Live modules", failed ? dash : juce::String (m.numLive) + " / " + juce::String (m.numNodes), col::text },
        { "Sample rate",  kHz (m.sampleRate), col::text },
        { "DSP threads",  failed || m.threads < 0 ? dash : juce::String (m.threads), col::text } };
    r.removeFromTop (drawMetrics (g, r, ms) + 10);
    if (! failed)
    {
        // seven-stage completion: one segment per "[k/7]" line actually present in the log
        auto pip = r.removeFromTop (sc (4.0f)).toFloat();
        pip.setWidth (juce::jmin (pip.getWidth(), (float) sc (180.0f)));
        const float gap = juce::jmin (4.0f, pip.getWidth() / 14.0f);
        const float segW = (pip.getWidth() - 6 * gap) / 7.0f;
        for (int s = 0; s < 7; ++s)
        {
            g.setColour (s < m.stagesDone ? col::accent.withAlpha (0.8f) : col::outline);
            g.fillRoundedRectangle (pip.getX() + (float) s * (segW + gap), pip.getY(), segW, pip.getHeight(), 2.0f);
        }
        r.removeFromTop (8);
        juce::StringArray foot;
        foot.add (juce::String (m.stagesDone) + "/7 stages complete");
        foot.add (m.cables >= 0 ? juce::String (m.cables) + " cables" : dash + " cables");
        foot.add (juce::String ((int) (m.bufferBytes / 1024)) + " KiB buffers");
        foot.add (juce::String (m.numFeedback) + " feedback");
        foot.add ("Parallel width " + juce::String (m.maxWidth));
        g.setFont (sgui::uiFont (11.5f)); g.setColour (col::textDim);
        auto fr = r.removeFromTop (sc (16.0f));
        int x = fr.getX();
        for (auto& f : foot)
        {
            const int w = juce::roundToInt (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), f)) + 18;
            if (x + w - 18 > fr.getRight()) { fr = r.removeFromTop (sc (16.0f)); x = fr.getX(); }
            g.drawText (f, x, fr.getY(), w, fr.getHeight(), juce::Justification::centredLeft);
            x += w;
        }
        r.removeFromTop (8);
    }
    else if (hasGood)
    {
        g.setColour (col::textDim); g.setFont (sgui::uiFont (11.5f));
        g.drawText ("Last valid graph still running: " + juce::String (good.numLive) + " live modules, compiled in "
                    + juce::String (good.compileMs, 2) + " ms", r.removeFromTop (sc (16.0f)), juce::Justification::centredLeft, true);
        r.removeFromTop (8);
    }
    // real issues from the compiler, shown automatically
    std::vector<std::pair<juce::String, juce::Colour>> issues;
    if (failed)
        for (auto& l : snap.log)
            if (juce::String (l).containsIgnoreCase ("error") || juce::String (l).containsIgnoreCase ("fail")) issues.push_back ({ juce::String (l).trim(), col::error });
    for (auto& w : snap.warnings) issues.push_back ({ "[WARNING] " + juce::String (w), col::warn });
    if (failed && issues.empty()) issues.push_back ({ "[ERROR] the compiler reported a failure - open the Terminal for the full log", col::error });
    juce::StringArray lines; for (const auto& issue : issues) lines.add(issue.first);
    details.setBounds(r); details.update(lines.joinIntoString("\n"), failed ? col::error : (nw ? col::warn : col::text));

}

//==============================================================================
void ProfilerView::PerformanceBody::paint(juce::Graphics& g)
{
    g.fillAll(col::panel);
    auto drawRow = [&](int index, const juce::String& name, const juce::String& domain, const juce::String& time, const juce::String& share, float fraction)
    {
        auto r = juce::Rectangle<int>(0, index * rowHeight, getWidth(), rowHeight);
        g.setColour(index == 0 || index % 2 == 0 ? col::panel2 : col::panel);
        g.fillRect(r);
        g.setColour(col::outline); g.drawHorizontalLine(r.getBottom()-1, 0.f, (float)getWidth());
        auto cell = [&](juce::String text, juce::Rectangle<int> bounds, juce::Colour colour) {
            g.setColour(colour); g.setFont(uiFont(12.f, index == 0));
            g.drawFittedText(text, bounds.reduced(6,0), juce::Justification::centredLeft, 1);
        };
        cell(name, r.removeFromLeft(getWidth()*40/100), col::text);
        cell(domain, r.removeFromLeft(getWidth()*18/100), index == 0 ? col::textDim : col::accent);
        cell(time, r.removeFromLeft(getWidth()*18/100), col::text);
        if (index != 0 && r.getWidth() > 90) {
            auto track = r.removeFromLeft(r.getWidth()/2).reduced(6, rowHeight/3).toFloat();
            g.setColour(col::outline); g.fillRoundedRectangle(track, 3.f);
            if (fraction > 0) { g.setColour(col::accent); g.fillRoundedRectangle(track.withWidth(track.getWidth()*fraction), 3.f); }
        }
        cell(share, r, col::textDim);
    };
    drawRow(0, "Module", "Domain", "us / block", "DSP budget", 0.f);
    const auto clip = g.getClipBounds();
    for (int i = juce::jmax(0, clip.getY()/rowHeight-1); i < (int)rows.size() && (i+1)*rowHeight < clip.getBottom(); ++i)
    { const auto& row = rows[(size_t)i]; drawRow(i+1, row.name, row.domain, row.time, row.share, row.fraction); }
}

void ProfilerView::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    struct Row { juce::String name; float us; sg::Domain dom; };
    std::vector<Row> rows;
    float total = 0;
    {
        const juce::ScopedLock sl (proc.patchLock);
        const auto& rep = proc.getReport();
        for (auto& n : proc.patch.nodes)
        {
            if (! n.node) continue;
            if (rep.live.count (n.id) && ! rep.live.at (n.id)) continue;
            const float us = n.node->avgNs.load() / 1000.0f;
            total += us;
            rows.push_back ({ n.label.empty() ? juce::String (n.node->spec.name) : juce::String (n.label) + " #" + juce::String (n.id), us,
                              rep.domains.count (n.id) ? rep.domains.at (n.id) : sg::Domain::Voice });
        }
    }
    std::sort (rows.begin(), rows.end(), [] (const Row& a, const Row& b) { return a.us > b.us; });
    const double budgetUs = (double) proc.patch.settings.blockSize / std::max (1.0, proc.getSampleRate()) * 1.0e6;
    auto r = getLocalBounds().reduced (12, 8);
    // summary metrics (measured values only)
    const bool on = proc.engine.profiling.load();
    std::vector<Metric> ms {
        { "Total us / block", on ? juce::String (total, 1) : dash, col::text },
        { "Block budget", sgui::fmt (budgetUs, 0) + " us", col::text },
        { "Budget used", on ? juce::String (total / std::max (1.0, budgetUs) * 100.0, 1) + " %" : dash,
          total > 0.8 * budgetUs ? col::error : (total > 0.5 * budgetUs ? col::warn : col::text) },
        { "Live modules", juce::String ((int) rows.size()), col::text } };
    r.removeFromTop (drawMetrics (g, r, ms, 120) + 10);
    if (! on)
    {
        g.setColour (col::textDim); g.setFont (sgui::uiFont (12.0f));
        g.drawText ("Profiler is off - enable it in System / CPU to measure per-module time", r.removeFromTop (sc (18.0f)), juce::Justification::centredLeft, true);
        r.removeFromTop (6);
    }
    auto bars = r.removeFromTop(juce::jmin(r.getHeight()/2,sc(28.f)*(int)rows.size()));
    for(const auto& row:rows){if(bars.getHeight()<sc(28.f))break;auto line=bars.removeFromTop(sc(28.f)).reduced(2);g.setColour(col::panel2);g.fillRoundedRectangle(line.toFloat(),5);auto label=line.removeFromLeft(line.getWidth()/3);g.setFont(uiFont(12));g.setColour(col::text);g.drawFittedText(row.name,label.reduced(5,0),juce::Justification::centredLeft,1);auto value=line.removeFromRight(sc(95.f));g.drawFittedText(on?juce::String(row.us,2)+" us":dash,value,juce::Justification::centredRight,1);auto track=line.reduced(5,7).toFloat();g.setColour(col::outline);g.fillRoundedRectangle(track,3);if(on){g.setColour(col::accent);g.fillRoundedRectangle(track.withWidth(track.getWidth()*juce::jlimit(0.f,1.f,(float)(row.us/std::max(1.0,budgetUs)))),3);}}
    body.rows.clear();
    for (const auto& row : rows)
    {
        const auto fraction = row.us / std::max (1.0, budgetUs);
        body.rows.push_back ({ row.name, row.dom == sg::Domain::Voice ? "Poly" : row.dom == sg::Domain::Pre ? "Pre" : "Mono",
            on ? juce::String(row.us, 2) : dash, on ? juce::String(fraction * 100.0, 1) + "%" : dash,
            on ? juce::jlimit(0.f, 1.f, (float)fraction) : 0.f });
    }
    body.rowHeight = sc(24.f);
    table.setBounds(r);
    body.setSize(juce::jmax(0, table.getMaximumVisibleWidth()), body.rowHeight * ((int)body.rows.size() + 1));
    body.repaint();

}

//==============================================================================
SystemView::SystemView (SpectraGridProcessor& p) : proc (p)
{
    addAndMakeVisible(details);
    threads.addItem ("Auto", 1);
    for (int i = 1; i <= 16; ++i) threads.addItem (juce::String (i), i + 1);
    block.addItem ("8 samples", 8); block.addItem ("16 samples", 16); block.addItem ("32 samples", 32); block.addItem ("64 samples", 64);
    for (auto* c : { (juce::Component*) &threads, (juce::Component*) &block, (juce::Component*) &mt, (juce::Component*) &guard,
                     (juce::Component*) &profiler, (juce::Component*) &heat, (juce::Component*) &threadsL, (juce::Component*) &blockL })
        addAndMakeVisible (c);
    auto apply = [this]
    {
        {
            const juce::ScopedLock sl (proc.patchLock);
            auto& s = proc.patch.settings;
            const int threadCount = threads.getSelectedId() <= 1 ? -1 : threads.getSelectedId() - 1;
            if (s.threads != threadCount || s.blockSize != block.getSelectedId()
                || s.multiThreaded != mt.getToggleState() || s.cpuGuard != guard.getToggleState())
                proc.pushUndo ("DSP engine settings");
            s.threads = threadCount;
            s.blockSize = block.getSelectedId();
            s.multiThreaded = mt.getToggleState();
            s.cpuGuard = guard.getToggleState();
        }
        proc.engine.profiling.store (profiler.getToggleState());
        proc.requestCompile();
    };
    threads.onChange = apply; block.onChange = apply;
    mt.onClick = apply; guard.onClick = apply; profiler.onClick = apply;
    heat.setToggleState (true, juce::dontSendNotification);
    heat.onClick = [this] { if (onHeatToggled) onHeatToggled (heat.getToggleState()); };
    refreshControls();
}

void SystemView::refreshControls()
{
    const juce::ScopedLock sl (proc.patchLock);
    const auto& s = proc.patch.settings;
    threads.setSelectedId (s.threads < 0 ? 1 : s.threads + 1, juce::dontSendNotification);
    block.setSelectedId (s.blockSize, juce::dontSendNotification);
    mt.setToggleState (s.multiThreaded, juce::dontSendNotification);
    guard.setToggleState (s.cpuGuard, juce::dontSendNotification);
    profiler.setToggleState (proc.engine.profiling.load(), juce::dontSendNotification);
}

void SystemView::paint (juce::Graphics& g)
{
    g.fillAll (col::bg);
    const auto& si = proc.engine.systemInfo();
    const auto& st = proc.engine.stats;
    auto r = getLocalBounds().reduced (12, 8);
    r.removeFromLeft (juce::jmin (sc (290.0f), r.getWidth() / 2) + 12);
    juce::String simd;
    if (si.sse2)   simd << "SSE2 ";
    if (si.avx)    simd << "AVX ";
    if (si.avx2)   simd << "AVX2 ";
    if (si.avx512) simd << "AVX-512 ";
    if (si.neon)   simd << "NEON";
    if (simd.isEmpty()) simd = dash;
    const char* modes[] = { "serial", "voice-parallel", "level-parallel" };
    const float load = st.cpuLoad.load();
    juce::String text;
    auto group = [&] (const juce::String& title, const std::vector<Metric>& ms, int)
    { text << title << "\n"; for(const auto& m:ms) text << m.name << ": " << m.value << "\n"; text << "\n"; };
    group ("ENGINE", {
        { "DSP load", juce::String (load * 100.0f, 1) + " %", load > 0.8f ? col::error : (load > 0.5f ? col::warn : col::accent) },
        { "Peak", juce::String (st.cpuPeak.load() * 100.0f, 1) + " %", col::text },
        { "Engine threads", juce::String (st.threadsUsed.load()) + "  (auto " + juce::String (proc.engine.autoThreadCount() + 1) + ")", col::text },
        { "Schedule", modes[juce::jlimit (0, 2, st.parallelMode.load())], col::text },
        { "Voices", juce::String (st.activeVoices.load()) + " / " + juce::String (st.voiceLimit.load()), col::text },
        { "Sample rate", sgui::fmt (proc.getSampleRate(), 0) + " Hz", col::text } }, 120);
    group ("PHASE TIME (us)", {
        { "Pre", juce::String (st.preUs.load(), 1), col::text },
        { "Voice", juce::String (st.voiceUs.load(), 1), col::text },
        { "Post", juce::String (st.postUs.load(), 1), col::text } }, 100);
    const auto& faults = st.numericalFaults;
    group ("DSP PROTECTION", {
        { "Fault events", juce::String (faults.events.load (std::memory_order_relaxed)), col::warn },
        { "Quarantines", juce::String (faults.quarantines.load (std::memory_order_relaxed)), col::warn },
        { "Latest source ID", juce::String (faults.latestOrigin.load (std::memory_order_relaxed)), col::text } }, 110);
    group ("SYSTEM", {
        { "CPU", juce::String (si.cpuName), col::text },
        { "Cores", juce::String (juce::SystemStats::getNumPhysicalCpus()) + " phys / " + juce::String (juce::SystemStats::getNumCpus()) + " log", col::text },
        { "SIMD", simd.trim(), col::text } }, 150);
    details.setBounds(r); details.update(text);
}

void SystemView::resized()
{
    auto r = getLocalBounds().reduced (12, 8).removeFromLeft (juce::jmin (sc (290.0f), getWidth() / 2));
    const int h = juce::jmax (22, sc (24.0f));
    auto row = [&] (int hh) { auto x = r.removeFromTop (hh); r.removeFromTop (4); return x; };
    auto a = row (h); threadsL.setBounds (a.removeFromLeft (sc (100.0f))); threads.setBounds (a);
    auto b = row (h); blockL.setBounds (b.removeFromLeft (sc (100.0f))); block.setBounds (b);
    mt.setBounds (row (h)); guard.setBounds (row (h)); profiler.setBounds (row (h)); heat.setBounds (row (h));
}

//==============================================================================
CompileSnapshot DebugPanel::snapshotOf (const sg::CompileReport& rep, int version, double sr)
{
    CompileSnapshot s;
    s.valid = true; s.ok = rep.ok; s.version = version;
    s.compileMs = rep.compileMs; s.sampleRate = sr;
    s.numNodes = rep.numNodes; s.numLive = rep.numLive; s.numFeedback = rep.numFeedback; s.maxWidth = rep.maxWidth;
    s.bufferBytes = rep.bufferBytes;
    s.log = rep.log; s.warnings = rep.warnings;
    bool seen[8] {};
    for (auto& l : rep.log)
    {
        const juce::String t (l);
        for (int k = 1; k <= 7; ++k)
            if (t.startsWith ("[" + juce::String (k) + "/7]")) seen[k] = true;
        if (t.startsWith ("[2/7]") && t.contains (" cables")) s.cables = t.fromFirstOccurrenceOf (":", false, false).trim().getIntValue();
        if (t.startsWith ("[7/7]") && t.contains ("threads:")) s.threads = t.fromLastOccurrenceOf ("threads:", false, false).trim().getIntValue();
        if (t.startsWith ("[1/7]") && t.contains ("@ ")) s.sampleRate = t.fromLastOccurrenceOf ("@ ", false, false).getDoubleValue();
    }
    for (int k = 1; k <= 7; ++k) s.stagesDone += seen[k] ? 1 : 0;
    return s;
}

//==============================================================================
DebugPanel::DebugPanel (SpectraGridProcessor& p) : proc (p), scope (p), profilerView (p), systemView (p)
{
    log.setMultiLine (true); log.setReadOnly (true); log.setPopupMenuEnabled (true); log.setScrollbarsShown (true); log.setCaretVisible (false);
    log.setFont (monoFont (12.5f));
    log.setColour (juce::TextEditor::backgroundColourId, col::bg);
    log.setColour (juce::TextEditor::outlineColourId, col::outline);
    log.setColour (juce::TextEditor::textColourId, col::text);
    tabs.addTab ("Compiler", col::panel, &compilerView, false);
    tabs.addTab ("Profiler", col::panel, &profilerView, false);
    tabs.addTab ("System / CPU", col::panel, &systemView, false);
    tabs.addTab ("Automated QA", col::panel, &automatedQA, false);
    tabs.setTabBarDepth (26);
    tabs.setOutline (0);
    addAndMakeVisible (tabs);
    addChildComponent (log); addChildComponent (copyBtn); addChildComponent (terminalL);
    terminalL.setColour (juce::Label::textColourId, col::textDim);
    // Terminal, Pause, Step, Step x10 and Recompile are hidden (the terminal still opens from "+N more" and on errors)
    for (auto* b : { &terminalBtn, &pauseBtn, &stepBtn, &step10Btn, &recompileBtn }) addChildComponent (b);
    terminalBtn.setClickingTogglesState (true);
    terminalBtn.setTooltip ("Show or hide the full compiler log");
    terminalBtn.onClick = [this] { setTerminal (terminalBtn.getToggleState()); };
    copyBtn.setTooltip ("Copy the selected text, or the whole log when nothing is selected");
    copyBtn.onClick = [this]
    {
        const auto sel = log.getHighlightedText();
        juce::SystemClipboard::copyTextToClipboard (sel.isNotEmpty() ? sel : log.getText());
    };
    compilerView.onOpenTerminal = [this] { setTerminal (true); };
    pauseBtn.setClickingTogglesState (true);
    pauseBtn.onClick = [this]
    {
        proc.engine.paused.store (pauseBtn.getToggleState());
        pauseBtn.setButtonText (pauseBtn.getToggleState() ? "Resume" : "Pause");
        scope.freeze = false;
    };
    stepBtn.onClick = [this] { if (! proc.engine.paused.load()) pauseBtn.triggerClick(); proc.engine.stepRequests.fetch_add (1); };
    step10Btn.onClick = [this] { if (! proc.engine.paused.load()) pauseBtn.triggerClick(); proc.engine.stepRequests.fetch_add (10); };
    recompileBtn.onClick = [this] { proc.compileNow(); };
    systemView.onHeatToggled = [this] (bool b) { if (onHeatToggled) onHeatToggled (b); };
    // the terminal starts collapsed; the user's choice is kept in the existing UI settings
    setTerminal (sgui::toolchain::settings().getBoolValue ("uiDebuggerTerminal", false));
    startTimerHz (20);
}

DebugPanel::~DebugPanel() { stopTimer(); tabs.clearTabs(); }

void DebugPanel::setTerminal (bool open)
{
    terminalOpen = open;
    terminalBtn.setToggleState (open, juce::dontSendNotification);
    log.setVisible (open); copyBtn.setVisible (open); terminalL.setVisible (open);
    sgui::toolchain::settings().setValue ("uiDebuggerTerminal", open);
    resized();
}

void DebugPanel::setProbe (int node, int port)
{
    probeNode = node; probePort = port;
    scope.setTarget (node, port);
    proc.engine.setProbe (node, port);
}

void DebugPanel::rebuildLog()
{
    // full original lines in their original order; colour by severity only
    const bool atEnd = log.getCaretPosition() >= log.getTotalNumChars() - 1 || log.getTotalNumChars() == 0;
    const int caret = log.getCaretPosition();
    log.clear();
    log.setFont (monoFont (12.5f));
    auto put = [this] (const juce::String& s, juce::Colour c) { log.setColour (juce::TextEditor::textColourId, c); log.insertTextAtCaret (s + "\n"); };
    for (size_t i = 0; i < history.size(); ++i)
    {
        const auto& h = history[i];
        if (i > 0) put ("", col::text);
        put ("== Open Grid graph compiler ==  " + juce::String (h.compileMs, 2) + " ms"
             + (i + 1 < history.size() ? "   (earlier run)" : ""), i + 1 < history.size() ? col::textDim : col::text);
        for (auto& l : h.log)
        {
            const juce::String t (l);
            put (t, t.containsIgnoreCase ("error") ? col::error : (t.containsIgnoreCase ("warning:") ? col::warn : col::text));
        }
        if (! h.warnings.empty())
        {
            put ("", col::text);
            put ("-- " + juce::String ((int) h.warnings.size()) + " warning(s) --", col::warn);
            for (auto& w : h.warnings) put ("warning: " + juce::String (w), col::warn);
        }
        else { put ("", col::text); put ("0 warnings", col::accent); }
    }
    if(proc.mutatorDiagnostics.isNotEmpty()) { put("\n== Intelligent Mutator ==",col::accent); put(proc.mutatorDiagnostics,col::text); }
    log.setColour (juce::TextEditor::textColourId, col::text);
    if (atEnd) log.moveCaretToEnd();
    else log.setCaretPosition (caret);                         // keep the user's place when they scrolled back
}

void DebugPanel::timerCallback()
{
    if (proc.getReportVersion() != lastReport)
    {
        CompileSnapshot s;
        {
            const juce::ScopedLock sl (proc.patchLock);            // the report is replaced under this lock (message thread)
            lastReport = proc.getReportVersion();
            s = snapshotOf (proc.getReport(), lastReport, proc.getSampleRate());
        }
        if (s.ok) lastGood = s;
        history.push_back (s);
        while (history.size() > 16) history.pop_front();        // bounded history
        compilerView.setSnapshot (s, s.ok ? nullptr : &lastGood);
        systemView.refreshControls();
        logDirty=true;
    }
    if((logDirty || lastMutatorDiagnostics != proc.mutatorDiagnostics) && log.getHighlightedRegion().isEmpty()) { rebuildLog(); lastMutatorDiagnostics=proc.mutatorDiagnostics; logDirty=false; }
    if (! isShowing()) return;
    const int t = tabs.getCurrentTabIndex();
    if (t == 1) profilerView.repaint();
    else if (t == 2) systemView.repaint();
}

void DebugPanel::paint (juce::Graphics& g)
{
    g.fillAll (col::panel);
    g.setColour (col::outline); g.drawHorizontalLine (0, 0.0f, (float) getWidth());
}

void DebugPanel::resized()
{
    auto r = getLocalBounds();
    const int barW = juce::jmin (r.getWidth() - 260, 430);
    auto bar = r.withHeight (26).withTrimmedLeft (r.getWidth() - juce::jmax (0, barW));
    recompileBtn.setBounds (bar.removeFromRight (90).reduced (2));
    step10Btn.setBounds (bar.removeFromRight (76).reduced (2));
    stepBtn.setBounds (bar.removeFromRight (60).reduced (2));
    pauseBtn.setBounds (bar.removeFromRight (76).reduced (2));
    terminalBtn.setBounds (bar.removeFromRight (90).reduced (2));
    auto content = getLocalBounds();
    if (terminalOpen)
    {
        auto term = content.removeFromBottom (juce::jmax (90, (content.getHeight() - 26) * 55 / 100)).reduced (8, 6);
        auto hdr = term.removeFromTop (24);
        copyBtn.setBounds (hdr.removeFromRight (84).reduced (0, 1));
        terminalL.setBounds (hdr);
        term.removeFromTop (4);
        log.setBounds (term);
    }
    tabs.setBounds (content);
}

} // namespace sgui
