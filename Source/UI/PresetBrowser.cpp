#include "UserPresetTrash.h"
#include <mutex>
// =============================================================================
//  Spectra Grid - preset browser (see PresetBrowser.h)
// =============================================================================
#include "PresetBrowser.h"
#include "BuildSystem.h"
#include "../Core/SGPatchMutator.h"
#include "../Core/SGMutatorEnsemble.h"
#include "../Core/SGMutatorGpu.h"
#include "../Plugin/PatchIO.h"

namespace sgui
{
static const juce::Colour kHeart (0xffff5c8a);

namespace {
// Compare actual graph content, not preset names or editor geometry.
static juce::String mutatorGraphSignature(const juce::String& text)
{
    auto xml=juce::parseXML(text);
    if(!xml || !xml->hasTagName("SpectraGridPatch")) return {};
    xml->removeAttribute("name");
    if(auto* panel=xml->getChildByName("SGPanel")) xml->removeChildElement(panel,true);
    for(auto* n:xml->getChildWithTagNameIterator("Node"))
        for(const auto* key:{"x","y","w","h","label","expanded","showIns"}) n->removeAttribute(key);
    return xml->toString();
}

// Keep existing learning data compatible with the current generator.
static juce::File mutatorMemoryDirectory(int category)
{
    const auto base=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("SpectraGrid");
    if(sg::mutator::isNewFamily(category))
        return base.getChildFile(juce::String("Mutator")+sg::mutator::familyName(category));
    const auto current=base.getChildFile(sg::mutator::isEffectCategory(category) ? "MutatorEffect" : "MutatorGenerator");
    const auto legacy=base.getChildFile(sg::mutator::isEffectCategory(category) ? "MutatorV7Effect" : "MutatorV7Generator");
    // A previous installation keeps its original data; new installations no longer use versioned names.
    return !current.isDirectory() && legacy.isDirectory() ? legacy : current;
}

class MutatorNotice final : public juce::Component
{
    juce::String title, detail;
    juce::TextButton first, second, close { "Close" };
    juce::Rectangle<int> titleArea, detailArea;
    float scale;
public:
    MutatorNotice(juce::String heading, juce::String description, juce::String a, juce::String b,
                  std::function<void()> one, std::function<void()> two, std::function<void()> dismiss, float sc)
        : title(std::move(heading)), detail(std::move(description)), first(a), second(b), scale(sc)
    {
        for(auto* c:{&first,&second,&close}) { addAndMakeVisible(*c); c->setWantsKeyboardFocus(false); }
        first.onClick=std::move(one); second.onClick=std::move(two); close.onClick=std::move(dismiss);
        setWantsKeyboardFocus(false);
    }
    void paint(juce::Graphics& g) override
    {
        auto r=getLocalBounds().toFloat().reduced(1);
        g.setColour(col::panel2);g.fillRoundedRectangle(r,10);
        g.setColour(col::outline);g.drawRoundedRectangle(r,10,1);
        g.setColour(title == "SUCCESS" ? juce::Colour(0xff65d99b) : col::accent);
        g.setFont(juce::Font(juce::FontOptions(24.f*scale,juce::Font::bold)));
        g.drawFittedText(title,titleArea,juce::Justification::centredLeft,1);
        g.setColour(col::text);g.setFont(juce::Font(juce::FontOptions(13.f*scale)));
        g.drawFittedText(detail,detailArea,juce::Justification::centredLeft,2);
    }
    void resized() override
    {
        auto r=getLocalBounds().reduced(juce::roundToInt(10*scale));
        auto h=r.removeFromTop(juce::roundToInt(32*scale));
        close.setBounds(h.removeFromRight(juce::roundToInt(64*scale)));
        titleArea=h;
        auto buttons=r.removeFromBottom(juce::roundToInt(34*scale));
        first.setBounds(buttons.removeFromLeft(buttons.getWidth()/2).reduced(3));
        second.setBounds(buttons.reduced(3));
        detailArea=r;
    }
};
class MutatorForm final : public juce::Component
{
    class ScaledLookAndFeel final : public SGLookAndFeel
    {
    public:
        explicit ScaledLookAndFeel(float s) : scale(s) {}
        float scale;
        juce::Font getTextButtonFont(juce::TextButton&, int h) override
        { return juce::Font(juce::FontOptions(juce::jmin(14.f*scale, h*.55f), juce::Font::bold)); }
        juce::Font getComboBoxFont(juce::ComboBox& b) override
        { return juce::Font(juce::FontOptions(juce::jmin(14.f*scale, b.getHeight()*.55f), juce::Font::bold)); }
        juce::Font getPopupMenuFont() override
        { return juce::Font(juce::FontOptions(14.f*scale, juce::Font::bold)); }
        juce::Font getLabelFont(juce::Label& l) override { return l.getFont(); }
    };
    class Fields final : public juce::Component
    {
    public:
        std::array<juce::Rectangle<int>,2> cards;
        float scale = 1.f;
        void paint(juce::Graphics& g) override
        {
            const char* sections[] = { "Preset & structure", "Sound & search" };
            for (size_t i=0; i<cards.size(); ++i)
            {
                auto bounds = cards[i].toFloat();
                g.setColour(col::panel2); g.fillRoundedRectangle(bounds, 8.f);
                g.setColour(col::outline); g.drawRoundedRectangle(bounds.reduced(.5f), 8.f, 1.f);
                g.setColour(col::accent);
                g.setFont(juce::Font(juce::FontOptions(14.f*scale, juce::Font::bold)));
                g.drawFittedText(sections[i], cards[i].reduced(juce::roundToInt(10*scale),0).removeFromTop(juce::roundToInt(28*scale)), juce::Justification::centredLeft,1);
            }
        }
    };
    ScaledLookAndFeel look;
    Fields fields;
    juce::Viewport viewport;
public:
    juce::ComboBox mode,type,category,complexity,character,pitch,neural,backend;
    juce::TextButton generate { "Generate" };
    std::array<juce::Label,8> labels;
    std::array<juce::ComboBox*,8> boxes { &mode,&type,&category,&complexity,&character,&pitch,&neural,&backend };
    float scale;
    explicit MutatorForm(float sc,int initialCategory) : look(sc), scale(sc)
    {
        setLookAndFeel(&look);
        fields.scale = scale;
        viewport.setViewedComponent(&fields, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        const char* names[]={"Mode","Preset type","Category","Complexity","Character","Pitch protection","Intelligence","Neural backend"};
        const juce::StringArray choices[]={ {"Generator","Variations","Evolution","Mutate"},{"Generator","Effect"},{"Lead","Bass","Pad","Pluck"},{"Simple","Adaptive","Complex"},{"Balanced","Warm","Bright","Spectral"},{"Preserve tuning","Allow tuning changes"},{"Neural balanced","Heuristic only","Neural novelty","Neural exploitation","Neural fresh session"},{"Auto","CPU","Vulkan GPU","Hybrid"} };
        for(size_t i=0;i<boxes.size();++i){fields.addAndMakeVisible(labels[i]);labels[i].setText(names[i],juce::dontSendNotification);labels[i].setColour(juce::Label::textColourId,col::textDim);fields.addAndMakeVisible(*boxes[i]);boxes[i]->addItemList(choices[i],1);boxes[i]->setSelectedId(i==3?2:1,juce::dontSendNotification);}
        for (auto& l : labels) l.setFont(juce::Font(juce::FontOptions(12.f*scale, juce::Font::bold)));
        type.onChange=[this]{ refreshCategories(-1); };
        if(sg::mutator::isEffectCategory(initialCategory))type.setSelectedId(2,juce::dontSendNotification);
        refreshCategories(initialCategory);
        addAndMakeVisible(generate);
        generate.setColour(juce::TextButton::buttonColourId,col::accent.darker(.65f));
        const auto* display=juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        const int maxW=display ? juce::jmax(320,display->userBounds.toNearestInt().getWidth()-80) : 1600;
        const int maxH=display ? juce::jmax(240,display->userBounds.toNearestInt().getHeight()-100) : 1200;
        const int initialW = juce::jmin(px(640),maxW);
        const int contentW = initialW - 2*px(10) - viewport.getScrollBarThickness();
        const int cardH = cardHeight();
        const int preferredH = 2*px(10) + px(34) + px(8)
                             + (contentW >= px(480) ? cardH : 2*cardH+px(8));
        setSize(initialW,juce::jmin(preferredH,maxH));
    }
    ~MutatorForm() override { setLookAndFeel(nullptr); viewport.setViewedComponent(nullptr,false); }
    int selectedCategory() const
    { return category.getSelectedId()-1+(type.getSelectedId()==2?4:0); }
    void refreshCategories(int initial)
    {
        category.clear(juce::dontSendNotification);
        if(type.getSelectedId()==2)
            category.addItemList(juce::StringArray{"Any FX","Dynamics","Distortion","Filter","Delay","Reverb","Modulation","Spectral","Multiband","Multi FX"},1);
        else
        {
            category.addItemList(juce::StringArray{"Lead","Bass","Pad","Pluck"},1);
            category.addItem("Brass",sg::mutator::Brass+1);
            category.addItem("ARP / SEQ",sg::mutator::ArpSeq+1);
            category.addItem("Acoustic",sg::mutator::Acoustic+1);
        }
        const int wanted=type.getSelectedId()==2?(initial>=4&&initial<=13?initial-3:1):
                         ((initial>=0&&initial<=3)||sg::mutator::isNewFamily(initial)?initial+1:1);
        category.setSelectedId(wanted,juce::dontSendNotification);
    }
    int px(float n) const { return juce::roundToInt(n*scale); }
    int rowHeight() const { return px(17)+px(3)+px(29)+px(6); }
    int cardHeight() const { return px(28)+4*rowHeight()+px(4); }
    void paint(juce::Graphics& g) override { g.fillAll(col::bg); }
    void resized() override
    {
        auto r=getLocalBounds().reduced(px(10));
        generate.setBounds(r.removeFromBottom(px(34)));
        r.removeFromBottom(px(8));
        viewport.setBounds(r);
        const int width=juce::jmax(1,r.getWidth()-viewport.getScrollBarThickness());
        const int gap=px(8), cardH=cardHeight();
        const bool twoColumns=width >= px(480);
        const int cardW=twoColumns ? (width-gap)/2 : width;
        const int cardsH=twoColumns ? cardH : 2*cardH+gap;
        fields.setSize(width,cardsH);
        for (int group=0; group<2; ++group)
        {
            auto card=juce::Rectangle<int>(twoColumns ? group*(cardW+gap) : 0, twoColumns ? 0 : group*(cardH+gap), cardW,cardH);
            fields.cards[(size_t)group]=card;
            auto cell=card.reduced(px(10),0);
            cell.removeFromTop(px(28));
            for(int j=0;j<4;++j)
            {
                const int k=group*4+j;
                auto row=cell.removeFromTop(rowHeight());
                labels[(size_t)k].setBounds(row.removeFromTop(px(17)));
                row.removeFromTop(px(3));
                boxes[(size_t)k]->setBounds(row.removeFromTop(px(29)));
            }
        }
        fields.repaint();
    }
};
}

//==============================================================================
PresetLibrary::PresetLibrary()
{
    userDir = defaultUserDirectory();
    favouritesFile = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid").getChildFile ("favourites.txt");
   #if SG_EMBEDDED_PATCH
    const auto product = juce::File::createLegalFileName (juce::String (JucePlugin_Name)) + "-" + juce::String::toHexString ((int) JucePlugin_PluginCode);
    userDir = userDir.getChildFile ("Products").getChildFile (product);
    favouritesFile = favouritesFile.getParentDirectory().getChildFile ("Products").getChildFile (product).getChildFile ("favourites.txt");
   #endif
    hiddenFactoryFile = favouritesFile.getSiblingFile ("hidden_factory_presets.txt");
}

// v39: colour per category, by family - sound generators warm/bright, effects violet, DSP code cyan, Init grey;
// your own categories get a stable colour from their name
juce::Colour presetCategoryColour (const juce::String& c)
{
    static const std::pair<const char*, juce::uint32> fixed[] = {
        { "Init", 0xff8a96a3 }, { "Bass", 0xffff6b6b }, { "Lead", 0xffff9f43 }, { "Pad", 0xff48dbfb }, { "Keys", 0xfffeca57 },
        { "Bells & Mallets", 0xfff2c14e }, { "Pluck & Perc", 0xffff7eb3 }, { "Sequence & Arp", 0xff1dd1a1 }, { "Texture & Drone", 0xffb48ead },
        { "Brass", 0xffe6a84d }, { "Acoustic", 0xffa4c98c }, { "FX", 0xff9c88ff }, { "Code", 0xff26c6da }, { "Other", 0xffa4b0be }, { "User", 0xfffeca57 } };
    for (auto& [n, v] : fixed) if (c == n) return juce::Colour (v);
    if (c == "All" || c == "Favourites" || c == "Factory") return col::textDim;
    const auto h = (juce::uint32) c.toLowerCase().hashCode();
    return juce::Colour::fromHSV ((float) (h % 360u) / 360.0f, 0.55f, 0.95f, 1.0f);
}

juce::StringArray PresetLibrary::standardCategories()
{
    return { "Init", "Bass", "Lead", "Pad", "Keys", "Bells & Mallets", "Pluck & Perc", "Sequence & Arp", "Texture & Drone", "FX", "Code", "Other", "Brass", "Acoustic" };
}

juce::String PresetLibrary::categoryFor (const juce::String& n)
{
    const auto s = n.toLowerCase();
    auto has = [&s] (std::initializer_list<const char*> w) { for (auto* x : w) if (s.contains (x)) return true; return false; };
    if (has ({ "init" })) return "Init";
    if (has ({ "code", "c++", "script" })) return "Code";
    if (has ({ " fx", "effect", "reverb", "delay", "filter fx", "granular cloud", "vocoder", "chorus" }) || s.endsWith ("fx")) return "FX";
    if (has ({ "seq", "arp", "acid", "gate" })) return "Sequence & Arp";
    if (has ({ "bell", "mallet", "modal", "resonator", "chime" })) return "Bells & Mallets";
    if (has ({ "bass", "sub" })) return "Bass";
    if (has ({ "lead", "supersaw", "solo" })) return "Lead";
    if (has ({ "pad", "string", "choir", "vowel" })) return "Pad";
    if (has ({ "keys", "organ", "piano", "ep ", "sampler" })) return "Keys";
    if (has ({ "pluck", "bongo", "drum", "perc", "kick", "snare" })) return "Pluck & Perc";
    if (has ({ "drone", "texture", "wobble", "noise", "spectral" })) return "Texture & Drone";
    return "Other";
}

void PresetLibrary::scan()
{
    items.clear();
    loadHiddenFactory();
   #if ! SG_EMBEDDED_PATCH
    const auto names = SpectraGridProcessor::templateNames();
    for (int i = 0; i < names.size(); ++i)
    {
        if (hiddenFactory.count ("factory:" + names[i]) > 0) continue;   // removed from the browser by the user
        PresetInfo p;
        p.name = names[i]; p.category = categoryFor (names[i]); p.key = "factory:" + names[i];
        p.factory = true; p.templateIndex = i;
        items.push_back (p);
    }
   #endif
    // user presets: <userDir>/<Category>/<Name>.sgpatch (files directly in userDir are "User")
    if (userDir.isDirectory())
        for (const auto& f : userDir.findChildFiles (juce::File::findFiles, true, "*.sgpatch"))
        {
            PresetInfo p;
            p.name = f.getFileNameWithoutExtension();
            p.category = f.getParentDirectory() == userDir ? juce::String ("User") : f.getParentDirectory().getFileName();
            p.key = f.getFullPathName(); p.factory = false; p.file = f;
            items.push_back (p);
        }
    std::stable_sort (items.begin(), items.end(), [] (const PresetInfo& a, const PresetInfo& b)
    {
        if (a.factory != b.factory) return a.factory;
        return a.name.compareNatural (b.name) < 0;
    });
    loadFavourites();
}

const PresetInfo* PresetLibrary::find (const juce::String& key) const
{
    for (auto& p : items) if (p.key == key) return &p;
    return nullptr;
}

juce::StringArray PresetLibrary::categories() const
{
    juce::StringArray used, out;
    out.add("Mutated Presets");
    for (auto& p : items) used.addIfNotAlreadyThere (p.category);
    for (auto& c : standardCategories()) if (used.contains (c)) out.add (c);
    for (auto& c : used) if (! out.contains (c)) out.add (c);       // user-made categories
    if (userDir.isDirectory())                                       // v38: new (still empty) categories show too
        for (auto& d : userDir.findChildFiles (juce::File::findDirectories, false)) if (! out.contains (d.getFileName())) out.add (d.getFileName());
    return out;
}

void PresetLibrary::loadFavourites()
{
    favourites.clear();
    juce::StringArray lines; lines.addLines (favouritesFile.loadFileAsString());
    for (auto& l : lines) if (l.trim().isNotEmpty()) favourites.insert (l.trim());
}

void PresetLibrary::saveFavourites() const
{
    juce::StringArray lines;
    for (auto& f : favourites) lines.add (f);
    favouritesFile.getParentDirectory().createDirectory();
    favouritesFile.replaceWithText (lines.joinIntoString ("\n"));
}

void PresetLibrary::loadHiddenFactory()
{
    hiddenFactory.clear();
    juce::StringArray lines; lines.addLines (hiddenFactoryFile.loadFileAsString());
    for (auto& l : lines) if (l.trim().isNotEmpty()) hiddenFactory.insert (l.trim());
}

void PresetLibrary::saveHiddenFactory() const
{
    juce::StringArray lines;
    for (auto& k : hiddenFactory) lines.add (k);
    hiddenFactoryFile.getParentDirectory().createDirectory();
    if (lines.isEmpty()) hiddenFactoryFile.deleteFile();
    else hiddenFactoryFile.replaceWithText (lines.joinIntoString ("\n"));
}

void PresetLibrary::hideFactory (const juce::StringArray& keys)
{
    for (auto& k : keys) if (k.startsWith ("factory:")) hiddenFactory.insert (k);
    saveHiddenFactory();
}

void PresetLibrary::restoreFactory()
{
    hiddenFactory.clear();
    saveHiddenFactory();
}

void PresetLibrary::setFavourite (const juce::String& key, bool on)
{
    if (on) favourites.insert (key); else favourites.erase (key);
    saveFavourites();
}

//==============================================================================
void drawHeart (juce::Graphics& g, juce::Rectangle<float> r, bool filled, juce::Colour c)
{
    const float s = juce::jmin (r.getWidth(), r.getHeight());
    auto b = juce::Rectangle<float> (s, s * 0.9f).withCentre (r.getCentre());
    juce::Path p;
    const float x = b.getX(), y = b.getY(), w = b.getWidth(), h = b.getHeight();
    p.startNewSubPath (x + w * 0.5f, y + h);
    p.cubicTo (x + w * 0.1f, y + h * 0.68f, x - w * 0.02f, y + h * 0.28f, x + w * 0.26f, y + h * 0.08f);
    p.cubicTo (x + w * 0.4f, y - h * 0.02f, x + w * 0.5f, y + h * 0.12f, x + w * 0.5f, y + h * 0.22f);
    p.cubicTo (x + w * 0.5f, y + h * 0.12f, x + w * 0.6f, y - h * 0.02f, x + w * 0.74f, y + h * 0.08f);
    p.cubicTo (x + w * 1.02f, y + h * 0.28f, x + w * 0.9f, y + h * 0.68f, x + w * 0.5f, y + h);
    p.closeSubPath();
    if (filled) { g.setColour (c); g.fillPath (p); }
    else { g.setColour (c.withAlpha (0.55f)); g.strokePath (p, juce::PathStrokeType (1.3f)); }
}

//==============================================================================
PresetBrowser::PresetBrowser (SpectraGridProcessor& p) : proc (p)
{
    catW = toolchain::settings().getIntValue ("uiPresetCategoryWidth", 200);
    addAndMakeVisible (catSplit);
    catSplit.setTooltip ("Drag to resize the categories (double-click resets)");
    catSplit.onDrag = [this] (int dx) { catW = catArea.getWidth() + dx; resized(); repaint(); };
    catSplit.onEnd = [this] { toolchain::settings().setValue ("uiPresetCategoryWidth", catW); toolchain::settings().saveIfNeeded(); };
    catSplit.onDoubleClick = [this] { catW = 200; catSplit.onEnd(); resized(); repaint(); };
    addAndMakeVisible (search);
    search.setTextToShowWhenEmpty ("Search name or category...", col::textDim);
    search.onTextChange = [this] { applyFilter(); };
    search.onReturnKey = [this] { if (auto* i = selectedInfo()) load (*i); };
    addAndMakeVisible (list);
    list.setRowHeight (30);
    list.onZoomWheel = [this] (float d) { zoomText (d); };
    list.setMultipleSelectionEnabled (true);
        list.enableMarquee = true;
    list.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff151a22));
    list.setOutlineThickness (0);
    for (auto* b : { &loadBtn, &saveBtn, &saveOverBtn, &deleteBtn, &folderBtn, &closeBtn, &mutatorBtn, &randomBtn })
    { b->setLookAndFeel (&infoLook); addAndMakeVisible (*b); }
   #if SG_EMBEDDED_PATCH
    mutatorBtn.setVisible (false);
   #endif
    mutatorBtn.onClick = [this] { if(mutatorBusy) { mutatorCancel.store(true); mutatorBtn.setButtonText("Stopping..."); } else showMutator(); };
    randomBtn.setTooltip ("Load a random preset from the list shown (search and category filters apply)");
    randomBtn.onClick = [this]
    {
        if (shown.empty()) return;
        static juce::Random rnd;
        int row = rnd.nextInt ((int) shown.size());
        if (shown.size() > 1 && row == list.getSelectedRow()) row = (row + 1) % (int) shown.size();   // always something new
        list.selectRow (row);
        list.scrollToEnsureRowIsOnscreen (row);
        loadRow (row);
    };
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    loadBtn.onClick = [this] { if (auto* i = selectedInfo()) load (*i); };
    saveBtn.setTooltip ("Save the current patch in " + library.userDir.getFullPathName());
    saveBtn.onClick = [this] { showSaveDialog(); };
    infoLine.setLookAndFeel (&infoLook);
    addAndMakeVisible (infoLine);
    infoLine.setColour (juce::Label::textColourId, col::textDim);
    infoLine.setJustificationType (juce::Justification::centredLeft);
    infoLine.setMinimumHorizontalScale (1.0f);
    infoLine.setBorderSize (juce::BorderSize<int> (0, 6, 0, 6));
    saveOverBtn.setTooltip ("Save over the current user preset");
    saveOverBtn.onClick = [this]
    {
        if (auto* cur = library.find (library.currentKey); cur && ! cur->factory) saveAs (cur->name, cur->category);
        else showSaveDialog();
    };
    deleteBtn.onClick = [this]
    {
        // v29.27: one path for any selection - user presets go to the trash, factory presets are
        // removed from the browser (they stay in the app; "Restore factory presets" brings them back)
        juce::Array<juce::File> files;
        juce::StringArray factoryKeys;
        for (int row = 0; row < (int) shown.size(); ++row)
            if (list.isRowSelected (row))
            {
                const auto& entry = library.all()[(size_t) shown[(size_t) row]];
                if (entry.factory) factoryKeys.add (entry.key); else files.add (entry.file);
            }
        if (files.isEmpty() && factoryKeys.isEmpty()) return;

        juce::String what;
        if (! files.isEmpty())       what << (files.size() == 1 ? juce::String ("1 user preset") : juce::String (files.size()) + " user presets") << " will be moved to the trash.";
        if (! factoryKeys.isEmpty()) what << (what.isEmpty() ? "" : "\n") << (factoryKeys.size() == 1 ? juce::String ("1 factory preset") : juce::String (factoryKeys.size()) + " factory presets")
                                          << " will be removed from the browser (right-click a category > Restore factory presets brings them back).";
        juce::Component::SafePointer<PresetBrowser> safe (this);
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete presets", what, "Delete", "Cancel", this,
            juce::ModalCallbackFunction::create ([safe, files, factoryKeys] (int r)
        {
            if (safe == nullptr || r != 1) return;
            juce::StringArray failed;
            for (const auto& f : files) if (f.existsAsFile() && ! f.moveToTrash()) failed.add (f.getFullPathName());
            if (! factoryKeys.isEmpty()) safe->library.hideFactory (factoryKeys);
            safe->list.deselectAllRows();
            safe->refresh();
            if (! failed.isEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not move some presets to trash", failed.joinIntoString ("\n"));
        }));
    };
    folderBtn.onClick = [this] { library.userDir.createDirectory(); library.userDir.revealToUser(); };
    setWantsKeyboardFocus (true);
    refresh();
}

PresetBrowser::~PresetBrowser()
{
    mutatorCancel.store(true);
    if (mutatorWorker.joinable()) mutatorWorker.join();
    for (auto* b : { &loadBtn, &saveBtn, &saveOverBtn, &deleteBtn, &folderBtn, &closeBtn, &mutatorBtn, &randomBtn })
        b->setLookAndFeel (nullptr);
    infoLine.setLookAndFeel (nullptr);
}

void PresetBrowser::visibilityChanged() { if (isVisible()) { refresh(); search.grabKeyboardFocus(); } }

void PresetBrowser::refresh()
{
    library.scan();
    applyFilter();
}

void PresetBrowser::applyFilter()
{
    selectionAnchor = -1;
    shown.clear();
    const auto q = search.getText().trim().toLowerCase();
    juce::StringArray words; words.addTokens (q, " ", "\"");
    words.removeEmptyStrings();
    const auto& all = library.all();
    for (int i = 0; i < (int) all.size(); ++i)
    {
        const auto& p = all[(size_t) i];
        if (category == "Favourites" && ! library.isFavourite (p.key)) continue;
        if (category == "Factory" && ! p.factory) continue;
        if (category == "User" && p.factory) continue;
        if (category != "All" && category != "Favourites" && category != "Factory" && category != "User" && p.category != category) continue;
        bool ok = true;
        const auto hay = (p.name + " " + p.category + (p.factory ? " factory" : " user")).toLowerCase();
        for (auto& w : words) if (! hay.contains (w)) { ok = false; break; }
        if (ok) shown.push_back (i);
    }
    list.updateContent();
    // keep the current preset selected when it is in the list
    int sel = -1;
    for (int r = 0; r < (int) shown.size(); ++r) if (all[(size_t) shown[(size_t) r]].key == library.currentKey) sel = r;
    if (sel >= 0) list.selectRow (sel, true, true); else list.deselectAllRows();
    resized();
    repaint();
}

const PresetInfo* PresetBrowser::selectedInfo() const
{
    const int r = list.getSelectedRow();
    if (r < 0 || r >= (int) shown.size()) return nullptr;
    return &library.all()[(size_t) shown[(size_t) r]];
}

bool PresetBrowser::load (const PresetInfo& info)
{
    bool ok = false;
    if (info.factory) { proc.pushUndo ("load preset"); proc.loadTemplate (info.templateIndex); ok = true; }
    else ok = proc.loadPatchFile (info.file);
    if (! ok) return false;
    library.currentKey = info.key;
    {
        const juce::ScopedLock sl (proc.patchLock);
        proc.patch.name = info.name.toStdString();
    }
    ++proc.patchVersion;
    if (onLoaded) onLoaded();
    list.repaint();
    return true;
}

bool PresetBrowser::saveAs (const juce::String& nameIn, const juce::String& cat)
{
    const auto name = juce::File::createLegalFileName (nameIn.trim());
    if (name.isEmpty()) return false;
    const auto c = juce::File::createLegalFileName (cat.trim().isEmpty() ? juce::String ("User") : cat.trim());
    auto dir = c == "User" ? library.userDir : library.userDir.getChildFile (c);
    if (! dir.createDirectory()) return false;
    {
        const juce::ScopedLock sl (proc.patchLock);
        proc.patch.name = nameIn.trim().toStdString();
    }
    auto f = dir.getChildFile (name + ".sgpatch");
    if (! proc.savePatchFile (f)) return false;
    library.scan();
    library.currentKey = f.getFullPathName();
    applyFilter();
    ++proc.patchVersion;
    return true;
}

bool PresetBrowser::deletePreset (const PresetInfo& info)
{
    if (info.factory || ! info.file.existsAsFile()) return false;
    if (! info.file.moveToTrash()) return false;
    library.setFavourite (info.key, false);
    if (library.currentKey == info.key) library.currentKey = {};
    refresh();
    return true;
}

void PresetBrowser::step (int delta)
{
    if (library.all().empty()) library.scan();
    if (shown.empty()) applyFilter();
    if (shown.empty()) return;
    int at = -1;
    for (int r = 0; r < (int) shown.size(); ++r) if (library.all()[(size_t) shown[(size_t) r]].key == library.currentKey) at = r;
    const int n = (int) shown.size();
    const int next = at < 0 ? (delta > 0 ? 0 : n - 1) : ((at + delta) % n + n) % n;
    const auto info = library.all()[(size_t) shown[(size_t) next]];
    load (info);
    list.selectRow (next, true, true);
}

juce::String PresetBrowser::currentName() const
{
    if (auto* p = library.find (library.currentKey)) return p->name;
    return juce::String (proc.patch.name);
}

#if ! SG_EMBEDDED_PATCH
void PresetBrowser::showMutator(int initialCategory)
{

    if (mutatorBusy) { mutatorCancel.store(true); mutatorBtn.setButtonText("Stopping..."); return; }
    if (mutatorDialogOpen) return;
    mutatorDialogOpen=true;
    auto* form = new MutatorForm(juce::jlimit(.75f,2.f,textScale),initialCategory);
    juce::Component::SafePointer<PresetBrowser> safe(this);
    form->generate.onClick=[safe,form]{
        if(safe==nullptr)return;
        const int mode=form->mode.getSelectedId(), cat=form->selectedCategory(), complexity=form->complexity.getSelectedId()-1;
        const int character=form->character.getSelectedId()-1, intelligence=form->neural.getSelectedId(), backend=form->backend.getSelectedId();
        const bool pitch=form->pitch.getSelectedId()==1;
        const int algorithm=0;
        if(auto* w=form->findParentComponentOfClass<juce::DialogWindow>())w->exitModalState(1);
        safe->runMutator(mode,cat,complexity,complexity==0?.25f:complexity==2?.55f:.4f,(unsigned)juce::Random::getSystemRandom().nextInt(),character,5,pitch,true,intelligence,backend,algorithm);
    };
    juce::DialogWindow::LaunchOptions o; o.content.setOwned(form);o.dialogTitle="Preset Mutator";o.dialogBackgroundColour=col::panel;o.componentToCentreAround=getTopLevelComponent();o.escapeKeyTriggersCloseButton=true;o.useNativeTitleBar=false;o.resizable=true;auto* dialog=o.launchAsync();
    if(dialog==nullptr){mutatorDialogOpen=false;return;}
    dialog->setResizeLimits(320,220,1600,1600);
    juce::ModalComponentManager::getInstance()->attachCallback(dialog,juce::ModalCallbackFunction::create([safe](int){if(safe!=nullptr)safe->mutatorDialogOpen=false;}));
}

void PresetBrowser::runMutator (int mode, int cat, int complexity, float strength, unsigned seed, int character, int budget, bool preservePitch, bool macros, int intelligence, int backend, int algorithm)
{
    if (mutatorBusy) return;
    if (!archiveMutated()) { juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Mutated Presets","Could not archive the previous graph. Generation was not started."); return; }
    ++noticeEpoch; notice.reset(); rateMutator={};
    mutatorBusy = true; mutatorCancel.store(false); mutatorBtn.setButtonText ("Cancel search");
    auto original = proc.patchToString();
    juce::Component::SafePointer<PresetBrowser> safe (this);
    // Independent patch instances: never render or mutate the live audio graph.
    if (mutatorWorker.joinable()) mutatorWorker.join();
    mutatorWorker = std::thread ([this, safe, original, mode, cat, complexity, strength, seed, character, budget, preservePitch, macros, intelligence, backend, algorithm] {
        juce::String best; double score = -1; sg::mutator::Result metrics;
        sg::mutator::NeuralRanker::Features bestFeatures{};
        int accepted=0, tested=0, proposed=0, learned=0, recalled=0; float predictionError=0; bool incompatibleFamily=false;
        std::vector<std::pair<double,juce::String>> pool;
        sg::mutator::GpuRanker gpu;
        try {
            const auto originalGraph=mutatorGraphSignature(original);
            std::mt19937 rng (seed); sg::mutator::Options options {cat, complexity, strength, seed, preservePitch, character, macros, algorithm};
            const bool neural=intelligence!=2;
            sg::mutator::NeuralCommittee net(seed);
            sg::mutator::NeuralRanker preference(seed+91); bool hasPreference=false;
            auto memory=mutatorMemoryDirectory(cat).getChildFile("replay.txt");
            // Serialize persistent sessions across plugin instances in this process.
            static std::mutex memoryMutex;
            std::unique_lock<std::mutex> memoryLock(memoryMutex,std::defer_lock);
            const bool persistent=neural&&intelligence!=5&&memoryLock.try_lock();
            if(persistent&&memory.existsAsFile()&&memory.getSize()<2000000)net.restore(memory.loadFileAsString().toStdString());
            auto weights=memory.getSiblingFile("weights.txt");
            auto ratings=memory.getSiblingFile("preferences.txt");
            if(persistent&&ratings.existsAsFile()&&ratings.getSize()<100000){std::istringstream stream(ratings.loadFileAsString().toStdString());sg::mutator::NeuralRanker::Features x;float y;while(stream>>y){bool ok=y==0||y==1;for(auto& v:x){if(!(stream>>v)||!std::isfinite(v)||v<0||v>1){ok=false;break;}}if(!ok)break;preference.observe(x,y);}hasPreference=preference.samples.size()>=4 && std::any_of(preference.samples.begin(),preference.samples.end(),[](auto& a){return a.y==0;}) && std::any_of(preference.samples.begin(),preference.samples.end(),[](auto& a){return a.y==1;});if(hasPreference)preference.train(12);}

            if(persistent&&weights.existsAsFile()&&weights.getSize()<100000)net.loadCheckpoint(weights.loadFileAsString().toStdString());
            recalled=(int)net.samples.size();
            for (int i=0; i<(budget==5?256:budget==1?8:budget==4?128:budget==3?64:24) && !mutatorCancel.load() && !incompatibleFamily; ++i) {
                juce::String proposal;
                std::vector<juce::String> graphs; std::vector<sg::mutator::NeuralRanker::Features> descriptors;
                const int proposals=neural && net.samples.size()>=8 && i%4!=0 ? 24 : 1;
                for(int attempt=0;attempt<proposals;++attempt){
                sg::Patch candidate;
                if (mode==2 || mode==4 || (mode==3 && !pool.empty() && i%3!=0)) {
                    auto xml=juce::parseXML(mode==3 ? pool[rng()%pool.size()].second : original);
                    const bool compatible=xml&&sgio::patchFromXml(*xml,candidate)&&sg::mutator::matchesType(candidate,options);
                    if(!compatible) {
                        if(sg::mutator::isNewFamily(cat)&&(mode==2||mode==4)) { incompatibleFamily=true; break; }
                        continue;
                    } else {
                        // Never execute user code or hosted plug-ins during an offline search.
                        bool allowed=true; for(auto& n:candidate.nodes) if(n.node->spec.cat==sg::Category::Plugin || n.type.find("code")!=std::string::npos || n.type.find("cpp")!=std::string::npos || n.type.find("script")!=std::string::npos || n.type=="group") allowed=false;
                        if(!allowed) continue;
                        if(mode==2) sg::mutator::vary(candidate,options,rng); else { sg::mutator::mutateGraph(candidate,options,rng);
                            if(mode==3&&pool.size()>1&&i%2==0){sg::Patch donor;auto dx=juce::parseXML(pool[rng()%pool.size()].second);if(dx&&sgio::patchFromXml(*dx,donor)){sg::mutator::crossover(candidate,donor,options,rng);if(strength>.25f)sg::mutator::topologyCrossover(candidate,donor,rng);}}
                        }
                        if(!sg::mutator::prepareFamilyVariation(candidate,options,rng))continue;
                    }
                } else if (!sg::mutator::generate(candidate,options,rng)) continue;
                ++proposed; auto xml=sgio::patchToXml(candidate);
                auto serialized=xml->toString();
                if(mutatorGraphSignature(serialized)==originalGraph) continue;
                graphs.push_back(serialized);descriptors.push_back(sg::mutator::describe(candidate,options));
                }
                if(!graphs.empty()){auto ranks=neural?gpu.rank(net,descriptors,intelligence==3?2:intelligence==4?0:1,(backend==1&&descriptors.size()<8)?2:backend,[this]{return mutatorCancel.load();}):std::vector<float>(graphs.size());if(hasPreference)for(size_t k=0;k<ranks.size();++k)ranks[k]+=.15f*preference.predict(descriptors[k]);proposal=graphs[std::distance(ranks.begin(),std::max_element(ranks.begin(),ranks.end()))];}
                if(proposal.isEmpty()||mutatorCancel.load())continue;
                sg::Patch candidate; auto xml=juce::parseXML(proposal); if(!xml||!sgio::patchFromXml(*xml,candidate))continue;
                auto features=sg::mutator::describe(candidate,options);
                ++tested; auto m=sg::mutator::validate(candidate,options,&mutatorCancel);
                if(m.ok) {
                    sg::Patch check; if(!sgio::patchFromXml(*xml,check))m.ok=false;
                    else {auto second=sg::mutator::validate(check,options,&mutatorCancel,72,44100);m.ok=second.ok;if(m.ok){m.score=std::min(m.score,second.score);m.cpu=std::max(m.cpu,second.cpu);m.peak=std::max(m.peak,second.peak);}}
                }
                if(neural&&!mutatorCancel.load()){net.observe(features,m.ok?float(m.score):0.f);gpu.train(net,backend,[this]{return mutatorCancel.load();});++learned;}
                if(m.ok){++accepted; pool.emplace_back(m.score,xml->toString()); std::stable_sort(pool.begin(),pool.end(),[](const auto& a,const auto& b){return a.first>b.first;}); if(pool.size()>32)pool.pop_back();}
                double utility=m.score+(hasPreference?.15*preference.predict(features):0.0);
                if(m.ok && utility>score){score=utility;metrics=m;best=xml->toString();bestFeatures=features;}
            }
            predictionError=net.error;
            if(persistent&&learned>0&&memory.getParentDirectory().createDirectory().wasOk()){memory.replaceWithText(juce::String::fromUTF8(net.serialize().c_str()));weights.replaceWithText(juce::String::fromUTF8(net.checkpoint().c_str()));}
        } catch (...) { best.clear(); }
        juce::MessageManager::callAsync ([safe, original, best, metrics, seed, mode, cat, accepted, tested, proposed, learned, recalled, predictionError, bestFeatures, intelligence, incompatibleFamily, gpuStatus=juce::String(gpu.status), gpuRows=gpu.gpuRows, trainedRows=gpu.trainedRows, cancelled=mutatorCancel.load()] {
            if(safe==nullptr)return;
            safe->mutatorBusy=false; safe->mutatorBtn.setEnabled(true); safe->mutatorBtn.setButtonText("Preset Mutator");
            if(cancelled || safe->mutatorCancel.load())return;
            if(best.isEmpty() || safe->proc.patchToString()!=original) {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,"Intelligent Mutator",best.isEmpty()?(incompatibleFamily?"Load a compatible family patch or select Generator first.":"No different candidate passed the offline test. Try Generator mode or unlock mutable parameters."):"Current patch changed during generation; result discarded."); return;
            }
            safe->proc.pushUndo("Intelligent Mutator");
            if(!safe->proc.patchFromString(best) || !safe->proc.getReport().ok ||
               mutatorGraphSignature(safe->proc.patchToString())==mutatorGraphSignature(original)) {
                safe->proc.patchFromString(original);
                safe->proc.finishUndoEdit();
                if(safe->onLoaded)safe->onLoaded();
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Preset Mutator","The candidate did not produce a different, compilable live graph. Original restored.");
                return;
            }
            {const juce::ScopedLock lock(safe->proc.patchLock); safe->proc.patch.name=std::string(sg::mutator::familyName(cat))+" "+((mode==2||mode==4)?"Mutation ":"Generated ")+std::to_string(seed);}
            safe->library.currentKey.clear(); safe->proc.needsArrange=(mode!=2); ++safe->proc.patchVersion;
            if(safe->onLoaded)safe->onLoaded(); safe->resized(); safe->repaint();
            auto summary = gpuStatus+" | GPU candidates: "+juce::String((int)gpuRows)+" | GPU training rows: "+juce::String((int)trainedRows)+" | Proposed: "+juce::String(proposed)+" | Recalled: "+juce::String(recalled)+" | Prediction MSE (EMA): "+juce::String(predictionError,5)+" | Neural training samples: "+juce::String(learned)+" | Accepted: "+juce::String(accepted)+" / "+juce::String(tested)+" | Brightness: "+juce::String(metrics.brightness,3)+" | Stereo: "+juce::String(metrics.stereo,3)+" | DC: "+juce::String(metrics.dc,4)+" | RMS: "+juce::String(metrics.rms,4)+" | Peak: "+juce::String(metrics.peak,4)+" | Render / audio time: "+juce::String(metrics.cpu,3);
            safe->proc.mutatorDiagnostics = summary;
            safe->generatedName=juce::String(safe->proc.patch.name);
            auto loaded=safe->proc.patchToString();
            safe->generatedSnapshot=loaded;
            if(!safe->archiveMutated()) {
                safe->showNotice("SAVE FAILED", "Graph generated, but preset could not be saved.", "Undo", "Retry Save",
                    [safe,loaded]{if(safe!=nullptr&&safe->proc.patchToString()==loaded){safe->proc.undo();safe->generatedSnapshot.clear();if(safe->onLoaded)safe->onLoaded();}},
                    [safe]{if(safe!=nullptr&&!safe->archiveMutated())juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,"Preset Mutator","Could not save generated preset.");});
                return;
            }
            const auto epoch=++safe->noticeEpoch;
            safe->showNotice("SUCCESS", (gpuRows>0 || trainedRows>0) ? "Generated by CPU + GPU" : "Generated by CPU", "Undo", "Save Preset",
                [safe,loaded]{if(safe!=nullptr&&safe->proc.patchToString()==loaded){safe->proc.undo();safe->generatedSnapshot.clear();++safe->noticeEpoch;if(safe->onLoaded)safe->onLoaded();}},
                [safe]{if(safe!=nullptr)safe->archiveMutated();});
            if(intelligence==2||intelligence==5)return;
            safe->rateMutator=[safe,bestFeatures,loaded,cat](bool liked){
                if(safe==nullptr||safe->proc.patchToString()!=loaded)return;
                auto file=mutatorMemoryDirectory(cat).getChildFile("preferences.txt");
                if(!file.getParentDirectory().createDirectory().wasOk())return;
                std::ostringstream row;row<<(liked?1:0);for(float v:bestFeatures)row<<' '<<v;row<<'\n';
                if(file.getSize()<95000&&file.appendText(juce::String::fromUTF8(row.str().c_str()))){safe->rateMutator={};}
            };
            juce::Timer::callAfterDelay(60000,[safe,loaded,epoch]{
                if(safe==nullptr||safe->noticeEpoch!=epoch||safe->proc.patchToString()!=loaded||!safe->rateMutator)return;
                safe->showNotice("How do you like this sound?","Help improve future generations.",juce::String::fromUTF8("👍"),juce::String::fromUTF8("👎"),
                    [safe]{if(safe!=nullptr&&safe->rateMutator){auto rate=safe->rateMutator;rate(true);}},[safe]{if(safe!=nullptr&&safe->rateMutator){auto rate=safe->rateMutator;rate(false);}});
            });
        });
    });
}

#else
void PresetBrowser::showMutator(int) {}
#endif

bool PresetBrowser::archiveMutated()
{
    if(generatedSnapshot.isEmpty()||juce::String(proc.patch.name)!=generatedName)return true;
    auto dir=library.userDir.getChildFile("Mutated Presets");if(!dir.createDirectory().wasOk())return false;
    auto snapshot=proc.patchToString();
    for(auto& f:dir.findChildFiles(juce::File::findFiles,false,"*.sgpatch"))if(f.loadFileAsString()==snapshot)return true;
    auto f=dir.getNonexistentChildFile(juce::File::createLegalFileName(generatedName),".sgpatch",false);
    if(!f.replaceWithText(snapshot))return false;
    refresh();return true;
}
void PresetBrowser::showNotice(juce::String title,juce::String detail,juce::String a,juce::String b,std::function<void()> one,std::function<void()> two)
{
    auto* host=getParentComponent();if(host==nullptr)return;
    juce::Component::SafePointer<PresetBrowser> safe(this);
    auto dismiss=[safe]{juce::MessageManager::callAsync([safe]{if(safe!=nullptr)safe->notice.reset();});};
    const auto sc=juce::jlimit(.75f,2.f,textScale);
    // Keep controls on screen even in a small host window.
    const auto area=host->getLocalBounds().reduced(12);
    const auto fit=juce::jmin(sc, area.getHeight()/132.f, area.getWidth()/320.f);
    notice=std::make_unique<MutatorNotice>(title,detail,a,b,[one,dismiss]{one();dismiss();},[two,dismiss]{two();dismiss();},dismiss,juce::jmax(.1f,fit));
    host->addAndMakeVisible(*notice);
    notice->setBounds(area.withHeight(juce::jmin(area.getHeight(),juce::roundToInt(132*fit))).removeFromRight(juce::jmin(area.getWidth(),juce::roundToInt(460*fit))));
    notice->toFront(false);
}

void PresetBrowser::showSaveDialog()
{
    saveWindow = std::make_unique<juce::AlertWindow> ("Save preset", "Saved to your user presets (" + library.userDir.getFullPathName() + ")", juce::MessageBoxIconType::NoIcon, this);
    saveWindow->addTextEditor ("name", currentName().isEmpty() ? juce::String ("My preset") : currentName(), "Name");
    juce::StringArray cats = PresetLibrary::standardCategories();
    cats.removeString ("Init");
    cats.insert (0, "User");
    // v29.27: categories the user created before (folders in the user preset dir) are listed too,
    // so they can be picked again instead of retyped (a typo would create a second folder).
    if (library.userDir.isDirectory())
    {
        juce::StringArray own;
        for (const auto& d : library.userDir.findChildFiles (juce::File::findDirectories, false))
            if (d.getFileName() != "Mutated Presets" && ! cats.contains (d.getFileName(), true))
                own.add (d.getFileName());
        own.sortNatural();
        cats.addArray (own);
    }
    saveWindow->addComboBox ("cat", cats, "Category");
    if (auto* cb = saveWindow->getComboBoxComponent ("cat"))
    {
        cb->setEditableText (true);
        juce::String initial;
        if (auto* cur = library.find (library.currentKey); cur != nullptr && ! cur->factory && cur->category != "Mutated Presets")
            initial = cur->category;                                  // re-saving a user preset keeps its category
        if (initial.isEmpty())
        {
            const auto guess = PresetLibrary::categoryFor (currentName());
            initial = guess == "Other" || guess == "Init" ? juce::String ("User") : guess;
        }
        cb->setText (initial, juce::dontSendNotification);
    }
    saveWindow->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    saveWindow->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    saveWindow->enterModalState (true, juce::ModalCallbackFunction::create ([this] (int r)
    {
        if (r == 1 && saveWindow != nullptr)
        {
            const auto nm = saveWindow->getTextEditorContents ("name");
            juce::String cat = "User";
            if (auto* cb = saveWindow->getComboBoxComponent ("cat"))
            {
                cat = cb->getText().trim();
                if (cat.isEmpty()) cat = "User";
                for (int i = 0; i < cb->getNumItems(); ++i)              // "cinematic" -> existing "Cinematic"
                    if (cb->getItemText (i).equalsIgnoreCase (cat)) { cat = cb->getItemText (i); break; }
            }
            const auto existing = library.userDir.getChildFile (cat == "User" ? juce::String() : juce::File::createLegalFileName (cat))
                                      .getChildFile (juce::File::createLegalFileName (nm) + ".sgpatch");
            if (existing.existsAsFile())
            {
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Replace preset", "\"" + nm + "\" already exists. Replace it?",
                                                    "Replace", "Cancel", this, juce::ModalCallbackFunction::create ([this, nm, cat] (int q) { if (q == 1) saveAs (nm, cat); }));
            }
            else saveAs (nm, cat);
        }
        saveWindow.reset();
    }), false);
}

//------------------------------------------------------------------------------
void PresetBrowser::resized()
{
    const ScopedTextScale sts (textScale);
    const auto width = [] (float size, const juce::String& label)
    { return juce::GlyphArrangement::getStringWidthInt (uiFont (size, true), label); };
    const int rh = juce::jmax (30, juce::roundToInt (uiFont (14.0f, true).getHeight()) + 12);
    if (rh != list.getRowHeight()) { list.setRowHeight (rh); list.updateContent(); }
    auto r = getLocalBounds().reduced (10);
    titleW = width (16, "Presets") + 10;
    // Keep button order identical on a single row and when wrapping.
    const int rowH = juce::jmax (30, juce::roundToInt (uiFont (14).getHeight()) + 12);
    search.setFont (uiFont (13.5f));
    const int gap = 4;
    const std::array<juce::TextButton*, 8> buttons { &mutatorBtn, &randomBtn, &loadBtn, &saveBtn,
                                                     &folderBtn, &saveOverBtn, &deleteBtn, &closeBtn };
    auto buttonWidth = [&] (juce::TextButton& b)
    {
        const auto label = &b == &mutatorBtn ? juce::String ("Preset Mutator") : b.getButtonText();
        return juce::jmax (48, width (13.5f, label) + 18);
    };
    int total = 0;
    for (auto* b : buttons) if (b->isVisible()) total += buttonWidth (*b) + gap;
    topArea = r.removeFromTop (rowH);
    auto t = topArea.withTrimmedLeft (titleW + 6);
    const int searchMin = width (13.5f, "Search name or category...") + 18;
    if (t.getWidth() >= total + searchMin)
        search.setBounds (t.removeFromLeft (t.getWidth() - total).reduced (0, 2));
    else
    {
        search.setBounds (t.reduced (0, 2));
        t = r.removeFromTop (rowH);
    }
    for (auto* b : buttons)
    {
        if (! b->isVisible()) continue;
        const int w = buttonWidth (*b);
        if (t.getWidth() < w + gap && t.getWidth() != r.getWidth())
            t = r.removeFromTop (rowH);
        t.removeFromLeft (gap);
        b->setBounds (t.removeFromLeft (w).reduced (0, 2));
    }
    r.removeFromTop (4);
    juce::StringArray cats { "All", "Favourites", "Factory", "User" };
    for (auto& x : library.categories()) if (! cats.contains (x)) cats.add (x);
    countW = width (11, juce::String ((int) library.all().size())) + 12;
    int longest = 0;
    for (auto& x : cats) longest = juce::jmax (longest, width (13, x));
    int sidebar = juce::jmax (catW, longest + countW + 52);
    catArea = r.removeFromLeft (juce::jmin (sidebar, r.getWidth() / 3));
    catSplit.setBounds (r.removeFromLeft (10).withSizeKeepingCentre (6, r.getHeight()));
    infoArea = r.removeFromBottom (juce::roundToInt (uiFont (12.0f).getHeight()) + 8);
    infoLine.setFont (uiFont (12.0f));
    infoLine.setBounds (infoArea);
    updateInfoLine();
    r.removeFromBottom (3);
    sourceW = juce::jmin (r.getWidth() / 4, width (10.5f, "FACTORY") + 40);
    categoryW = juce::jmin (r.getWidth() / 3, longest + 48);
    listHeader = r.removeFromTop (juce::jmax (26, juce::roundToInt (uiFont (10.5f).getHeight()) + 10));               // NAME | CATEGORY | SOURCE column titles
    listCard = listHeader.getUnion (r);
    list.setBounds (r.reduced (1, 0).withTrimmedBottom (1));
    // category buttons
    catAreas.clear();
    auto c = catArea.reduced (6);
    const int catH = juce::jmax (26, juce::roundToInt (uiFont (13).getHeight()) + 7);
    const int visible = juce::jmax (1, c.getHeight() / catH);
    catOffset = juce::jlimit (0, juce::jmax (0, cats.size() - visible), catOffset);
    for (int i = catOffset; i < cats.size() && i < catOffset + visible; ++i)
        catAreas.push_back ({ cats[i], c.removeFromTop (catH) });
    const auto* cur = library.find (library.currentKey);
    saveOverBtn.setEnabled (cur != nullptr && ! cur->factory);
    deleteBtn.setEnabled (list.getNumSelectedRows() > 0);           // v29.27: factory presets can be removed too
}

void PresetBrowser::paint (juce::Graphics& g)
{
    const ScopedTextScale sts (textScale);
    g.fillAll (col::bg);
    g.setColour (col::text); g.setFont (uiFont (16.0f, true));
    g.drawText ("Presets", topArea.withWidth (titleW), juce::Justification::centredLeft);
    // two clearly separated columns: categories card | presets card with a column header
    g.setColour (col::panel); g.fillRoundedRectangle (catArea.toFloat(), 6.0f);
    g.setColour (juce::Colour (0xff151a22)); g.fillRoundedRectangle (listCard.toFloat(), 6.0f);
    {
        auto h = listHeader;
        g.setColour (col::panel); g.fillRoundedRectangle (h.toFloat().reduced (1.0f), 5.0f);
        g.setColour (juce::Colour (0xff303a45)); g.fillRect (h.getX(), h.getBottom() - 1, h.getWidth(), 1);
        g.setColour (juce::Colour (0xff9ba9b9)); g.setFont (uiFont (10.5f, true));
        h = h.withX (list.getX()).withWidth (list.getVisibleContentWidth());
        auto source = h.removeFromRight (sourceW);
        auto cat = h.removeFromRight (categoryW);
        g.drawFittedText ("NAME", h.withTrimmedLeft (40), juce::Justification::centredLeft, 1);
        g.drawFittedText ("CATEGORY", cat.reduced (10, 0), juce::Justification::centredLeft, 1);
        g.drawFittedText ("SOURCE", source, juce::Justification::centred, 1);
    }
    const auto& all = library.all();
    for (auto& [name, a] : catAreas)
    {
        if (name == "__new__")
        {
            g.setColour (col::accent.withAlpha (0.9f)); g.setFont (uiFont (12.5f, true));
            g.drawText ("+  New category", a.reduced (8, 0), juce::Justification::centredLeft);
            continue;
        }
        int count = 0;
        for (auto& p : all)
            if (name == "All" || (name == "Favourites" && library.isFavourite (p.key)) || (name == "Factory" && p.factory)
                || (name == "User" && ! p.factory) || p.category == name) ++count;
        const bool on = name == category;
        if (on) { g.setColour (presetCategoryColour (name).withAlpha (0.22f)); g.fillRoundedRectangle (a.toFloat(), 4.0f); }
        auto row = a.reduced (8, 0);
        if (name == "Favourites") { drawHeart (g, row.removeFromLeft (16).toFloat().reduced (0, 7), true, kHeart); row.removeFromLeft (6); }
        else if (name != "All" && name != "Factory")             // v39: colour-coded categories
        {
            const auto dot = row.removeFromLeft (12).toFloat().withSizeKeepingCentre (8.0f, 8.0f);
            g.setColour (presetCategoryColour (name)); g.fillEllipse (dot);
            row.removeFromLeft (6);
        }
        g.setColour (on ? col::text : col::textDim); g.setFont (uiFont (13.0f, on));
        auto countBox = row.removeFromRight (countW);
        g.drawFittedText (name, row, juce::Justification::centredLeft, 1);
        g.setFont (uiFont (11.0f)); g.setColour (col::textDim);
        g.drawText (juce::String (count), countBox, juce::Justification::centredRight);
    }
    g.setColour (col::outline);
    g.drawHorizontalLine (infoArea.getY(), (float)infoArea.getX(), (float)infoArea.getRight());
}

void PresetBrowser::updateInfoLine()
{
    auto summary = juce::String ((int) shown.size()) + " presets";
    auto detail = juce::String ("Double-click or Enter to load; click the heart to add to Favourites.");
    if (auto* p = selectedInfo())
    {
        summary += "  |  " + p->name + "  |  " + p->category + "  |  " + (p->factory ? juce::String ("Factory") : juce::String ("User"));
        if (! p->factory) detail = p->file.getFullPathName() + "\n" + detail;
    }
    infoLine.setText (summary, juce::dontSendNotification);
    infoLine.setTooltip (summary + "\n" + detail);
}

void PresetBrowser::paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel)
{
    const ScopedTextScale sts (textScale);
    if (row < 0 || row >= (int) shown.size()) return;
    const auto& p = library.all()[(size_t) shown[(size_t) row]];
    const bool current = p.key == library.currentKey;
    const auto cc = presetCategoryColour (p.category);
    if (sel) drawBrowserSelection (g, w, h, cc);
    else if (row % 2) { g.setColour (juce::Colours::white.withAlpha (0.02f)); g.fillRect (0, 0, w, h); }
    g.setColour (juce::Colour (0xff303a45).withAlpha (0.6f));                 // column separators (match the header)
    const int catX = w - sourceW - categoryW;
    for (int x : { catX, w - sourceW }) g.fillRect (x, 4, 1, h - 8);
    g.fillRect (0, h - 1, w, 1);
    drawHeart (g, heartArea (w, h).toFloat().reduced (6.0f, 8.0f), library.isFavourite (p.key), kHeart);
    g.setColour (current && ! sel ? cc : col::text); g.setFont (uiFont (14.0f, current || sel));
    g.drawFittedText (p.name, 40, 0, juce::jmax (1, catX - 48), h, juce::Justification::centredLeft, 1, 0.8f);   // v70: shrinks a little before it truncates
    {   // v39: category chip in its colour
        g.setFont (uiFont (11.5f, true));
        const int cw = juce::jmin (categoryW - 20, juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), p.category) + 18);
        const auto chip = juce::Rectangle<int> (catX + 10, 4, cw, h - 8).toFloat();
        g.setColour (cc.withAlpha (0.16f)); g.fillRoundedRectangle (chip, 9.0f);
        g.setColour (cc); g.drawFittedText (p.category, chip.toNearestInt().reduced (4, 0), juce::Justification::centred, 1);
    }
    // source tag
    auto tag = juce::Rectangle<int> (w - sourceW + 8, 4, sourceW - 16, h - 8).toFloat();
    const auto tc = p.factory ? juce::Colour (0xff7bdcff) : juce::Colour (0xfffeca57);
    g.setColour (tc.withAlpha (0.16f)); g.fillRoundedRectangle (tag, 9.0f);
    g.setColour (tc); g.setFont (uiFont (10.5f, true));
    g.drawFittedText (p.factory ? "FACTORY" : "USER", tag.toNearestInt(), juce::Justification::centred, 1);
}

void PresetBrowser::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    if (row < 0 || row >= (int) shown.size()) return;
    if (e.mods.isPopupMenu()) { showPresetMenu (row); return; }       // v38
    const auto& p = library.all()[(size_t) shown[(size_t) row]];
    if (heartArea (list.getWidth(), list.getRowHeight()).contains (e.getPosition().withY (list.getRowHeight() / 2)))
    {
        library.setFavourite (p.key, ! library.isFavourite (p.key));
        if (category == "Favourites") applyFilter();
        list.repaint(); repaint();
        return;
    }
}

void PresetBrowser::loadRow (int row)
{
    if (row >= 0 && row < (int) shown.size()) { const auto info = library.all()[(size_t) shown[(size_t) row]]; load (info); }
}

// v38: double-click renames a user preset (factory presets load, as before)
void PresetBrowser::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= (int) shown.size()) return;
    const auto p = library.all()[(size_t) shown[(size_t) row]];
    if (p.factory) { loadRow (row); return; }
    renamePreset (p);
}

void PresetBrowser::renamePreset (const PresetInfo& p)
{
    if (p.factory) return;
    juce::Component::SafePointer<PresetBrowser> safe (this);
    askText (this, "Rename preset", "New name for \"" + p.name + "\":", p.name, [safe, p] (const juce::String& nm)
    {
        if (safe == nullptr) return;
        juce::File moved;
        if (! renameFile (p.file, nm, &moved)) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Rename preset", "A preset called \"" + nm + "\" already exists here."); return; }
        if (safe->library.currentKey == p.key) safe->library.currentKey = moved.getFullPathName();
        safe->refresh();
    });
}

void PresetBrowser::showPresetMenu (int row)
{
    if (row < 0 || row >= (int) shown.size()) return;
    const auto p = library.all()[(size_t) shown[(size_t) row]];
    if (! list.isRowSelected (row)) list.selectRow (row);              // right-click always acts on the clicked row (a multi-selection is kept)
    juce::Array<juce::File> selected;
    for (int i = 0; i < (int) shown.size(); ++i) if (list.isRowSelected (i))
    { const auto& entry = library.all()[(size_t) shown[(size_t) i]]; if (!entry.factory) selected.addIfNotAlreadyThere (entry.file); }
    const bool single = list.getNumSelectedRows() == 1;
    juce::PopupMenu m, move;
    m.addItem (1, "Load", single);
    m.addItem (2, "Rename...", single && ! p.factory);
    m.addItem (3, list.getNumSelectedRows() > 1 ? "Delete selected..." : "Delete...", list.getNumSelectedRows() > 0);   // user presets -> trash, factory presets -> hidden (restorable)
    m.addItem (5, "Show in Explorer", ! p.factory);
    m.addItem (6, "Copy path", ! p.factory);
    m.addItem (7, "Duplicate selected user presets", ! selected.isEmpty());
    move.addItem (100, "User (no category)", ! p.factory);
    const auto cats = library.categories();
    for (int i = 0; i < cats.size(); ++i) if (cats[i] != "User") move.addItem (200 + i, cats[i], ! p.factory && cats[i] != p.category);
    move.addSeparator(); move.addItem (4, "New category...", ! p.factory);
    m.addSubMenu ("Move to category", move, single && ! p.factory);
    juce::Component::SafePointer<PresetBrowser> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, p, cats, selected] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto moveTo = [safe, p] (const juce::String& cat)
        {
            const auto dir = cat.isEmpty() ? safe->library.userDir : safe->library.userDir.getChildFile (cat);
            dir.createDirectory();
            const auto target = dir.getChildFile (p.file.getFileName());
            if (! target.exists() && p.file.moveFileTo (target)) { if (safe->library.currentKey == p.key) safe->library.currentKey = target.getFullPathName(); safe->refresh(); }
        };
        if (r == 1) safe->load (p);
        else if (r == 2) safe->renamePreset (p);
        else if (r == 3) safe->deleteBtn.triggerClick();                   // same path as the Delete button / key (asks first)
        else if (r == 5) p.file.revealToUser();
        else if (r == 6) juce::SystemClipboard::copyTextToClipboard (p.file.getFullPathName());
        else if (r == 7) { for (const auto& file : selected) file.copyFileTo (file.getParentDirectory().getNonexistentChildFile (file.getFileNameWithoutExtension() + " Copy", file.getFileExtension())); safe->refresh(); }
        else if (r == 4) askText (safe.getComponent(), "New category", "Name of the new category:", {}, [moveTo] (const juce::String& nm) { moveTo (nm); });
        else if (r == 100) moveTo ({});
        else if (r >= 200 && r - 200 < cats.size()) moveTo (cats[r - 200]);
    });
}

void PresetBrowser::showCategoryMenu (const juce::String& name)
{
    // classic category menu (right-click a category or the empty space of the category list)
    const auto dir = name.isNotEmpty() ? library.userDir.getChildFile (name) : juce::File();
    const bool own = name.isNotEmpty() && dir.isDirectory();             // rename: only your own categories
    juce::StringArray factoryKeys;                                       // delete: also factory categories (hidden, "Restore factory presets" brings them back)
    if (name.isNotEmpty()) for (auto& pr : library.all()) if (pr.factory && pr.category == name) factoryKeys.add (pr.key);
    const bool canDelete = own || ! factoryKeys.isEmpty();
    juce::PopupMenu m;
    m.addSectionHeader (own ? name : juce::String ("Categories"));
    m.addItem (3, "New category...");
    m.addItem (1, "Rename category...", own);
    m.addItem (2, own ? "Delete category (your presets move to User)..." : "Delete category (hide its factory presets)...", canDelete);
    m.addSeparator();
    m.addItem (4, "Show presets folder");
    m.addItem (5, "Refresh");
    m.addItem (6, "Restore factory presets (" + juce::String (library.numHiddenFactory()) + " hidden)", library.numHiddenFactory() > 0);
    juce::Component::SafePointer<PresetBrowser> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, dir, name, own, factoryKeys] (int r)
    {
        if (safe == nullptr) return;
        if (r == 3)
            askText (safe.getComponent(), "New category", "Name of the new category:", {}, [safe] (const juce::String& nm)
            {
                if (safe == nullptr || nm.trim().isEmpty()) return;
                safe->library.userDir.getChildFile (nm.trim()).createDirectory();
                safe->category = nm.trim();
                safe->refresh();
            });
        else if (r == 4) safe->library.userDir.startAsProcess();
        else if (r == 5) safe->refresh();
        else if (r == 6) { safe->library.restoreFactory(); safe->refresh(); }
        else if (r == 1)
            askText (safe.getComponent(), "Rename category", "New name for \"" + name + "\":", name, [safe, dir] (const juce::String& nm)
            {
                if (safe == nullptr) return;
                const auto target = dir.getSiblingFile (nm);
                if (target.exists() || ! dir.moveFileTo (target)) return;
                if (safe->category == dir.getFileName()) safe->category = nm;
                safe->refresh();
            });
        else if (r == 2)
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete category",
                                                "Delete the category \"" + name + "\"?"
                                                    + (own ? juce::String ("\nYour presets in it are kept and move to User.") : juce::String())
                                                    + (factoryKeys.isEmpty() ? juce::String() : "\n" + juce::String (factoryKeys.size()) + " factory preset(s) are removed from the browser (right-click a category > Restore factory presets brings them back)."),
                                                "Delete", "Cancel", safe.getComponent(),
                                                juce::ModalCallbackFunction::create ([safe, dir, own, factoryKeys] (int q)
            {
                if (safe == nullptr || q != 1) return;
                if (own)
                {
                    for (auto& f : dir.findChildFiles (juce::File::findFiles, true, "*.sgpatch"))
                    {
                        auto target = safe->library.userDir.getChildFile (f.getFileName());
                        for (int k = 2; target.exists(); ++k) target = safe->library.userDir.getChildFile (f.getFileNameWithoutExtension() + " " + juce::String (k) + f.getFileExtension());
                        f.moveFileTo (target);
                    }
                    dir.deleteRecursively();
                }
                if (! factoryKeys.isEmpty()) safe->library.hideFactory (factoryKeys);
                safe->category = "User";
                safe->refresh();
            }));
    });
}

void PresetBrowser::returnKeyPressed (int row) { loadRow (row); }

void PresetBrowser::mouseDown (const juce::MouseEvent& e)
{
    for (auto& [name, a] : catAreas)
        if (a.contains (e.getPosition()))
        {
            if (e.mods.isPopupMenu()) { showCategoryMenu (name); return; }
            category = name; applyFilter(); return;
        }
    // right-click on the empty part of the category list: the same menu (New category ...)
    if (e.mods.isPopupMenu() && catArea.contains (e.getPosition())) showCategoryMenu ({});
}

bool PresetBrowser::keyPressed (const juce::KeyPress& k)
{
    if (list.hasKeyboardFocus (true) && k.getModifiers().isCtrlDown())
    {
        const int key = k.getKeyCode();
        if (key == 'A' || key == 'a') { juce::SparseSet<int> all; all.addRange ({ 0, (int) shown.size() }); list.setSelectedRows (all); resized(); return true; }
        if (key == 'D' || key == 'd' || key == 'C' || key == 'c')
        {
            juce::StringArray paths;
            for (int i = 0; i < (int) shown.size(); ++i) if (list.isRowSelected (i))
            { const auto& entry = library.all()[(size_t) shown[(size_t) i]]; if (!entry.factory) { if (key == 'D' || key == 'd') entry.file.copyFileTo (entry.file.getParentDirectory().getNonexistentChildFile (entry.file.getFileNameWithoutExtension() + " Copy", entry.file.getFileExtension())); else paths.add (entry.file.getFullPathName()); } }
            if (key == 'D' || key == 'd') refresh(); else if (!paths.isEmpty()) juce::SystemClipboard::copyTextToClipboard (paths.joinIntoString ("\r\n"));
            return true;
        }
    }
    if (list.hasKeyboardFocus (true) && k.isKeyCode (juce::KeyPress::escapeKey) && list.getNumSelectedRows() > 0) { list.deselectAllRows(); return true; }
    if (list.hasKeyboardFocus (true) && k.isKeyCode (juce::KeyPress::deleteKey)) { deleteBtn.triggerClick(); return true; }
    if (list.hasKeyboardFocus (true) && k.isKeyCode (juce::KeyPress::F2Key) && list.getNumSelectedRows() == 1) { if (auto* p = selectedInfo(); p && !p->factory) renamePreset (*p); return true; }
    if (k.isKeyCode (juce::KeyPress::escapeKey)) { if (onClose) onClose(); return true; }
    return false;
}

//==============================================================================
void PresetBar::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    if (badge.isNotEmpty())
    {
        auto b = r.removeFromLeft (badgeW()).withTrimmedRight (6).reduced (0, 9).toFloat();
        g.setColour (badgeColour.withAlpha (0.25f)); g.fillRoundedRectangle (b, 3.0f);
        g.setColour (badgeColour); g.setFont (uiFont (10.0f, true));
        g.drawText (badge, b, juce::Justification::centred);
    }
    const auto key = browser.library.currentKey;
    drawHeart (g, heartR().toFloat().reduced (4.0f, 8.0f), key.isNotEmpty() && browser.library.isFavourite (key), kHeart);
    const auto mp = getMouseXYRelative();
    const bool over = isMouseOver();
    auto arrow = [&] (juce::Rectangle<int> a, bool left)
    {
        juce::Path p;
        const auto c = a.toFloat().getCentre();
        if (left) p.addTriangle (c.x + 3.0f, c.y - 5.0f, c.x + 3.0f, c.y + 5.0f, c.x - 4.0f, c.y);
        else p.addTriangle (c.x - 3.0f, c.y - 5.0f, c.x - 3.0f, c.y + 5.0f, c.x + 4.0f, c.y);
        g.setColour (over && a.contains (mp) ? col::text : col::textDim); g.fillPath (p);
    };
    arrow (prevR(), true);
    arrow (nextR(), false);
    auto nameR = getLocalBounds().withTrimmedLeft (badgeW() + 46).withTrimmedRight (22);
    if (over && nameR.contains (mp)) { g.setColour (col::panel2); g.fillRoundedRectangle (nameR.toFloat().reduced (0.0f, 6.0f), 4.0f); }
    g.setColour (col::text); g.setFont (uiFont (13.5f, true));
    auto nm = browser.currentName();
    // narrow windows: the font shrinks a little before the name is shortened with "..."
    g.drawFittedText (nm.isEmpty() ? juce::String ("(untitled)") : nm, nameR.reduced (6, 0).withTrimmedRight (12), juce::Justification::centredLeft, 1, 0.72f);
    g.setColour (col::textDim);
    juce::Path tri; const auto c = nameR.toFloat().removeFromRight (14.0f).getCentre();
    tri.addTriangle (c.x - 4.0f, c.y - 2.0f, c.x + 4.0f, c.y - 2.0f, c.x, c.y + 3.0f);
    g.fillPath (tri);
}

void PresetBar::mouseDown (const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    if (heartR().contains (p))
    {
        const auto key = browser.library.currentKey;
        if (key.isNotEmpty()) browser.library.setFavourite (key, ! browser.library.isFavourite (key));
        repaint(); browser.repaint();
    }
    else if (prevR().contains (p)) browser.step (-1);
    else if (nextR().contains (p)) browser.step (1);
    else if (onOpenBrowser) onOpenBrowser();
    repaint();
}
} // namespace sgui
