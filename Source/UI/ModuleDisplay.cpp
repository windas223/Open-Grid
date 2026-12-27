// Implementation owned by PanelDesigner.cpp, including legacy generated projects.
#if defined(SG_COMPILE_MODULEDISPLAY)
// Shared native module display renderer: Grid, Builder preview and embedded products.
#include "ModuleDisplay.h"
#include "../Core/SGProEQ.h"
#include "../Core/SGTransient.h"
#include "../Core/SGSuppressor.h"
#include "../Core/SGCompressorCurve.h"
#include "ModuleIcons.h"
#include "../Core/SGCompat.h"
#include "../Plugin/FileModules.h"
#include <complex>
#include <map>
#include "CodeLibrary.h"
#include "../Plugin/JuceDspModules.h"
#include "../Core/SGCppNode.h"
#include "ResonatorEditor.h"
#include "Matrix10Editor.h"
#include "../Plugin/PatchIO.h"
#include "../Core/SGSpectralNodes.h"
#include "../Core/SGGranular.h"
#include "../Core/SGNodesExt.h"
#include "ModuleEditors.h"
#include "SequencerEditor.h"
#include "../Core/SGPluckMatch.h"
#include "../Core/SGMorphEngine.h"
#include <thread>
#include "../Core/SGChronoflow.h"
#include "../Core/SGSequencer.h"
#include "../Plugin/HostedPlugin.h"
#include "../Core/SGNodesV5.h"
#include "ModuleGraphs.h"
#include "ModernFaces.h"
#include "CodeView.h"
#include "../Core/SGResynthX.h"

namespace sgui
{
void drawModuleDisplay (SpectraGridProcessor& proc, juce::Graphics& g, const sg::PatchNode& n, juce::Rectangle<float> r, bool& animatedViews)
{
    if (modern::handles (n.node->spec.editor)) { modern::draw (g, *n.node, r, false); return; }
    g.setColour (col::bg.withAlpha (0.85f));
    g.fillRoundedRectangle (r, 3.0f);
    const auto& ed = n.node->spec.editor;
    const auto cc = categoryColour (n.node->spec.cat);
    if (n.node->fxAudio && (ed.empty() || ed == "juce_dsp")) {
        constexpr int N=2048; std::array<float,N> samples{}; std::array<std::complex<float>,N> b{};
        n.node->fxAudio->readLatest(samples.data(),N);
        for(int i=0;i<N;++i)b[i]={samples[i]*(0.5f-0.5f*std::cos(sg::kTwoPi*i/N)),0};
        sg::FFT::get(N).perform(b.data(),false); juce::Path p; p.startNewSubPath(r.getX(),r.getBottom());
        for(int i=0;i<96;++i){int k=juce::jlimit(1,N/2-1,int(20*std::pow(1000.0,double(i)/95)*N/n.node->sr)); float db=20*std::log10(std::abs(b[k])*4/N+1e-7f); p.lineTo(r.getX()+r.getWidth()*i/95,r.getBottom()-r.getHeight()*juce::jlimit(0.0f,1.0f,(db+96)/96));}
        p.lineTo(r.getRight(),r.getBottom());p.closeSubPath();g.setColour(cc.withAlpha(0.55f));g.fillPath(p); return;
    }
    if (ed == "groupview")
    {
        int count = 0; for (auto& m : proc.patch.nodes) if (m.parent == n.id && m.type != "group_in" && m.type != "group_out") ++count;
        g.setColour (col::text); g.setFont (uiFont (11.0f, true));
        g.drawText (juce::String (count) + (count == 1 ? " module  (double-click)" : " modules  (double-click)"), r.reduced (6.0f, 0.0f), juce::Justification::centred, true);
        return;
    }
    if (ed == "trancegate")
    {
        const int steps = juce::jlimit (1, sg::kTranceMaxSteps, n.node->pi (0));
        const float w = r.getWidth() / (float) steps;
        float ph = -1.0f;
        if (auto* tg = n.node.get()) ph = tg->displayValue.load();
        for (int i = 0; i < steps; ++i)
        {
            const float v = n.node->p (sg::kTranceFirstStep + i);
            auto cell = juce::Rectangle<float> (r.getX() + (float) i * w + 0.75f, r.getY() + 2.0f, w - 1.5f, r.getHeight() - 4.0f);
            g.setColour (col::outline.withAlpha ((i / 4) % 2 ? 0.55f : 0.85f)); g.fillRect (cell);
            g.setColour (cc.withAlpha (0.35f + 0.65f * v));
            g.fillRect (cell.withTrimmedTop (cell.getHeight() * (1.0f - v)));
        }
        if (ph >= 0.0f)
        {
            const float x = r.getX() + ph * r.getWidth();
            g.setColour (col::select); g.drawLine (x, r.getY(), x, r.getBottom(), 1.5f);
        }
        return;
    }
    if (ed == "matrix10")
    {
        drawMatrix10Mini (g, r.reduced (3.0f), n.node.get());
        return;
    }
    if (ed == "resonator")
    {
        if (auto* rn = dynamic_cast<const sg::ResonatorNode*> (n.node.get()))
        {
            const bool bOn = rn->p (sg::reso::kStructure) >= 0.5f;
            if (! bOn) drawResonatorModes (g, r, *rn, 0, juce::Colour (0xff5ee8d2), false);
            else
            {
                auto a = r; auto b = a.removeFromBottom (r.getHeight() * 0.5f);
                drawResonatorModes (g, a.withTrimmedBottom (1.0f), *rn, 0, juce::Colour (0xff5ee8d2), false);
                drawResonatorModes (g, b.withTrimmedTop (1.0f), *rn, 1, juce::Colour (0xffb48ead), false);
            }
        }
        return;
    }
    if (ed == "cppcode")
    {
        if (codeview::displayHeight (*n.node) > 0 && r.getHeight() > 30.0f)
        {
            // v16.9: the module's draw() below the status line
            codeview::paint (g, r.withTrimmedTop (22.0f).reduced (2.0f, 1.0f), *n.node, cc);
            animatedViews = true;
            r = r.withHeight (22.0f);
        }
        // C++ module status: building / running / errors
        auto* cn = dynamic_cast<const sg::CppCodeNode*> (n.node.get());
        if (cn != nullptr && cn->untrusted())
        {   // v72: native code from a file waits for the user's approval (silent until then)
            g.setColour (juce::Colour (0xffffbd6d)); g.setFont (uiFont (10.0f, true));
            g.drawText ("Code from a file - open to review and trust", r.reduced (4.0f, 0.0f), juce::Justification::centredLeft, true);
            return;
        }
        auto m = cn ? cn->getModule() : nullptr;
        const int st = m ? m->state.load() : 0;
        juce::String txt; juce::Colour c = col::textDim;
        if (m && m->crashed()) { txt = "CRASHED - off (right-click: Restart)"; c = col::error; }
        else if (m && ! m->decl.ok()) { txt = "declaration error - open the editor"; c = col::error; }
        else if (st == 2) { txt = "C++  |  compiled, running"; c = juce::Colour (0xff7bdcff); }
        else if (st == 3) { const auto e = m->errors(); txt = juce::String ((int) e.size()) + " compile error" + (e.size() == 1 ? "" : "s") + " - open the editor"; c = col::error; }
        else if (st == 1) { txt = "C++  |  compiling..."; c = col::warn; }
        else txt = "C++  |  waiting for the compiler";
        g.setColour (juce::Colours::black.withAlpha (0.25f)); g.fillRoundedRectangle (r.reduced (3.0f, 2.0f), 3.0f);
        g.setColour (c); g.setFont (uiFont (10.5f, true));
        g.drawText (txt, r.reduced (8.0f, 2.0f), juce::Justification::centredLeft, true);
        return;
    }
    if (ed == "script")
    {
        auto* sn = dynamic_cast<const sg::ScriptNode*> (n.node.get());
        auto pr = sn ? sn->getProgram() : nullptr;
        auto rr = r.reduced (4.0f, 3.0f);
        if (pr == nullptr) return;
        if (! pr->ok())
        {
            for (auto& d : pr->diags) if (d.error)
            {
                g.setColour (col::error); g.setFont (uiFont (10.5f, true));
                g.drawFittedText ("line " + juce::String (d.line) + ": " + juce::String (d.message), rr.toNearestInt(), juce::Justification::centredLeft, 2);
                break;
            }
            return;
        }
        if (pr->drawHeight > 0)
        {
            // v16.9: @draw - the script paints its own animated display
            codeview::paint (g, r.reduced (2.0f, 2.0f), *n.node, cc);
            animatedViews = true;
            if (pr->nativeState.load() == 4 || sn->runtimeTrouble())
            {
                g.setColour (col::warn); g.setFont (uiFont (9.5f, true));
                g.drawText (pr->nativeState.load() == 4 ? "native code crashed - safe interpreter now" : "loop limit hit - check while / for", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
            }
            return;
        }
        if (pr->nativeState.load() == 4)
        {
            g.setColour (col::warn); g.setFont (uiFont (10.0f, true));
            g.drawText ("native code crashed - safe interpreter now", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
        }
        else if (sn->runtimeTrouble())
        {
            g.setColour (col::warn); g.setFont (uiFont (10.0f, true));
            g.drawText ("loop limit hit - check while / for", rr.removeFromBottom (12.0f), juce::Justification::centredLeft);
        }
        // scope / xy on the right, meters / leds / labels on the left
        int wi = 0;
        bool hasScope = false, hasXY = false;
        for (auto& u : pr->ui) { hasScope |= u.kind == "scope"; hasXY |= u.kind == "xy"; }
        juce::Rectangle<float> big;
        if (hasScope || hasXY) big = rr.removeFromRight (hasXY && ! hasScope ? rr.getHeight() : rr.getWidth() * 0.55f);
        float x = rr.getX();
        g.setFont (uiFont (9.5f));
        for (auto& u : pr->ui)
        {
            if (u.kind == "meter" && wi < (int) sn->watchNames.size())
            {
                const float v = juce::jlimit (0.0f, 1.0f, std::abs (sn->watch[wi++].load()));
                auto m = juce::Rectangle<float> (x, rr.getY(), 9.0f, rr.getHeight() - 11.0f);
                g.setColour (col::outline); g.fillRect (m);
                g.setColour (cc); g.fillRect (m.withTrimmedTop (m.getHeight() * (1.0f - v)));
                g.setColour (col::textDim); g.drawText (juce::String (u.a).substring (0, 4), juce::Rectangle<float> (x - 6.0f, rr.getBottom() - 10.0f, 21.0f, 10.0f), juce::Justification::centred);
                x += 22.0f;
            }
            else if (u.kind == "led" && wi < (int) sn->watchNames.size())
            {
                const bool on = sn->watch[wi++].load() > 0.5f;
                auto c2 = juce::Rectangle<float> (x + 1.0f, rr.getY() + 2.0f, 10.0f, 10.0f);
                g.setColour (on ? cc : col::outline); g.fillEllipse (c2);
                if (on) { g.setColour (cc.withAlpha (0.3f)); g.fillEllipse (c2.expanded (3.0f)); }
                g.setColour (col::textDim); g.drawText (juce::String (u.a).substring (0, 4), juce::Rectangle<float> (x - 6.0f, rr.getBottom() - 10.0f, 21.0f, 10.0f), juce::Justification::centred);
                x += 22.0f;
            }
            else if (u.kind == "label")
            {
                g.setColour (col::text); g.setFont (uiFont (10.5f, true));
                g.drawText (juce::String (u.text), juce::Rectangle<float> (x, rr.getY(), rr.getRight() - x, 14.0f), juce::Justification::centredLeft, true);
                g.setFont (uiFont (9.5f));
                x += 4.0f + (float) juce::GlyphArrangement::getStringWidthInt (uiFont (10.5f, true), u.text);
            }
        }
        if (! big.isEmpty() && hasScope)
        {
            auto sc = hasXY ? big.removeFromLeft (big.getWidth() - big.getHeight() - 4.0f) : big;
            g.setColour (col::bg); g.fillRect (sc);
            float buf[256];
            sn->scope.readLatest (buf, 256);
            float pk = 0.05f; for (float v : buf) pk = std::max (pk, std::abs (v));
            juce::Path pth;
            for (int i = 0; i < 256; ++i)
            {
                const float px = sc.getX() + sc.getWidth() * (float) i / 255.0f, py = sc.getCentreY() - buf[i] / pk * sc.getHeight() * 0.45f;
                if (i == 0) pth.startNewSubPath (px, py); else pth.lineTo (px, py);
            }
            g.setColour (cc); g.strokePath (pth, juce::PathStrokeType (1.2f));
            if (hasXY) big = big.removeFromRight (big.getHeight());
        }
        if (! big.isEmpty() && hasXY)
            for (auto& u : pr->ui) if (u.kind == "xy")
            {
                int ia = -1, ib = -1;
                for (int i = 0; i < n.node->numParams(); ++i) { if (n.node->spec.params[(size_t) i].name == u.a) ia = i; if (n.node->spec.params[(size_t) i].name == u.b) ib = i; }
                auto pad = big.withSizeKeepingCentre (big.getHeight(), big.getHeight());
                g.setColour (col::bg); g.fillRect (pad);
                g.setColour (col::outline); g.drawRect (pad, 1.0f);
                if (ia >= 0 && ib >= 0)
                {
                    const float nx = n.node->spec.params[(size_t) ia].toNorm (n.node->p (ia)), ny = n.node->spec.params[(size_t) ib].toNorm (n.node->p (ib));
                    const juce::Point<float> pt (pad.getX() + nx * pad.getWidth(), pad.getBottom() - ny * pad.getHeight());
                    g.setColour (cc.withAlpha (0.25f)); g.fillEllipse (juce::Rectangle<float> (14.0f, 14.0f).withCentre (pt));
                    g.setColour (cc); g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (pt));
                }
                break;
            }
        if (pr->ui.empty() || (! hasScope && ! hasXY && x == rr.getX()))
        {
            g.setColour (col::textDim); g.setFont (uiFont (10.0f));
            g.drawText ("code - double-click to edit", rr, juce::Justification::centredLeft, true);
        }
        return;
    }
    if (ed == "plugin")
    {
        if (auto* hp = dynamic_cast<sghost::HostedPluginNode*> (n.node.get()))
        {
            auto rr = r.reduced (6.0f, 4.0f);
            const auto& d = hp->description();
            g.setFont (uiFont (12.0f, true)); g.setColour (hp->isLoaded() ? cc : col::warn);
            g.drawText (hp->isLoaded() ? d.name : juce::String (hp->pluginName()), rr.removeFromTop (15.0f), juce::Justification::centredLeft, true);
            g.setFont (uiFont (10.0f)); g.setColour (col::textDim);
            if (hp->isLoaded())
            {
                g.drawText (d.manufacturerName + "  -  " + (d.isInstrument ? "instr. " : "effect ") + juce::String (d.numInputChannels) + "/" + juce::String (d.numOutputChannels) + " ch",
                            rr.removeFromTop (13.0f), juce::Justification::centredLeft, true);
                juce::String maps;
                for (int i = 0; i < 4; ++i) if (hp->pi (sghost::HostedPluginNode::pMap1 + i) >= 0) maps << "M" << (i + 1) << ":" << hp->mapName (i).substring (0, 9) << " ";
                g.drawText (maps.isEmpty() ? juce::String ("double-click: plugin window") : maps, rr.removeFromTop (13.0f), juce::Justification::centredLeft, true);
            }
            else g.drawFittedText ("Drop a .vst3 here, or right-click > Plugin: load", rr.toNearestInt(), juce::Justification::topLeft, 2);
        }
        return;
    }
    if (ed == "chronoflow")
    {
        if (auto* cf = dynamic_cast<sg::ChronoflowNode*> (n.node.get()))
        {
            float h=r.getHeight()/std::max(1,cf->laneCount());
            for(int l=0;l<cf->laneCount();++l){int count=cf->laneSteps(l);float w=r.getWidth()/count;for(int k=0;k<count;++k){auto cell=cf->pattern()[l].cells[k];g.setColour(cc.withAlpha(0.08f+0.85f*cell.amount));g.fillRect(juce::Rectangle<float>(r.getX()+k*w,r.getY()+l*h,w,h).reduced(0.5f));}if(cf->playhead(l)>=0){g.setColour(col::text);g.drawVerticalLine((int)(r.getX()+cf->playhead(l)*w),r.getY()+l*h,r.getY()+(l+1)*h);}}

        }
        return;
    }
    if (ed == "sequencer")
    {
        if (auto* sq = dynamic_cast<sg::SequencerNode*> (n.node.get()))
        {
            const auto& pat = sq->getPattern();
            int lo = 127, hi = 0;
            for (auto& nt : pat.notes) { lo = std::min (lo, nt.pitch); hi = std::max (hi, nt.pitch); }
            if (lo > hi) { lo = 48; hi = 72; }
            lo -= 1; hi += 1;
            const float len = std::max (0.25f, pat.lengthBeats);
            const float rowH = r.getHeight() / (float) std::max (1, hi - lo + 1);
            for (int b = 1; b < (int) len; ++b)
            {
                const float x = r.getX() + r.getWidth() * (float) b / len;
                g.setColour (col::outline.withAlpha (b % 4 == 0 ? 0.9f : 0.4f)); g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            for (auto& nt : pat.notes)
            {
                const float x = r.getX() + r.getWidth() * nt.start / len, wN = std::max (2.0f, r.getWidth() * nt.len / len);
                const float y = r.getBottom() - (float) (nt.pitch - lo + 1) * rowH;
                g.setColour (cc.withAlpha (0.35f + 0.65f * nt.vel * nt.prob));
                g.fillRoundedRectangle (x, y, wN - 1.0f, std::max (2.0f, rowH - 0.5f), 1.0f);
            }
            const float ph = sq->uiPlayhead();
            if (ph >= 0.0f)
            {
                g.setColour (col::text.withAlpha (0.8f));
                g.drawVerticalLine ((int) (r.getX() + r.getWidth() * ph / len), r.getY(), r.getBottom());
            }
        }
        return;
    }
    // v19 displays
    if (ed == "spectrum_view")
    {
        if (auto* ring = n.node->displayRing())
        {
            constexpr int N = 2048;
            static std::map<const sg::Node*, std::vector<float>> smooth;           // per module, UI thread only
            auto& sm = smooth[n.node.get()];
            if (sm.size() != N / 2) sm.assign (N / 2, -140.0f);
            std::vector<float> buf (N); ring->readLatest (buf.data(), N);
            std::vector<std::complex<float>> X (N);
            for (int i = 0; i < N; ++i) X[(size_t) i] = { buf[(size_t) i] * (0.5f - 0.5f * std::cos (2.0f * sg::kPi * i / N)), 0.0f };
            sg::FFT::get (N).perform (X.data(), false);
            const float sr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0);
            const float range = n.node->p (0), tilt = n.node->p (1), a = n.node->p (2);
            for (int k = 1; k < N / 2; ++k)
            {
                const float db = 20.0f * std::log10 (std::abs (X[(size_t) k]) * 4.0f / N + 1e-9f) + tilt * std::log2 (std::max (1.0f, k * sr / N) / 1000.0f);
                sm[(size_t) k] = db > sm[(size_t) k] ? db : sm[(size_t) k] * a + db * (1.0f - a);
            }
            g.setColour (col::outline.withAlpha (0.6f));
            for (float f : { 100.0f, 1000.0f, 10000.0f })
            {
                const float x = r.getX() + r.getWidth() * std::log (f / 20.0f) / std::log (1000.0f);
                g.drawVerticalLine ((int) x, r.getY(), r.getBottom());
            }
            juce::Path p; bool started = false;
            for (int px = 0; px < (int) r.getWidth(); ++px)
            {
                const float f = 20.0f * std::pow (1000.0f, (float) px / r.getWidth());
                const int k = juce::jlimit (1, N / 2 - 1, (int) (f * N / sr));
                const int k2 = juce::jlimit (k, N / 2 - 1, (int) (20.0f * std::pow (1000.0f, (float) (px + 1) / r.getWidth()) * N / sr));
                float v = -200.0f; for (int q = k; q <= k2; ++q) v = std::max (v, sm[(size_t) q]);
                const float y = r.getBottom() - juce::jlimit (0.0f, 1.0f, (v + range) / range) * r.getHeight();
                if (! started) { p.startNewSubPath (r.getX() + px, y); started = true; } else p.lineTo (r.getX() + px, y);
            }
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.2f));
            animatedViews = true;
        }
        return;
    }
    if (ed == "eq_spectrogram")
    {
        if (auto* ring = n.node->displayRing())
        {
            const float displaySr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0);
            const float maxHz = displaySr * 0.48f;
            constexpr int fftSize = 1024, columns = 32, rows = 64, hop = 512;
            constexpr int historySize = (columns - 1) * hop + fftSize;
            struct Cache { juce::Image image; juce::uint32 updated = 0; };
            static std::map<const sg::Node*, Cache> caches;
            auto& cache = caches[n.node.get()];
            const auto now = juce::Time::getMillisecondCounter();
            if (cache.image.isNull() || now - cache.updated >= 180)
            {
                std::vector<float> samples (historySize);
                ring->readLatest (samples.data(), historySize);
                juce::Image image (juce::Image::RGB, columns, rows, true);
                std::vector<std::complex<float>> spectrum (fftSize);
                for (int x = 0; x < columns; ++x)
                {
                    std::fill (spectrum.begin(), spectrum.end(), std::complex<float> {});
                    const int start = x * hop;
                    for (int i = 0; i < fftSize; ++i)
                    {
                        const float hann = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) (fftSize - 1));
                        spectrum[(size_t) i] = { samples[(size_t) (start + i)] * hann, 0.0f };
                    }
                    sg::FFT::get (fftSize).perform (spectrum.data(), false);
                    for (int y = 0; y < rows; ++y)
                    {
                        const float fTop = maxHz * std::pow (30.0f / maxHz, (float) y / (float) rows);
                        const float fBottom = maxHz * std::pow (30.0f / maxHz, (float) (y + 1) / (float) rows);
                        const int k0 = juce::jlimit (1, fftSize / 2 - 1, (int) std::floor (fBottom * fftSize / displaySr));
                        const int k1 = juce::jlimit (k0, fftSize / 2 - 1, (int) std::ceil (fTop * fftSize / displaySr));
                        float mag = 0.0f;
                        for (int k = k0; k <= k1; ++k) mag = juce::jmax (mag, std::abs (spectrum[(size_t) k]) * (2.0f / (float) fftSize));
                        const float db = 20.0f * std::log10 (mag + 1.0e-6f);
                        const float spectralLevel = juce::jlimit (0.0f, 1.0f, (db + 84.0f) / 78.0f);
                        image.setPixelAt (x, y, juce::Colour::fromHSV (0.68f - 0.64f * spectralLevel, 0.86f, 0.12f + 0.88f * spectralLevel, 1.0f));
                    }
                }
                cache.image = std::move (image);
                cache.updated = now;
            }
            g.drawImage (cache.image, r);
            g.setColour (col::outline.withAlpha (0.6f));
            for (float hz : { 100.0f, 1000.0f, 10000.0f })
            {
                const float y = r.getY() + r.getHeight() * std::log (maxHz / hz) / std::log (maxHz / 30.0f);
                g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            }
            g.setColour (col::text.withAlpha (0.82f)); g.setFont (uiFont (8.5f, true));
            g.drawText ("10k", r.withTrimmedTop (2.0f).removeFromTop (10.0f).withTrimmedLeft (4.0f), juce::Justification::centredLeft);
            g.drawText ("1k", juce::Rectangle<float> (r.getX() + 4.0f, r.getCentreY() - 5.0f, 22.0f, 10.0f), juce::Justification::centredLeft);
            g.drawText ("100", juce::Rectangle<float> (r.getX() + 4.0f, r.getBottom() - 12.0f, 24.0f, 10.0f), juce::Justification::centredLeft);
            animatedViews = true;
        }
        return;
    }
    if (ed == "xy_view")
    {
        auto* rx = n.node->displayRingN (0); auto* ry = n.node->displayRingN (1);
        if (rx != nullptr && ry != nullptr)
        {
            constexpr int M = 1024;
            float xs[M], ys[M]; rx->readLatest (xs, M); ry->readLatest (ys, M);
            const bool gonio = n.node->pi (0) == 0;
            const float displayZoom = n.node->p (1);
            auto sq = r.withSizeKeepingCentre (std::min (r.getWidth(), r.getHeight()), std::min (r.getWidth(), r.getHeight())).reduced (3.0f);
            g.setColour (col::outline.withAlpha (0.6f));
            g.drawLine (sq.getCentreX(), sq.getY(), sq.getCentreX(), sq.getBottom()); g.drawLine (sq.getX(), sq.getCentreY(), sq.getRight(), sq.getCentreY());
            g.setColour (cc.withAlpha (0.55f));
            for (int i = 0; i < M; ++i)
            {
                float x = xs[i], y = ys[i];
                if (gonio) { const float m = (x + y) * 0.7071f, s = (x - y) * 0.7071f; x = s; y = m; }
                const float px = sq.getCentreX() + juce::jlimit (-1.0f, 1.0f, x * displayZoom) * sq.getWidth() * 0.5f;
                const float py = sq.getCentreY() - juce::jlimit (-1.0f, 1.0f, y * displayZoom) * sq.getHeight() * 0.5f;
                g.fillRect (px, py, 1.3f, 1.3f);
            }
            if (gonio)
            {
                g.setColour (col::textDim); g.setFont (uiFont (10.0f));
                g.drawText ("corr " + juce::String (n.node->displayValue.load(), 2), r.reduced (3.0f), juce::Justification::bottomLeft);
            }
            animatedViews = true;
        }
        return;
    }
    if (ed == "scope4")
    {
        const float sr = (float) juce::jmax (8000.0, proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0);
        const int win = juce::jlimit (32, 8192, (int) (n.node->p (0) * 0.001f * sr));
        const float range = std::max (1e-4f, n.node->p (1));
        const bool trig = n.node->pi (2) == 0;
        std::vector<float> b0 (win * 2);
        if (auto* r0 = n.node->displayRingN (0)) r0->readLatest (b0.data(), win * 2);
        int start = win;                                                   // newest full window
        if (trig) for (int i = win - 1; i > 0; --i) if (b0[(size_t) i - 1] <= 0.0f && b0[(size_t) i] > 0.0f) { start = i; break; }
        const juce::Colour cols[4] { cc, col::accent2, col::select, col::warn };
        for (int k = 0; k < 4; ++k)
        {
            auto* ring = n.node->displayRingN (k);
            if (ring == nullptr) continue;
            std::vector<float> b (win * 2); ring->readLatest (b.data(), win * 2);
            juce::Path p;
            const int pts = std::min (win, (int) r.getWidth() * 2);
            for (int j = 0; j < pts; ++j)
            {
                const int i = start + (int) ((int64_t) j * win / pts);
                const float x = r.getX() + r.getWidth() * (float) j / (float) (pts - 1);
                const float y = r.getCentreY() - juce::jlimit (-1.2f, 1.2f, b[(size_t) juce::jmin (i, win * 2 - 1)] / range) * r.getHeight() * 0.42f;
                if (j == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (cols[k].withAlpha (0.9f)); g.strokePath (p, juce::PathStrokeType (1.1f));
        }
        animatedViews = true;
        return;
    }
    if (ed == "fileplayer" || ed == "filerec")
    {
        const float pr = sgfile::progress (*n.node);
        if (pr >= 0.0f)
        {
            g.setColour (cc.withAlpha (0.35f));
            g.fillRect (r.withWidth (r.getWidth() * juce::jlimit (0.0f, 1.0f, pr)).reduced (0.0f, 2.0f));
        }
        g.setColour (col::text); g.setFont (uiFont (11.0f));
        g.drawFittedText (sgfile::statusText (*n.node), r.reduced (4.0f, 1.0f).toNearestInt(), juce::Justification::centredLeft, 2);
        animatedViews = true;
        return;
    }
    if (ed == "scope")
    {
        if (auto* ring = n.node->displayRing())
        {
            float buf[512]; ring->readLatest (buf, 512);
            int start = 0;
            for (int i = 1; i < 256; ++i) if (buf[i - 1] <= 0.0f && buf[i] > 0.0f) { start = i; break; }
            float pk = 0.05f; for (int i = 0; i < 256; ++i) pk = std::max (pk, std::abs (buf[start + i]));
            juce::Path p;
            for (int i = 0; i < 256; ++i)
            {
                const float x = r.getX() + r.getWidth() * (float) i / 255.0f;
                const float y = r.getCentreY() - buf[start + i] / pk * r.getHeight() * 0.45f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (col::accent); g.strokePath (p, juce::PathStrokeType (1.2f));
        }
    }
    else if (ed == "readout")
    {
        g.setColour (col::text); g.setFont (monoFont (14.0f));
        g.drawText (juce::String (n.node->displayValue.load(), 3), r, juce::Justification::centred);
    }
    else if (ed == "compressor")
    {
        // v51 face: transfer curve with the live input level on it (left) + gain-reduction meter (right)
        const float gr = juce::jlimit (0.0f, 36.0f, n.node->displayValue.load (std::memory_order_relaxed));
        auto area = r.reduced (3.0f, 3.0f);
        auto tc = area.removeFromLeft (std::min (area.getHeight() * 1.25f, area.getWidth() * 0.45f));
        area.removeFromLeft (5.0f);
        g.setColour (col::grid); g.fillRoundedRectangle (tc, 3.0f);
        auto& nd = *n.node;
        const float thr = nd.p (0), ratio = nd.p (1), knee = nd.p (4), range = nd.p (sg::dynamics::rangeParam);
        const int style = nd.pi (9), mode = nd.pi (sg::dynamics::modeParam);
        auto xOf = [&tc] (float db) { return tc.getX() + tc.getWidth() * (db + 60.0f) / 60.0f; };
        auto yOf = [&tc] (float db) { return tc.getBottom() - tc.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); };
        g.setColour (col::outline.withAlpha (0.5f)); g.drawLine (xOf (-60.0f), yOf (-60.0f), xOf (0.0f), yOf (0.0f), 0.8f);
        juce::Path tp;
        for (int i = 0; i <= 48; ++i)
        {
            const float in = -60.0f + 60.0f * (float) i / 48.0f;
            const float o = in + sg::dynamics::gainDb (in, thr, ratio, knee, style, mode, range);
            if (i == 0) tp.startNewSubPath (xOf (in), yOf (o)); else tp.lineTo (xOf (in), yOf (o));
        }
        g.setColour (cc); g.strokePath (tp, juce::PathStrokeType (1.5f));
        const auto dm = nd.dynamicsMeter();
        const float inDb = juce::jlimit (-60.0f, 0.0f, sg::gainToDb (std::max (1.0e-6f, dm.input)));
        if (inDb > -59.0f)
        {
            const float o = inDb + sg::dynamics::gainDb (inDb, thr, ratio, knee, style, mode, range);
            g.setColour (juce::Colours::white); g.fillEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ xOf (inDb), yOf (o) }));
        }
        const auto meter = area.withSizeKeepingCentre (area.getWidth(), std::min (14.0f, area.getHeight()));
        g.setColour (col::grid); g.fillRoundedRectangle (meter, 3.0f);
        g.setColour (juce::Colour (0xffffbd6d));
        g.fillRoundedRectangle (meter.withWidth (meter.getWidth() * gr / 36.0f), 3.0f);
        g.setColour (col::text); g.setFont (monoFont (10.0f));
        g.drawText (juce::String (gr, 1) + " dB", meter.reduced (4.0f, 0.0f), juce::Justification::centredRight);
        g.setColour (col::textDim); g.setFont (uiFont (9.0f, true));
        g.drawText ("GR", area.withTrimmedBottom (area.getHeight() * 0.5f + 8.0f), juce::Justification::bottomLeft);
        animatedViews = true;
    }
    else if (ed == "limiter")
    {
        // v61 face: output peak against the ceiling (top) and gain reduction (bottom)
        const auto dm = n.node->dynamicsMeter();
        const float ceiling = n.node->p (1);
        auto area = r.reduced (4.0f, 4.0f);
        auto row = [&] (juce::Rectangle<float> m, float frac, juce::Colour c, const juce::String& txt, const juce::String& tag)
        {
            g.setColour (col::grid); g.fillRoundedRectangle (m, 3.0f);
            g.setColour (c); g.fillRoundedRectangle (m.withWidth (m.getWidth() * juce::jlimit (0.0f, 1.0f, frac)), 3.0f);
            g.setColour (col::text); g.setFont (monoFont (9.5f));
            g.drawText (txt, m.reduced (4.0f, 0.0f), juce::Justification::centredRight);
            g.setColour (col::bg); g.setFont (uiFont (9.0f, true));
            g.drawText (tag, m.reduced (4.0f, 0.0f), juce::Justification::centredLeft);
        };
        const float outDb = sg::gainToDb (std::max (1.0e-6f, dm.output));
        auto top = area.removeFromTop (area.getHeight() * 0.5f).reduced (0.0f, 1.5f);
        row (top, (outDb + 48.0f) / 48.0f, cc, juce::String (outDb, 1) + " dB", "OUT");
        const float cx = top.getX() + top.getWidth() * juce::jlimit (0.0f, 1.0f, (ceiling + 48.0f) / 48.0f);
        g.setColour (juce::Colour (0xffff6b6b)); g.drawLine (cx, top.getY() - 1.0f, cx, top.getBottom() + 1.0f, 1.5f);
        row (area.reduced (0.0f, 1.5f), -dm.gain / 18.0f, juce::Colour (0xffff6b6b), juce::String (-dm.gain, 1) + " dB", "GR");
        animatedViews = true;
    }
    else if (ed == "transient")
    {
        // v62 face: the Attack / Body / Sustain gain bars (centre = 0 dB) and the live gain needle
        using T = sg::TransientShaperNode;
        auto& nd = *n.node;
        auto area = r.reduced (4.0f, 3.0f);
        const float vals[3] = { nd.p (T::pAttack), nd.p (T::pBody), nd.p (T::pSustain) };
        const juce::Colour cols[3] = { juce::Colour (0xffff6b6b), juce::Colour (0xfffeca57), cc };
        const char* tags[3] = { "A", "B", "S" };
        const float w = area.getWidth() / 3.0f;
        for (int k = 0; k < 3; ++k)
        {
            auto col3 = juce::Rectangle<float> (area.getX() + w * (float) k, area.getY(), w, area.getHeight()).reduced (3.0f, 0.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (col3, 3.0f);
            const float mid = col3.getCentreY(), h = col3.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, vals[k] / 24.0f);
            g.setColour (cols[k].withAlpha (0.85f));
            g.fillRect (h >= 0 ? juce::Rectangle<float> (col3.getX() + 1.0f, mid - h, col3.getWidth() - 2.0f, h)
                               : juce::Rectangle<float> (col3.getX() + 1.0f, mid, col3.getWidth() - 2.0f, -h));
            g.setColour (col::text); g.setFont (uiFont (9.0f, true));
            g.drawText (juce::String (tags[k]) + " " + juce::String (vals[k], 1), col3.reduced (3.0f, 1.0f), h >= 0 ? juce::Justification::centredBottom : juce::Justification::centredTop);
        }
        const float gnow = juce::jlimit (-24.0f, 24.0f, nd.displayValue.load (std::memory_order_relaxed));
        const float y = area.getCentreY() - area.getHeight() * 0.5f * gnow / 24.0f;
        g.setColour (juce::Colours::white.withAlpha (0.8f)); g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
        animatedViews = true;
    }
    else if (ed == "proeq")
    {
        // v61 face: summed EQ curve with the numbered band dots (dynamic bands move live)
        if (auto* eq = dynamic_cast<sg::ProEQNode*> (n.node.get()))
        {
            using namespace sg::proeq;
            const auto pr = r.reduced (3.0f, 3.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (pr, 3.0f);
            auto xOf = [&pr] (float hz) { return pr.getX() + pr.getWidth() * std::log (juce::jlimit (20.0f, 20000.0f, hz) / 20.0f) / std::log (1000.0f); };
            auto yOf = [&pr] (float db) { return juce::jlimit (pr.getY(), pr.getBottom(), pr.getCentreY() - db / 24.0f * pr.getHeight() * 0.5f); };
            g.setColour (col::outline.withAlpha (0.5f)); g.drawHorizontalLine ((int) pr.getCentreY(), pr.getX(), pr.getRight());
            // Same pre/post analyzer selection and pink-noise tilt as the full editor.
            const int analyzer=eq->pi(pAnalyzer);
            for(int which=0;which<2;++which){
                if(!(which==0?(analyzer==2||analyzer==3):(analyzer==1||analyzer==3))) continue;
                const auto* ring=eq->displayRingN(which); if(!ring) continue;
                constexpr int N=4096;
                std::array<float,N> samples{}; std::array<std::complex<float>,N> bins{};
                ring->readLatest(samples.data(),N);
                for(int i=0;i<N;++i) bins[i]={samples[i]*(.5f-.5f*std::cos(sg::kTwoPi*i/N)),0};
                sg::FFT::get(N).perform(bins.data(),false);
                juce::Path spectrum; spectrum.startNewSubPath(pr.getX(),pr.getBottom());
                for(int x=0;x<=int(pr.getWidth());++x){
                    const float hz=20.f*std::pow(1000.f,x/std::max(1.f,pr.getWidth()));
                    const int k=std::clamp(int(hz*N/std::max(8000.,proc.getSampleRate())),1,N/2-1);
                    const float db=juce::Decibels::gainToDecibels(std::abs(bins[k])*4.f/N,-120.f)+3.f*std::log2(hz/1000.f);
                    spectrum.lineTo(pr.getX()+x,pr.getBottom()-pr.getHeight()*juce::jlimit(0.f,1.f,(db+90.f)/90.f));
                }
                spectrum.lineTo(pr.getRight(),pr.getBottom()); spectrum.closeSubPath();
                g.setColour((which==0?cc:col::textDim).withAlpha(.15f)); g.fillPath(spectrum);
            }
            Coef st[kBands][8]; int ns[kBands] {}; bool on[kBands] {};
            const double sr = std::max(8000.0, proc.getSampleRate());
            for (int b = 0; b < kBands; ++b)
            {
                const int o = bandBase(b);
                on[b] = eq->p (o + pOn) > 0.5f;
                if (on[b]) ns[b] = design (eq->pi (o + pType), eq->p (o + pFreq), eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed), eq->p (o + pQ), sr, st[b], 1 + std::clamp(eq->pi(slopeParam(b)),0,7));
            }
            juce::Path curve;
            const int W = std::max (2, (int) pr.getWidth());
            for (int i = 0; i <= W; i += 2)
            {
                const float x = pr.getX() + (float) i;
                const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) W);
                double db = 0;
                for (int b = 0; b < kBands; ++b) if (on[b]) db += magDb (st[b], ns[b], hz, sr);
                if (i == 0) curve.startNewSubPath (x, yOf ((float) db)); else curve.lineTo (x, yOf ((float) db));
            }
            g.setColour (cc); g.strokePath (curve, juce::PathStrokeType (1.6f));
            g.setFont (uiFont (8.5f, true));
            for (int b = 0; b < kBands; ++b)
            {
                if (! on[b]) continue;
                const int o = bandBase(b), t = eq->pi (o + pType);
                const bool flat = t == LowCut || t == HighCut || t == Notch || t == BandPass;
                const juce::Point<float> c (xOf (eq->p (o + pFreq)), yOf (flat ? 0.0f : eq->p (o + pGain) + eq->dynGainDb[b].load (std::memory_order_relaxed)));
                g.setColour (cc.withAlpha (0.9f)); g.fillEllipse (juce::Rectangle<float> (11.0f, 11.0f).withCentre (c));
                g.setColour (col::bg); g.drawText (juce::String (b + 1), juce::Rectangle<float> (11.0f, 11.0f).withCentre (c), juce::Justification::centred);
            }
            if (eq->pi (pListen) > 0)
            {
                g.setColour (juce::Colours::white); g.setFont (uiFont (9.0f, true));
                g.drawText ("LISTEN " + juce::String (eq->pi (pListen)), pr.reduced (4.0f, 2.0f), juce::Justification::topRight);
            }
            animatedViews = true;
        }
    }
    else if (ed == "suppressor")
    {
        // v51 Spectral Suppressor face: live spectrum (fill) and the per-band cut (red, hanging from the top)
        if (auto* su = dynamic_cast<sg::SpectralSuppressorNode*> (n.node.get()))
        {
            const auto pr = r.reduced (3.0f, 3.0f);
            g.setColour (col::grid); g.fillRoundedRectangle (pr, 3.0f);
            const int D = sg::SpectralSuppressorNode::kDisp;
            juce::Path lvl, cut;
            lvl.startNewSubPath (pr.getX(), pr.getBottom());
            cut.startNewSubPath (pr.getX(), pr.getY());
            for (int x = 0; x <= (int) pr.getWidth(); ++x)
            {
                const int d = juce::jlimit (0, D - 1, (int) ((float) x / pr.getWidth() * (float) D));
                const float lv = su->dispLevel[(size_t) d].load (std::memory_order_relaxed);
                const float cdb = su->dispCut[(size_t) d].load (std::memory_order_relaxed);
                lvl.lineTo (pr.getX() + (float) x, pr.getBottom() - pr.getHeight() * juce::jlimit (0.0f, 1.0f, (lv + 90.0f) / 90.0f));
                cut.lineTo (pr.getX() + (float) x, pr.getY() + pr.getHeight() * juce::jlimit (0.0f, 1.0f, cdb / 24.0f));
            }
            lvl.lineTo (pr.getRight(), pr.getBottom()); lvl.closeSubPath();
            cut.lineTo (pr.getRight(), pr.getY()); cut.closeSubPath();
            g.setColour (cc.withAlpha (0.28f)); g.fillPath (lvl);
            g.setColour (juce::Colour (0xffff6b6b).withAlpha (0.75f)); g.fillPath (cut);
            g.setColour (col::text); g.setFont (monoFont (9.5f));
            g.drawText ("-" + juce::String (su->dispMaxCut.load(), 1) + " dB", pr.reduced (4.0f, 2.0f), juce::Justification::bottomRight);
            animatedViews = true;
        }
    }
    else if (ed == "steps")
    {
        const int steps = n.node->pi (0);
        const float w = r.getWidth() / 16.0f;
        for (int i = 0; i < 16; ++i)
        {
            const float v = n.node->p (5 + i);
            const bool on = n.node->p (21 + i) > 0.5f;
            auto bar = juce::Rectangle<float> (r.getX() + (float) i * w + 1.0f, r.getY(), w - 2.0f, r.getHeight());
            g.setColour (col::outline.withAlpha (i < steps ? 0.8f : 0.3f)); g.fillRect (bar);
            const float cy = bar.getCentreY(), h = v * bar.getHeight() * 0.5f;
            g.setColour ((on ? cc : col::textDim).withAlpha (i < steps ? 1.0f : 0.35f));
            g.fillRect (juce::Rectangle<float> (bar.getX(), std::min (cy, cy - h), bar.getWidth(), std::abs (h) + 1.0f));
        }
    }
    else if (ed == "partials")
    {
        if (auto* a = dynamic_cast<sg::AdditiveNode*> (n.node.get()))
        {
            const int N = 48;
            const float w = r.getWidth() / (float) N;
            const auto& amps = a->getAmps (a->nearestFrame (a->p (4)));
            g.setColour (col::accent.withAlpha (0.9f));
            for (int k = 1; k <= N; ++k)
            {
                const float h = juce::jlimit (0.0f, 1.0f, amps[(size_t) k]) * (r.getHeight() - 2.0f);
                g.fillRect (r.getX() + (float) (k - 1) * w, r.getBottom() - 1.0f - h, w * 0.75f, h);
            }
        }
    }
    else if (ed == "wavetable")
    {
        if (auto* wtn = dynamic_cast<sg::WavetableNode*> (n.node.get()))
        {
            const auto& banks = sg::builtinWaveBanks();
            const int t = wtn->pi (4);
            const float pos = wtn->p (5);
            std::vector<float> pts (128, 0.0f);
            if (t < (int) banks.size())
            {
                const auto& b = *banks[(size_t) t];
                const int f = juce::jlimit (0, b.numFrames() - 1, (int) std::lround (pos * (float) (b.numFrames() - 1)));
                for (int i = 0; i < 128; ++i) pts[(size_t) i] = b.frames[(size_t) f].read ((float) i / 128.0f, 0);
            }
            else if (! wtn->getUserFrames().empty())
            {
                const auto& fr = wtn->getUserFrames();
                const auto& w = fr[(size_t) juce::jlimit (0, (int) fr.size() - 1, (int) std::lround (pos * (float) (fr.size() - 1)))];
                for (int i = 0; i < 128; ++i) pts[(size_t) i] = w[(size_t) (i * (int) w.size() / 128)];
            }
            juce::Path p;
            for (int i = 0; i < 128; ++i)
            {
                const float x = r.getX() + r.getWidth() * (float) i / 127.0f, y = r.getCentreY() - pts[(size_t) i] * r.getHeight() * 0.42f;
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.5f));
        }
    }
    else if (ed == "curve")
    {
        if (auto* h = dynamic_cast<sg::CurveHost*> (n.node.get()))
        {
            const auto cv = h->getCurve (0);
            juce::Path p;
            for (int i = 0; i <= 64; ++i)
            {
                const float x = (float) i / 64.0f;
                const auto pt = juce::Point<float> (r.getX() + x * r.getWidth(), r.getBottom() - 3.0f - cv.eval (x) * (r.getHeight() - 6.0f));
                if (i == 0) p.startNewSubPath (pt); else p.lineTo (pt);
            }
            if (h->loopStartParam (0) >= 0 && n.node->pi (4) > 0)
            {
                const float a = n.node->p (h->loopStartParam (0)), b = n.node->p (h->loopEndParam (0));
                g.setColour (col::accent2.withAlpha (0.12f)); g.fillRect (r.getX() + a * r.getWidth(), r.getY(), (b - a) * r.getWidth(), r.getHeight());
            }
            const bool custom = n.type != "lfo" || n.node->pi (0) == 8;
            g.setColour (cc.withAlpha (custom ? 1.0f : 0.35f)); g.strokePath (p, juce::PathStrokeType (1.5f));
            const float ph = h->playhead (0);
            if (ph >= 0.0f && custom) { const float x = r.getX() + ph * r.getWidth(); g.setColour (col::text); g.fillEllipse (x - 2.5f, r.getBottom() - 3.0f - cv.eval (ph) * (r.getHeight() - 6.0f) - 2.5f, 5.0f, 5.0f); }
            if (! custom) { g.setColour (col::textDim); g.setFont (uiFont (10.0f)); g.drawText ("double-click to draw a shape", r, juce::Justification::centred); }
        }
    }
    else if (ed == "specfilter")
    {
        if (auto* sf = dynamic_cast<sg::SpectralFilterNode*> (n.node.get()))
        {
            juce::Path p;
            for (int i = 0; i <= 80; ++i)
            {
                const float hz = 20.0f * std::pow (1000.0f, (float) i / 80.0f);
                const float db = juce::jlimit (-48.0f, 24.0f, sg::gainToDb (sf->responseGain (hz, 60.0f)));
                const float x = r.getX() + r.getWidth() * (float) i / 80.0f, y = r.getY() + (24.0f - db) / 72.0f * r.getHeight();
                if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
            }
            g.setColour (col::outline); g.drawHorizontalLine ((int) (r.getY() + r.getHeight() / 3.0f), r.getX(), r.getRight());
            g.setColour (cc); g.strokePath (p, juce::PathStrokeType (1.5f));
        }
    }
    else if (ed == "modal")
    {
        const int nm = n.node->pi (4);
        g.setColour (cc.withAlpha (0.8f));
        for (int k = 0; k < std::min (nm, 32); ++k)
        {
            const float x = r.getX() + 3.0f + (r.getWidth() - 6.0f) * (float) k / 32.0f;
            const float h = (r.getHeight() - 6.0f) * std::pow (0.88f, (float) k) * (0.3f + 0.7f * std::abs (std::sin (sg::kPi * (k + 1) * (0.07f + n.node->p (9) * 0.86f))));
            g.fillRect (x, r.getBottom() - 3.0f - h, std::max (1.5f, (r.getWidth() - 6.0f) / 40.0f), h);
        }
        g.setColour (col::textDim); g.setFont (uiFont (10.0f));
        g.drawText (formatParam (n.node->spec.params[3], n.node->p (3)).toUpperCase(), r.reduced (4.0f), juce::Justification::topRight);
    }
    else if (ed == "sampler")
    {
        if (auto* sm = dynamic_cast<sg::SamplerNode*> (n.node.get()))
        {
            const auto* sd = sm->uiSample();
            if (sd != nullptr && sd->length() > 0)
            {
                const int cols = (int) r.getWidth(), len = sd->length();
                for (int x = 0; x < cols; ++x)
                {
                    const int a = (int) ((int64_t) x * len / cols), b = std::max (a + 1, (int) ((int64_t) (x + 1) * len / cols));
                    float mn = 0, mx = 0;
                    for (int i = a; i < b; i += std::max (1, (b - a) / 24)) { mn = std::min (mn, sd->ch[0][(size_t) i]); mx = std::max (mx, sd->ch[0][(size_t) i]); }
                    g.setColour (juce::Colour::fromHSV (0.55f + 0.28f * std::sin ((float) x / (float) juce::jmax (1, cols) * juce::MathConstants<float>::twoPi), 0.72f, 0.96f, 0.95f));
                    g.drawVerticalLine ((int) r.getX() + x, r.getCentreY() - mx * r.getHeight() * 0.48f, r.getCentreY() - mn * r.getHeight() * 0.48f + 1.0f);
                }
                if (sm->pi (sg::SamplerNode::pLoop) > 0)
                {
                    const float a = sm->p (sg::SamplerNode::pLoopStart), b = sm->p (sg::SamplerNode::pLoopEnd);
                    g.setColour (col::accent2.withAlpha (0.18f)); g.fillRect (r.getX() + a * r.getWidth(), r.getY(), (b - a) * r.getWidth(), r.getHeight());
                }
                // slices
                if (const auto* tb = sm->uiSlices(); tb != nullptr && tb->count > 0 && tb->sampleId == sd->id)
                {
                    g.setColour (juce::Colour (0xffff9f43).withAlpha (0.85f));
                    for (int k = 0; k < tb->count; ++k)
                        g.drawVerticalLine ((int) (r.getX() + (float) (tb->starts[(size_t) k] / std::max (1, len - 1)) * r.getWidth()), r.getY() + r.getHeight() * 0.55f, r.getBottom());
                }
                // one playhead per sounding voice
                const float hv = sm->uiPlayhead();
                if (hv >= 0.0f)
                {
                    g.setColour (juce::Colour (0xff8fd9ff));
                    g.drawVerticalLine ((int) (r.getX() + hv * r.getWidth()), r.getY(), r.getBottom());
                }
                const int eng = sm->pi (sg::SamplerNode::pEngine), slc = sm->pi (sg::SamplerNode::pSliceMode), chr = sm->pi (sg::SamplerNode::pCharacter);
                juce::String tag = eng == 1 ? "FRAGMENTS" : eng == 2 ? "CYCLES" : sm->pi (sg::SamplerNode::pWarp) == 2 && slc == 0 ? "GRANULAR" : sm->pi (sg::SamplerNode::pWarp) == 1 && slc == 0 ? "STRETCH" : "";
                if (slc != 0) tag << (tag.isEmpty() ? "" : " ") << "SLICED";
                if (chr != 0 && eng == 0) tag << (tag.isEmpty() ? "" : " ") << (chr == 1 ? "SP12" : chr == 2 ? "8-BIT" : "TAPE");
                if (tag.isNotEmpty()) { g.setColour (col::textDim); g.setFont (uiFont (9.0f, true)); g.drawText (tag, r.reduced (3.0f, 1.0f), juce::Justification::topRight); }
            }
            else { g.setColour (col::textDim); g.setFont (uiFont (10.5f)); g.drawText ("drop audio here / double-click", r, juce::Justification::centred); }
        }
    }
    else if (ed == "convolver")
    {
        if (auto* cvn = dynamic_cast<sgdsp::ConvolverNode*> (n.node.get()))
        {
            const auto env = cvn->irPreview ((int) r.getWidth());
            g.setColour (cc.withAlpha (0.75f));
            for (int x = 0; x < (int) env.size(); ++x)
                g.drawVerticalLine ((int) r.getX() + x, r.getBottom() - env[(size_t) x] * (r.getHeight() - 12.0f), r.getBottom());
            g.setColour (col::text); g.setFont (uiFont (9.5f, true));
            g.drawText (cvn->irName() + "  " + juce::String (cvn->irSeconds(), 2) + " s", r.reduced (3.0f, 1.0f), juce::Justification::topLeft, true);
        }
    }
    else if (ed == "resynth")
    {
        if (auto* rs = dynamic_cast<sg::ResynthNode*> (n.node.get()))
            if (const auto* d = rs->uiData())
            {
                const int cols = std::min ((int) r.getWidth(), d->numFrames), rows = 24;
                const float cw = r.getWidth() / (float) cols, rh = r.getHeight() / (float) rows;
                for (int x = 0; x < cols; ++x)
                {
                    const int f = x * d->numFrames / cols;
                    for (int y = 0; y < rows; ++y)
                    {
                        const float v = d->spec[(size_t) f * sg::ResynthData::S + (size_t) (y * sg::ResynthData::S / rows)];
                        if (v < 0.15f) continue;
                        g.setColour (juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, v, 1.0f));
                        g.fillRect (r.getX() + (float) x * cw, r.getBottom() - (float) (y + 1) * rh, cw + 0.5f, rh + 0.5f);
                    }
                }
                const float ph = rs->uiPlayhead();
                if (ph >= 0.0f) { g.setColour (col::select); g.drawVerticalLine ((int) (r.getX() + ph * r.getWidth()), r.getY(), r.getBottom()); }
            }
    }
    else if (ed == "resynthx")
    {
        // v16.9 Resynth X: the sound's spectrogram (or the image), playhead, and what the analysis / the net are doing
        if (auto* rxn = dynamic_cast<sg::ResynthXNode*> (n.node.get()))
        {
            auto m = rxn->modelA();
            if (m && m->frames > 0)
            {
                const int cols = std::min ((int) r.getWidth(), m->frames), rows = 20;
                const float cw = r.getWidth() / (float) cols, rh = (r.getHeight() - 12.0f) / (float) rows;
                for (int x = 0; x < cols; ++x)
                {
                    const int f = x * m->frames / cols;
                    for (int y = 0; y < rows; ++y)
                    {
                        const float v = m->spec[(size_t) f * sg::rx::S + (size_t) (y * sg::rx::S / rows)];
                        if (v < 0.15f) continue;
                        g.setColour (m->fromImage ? juce::Colour::fromHSV (0.12f, 0.15f, v, 1.0f) : juce::Colour::fromHSV (0.72f - 0.62f * v, 0.85f, v, 1.0f));
                        g.fillRect (r.getX() + (float) x * cw, r.getBottom() - 12.0f - (float) (y + 1) * rh, cw + 0.5f, rh + 0.5f);
                    }
                }
                const float ph = rxn->uiPlayhead();
                if (ph >= 0.0f && proc.engine.stats.activeVoices.load (std::memory_order_relaxed) > 0)
                { g.setColour (col::select); g.drawVerticalLine ((int) (r.getX() + ph / (float) std::max (1, m->frames - 1) * r.getWidth()), r.getY(), r.getBottom() - 12.0f); }
            }
            const int st = rxn->stage();
            auto net = rxn->net();
            g.setFont (uiFont (9.5f, true));
            g.setColour (st != 0 ? col::warn : col::textDim);
            const juce::String status = st == 1 ? juce::String ("analysing...")
                                      : st == 2 ? "net learning " + juce::String ((int) std::lround (rxn->progress() * 100.0f)) + "%"
                                      : m == nullptr ? juce::String ("drop a sound or an image")
                                      : juce::String (m->name) + (net && net->trained ? "  |  net ready" : "");
            g.drawText (status, r.withTop (r.getBottom() - 12.0f).reduced (3.0f, 0.0f), juce::Justification::centredLeft, true);
            if (st != 0) animatedViews = true;
        }
    }
    else if (ed == "sample")
    {
        if (auto* gr = dynamic_cast<sg::GranularNode*> (n.node.get()))
        {
            const auto* sd = gr->uiSample();
            if (gr->pi (0) == 1 && sd != nullptr && sd->length() > 0)
            {
                const int cols = (int) r.getWidth();
                const int len = sd->length();
                g.setColour (cc.withAlpha (0.8f));
                for (int x = 0; x < cols; ++x)
                {
                    const int a = (int) ((int64_t) x * len / cols), b = std::max (a + 1, (int) ((int64_t) (x + 1) * len / cols));
                    float mn = 0, mx = 0;
                    for (int i = a; i < b; i += std::max (1, (b - a) / 32)) { mn = std::min (mn, sd->ch[0][(size_t) i]); mx = std::max (mx, sd->ch[0][(size_t) i]); }
                    g.drawVerticalLine ((int) r.getX() + x, r.getCentreY() - mx * r.getHeight() * 0.48f, r.getCentreY() - mn * r.getHeight() * 0.48f + 1.0f);
                }
                const float ph = gr->uiPlayhead();
                g.setColour (col::text); g.drawVerticalLine ((int) (r.getX() + ph * r.getWidth()), r.getY(), r.getBottom());
            }
            else
            {
                g.setColour (col::textDim); g.setFont (uiFont (11.0f));
                g.drawText (gr->pi (0) == 1 ? "double-click to load a sample" : "LIVE INPUT BUFFER", r, juce::Justification::centred);
                const float pos = gr->p (1);
                g.setColour (cc); g.drawVerticalLine ((int) (r.getRight() - pos * r.getWidth()), r.getY(), r.getBottom());
            }
        }
    }
}
}

#endif
