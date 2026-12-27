// =============================================================================
//  Spectra Grid - searchable module browser (drag onto the grid)
// =============================================================================
#pragma once
#include "Theme.h"
#include "ModuleIcons.h"
#include "../Core/SGSearch.h"
#include "../Core/SGCompat.h"
#include "../Plugin/HostedPlugin.h"
#include "CodeLibrary.h"
#include "UserPresetTrash.h"
#include <set>

namespace sgui
{
class ModuleBrowser : public juce::Component, private juce::ListBoxModel, private juce::TextEditor::Listener, private juce::Timer
{
public:
    ModuleBrowser()
    {
        addAndMakeVisible (search);
        addChildComponent (fitsBtn);                       // removed from the UI (filter stays off); the search box uses the full width
        fitsBtn.setTooltip ("Show only modules that can take a cable from the selected module's outputs");
        fitsBtn.onClick = [this] { rebuild(); };
        search.setTextToShowWhenEmpty ("Search " + juce::String ((int) std::count_if (sg::Registry::get().all().begin(), sg::Registry::get().all().end(), [] (const auto& t) { return ! t->spec.hidden; })) + " modules...", col::textDim);
        search.addListener (this);
        search.setFont (uiFont (14.0f));
        list.onDescriptionWheel = [this] (float delta) { scaleText (delta); };
        search.addMouseListener (&wheelForwarder, false);
        addAndMakeVisible (list);
        list.setModel (this);
        list.onKey = [this] (const juce::KeyPress& k) { return browserKey (k); };
        list.setMultipleSelectionEnabled (true);
        list.enableMarquee = true;
        list.selectable = [this] (int i) { return isSelectableRow (i); };
        list.setRowHeight (22);
        list.setColour (juce::ListBox::backgroundColourId, col::panel);
        rebuild();
        startTimerHz (4);
    }
    ~ModuleBrowser() override { stopTimer(); }

    std::function<void (const std::string&)> onAdd;
    // v37: output types of the selected module (empty = nothing selected); used by the "Fits selected" filter
    std::function<std::vector<sg::SigType>()> selectionOutputs;
    juce::ToggleButton fitsBtn { "Fits selected" };
    void selectionChanged() { if (fitsBtn.getToggleState()) rebuild(); }
    bool fitsSelection (const sg::NodeSpec& sp) const
    {
        if (! fitsBtn.getToggleState() || ! selectionOutputs) return true;
        const auto outs = selectionOutputs();
        if (outs.empty()) return true;
        float best = 0.0f; for (auto t : outs) best = std::max (best, sg::compat::moduleFit (sp, t, true));
        return best >= sg::compat::kCompatible;
    }
    // v36: recently used modules (kept between sessions)
    static std::vector<std::string>& recentModules()
    {
        static std::vector<std::string> r = []
        {
            std::vector<std::string> v;
            const auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid/recent_modules.txt");
            juce::StringArray lines; lines.addLines (f.loadFileAsString());
            for (auto& l : lines) if (l.trim().isNotEmpty() && v.size() < 8) v.push_back (l.trim().toStdString());
            return v;
        }();
        return r;
    }
    static void noteRecent (const std::string& id)
    {
        auto& r = recentModules();
        r.erase (std::remove (r.begin(), r.end(), id), r.end());
        r.insert (r.begin(), id);
        if (r.size() > 8) r.resize (8);
        const auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid/recent_modules.txt");
        f.getParentDirectory().createDirectory();
        juce::String txt; for (auto& x : r) txt << juce::String (x) << "\n";
        f.replaceWithText (txt);
    }
    std::function<void (const juce::PluginDescription&)> onAddPlugin;   // hosted plugins appear as modules
    std::function<void()> onAddPluginFile;
    std::function<void (const juce::File&)> onAddMacroFile;          // saved Macros (My Macros)
    std::function<void (const juce::File&)> onAddCodeFile;           // saved scripts / C++ (My Code)
    static juce::File macroFolder() { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("Macros"); }
    void focusSearch() { search.grabKeyboardFocus(); search.selectAll(); }
    void setSearch (const juce::String& t) { search.setText (t, true); rebuild(); }
    int numPluginRows() const { int n = 0; for (auto& r : rows) n += r.plugin >= 0; return n; }
    bool listsGenericPluginModule() const { for (auto& r : rows) if (r.type && r.type->spec.id == "vst_plugin") return true; return false; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (col::panel);
        auto r = getLocalBounds().removeFromBottom (helpH()).reduced (8, 6);
        g.setColour (col::outline); g.drawHorizontalLine (getHeight() - helpH(), 0.0f, (float) getWidth());
        const int row = list.getSelectedRow();
        if (row >= 0 && row < (int) rows.size() && rows[(size_t) row].plugin >= 0)
        {
            const auto& d = plugins.getReference (rows[(size_t) row].plugin);
            g.setColour (categoryColour (sg::Category::Plugin)); g.setFont (uiFont (13.0f * descriptionScale, true));
            g.drawText (d.name, r.removeFromTop (juce::roundToInt (18.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::textDim); g.setFont (uiFont (11.5f * descriptionScale));
            g.drawText (d.manufacturerName + "  -  " + d.pluginFormatName + " " + d.version, r.removeFromTop (juce::roundToInt (16.0f * descriptionScale)), juce::Justification::centredLeft);
            g.drawText (juce::String (d.isInstrument ? "Instrument" : "Effect") + "  -  " + juce::String (d.numInputChannels) + " in / " + juce::String (d.numOutputChannels) + " out",
                        r.removeFromTop (juce::roundToInt (16.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::text);
            g.drawFittedText ("Drag onto the grid: the plugin becomes a module with its own audio / MIDI ports. Double-click the module to open the plugin window.",
                              r, juce::Justification::topLeft, bodyLines (r), 1.0f);
        }
        else if (row >= 0 && row < (int) rows.size() && rows[(size_t) row].code != juce::File())
        {
            const auto& f = rows[(size_t) row].code;
            g.setColour (categoryColour (sg::Category::Util)); g.setFont (uiFont (13.0f * descriptionScale, true));
            g.drawText (f.getFileNameWithoutExtension(), r.removeFromTop (juce::roundToInt (18.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::textDim); g.setFont (uiFont (11.5f * descriptionScale));
            g.drawText (codelib::isCppFile (f) ? "My Code - C++ module" : "My Code - Code node (Spectra Script)", r.removeFromTop (juce::roundToInt (16.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::text);
            g.drawFittedText (selectedOscillatorNotes.isNotEmpty() ? selectedOscillatorNotes : "Drag onto the grid or double-click to add it. Saved from the code editor (Save code...), stored as a text file in "
                              + codelib::folder().getFullPathName(), r, juce::Justification::topLeft, bodyLines (r), 1.0f);
        }
        else if (row >= 0 && row < (int) rows.size() && rows[(size_t) row].type != nullptr)
        {
            const auto& sp = rows[(size_t) row].type->spec;
            g.setColour (categoryColour (sp.cat)); g.setFont (uiFont (13.0f * descriptionScale, true));
            g.drawText (sp.name, r.removeFromTop (juce::roundToInt (18.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::textDim); g.setFont (uiFont (11.5f * descriptionScale));
            juce::String ports;
            ports << sp.ins.size() << " in / " << sp.outs.size() << " out / " << sp.params.size() << " params"
                  << (sp.defaultGlobal || sp.forceGlobal ? "  -  post-voice" : "  -  per-voice");
            g.drawText (ports, r.removeFromTop (juce::roundToInt (16.0f * descriptionScale)), juce::Justification::centredLeft);
            g.setColour (col::text);
            g.drawFittedText (sp.help, r, juce::Justification::topLeft, bodyLines (r), 1.0f);
        }
        else
        {
            g.setColour (col::textDim); g.setFont (uiFont (11.5f * descriptionScale));
            g.drawFittedText ("Drag a module onto the grid, double-click to add it, or right-click / double-click "
                              "the grid. Drag from an output into empty space to add a connected module.", r, juce::Justification::topLeft, bodyLines (r), 1.0f);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        // the search row grows with the browser text size (Ctrl+wheel up to 2x), so the text never overlaps the list
        const int sh = juce::jmax (30, juce::roundToInt ((14.0f * descriptionScale * juce::jmax (1.0f, textScaleRef())) + 16.0f));
        auto top = r.removeFromTop (sh).reduced (6, 4);
        fitsBtn.setVisible (false);
        top.removeFromRight (4);
        search.setBounds (top);
        r.removeFromBottom (helpH());
        list.setBounds (r);
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    {
        if (! (e.mods.isCtrlDown() || e.mods.isCommandDown())) { juce::Component::mouseWheelMove (e, d); return; }
        const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
        if (dy != 0.0f) { scaleText (dy); return; }
        juce::Component::mouseWheelMove (e, d);
    }

private:
    struct WheelForwarder : juce::MouseListener
    {
        ModuleBrowser& owner;
        explicit WheelForwarder (ModuleBrowser& b) : owner (b) {}
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
        {
            if (e.mods.isCtrlDown() || e.mods.isCommandDown())
            {
                const float dy = std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX;
                if (dy != 0.0f) owner.scaleText (dy);
            }
        }
    };

    struct BrowserList : WindowsBrowserList
    {
        std::function<void (float)> onDescriptionWheel;
        std::function<bool (const juce::KeyPress&)> onKey;
        bool keyPressed (const juce::KeyPress& k) override { return (onKey && onKey (k)) || juce::ListBox::keyPressed (k); }
        using WindowsBrowserList::WindowsBrowserList;
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
        {
            if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && (d.deltaY != 0.0f || d.deltaX != 0.0f))
            { if (onDescriptionWheel) onDescriptionWheel (std::abs (d.deltaY) > std::abs (d.deltaX) ? d.deltaY : d.deltaX); return; }
            juce::ListBox::mouseWheelMove (e, d);
        }
    };
    struct Row { juce::String header; const sg::NodeType* type = nullptr; int plugin = -1; int action = 0; juce::File macro, code; int cat = -1; };   // cat: header category (shared Grid colour)   // action 1 scan, 2 add file

    void rebuild (bool preserveSelection = false, const juce::Array<juce::File>* scannedCode = nullptr)
    {
        auto keyOf = [] (const Row& r) -> juce::String { if (r.type) return "type:" + juce::String (r.type->spec.id); if (r.code != juce::File()) return "code:" + r.code.getFullPathName(); if (r.macro != juce::File()) return "macro:" + r.macro.getFullPathName(); return {}; };
        juce::StringArray saved;
        juce::String savedAnchor;
        if (preserveSelection) { for (int i = 0; i < (int) rows.size(); ++i) if (list.isRowSelected (i)) saved.addIfNotAlreadyThere (keyOf (rows[(size_t)i])); if (juce::isPositiveAndBelow (selectionAnchor, (int) rows.size())) savedAnchor = keyOf (rows[(size_t)selectionAnchor]); }
        list.deselectAllRows();
        selectionAnchor = -1;
        rows.clear();
        const auto q = search.getText().trim().toLowerCase();
        const auto& all = sg::Registry::get().all();
        // v16.13: your saved scripts / C++ modules, by category (a built-in category name puts them among those modules)
        const auto codeFiles = scannedCode ? *scannedCode : codelib::list();
        std::vector<std::pair<juce::String, juce::File>> code;
        for (auto& f : codeFiles)
        {
            const auto parent = f.getParentDirectory().getFileName();
            if (parent == "DSP Lab" || parent == "Discovered Modules" || parent == "Discovered Compositions") continue;
            const bool cpp = codelib::isCppFile (f);
            const juce::String category = cpp ? "User C++ DSP" : "User Scripts";
            if (q.isNotEmpty() && ! (f.getFileNameWithoutExtension() + (cpp ? " c++ cpp code " : " script code ") + category).toLowerCase().contains (q)) continue;
            code.push_back ({ category, f });
        }
        lastCodeCount = codeFiles.size();
        lastCodeSig = codeSignature (codeFiles);
        auto builtinIndex = [] (const juce::String& n) { for (int c = 0; c < (int) sg::Category::NumCategories; ++c) if (n.equalsIgnoreCase (sg::categoryName ((sg::Category) c))) return c; return -1; };
        // v36: a search lists the modules ranked by a fuzzy, typo-tolerant score (name > id > category > uses > help)
        if (q.isNotEmpty())
        {
            std::vector<std::pair<float, const sg::NodeType*>> hits;
            for (auto& t : all)
            {
                if (t->spec.hidden || t->spec.id == "vst_plugin" || ! fitsSelection (t->spec)) continue;
                const sg::search::Fields f { t->spec.name, t->spec.id, sg::categoryName (t->spec.cat), t->spec.help };
                const float sc = sg::search::score (q.toStdString(), f);
                if (sc > 0.0f) hits.push_back ({ sc, t.get() });
            }
            std::stable_sort (hits.begin(), hits.end(), [] (const auto& a, const auto& b) { return a.first > b.first; });
            if (! hits.empty()) rows.push_back ({ "Matches (" + juce::String ((int) hits.size()) + ")", nullptr });
            for (auto& h : hits) rows.push_back ({ {}, h.second });
        }
        else
        {
            // v36: recently used modules first
            bool h = false;
            for (auto& id : recentModules())
                if (auto* t = sg::Registry::get().find (id); t != nullptr && ! t->spec.hidden)
                {
                    if (! h) { rows.push_back ({ "Recently Used", nullptr }); h = true; }
                    rows.push_back ({ {}, t });
                }
        }
        for (int c = 0; c < (int) sg::Category::NumCategories; ++c)
        {
            bool headerAdded = false;
            for (auto& t : all)
            {
                if ((int) t->spec.cat != c || t->spec.hidden || q.isNotEmpty() || ! fitsSelection (t->spec)) continue;   // searches are ranked above
                if (t->spec.id == "vst_plugin") continue;     // plugins are listed individually below
                const juce::String hay = (juce::String (t->spec.name) + " " + juce::String (t->spec.id) + " " + juce::String (t->spec.help) + " "
                                          + sg::categoryName (t->spec.cat)).toLowerCase();
                if (q.isNotEmpty() && ! hay.contains (q)) continue;
                if (! headerAdded) { Row hr { sg::categoryName ((sg::Category) c), nullptr }; hr.cat = c; rows.push_back (hr); headerAdded = true; }
                rows.push_back ({ {}, t.get() });
            }
            for (auto& [cat, f] : code)
                if (builtinIndex (cat) == c)
                {
                    if (! headerAdded) { Row hr { sg::categoryName ((sg::Category) c), nullptr }; hr.cat = c; rows.push_back (hr); headerAdded = true; }
                    Row r; r.code = f; rows.push_back (r);
                }
        }
        // User code is separate from factory modules and research outputs.
        if (q.isEmpty() || ! code.empty())
        {
            rows.push_back ({ "User DSP Modules", nullptr });
            for (const auto* cat : { "User Scripts", "User C++ DSP" })
            {
                Row hr { cat, nullptr }; hr.cat = (int) sg::Category::Util; rows.push_back (hr);
                for (auto& [c2, f] : code) if (c2 == cat) { Row r; r.code = f; rows.push_back (r); }
            }
        }
        // ---- your saved Macros
        {
            auto files = macroFolder().findChildFiles (juce::File::findFiles, false, "*.sgmacro");
            files.sort();
            bool h = false;
            for (auto& f : files)
            {
                if (q.isNotEmpty() && ! (f.getFileNameWithoutExtension() + " macro").toLowerCase().contains (q)) continue;
                if (! h) { Row hr { "My Macros", nullptr }; hr.cat = (int) sg::Category::Util; rows.push_back (hr); h = true; }
                Row r; r.macro = f; rows.push_back (r);
            }
            lastMacroCount = files.size();
        }
        // ---- plugins: each installed VST3 appears as a module
        auto& host = sghost::PluginHost::get();
        plugins = host.known.getTypes();
        std::sort (plugins.begin(), plugins.end(), [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
                   { return a.isInstrument != b.isInstrument ? a.isInstrument : a.name.compareIgnoreCase (b.name) < 0; });
        bool header = false;
        auto addHeader = [&] { if (! header) { Row hr { "Plugins (VST3)", nullptr }; hr.cat = (int) sg::Category::Plugin; rows.push_back (hr); header = true; } };
        for (int i = 0; i < (int) plugins.size(); ++i)
        {
            const auto& d = plugins.getReference (i);
            const juce::String hay = (d.name + " " + d.manufacturerName + " " + d.category + (d.isInstrument ? " instrument synth vst3 plugin" : " effect fx vst3 plugin")).toLowerCase();
            if (q.isNotEmpty() && ! hay.contains (q)) continue;
            addHeader();
            Row r; r.plugin = i; rows.push_back (r);
        }
        if (q.isEmpty() || juce::String ("plugin vst3 scan").contains (q))
        {
            addHeader();
            Row s1; s1.action = 1; rows.push_back (s1);
            Row s2; s2.action = 2; rows.push_back (s2);
        }
        for (const auto& row : rows)
            if (row.type == nullptr && row.plugin < 0 && row.action == 0 && row.macro == juce::File() && row.code == juce::File())
            {
                const auto key = row.header.toStdString();
                if (initializedGroups.insert (key).second) collapsed.insert (key);
            }
        std::vector<Row> visibleRows;
        bool hideChildren = false;
        for (const auto& row : rows)
        {
            if (row.type == nullptr && row.plugin < 0 && row.action == 0 && row.macro == juce::File() && row.code == juce::File())
            {
                hideChildren = q.isEmpty() && collapsed.count (row.header.toStdString()) != 0;
                visibleRows.push_back (row);
            }
            else if (! hideChildren) visibleRows.push_back (row);
        }
        rows.swap (visibleRows);
        selectedRowsChanged(list.getSelectedRow());
        lastListVersion = host.listVersion.load();
        list.updateContent();
        if (preserveSelection) { juce::SparseSet<int> restored; for (int i = 0; i < (int) rows.size(); ++i) { const auto key = keyOf (rows[(size_t)i]); if (key.isNotEmpty() && saved.contains (key)) restored.addRange ({ i, i+1 }); if (key.isNotEmpty() && key == savedAnchor) selectionAnchor = i; } list.setSelectedRows (restored); }
        list.repaint();
        repaint();
    }

    void scaleText (float delta)
    {
        descriptionScale = juce::jlimit (0.75f, 2.0f, descriptionScale * (delta > 0.0f ? 1.1f : 1.0f / 1.1f));
        search.setFont (uiFont (14.0f * descriptionScale));
        list.setRowHeight (juce::jlimit (18, 44, juce::roundToInt (22.0f * descriptionScale)));
        search.applyFontToAllText (uiFont (14.0f * descriptionScale));
        list.updateContent(); list.repaint();
        resized(); repaint();                                            // the description area grows / shrinks at once
    }
    int bodyLines (juce::Rectangle<int> r) const noexcept { return juce::jmax (1, (int) ((float) r.getHeight() / (14.0f * descriptionScale))); }

    int getNumRows() override { return (int) rows.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override
    {
        if (row < 0 || row >= (int) rows.size()) return;
        const auto& r = rows[(size_t) row];
        if (r.code != juce::File())
        {
            if (sel) sgui::drawBrowserSelection (g, w, h, categoryColour (sg::Category::Util));
            const bool cpp = codelib::isCppFile (r.code);
            g.setColour (categoryColour (sg::Category::Util));
            g.setFont (monoFont (9.5f * descriptionScale));
            g.drawText ("</>", 4, 0, 22, h, juce::Justification::centred);
            auto badge = juce::Rectangle<float> ((float) w - 40.0f, (float) h * 0.5f - 7.0f, 34.0f, 14.0f);
            g.setColour ((cpp ? col::accent2 : col::accent).withAlpha (0.25f)); g.fillRoundedRectangle (badge, 3.0f);
            g.setColour (cpp ? col::accent2 : col::accent); g.setFont (uiFont (9.0f * descriptionScale, true));
            g.drawText (cpp ? "C++" : "CODE", badge, juce::Justification::centred);
            g.setColour (col::text); g.setFont (uiFont (13.0f * descriptionScale));
            g.drawText (r.code.getFileNameWithoutExtension(), 26, 0, w - 72, h, juce::Justification::centredLeft, true);
            return;
        }
        if (r.macro != juce::File())
        {
            if (sel) sgui::drawBrowserSelection (g, w, h, categoryColour (sg::Category::Util));
            g.setColour (categoryColour (sg::Category::Util));
            g.drawRoundedRectangle (9.0f, (float) h * 0.5f - 5.0f, 10.0f, 10.0f, 2.0f, 1.2f);
            g.fillRoundedRectangle (12.0f, (float) h * 0.5f - 2.0f, 4.0f, 4.0f, 1.0f);
            g.setColour (col::text); g.setFont (uiFont (13.0f * descriptionScale));
            g.drawText (r.macro.getFileNameWithoutExtension(), 26, 0, w - 30, h, juce::Justification::centredLeft, true);
            return;
        }
        if (r.plugin >= 0)
        {
            const auto& d = plugins.getReference (r.plugin);
            if (sel) sgui::drawBrowserSelection (g, w, h, categoryColour (sg::Category::Plugin));
            g.setColour (categoryColour (sg::Category::Plugin));
            g.fillRoundedRectangle (10.0f, (float) h * 0.5f - 4.0f, 8.0f, 8.0f, 2.0f);
            auto badge = juce::Rectangle<float> ((float) w - 40.0f, (float) h * 0.5f - 7.0f, 34.0f, 14.0f);
            g.setColour ((d.isInstrument ? col::accent : col::accent2).withAlpha (0.25f)); g.fillRoundedRectangle (badge, 3.0f);
            g.setColour (d.isInstrument ? col::accent : col::accent2); g.setFont (uiFont (9.0f * descriptionScale, true));
            g.drawText (d.isInstrument ? "INST" : "FX", badge, juce::Justification::centred);
            g.setColour (col::text); g.setFont (uiFont (13.0f * descriptionScale));
            g.drawText (d.name, 26, 0, w - 72, h, juce::Justification::centredLeft, true);
            return;
        }
        if (r.action != 0)
        {
            const bool scanning = sghost::PluginHost::get().isScanning();
            if (sel) sgui::drawBrowserSelection (g, w, h, categoryColour (sg::Category::Plugin));
            g.setColour (col::accent); g.setFont (uiFont (12.0f, true));
            const juce::String t = r.action == 1 ? (scanning ? "Scanning plugin folders..." : (plugins.isEmpty() ? "+ Scan plugin folders (find installed VST3s)" : "+ Rescan plugin folders"))
                                                 : juce::String ("+ Add a plugin file (.vst3)...");
            g.drawText (t, 12, 0, w - 16, h, juce::Justification::centredLeft, true);
            return;
        }
        if (r.type == nullptr)
        {
            // category header in the same colour as its modules on the Grid (collapsed and expanded alike)
            const auto cc = r.cat >= 0 ? categoryColour ((sg::Category) r.cat) : col::textDim;
            const bool isCollapsed = collapsed.count (r.header.toStdString()) != 0;
            auto hb = juce::Rectangle<float> (4.0f, 2.0f, (float) w - 8.0f, (float) h - 3.0f);
            g.setColour (cc.withAlpha (isCollapsed ? 0.14f : 0.09f)); g.fillRoundedRectangle (hb, 4.0f);
            if (sel) drawBrowserSelection (g, w, h, cc);
            g.setFont (uiFont (11.0f * descriptionScale, true));
            g.drawText ((isCollapsed ? ">  " : "v  ") + r.header.toUpperCase(), 12, 0, w - 16, h, juce::Justification::centredLeft);
            return;
        }
        if (sel) sgui::drawBrowserSelection (g, w, h, categoryColour (r.type->spec.cat));
        {   // v33: module icon in its category colour
            const auto cc = categoryColour (r.type->spec.cat);
            const auto ir = juce::Rectangle<float> (5.0f, (float) h * 0.5f - 8.0f, 17.0f, 16.0f);
            g.setColour (cc.withAlpha (0.16f)); g.fillRoundedRectangle (ir.expanded (1.0f), 4.0f);
            sgui::icons::drawModuleIcon (g, ir.reduced (2.0f), r.type->spec, cc.brighter (0.25f));
        }
        g.setColour (col::text); g.setFont (uiFont (13.0f * descriptionScale));
        g.drawText (r.type->spec.name, 26, 0, w - 30, h, juce::Justification::centredLeft);
    }

    void selectedRowsChanged (int row) override
    {
        selectedOscillatorNotes = juce::isPositiveAndBelow(row,int(rows.size())) && rows[size_t(row)].code!=juce::File()
            ? codelib::oscillatorNotes(rows[size_t(row)].code).upToFirstOccurrenceOf(". ",true,false) : juce::String();
        repaint();
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
    {
        if (row < 0 || row >= (int) rows.size()) return;
        const auto& r = rows[(size_t) row];
        if (r.type && onAdd) { noteRecent (r.type->spec.id); onAdd (r.type->spec.id); }
        if (r.plugin >= 0 && onAddPlugin) onAddPlugin (plugins.getReference (r.plugin));
        if (r.macro != juce::File() && onAddMacroFile) onAddMacroFile (r.macro);
        if (r.code != juce::File() && onAddCodeFile) onAddCodeFile (r.code);
    }

    bool browserKey (const juce::KeyPress& k)
    {
        const bool ctrl = k.getModifiers().isCtrlDown() || k.getModifiers().isCommandDown();
        const int key = k.getKeyCode();
        if (ctrl && (key == 'A' || key == 'a'))
        {
            juce::SparseSet<int> selected;
            for (int i = 0; i < (int) rows.size(); ++i)
            { const auto& r = rows[(size_t) i]; if (r.type || r.plugin >= 0 || r.code != juce::File() || r.macro != juce::File()) selected.addRange ({ i, i + 1 }); }
            list.setSelectedRows (selected); return true;
        }
        if (key == juce::KeyPress::escapeKey) { list.deselectAllRows(); selectionAnchor = -1; return true; }
        juce::Array<juce::File> selected;
        juce::StringArray names;
        for (int i = 0; i < (int) rows.size(); ++i) if (list.isRowSelected (i))
        {
            const auto& r = rows[(size_t) i]; const auto f = r.code != juce::File() ? r.code : r.macro;
            if (f != juce::File()) { selected.addIfNotAlreadyThere (f); names.add (f.getFullPathName()); }
            else if (r.type) names.add (juce::String (r.type->spec.name));
        }
        juce::Component::SafePointer<ModuleBrowser> safe (this);
        if (key == juce::KeyPress::deleteKey) { if (! selected.isEmpty()) trashUserItems (*this, selected, [safe] { if (safe != nullptr) safe->rebuild(); }); return true; }
        if (ctrl && (key == 'C' || key == 'c')) { if (! names.isEmpty()) juce::SystemClipboard::copyTextToClipboard (names.joinIntoString ("\r\n")); return true; }
        if (ctrl && (key == 'D' || key == 'd')) { for (const auto& f : selected) f.copyFileTo (f.getParentDirectory().getNonexistentChildFile (f.getFileNameWithoutExtension() + " Copy", f.getFileExtension())); rebuild(); return true; }
        if (key == juce::KeyPress::F2Key && selected.size() == 1 && list.getNumSelectedRows() == 1)
        {
            const auto f = selected[0];
            askText (this, "Rename", "New file name:", f.getFileNameWithoutExtension(), [safe, f] (const juce::String& name) { if (safe != nullptr && renameFile (f, name)) safe->rebuild(); }); return true;
        }
        return false;
    }
    bool isSelectableRow (int i) const
    { if (!juce::isPositiveAndBelow (i, (int) rows.size())) return false; const auto& r = rows[(size_t)i]; return r.type || r.plugin >= 0 || r.code != juce::File() || r.macro != juce::File(); }
    int selectionAnchor = -1;
    void backgroundClicked (const juce::MouseEvent& e) override { if (!e.mods.isCtrlDown() && !e.mods.isShiftDown()) { list.deselectAllRows(); selectionAnchor = -1; } }
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* old) override
    { return browserSelectionRow (list, *this, selectionAnchor, row, selected, old, list.selectable); }
    void listBoxItemClicked (int row, const juce::MouseEvent& e) override
    {
        if (row < 0 || row >= (int) rows.size()) return;
        const auto& r = rows[(size_t) row];
        if (e.mods.isPopupMenu())
        {
            const auto file = r.code != juce::File() ? r.code : r.macro;

            juce::PopupMenu menu;
            menu.addItem (1, "Delete selected user items...", file != juce::File());
            menu.addItem (2, "Add to Grid", r.type != nullptr || r.plugin >= 0 || file != juce::File());
            menu.addItem (3, "Show in Explorer", file != juce::File());
            menu.addItem (4, "Copy name", r.type != nullptr || file != juce::File());
            menu.addItem (5, "Rename...", file != juce::File() && list.getNumSelectedRows() == 1);

            juce::Array<juce::File> selected;
            for (int i = 0; i < (int) rows.size(); ++i) if (list.isRowSelected (i))
            { const auto& item = rows[(size_t) i]; const auto f = item.code != juce::File() ? item.code : item.macro; if (f != juce::File()) selected.addIfNotAlreadyThere (f); }
            menu.addItem (6, "Duplicate selected user items", !selected.isEmpty());
            const auto name = r.type ? juce::String (r.type->spec.name) : file.getFileName();
            const auto add = [this, r] { if (r.type && onAdd) onAdd (r.type->spec.id); else if (r.plugin >= 0 && r.plugin < plugins.size() && onAddPlugin) onAddPlugin (plugins.getReference (r.plugin)); else if (r.code != juce::File() && onAddCodeFile) onAddCodeFile (r.code); else if (r.macro != juce::File() && onAddMacroFile) onAddMacroFile (r.macro); };
            juce::Component::SafePointer<ModuleBrowser> safe (this);
            menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, file, selected, name, add] (int result)
            {
                if (safe == nullptr) return;
                if (result == 1) trashUserItems (*safe.getComponent(), selected, [safe] { if (safe != nullptr) safe->rebuild(); });
                if (result == 2) add();
                if (result == 3) file.revealToUser();
                if (result == 4) juce::SystemClipboard::copyTextToClipboard (name);
                if (result == 5) askText (safe.getComponent(), "Rename", "New file name:", file.getFileNameWithoutExtension(), [safe, file] (const juce::String& nm)
                {
                    if (safe == nullptr || nm.isEmpty() || juce::File::createLegalFileName (nm) != nm) return;
                    const auto target = file.getSiblingFile (nm + file.getFileExtension());
                    if (! target.exists() && file.moveFileTo (target)) safe->rebuild();
                });
                if (result == 6) { for (const auto& item : selected) item.copyFileTo (item.getParentDirectory().getNonexistentChildFile (item.getFileNameWithoutExtension() + " Copy", item.getFileExtension())); safe->rebuild(); }
            });
            return;
        }
        if (r.type == nullptr && r.plugin < 0 && r.action == 0 && r.macro == juce::File() && r.code == juce::File())
        {
            const auto key = r.header.toStdString();
            if (! collapsed.erase (key)) collapsed.insert (key);
            rebuild();
            return;
        }
        if (r.action == 1 && ! sghost::PluginHost::get().isScanning()) { sghost::PluginHost::get().scanFromUI(); list.repaint(); }
        if (r.action == 2 && onAddPluginFile) onAddPluginFile();
    }

    void timerCallback() override
    {
        if (!isShowing()) return;
        auto& host = sghost::PluginHost::get();
        const bool pluginChanged = host.listVersion.load() != lastListVersion;
        if (++macroTick % 8 == 0)
        {
            const auto code = codelib::list();
            const bool macrosChanged = macroFolder().findChildFiles (juce::File::findFiles, false, "*.sgmacro").size() != lastMacroCount;
            if (pluginChanged || macrosChanged || code.size() != lastCodeCount || codeSignature (code) != lastCodeSig)
                rebuild (true, &code);
        }
        else if (pluginChanged) rebuild (true);
        else if (host.isScanning() || wasScanning) list.repaint();
        wasScanning = host.isScanning();
    }

    juce::var getDragSourceDescription (const juce::SparseSet<int>& sel) override
    {
        if (sel.size() == 0) return {};
        const int row = sel[0];
        if (row < 0 || row >= (int) rows.size()) return {};
        if (rows[(size_t) row].plugin >= 0) return "sgplug:" + plugins.getReference (rows[(size_t) row].plugin).createIdentifierString();
        if (rows[(size_t) row].macro != juce::File()) return "sgmacro:" + rows[(size_t) row].macro.getFullPathName();
        if (rows[(size_t) row].code != juce::File()) return "sgcode:" + rows[(size_t) row].code.getFullPathName();
        if (rows[(size_t) row].type == nullptr) return {};
        noteRecent (rows[(size_t) row].type->spec.id);                 // v36: dragged onto the grid = used
        return juce::String ("sgmod:") + juce::String (rows[(size_t) row].type->spec.id);
    }

    void textEditorTextChanged (juce::TextEditor&) override { rebuild(); }
    void textEditorReturnKeyPressed (juce::TextEditor&) override
    {
        for (auto& r : rows)
        {
            if (r.type) { if (onAdd) onAdd (r.type->spec.id); return; }
            if (r.plugin >= 0) { if (onAddPlugin) onAddPlugin (plugins.getReference (r.plugin)); return; }
        }
    }

    WheelForwarder wheelForwarder { *this };
    juce::TextEditor search;
    BrowserList list { "modules", nullptr };
    std::vector<Row> rows;
    juce::Array<juce::PluginDescription> plugins;
    int lastListVersion = -1, lastMacroCount = -1, lastCodeCount = -1, macroTick = 0;
    juce::String lastCodeSig;
    std::set<std::string> collapsed;
    std::set<std::string> initializedGroups;
    juce::String selectedOscillatorNotes;
    float descriptionScale = 1.0f;
    // paths + modification times: a file saved into another category (or edited outside) refreshes the list
    static juce::String codeSignature (const juce::Array<juce::File>& fs)
    { juce::String s; for (auto& f : fs) s << f.getFullPathName() << ":" << f.getLastModificationTime().toMilliseconds() << ";"; return s; }
    bool wasScanning = false;
    int helpH() const noexcept { return juce::jlimit (150, juce::jmax (150, getHeight() / 2), juce::roundToInt (150.0f * descriptionScale)); }   // grows with the text size
};

} // namespace sgui
