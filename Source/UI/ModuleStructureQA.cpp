// Implementation owned by GridCanvas.cpp, including legacy generated projects.
#if defined(SG_COMPILE_MODULESTRUCTUREQA)
#include "PanelBoundsPolicy.h"
#include "UIGapPolicy.h"
#include "ModuleStructureQA.h"
#include <type_traits>
#if !SG_EMBEDDED_PATCH
#include "ModuleLayoutAudit.h"
#include "ModuleControlPolicy.h"
#include "../Core/SGQA2.h"
#include "GridCanvas.h"
#include "ModuleEditors.h"
#include "ModernEditor.h"
#include "OscEditor.h"
#include "MsegEditor.h"
#include "PartialEditor.h"
#include "ChronoflowEditor.h"
#include "SequencerEditor.h"
#include "WavetableEditor.h"
#include "ResonatorEditor.h"
#include "ResynthEditor.h"
#include "ResynthXEditor.h"
#include "Matrix10Editor.h"

namespace sgui::structureqa
{
namespace
{
juce::String controlName(juce::Component& c)
{
    if (auto* b = dynamic_cast<juce::Button*>(&c)) return b->getButtonText();
    if (auto* b = dynamic_cast<juce::ComboBox*>(&c)) return b->getTooltip().isNotEmpty() ? b->getTooltip() : b->getText();
    if (auto* b = dynamic_cast<juce::Slider*>(&c)) return b->getTooltip();
    return c.getName();
}
bool inputControl(juce::Component& c)
{
    return dynamic_cast<juce::Button*>(&c) || dynamic_cast<juce::ComboBox*>(&c)
        || dynamic_cast<juce::Slider*>(&c) || dynamic_cast<juce::TextEditor*>(&c);
}
// Paint only a detached QA editor. No desktop screenshots or user patch.
void inspectPixels(juce::Component& editor,juce::XmlElement& test,const juce::String& source,juce::Rectangle<int> plot)
{
    constexpr int tile=4, w=uigap::cols*tile, h=uigap::rows*tile;
    juce::Image image(juce::Image::ARGB,w,h,true);
    {
        juce::Graphics graphics(image);
        graphics.addTransform(juce::AffineTransform::scale(float(w)/editor.getWidth(),float(h)/editor.getHeight()));
        editor.paintEntireComponent(graphics,true);
    }
    uigap::Mask quiet{};
    for(int y=0;y<uigap::rows;++y) for(int x=0;x<uigap::cols;++x){
        const auto ref=image.getPixelAt(x*tile,y*tile);
        int delta=0;
        for(int j=0;j<tile;++j) for(int i=0;i<tile;++i){
            auto c=image.getPixelAt(x*tile+i,y*tile+j);
            delta=std::max({delta,std::abs(int(c.getRed())-int(ref.getRed())),
                std::abs(int(c.getGreen())-int(ref.getGreen())),std::abs(int(c.getBlue())-int(ref.getBlue())),
                std::abs(int(c.getAlpha())-int(ref.getAlpha()))});
        }
        quiet[y][x]=delta<=5;
    }
    const auto raw=uigap::largest(quiet);
    test.setAttribute("rawQuietAreaPercent",raw.area()*100/(uigap::rows*uigap::cols));
    plot=plot.getIntersection(editor.getLocalBounds());
    test.setAttribute("plotMaskApplied",!plot.isEmpty());
    const auto r=uigap::outsidePlot(quiet,editor.getWidth(),editor.getHeight(),
                                  plot.getX(),plot.getY(),plot.getRight(),plot.getBottom());
    if(!plot.isEmpty()){
        // Independent guard for an entirely unpainted or flat graph.
        const auto preview=plot.toFloat().transformedBy(juce::AffineTransform::scale(
            float(w)/editor.getWidth(),float(h)/editor.getHeight())).getSmallestIntegerContainer()
            .getIntersection(image.getBounds()).reduced(2);
        if(preview.getWidth()>=16 && preview.getHeight()>=10){
            const auto first=image.getPixelAt(preview.getX(),preview.getY());
            bool flat=true;
            for(int y=preview.getY();y<preview.getBottom() && flat;++y)
                for(int x=preview.getX();x<preview.getRight();++x)
                    if(image.getPixelAt(x,y)!=first){flat=false;break;}
            if(flat) layoutaudit::finding(test,"WARN","FLAT_PLOT",source,"Graph",
                "Check for missing visual content","Single colour across preview interior",
                "Check with active input before changing the display.",plot);
        }
    }
    const int pct=r.area()*100/(uigap::rows*uigap::cols);
    test.setAttribute("quietAreaPercent",pct);
    if(uigap::large(r)){
        const juce::Rectangle<int> gap(r.x*editor.getWidth()/uigap::cols,r.y*editor.getHeight()/uigap::rows,
                                      r.w*editor.getWidth()/uigap::cols,r.h*editor.getHeight()/uigap::rows);
        layoutaudit::finding(test,"WARN","LARGE_QUIET_AREA",source,"Fullscreen pixels",
            "Review low-detail regions covering 18% or more",juce::String(pct)+"% at "+layoutaudit::rect(gap),
            "Check empty graphs and intentional workspaces before reflow.",gap);
    }
}
// Inspect the actual JUCE children laid out by the native editor. Do not flag
// viewport clipping as unreachable: scrolling is intentional. ParamPanel has
// a more precise audit that checks its scrollable content and painted labels.
void inspect(juce::Component& root, juce::XmlElement& test, const juce::String& source)
{
    if (auto* panel = dynamic_cast<ParamPanel*>(&root)) {
        // A Viewport owns an intermediate content holder. Only its direct
        // viewed component may exceed the clip on scrollable axes.
        auto* view = panel->findParentComponentOfClass<juce::Viewport>();
        if (view && view->getViewedComponent() == panel)
        {
            const auto clip = view->getViewArea();
            if (auto* parent = view->getParentComponent())
                layoutaudit::checkBounds(test,source,"Parameter viewport",view->getBounds(),parent->getLocalBounds());
            if (!sgui::panelbounds::reachable(panel->getWidth(),panel->getHeight(),
                    clip.getWidth(),clip.getHeight(),view->getHorizontalScrollBar().isVisible(),
                    view->getVerticalScrollBar().isVisible()))
                layoutaudit::finding(test,"FAIL","BOUNDS",source,"Parameter panel",
                    "Non-empty and reachable in " + layoutaudit::rect(clip),
                    layoutaudit::rect(panel->getBounds()),"Check viewport dimensions and scrolling.",panel->getBounds());
        }
        else if (auto* parent=panel->getParentComponent())
            layoutaudit::checkBounds(test,source,"Parameter panel",panel->getBounds(),parent->getLocalBounds());
        panel->resized(); panel->auditLayout(test); return;
    }
    if (auto* view=dynamic_cast<juce::Viewport*>(&root))
    { if (auto* content=view->getViewedComponent()) inspect(*content,test,source); return; }
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> controls;
    for (int i = 0; i < root.getNumChildComponents(); ++i)
    {
        auto* c = root.getChildComponent(i);
        if (!c || !c->isVisible()) continue;
        auto name = controlName(*c);
        if (inputControl(*c))
        {
            if (name.isEmpty()) name = "Control " + juce::String(i);
            const auto r = c->getBounds();
            layoutaudit::checkBounds(test, source, name, r, root.getLocalBounds());
            if (c->isEnabled() && !r.isEmpty()) {
                bool reachable=false;
                for(int x:{1,2,3}) for(int y:{1,2,3}){
                    auto* target=root.getComponentAt(r.getX()+x*r.getWidth()/4,r.getY()+y*r.getHeight()/4);
                    if(target && (target==c || c->isParentOf(target))) reachable=true;
                }
                if(!reachable) layoutaudit::finding(test,"WARN","POINTER_BLOCKED",source,name,
                    "Pointer can reach a control or its child","No target at nine sample points",
                    "Check overlay stacking and custom hit regions.",r);
            }
            controls.emplace_back(name, r);
        }
        else
            inspect(*c, test, source);
    }
    for (size_t i = 0; i < controls.size(); ++i)
        for (size_t j = i+1; j < controls.size(); ++j)
            if (auto overlap = controls[i].second.getIntersection(controls[j].second); overlap.getWidth() > 2 && overlap.getHeight() > 2)
                layoutaudit::finding(test, "FAIL", "CONTROL_OVERLAP", source, controls[i].first + " / " + controls[j].first,
                                     "Non-overlapping interactive siblings", layoutaudit::rect(overlap),
                                     "Reflow the toolbar or parameter row, preserving both controls.", overlap);
}
void refreshPanels(juce::Component& root)
{
    if (auto* panel = dynamic_cast<ParamPanel*>(&root)) { panel->refreshConnectionLayout(); return; }
    for (int i=0; i<root.getNumChildComponents(); ++i)
        if (auto* c = root.getChildComponent(i); c && c->isVisible()) refreshPanels(*c);
}
void probeBindings(juce::Component& root, juce::XmlElement& test)
{
    if (auto* panel=dynamic_cast<ParamPanel*>(&root)) { panel->auditBindings(test); return; }
    if (auto* view=dynamic_cast<juce::Viewport*>(&root)) {
        if (auto* content=view->getViewedComponent()) probeBindings(*content,test);
        return;
    }
    for (int i=0;i<root.getNumChildComponents();++i)
        if (auto* c=root.getChildComponent(i);c&&c->isVisible()) probeBindings(*c,test);
}
template <typename Editor>
std::unique_ptr<juce::Component> open(SpectraGridProcessor& p, int id)
{
    auto e = std::make_unique<Editor>(p);
    if constexpr (requires(Editor& x) { x.modulePresetsButton; })
        if (e->modulePresetsButton.getParentComponent() == nullptr) e->addAndMakeVisible(e->modulePresetsButton);
    e->setBounds(0,0,1280,800);
    if constexpr (std::is_same_v<Editor, PartialEditor>) e->setNode(id);
    else if (!e->open(id)) return {};
    e->setVisible(true);
    return e;
}
std::unique_ptr<juce::Component> nativeEditor(SpectraGridProcessor& p, const sg::PatchNode& n, juce::String& source)
{
    const auto& spec = n.node->spec;
    const auto& ed = spec.editor;
#define OG_QA_EDITOR(condition, type) if (condition) { source = "Source/UI/" #type ".cpp"; return open<type>(p, n.id); }
    OG_QA_EDITOR(ed == "partials", PartialEditor)
    if (ed == "chronoflow") { source = "Source/UI/ChronoflowEditor.h"; return open<ChronoflowEditor>(p,n.id); }
    OG_QA_EDITOR(ed == "sequencer", SequencerEditor)
    OG_QA_EDITOR(ed == "wavetable", WavetableEditor)
    OG_QA_EDITOR(ed == "resonator", ResonatorEditor)
    OG_QA_EDITOR(ed == "resynth", ResynthEditor)
    OG_QA_EDITOR(ed == "resynthx", ResynthXEditor)
    if (ed == "matrix10") { source = "Source/UI/Matrix10Editor.inc"; return open<Matrix10Editor>(p,n.id); }
    OG_QA_EDITOR(MsegEditor::handles(spec), MsegEditor)
    OG_QA_EDITOR(ModernEditor::handles(spec), ModernEditor)
    OG_QA_EDITOR(OscEditor::handles(spec), OscEditor)
#undef OG_QA_EDITOR
    // These routes open an external window, file chooser, or code workspace.
    if (ed == "convolver" || ed == "script" || ed == "cppcode" || ed == "plugin") return {};
    source = "Source/UI/ModuleEditors.cpp";
    return open<ModuleEditorOverlay>(p, n.id);
}
void finishCase(juce::XmlElement& test)
{
    test.setAttribute("result", layoutaudit::hasFailure(test) ? "FAIL" : layoutaudit::hasWarning(test) ? "WARN" : "PASS");
}
juce::XmlElement& newCase(Result& result, const char* view, const juce::String& cable, int w, int h, float scale)
{
    auto* test = result.details.createNewChildElement("case");
    test->setAttribute("view", view); test->setAttribute("connection", cable);
    test->setAttribute("width", w); test->setAttribute("height", h);
    test->setAttribute("textScale", (double)scale);
    return *test;
}
}
void run(SpectraGridProcessor& proc, const std::string& moduleId, Result& result)
{
    result.details.setAttribute("module", juce::String(moduleId));
    const auto* type = sg::Registry::get().find(moduleId);
    if (!type || type->spec.cat == sg::Category::Plugin || moduleId == "cpp_code" || moduleId == "script")
    {
        result.summary = "Requires dedicated external/code fixture";
        result.details.setAttribute("coverage", "SKIP: external/code fixture");
        return;
    }
    // The helper has no audio device. Reuse its processor, not the live patch.
    // Destroy all editor controls before clearing their fixture nodes.
    proc.patch.clear();
    struct ClearPatch { sg::Patch& patch; ~ClearPatch() { patch.clear(); } } cleanup{proc.patch};
    auto* node = proc.patch.add(moduleId, 0, 0);
    if (!node || !node->node)
    {
        result.status = "FAIL"; result.summary = "Module factory failed";
        auto& test = newCase(result, "fixture", "none", 0, 0, 1.f);
        layoutaudit::finding(test, "FAIL", "FACTORY", "Source/Core", "Module", "Fixture node created", "Null",
                             "Check registry and module factory.");
        finishCase(test); return;
    }
    const int fmPort = modulecontrols::externalFmPort(node->node->spec);
    int testPort = fmPort;
    const auto& spec = node->node->spec;
    if (testPort < 0)
        for (int i=0; i<(int)spec.ins.size(); ++i)
        {
            const auto& p = spec.ins[(size_t)i];
            if (p.autoMod || (spec.cat == sg::Category::Envelope && p.param >= 0)) { testPort=i; break; }
        }
    int srcId = -1, srcPort = -1;
    if (testPort >= 0)
    {
        const auto signal = spec.ins[(size_t)testPort].type;
        for (const auto& candidate : {std::string("saw"),std::string("lfo"),std::string("note_in")})
        {
            const auto* t = sg::Registry::get().find(candidate);
            if (!t) continue;
            for (int i=0; i<(int)t->spec.outs.size(); ++i)
                if (t->spec.outs[(size_t)i].type == signal)
                {
                    if (auto* src = proc.patch.add(candidate,-400,0); src && src->node) { srcId=src->id; srcPort=i; }
                    break;
                }
            if (srcId >= 0) break;
        }
    }
    const int nodeId = node->id;
    GridCanvas grid(proc);
    SGLookAndFeel lnf;
    juce::String editorSource;
    std::unique_ptr<juce::Component> editor;
    bool fullscreenAvailable = false;
    int cases = 0, skips = 0, fails = 0, warnings = 0, findings = 0;
    for (int state=0; state<(testPort >= 0 ? 3 : 1); ++state)
    {
        const auto cable = state == 0 ? juce::String("No cables") :
            juce::String(spec.ins[(size_t)testPort].name) + (state==1 ? " connected" : " disconnected again");
        if (state == 1 && (srcId < 0 || !proc.patch.connect(srcId, srcPort, nodeId, testPort)))
        {
            auto& test = newCase(result, "fixture", cable, 0, 0, 1.f);
            test.setAttribute("result", "SKIP"); test.setAttribute("reason", "Could not create a matching signal source cable");
            ++skips; break;
        }
        if (state == 2) proc.patch.disconnectInput(nodeId, testPort);
        if (state == 0)
        {
            const ScopedTextScale scale(1.f);
            editor = nativeEditor(proc, *node, editorSource);
            fullscreenAvailable = editor != nullptr;
            if (editor) editor->setLookAndFeel(&lnf);
        }
        else if (editor) refreshPanels(*editor);
        if (editor)
        {
            const ScopedTextScale scale(1.f);
            editor->resized();
            auto& bindings=newCase(result,"Parameter interaction",cable,editor->getWidth(),editor->getHeight(),1.f);
            probeBindings(*editor,bindings);
            if(auto* overlay=dynamic_cast<ModuleEditorOverlay*>(editor.get())) overlay->auditStepBindings(bindings);
            int writes=0;
            for(auto* item:bindings.getChildIterator())
                if(item->hasTagName("bindingCoverage")) writes+=item->getIntAttribute("checked");
            bindings.setAttribute("verifiedWrites",writes);
            // A custom editor with no ParamPanel needs its own interaction fixture.
            if (!writes && !bindings.getIntAttribute("stepSelectorsTested") && !layoutaudit::hasFailure(bindings)) {
                bindings.setAttribute("result","SKIP");
                bindings.setAttribute("reason","No mutable parameter verified; dedicated interaction fixture required");
                ++skips;
            } else finishCase(bindings);
        }
        for (float scale : {1.f, 1.5f, 2.f})
        {
            const ScopedTextScale scoped(scale);
            for (bool expanded : {false,true})
            {
                node->expanded = expanded;
                node->userW = 0; node->userH = 0;
                auto& test = newCase(result, expanded ? "Grid expanded" : "Grid compact", cable, 0, 0, scale);
                grid.auditLayout(*node, test); finishCase(test);
                node->userW = 320; node->userH = 0;
                auto& resized = newCase(result, expanded ? "Grid resized expanded" : "Grid resized compact", cable, 320, 0, scale);
                grid.auditLayout(*node, resized); finishCase(resized);
                node->userW = 0;
            }
            if (!editor) continue;
            for (const auto size : {juce::Point<int>(900,600), juce::Point<int>(1280,800), juce::Point<int>(1920,1080)})
            {
                if (editor->getWidth() == size.x && editor->getHeight() == size.y)
                    editor->resized(); // scale may have changed without a resize
                else editor->setBounds(0,0,size.x,size.y);
                auto& test = newCase(result, "Native fullscreen", cable, size.x, size.y, scale);
                test.setAttribute("editorSource", editorSource);
                inspect(*editor, test, editorSource);
                juce::Rectangle<int> plot;
                if(auto* overlay=dynamic_cast<ModuleEditorOverlay*>(editor.get())) overlay->auditLayout(test,&plot);
                if(state==0 && ((size.x==900 && scale==1.f) || (size.x==1280 && scale==1.5f)
                    || (size.x==1920 && scale==2.f))) inspectPixels(*editor,test,editorSource,plot);
                finishCase(test);
            }
        }
        node->expanded = false;
        if (state==0 && testPort>=0) {
            const ScopedTextScale scale(2.f);
            node->shownIns.push_back(testPort);
            auto& pinned=newCase(result,"Grid pinned input","Pinned",0,0,2.f);
            grid.auditLayout(*node,pinned); finishCase(pinned);
            node->shownIns.pop_back();
        }
    }
    if (editor) { editor->setLookAndFeel(nullptr); editor.reset(); }
    if (!fullscreenAvailable)
    {
        auto& test = newCase(result, "Native fullscreen", "No cables", 0, 0, 1.f);
        test.setAttribute("result", "SKIP"); test.setAttribute("reason", "No native fullscreen editor opened (or dedicated fixture required)");
        ++skips;
    }
    for (auto* test : result.details.getChildIterator())
    {
        if (!test->hasTagName("case")) continue;
        const auto status = test->getStringAttribute("result");
        if (status == "SKIP") continue;
        ++cases;
        if (status == "FAIL") ++fails; else if (status == "WARN") ++warnings;
        for (auto* f : test->getChildIterator()) if (f->hasTagName("finding")) ++findings;
    }
    result.status = sg::qa2::layout(cases,fails,warnings,skips);
    result.summary = juce::String(cases) + " measured layouts; " + juce::String(fails) + " failed, "
                   + juce::String(warnings) + " warned, " + juce::String(skips) + " skipped; "
                   + juce::String(findings) + " findings";
    result.details.setAttribute("cases", cases);
    result.details.setAttribute("failedCases", fails);
    result.details.setAttribute("warningCases", warnings);
    result.details.setAttribute("skippedCases", skips);
}
}
#else
namespace sgui::structureqa
{
void run(SpectraGridProcessor&, const std::string&, Result& result) { result.summary = "QA unavailable in exported product"; }
}
#endif

#endif
