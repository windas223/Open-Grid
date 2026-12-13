// =============================================================================
//  Spectra Grid - preset browser
//  Factory presets (the built-in templates) and your own presets (.sgpatch files
//  in Documents/Spectra Grid/Presets/<Category>/), with categories, search,
//  favourites (heart icons, remembered between sessions), load, save, save-over,
//  delete, and previous / next stepping from the top bar.
// =============================================================================
#pragma once
#include <JuceHeader.h>
#include "Theme.h"
#include "../Plugin/PluginProcessor.h"

namespace sgui
{
struct PresetInfo
{
    juce::String name, category, key;      // key: "factory:<name>" or the file path
    bool factory = true;
    int templateIndex = -1;
    juce::File file;
};

class PresetLibrary
{
public:
    PresetLibrary();
    static juce::File defaultUserDirectory()
    {
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
            .getChildFile ("Spectra Grid").getChildFile ("Presets");
    }
    void scan();
    const std::vector<PresetInfo>& all() const noexcept { return items; }
    bool isFavourite (const juce::String& key) const { return favourites.count (key) > 0; }
    void setFavourite (const juce::String& key, bool on);
    juce::StringArray categories() const;                  // in display order, only those in use
    static juce::String categoryFor (const juce::String& name);
    static juce::StringArray standardCategories();
    // where things live (can be redirected for tests)
    juce::File userDir, favouritesFile;
    juce::String currentKey;                                // last loaded / saved preset
    const PresetInfo* find (const juce::String& key) const;
private:
    void loadFavourites();
    void saveFavourites() const;
    std::vector<PresetInfo> items;
    std::set<juce::String> favourites;
};

// heart icon (filled = favourite)
void drawHeart (juce::Graphics& g, juce::Rectangle<float> r, bool filled, juce::Colour c);

class PresetBrowser : public juce::Component, private juce::ListBoxModel
{
public:
    explicit PresetBrowser (SpectraGridProcessor& p);
    ~PresetBrowser() override;
    PresetLibrary library;
    std::function<void()> onClose, onLoaded;

    void showMutator();
    void refresh();                                        // rescan and refilter
    bool load (const PresetInfo&);
    bool saveAs (const juce::String& name, const juce::String& category);   // into the user folder; overwrites
    bool deletePreset (const PresetInfo&);
    void step (int delta);                                 // previous / next in the current list
    juce::String currentName() const;

    // filters
    void setSearch (const juce::String& s) { search.setText (s, juce::dontSendNotification); applyFilter(); }
    void setCategory (const juce::String& c) { category = c; applyFilter(); }
    const std::vector<int>& visible() const noexcept { return shown; }
    int numVisible() const noexcept { return (int) shown.size(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void visibilityChanged() override;

private:
    int getNumRows() override { return (int) shown.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int w, int h, bool selected) override;
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* old) override
    { return browserSelectionRow (list, *this, selectionAnchor, row, selected, old); }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void selectedRowsChanged (int) override { resized(); repaint(); }
    void backgroundClicked (const juce::MouseEvent& e) override { if (!e.mods.isCtrlDown() && !e.mods.isShiftDown()) { list.deselectAllRows(); selectionAnchor = -1; } }
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void loadRow (int row);
    void renamePreset (const PresetInfo&);                 // v38
    void showPresetMenu (int row);
    void showCategoryMenu (const juce::String& name);
    void returnKeyPressed (int row) override;
    void applyFilter();
    void showSaveDialog();

    void runMutator (int mode, int category, int complexity, float strength, unsigned seed, int character, int budget, bool preservePitch, bool macros, int intelligence, int backend);
    bool archiveMutated();
    void showNotice(juce::String,juce::String,juce::String,juce::String,std::function<void()>,std::function<void()>);
    std::unique_ptr<juce::Component> notice;
    juce::String generatedSnapshot, generatedName;
    unsigned noticeEpoch=0;
    juce::TextButton mutatorBtn { "Intelligent Mutator" };
    std::function<void(bool)> rateMutator;
    bool mutatorBusy = false, mutatorDialogOpen = false;
    std::atomic<bool> mutatorCancel { false };
    std::thread mutatorWorker;
    const PresetInfo* selectedInfo() const;
    juce::Rectangle<int> heartArea (int /*rowWidth*/, int rowHeight) const { return { 6, 0, 28, rowHeight }; }

    SpectraGridProcessor& proc;
    juce::TextEditor search;
    int selectionAnchor = -1;
    ZoomListBox list { "presets", this };
    float textScale = 1.0f;                                  // v35: Ctrl + wheel
    int titleW = 140;                                        // v70
    void zoomText (float d) { textScale = zoomStep (textScale, d); list.setRowHeight (juce::roundToInt (30.0f * textScale)); list.updateContent(); repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override
    { if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && wheelOf (d) != 0.0f) zoomText (wheelOf (d)); else juce::Component::mouseWheelMove (e, d); }
    juce::TextButton loadBtn { "Load" }, saveBtn { "Save as..." }, saveOverBtn { "Save" }, deleteBtn { "Delete" },
                     folderBtn { "Show folder" }, closeBtn { "Close" },
                     randomBtn { "Random" };                    // v35: load a random preset from the current list
    juce::String category { "All" };
    std::vector<int> shown;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> catAreas;
    juce::Rectangle<int> topArea, catArea, infoArea, listHeader, listCard;
    std::unique_ptr<juce::AlertWindow> saveWindow;
    PanelSplitter catSplit;                                  // resizes categories / preset names (width kept in the settings)
    int catW = 200;
};

// Compact preset strip for the top bar:  [heart] [<] Preset name [>]   (click the name: open the browser)
class PresetBar : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit PresetBar (PresetBrowser& b) : browser (b) { setRepaintsOnMouseActivity (true); }
    std::function<void()> onOpenBrowser;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    juce::String badge;                       // e.g. "AUDIO FX"
    juce::Colour badgeColour;
private:
    juce::Rectangle<int> heartR() const { return getLocalBounds().withTrimmedLeft (badgeW()).removeFromLeft (24); }
    juce::Rectangle<int> prevR() const { return getLocalBounds().withTrimmedLeft (badgeW() + 24).removeFromLeft (20); }
    juce::Rectangle<int> nextR() const { return getLocalBounds().removeFromRight (20); }
    int badgeW() const { return badge.isEmpty() ? 0 : 66; }
    PresetBrowser& browser;
};
} // namespace sgui
