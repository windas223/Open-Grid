// =============================================================================
//  Spectra Grid - patch <-> XML serialization
// =============================================================================
#include "PatchIO.h"
#include "LegacyNativeModules.h"
#include "../Core/SGParamText.h"

namespace sgio
{
juce::String floatsToBase64 (const std::vector<float>& v)
{
    juce::MemoryBlock mb (v.data(), v.size() * sizeof (float));
    return mb.toBase64Encoding();
}

std::vector<float> base64ToFloats (const juce::String& s)
{
    juce::MemoryBlock mb;
    if (! mb.fromBase64Encoding (s)) return {};
    std::vector<float> v (mb.getSize() / sizeof (float));
    std::memcpy (v.data(), mb.getData(), v.size() * sizeof (float));
    return v;
}

static void writeNode (juce::XmlElement& parent, const sg::PatchNode& n)
{
    auto* e = parent.createNewChildElement ("Node");
    e->setAttribute ("id", n.id);
    e->setAttribute ("type", juce::String (n.type));
    e->setAttribute ("x", n.x);
    e->setAttribute ("y", n.y);
    e->setAttribute ("global", n.global ? 1 : 0);
    if (! n.label.empty()) e->setAttribute ("label", juce::String (n.label));
    if (n.expanded) e->setAttribute ("expanded", true);
    if (n.userW > 0.0f) e->setAttribute ("w", (double) n.userW);      // v64 Smart Module Resize (absent = default size)
    if (n.userH > 0.0f) e->setAttribute ("h", (double) n.userH);
    if (! n.shownIns.empty())
    {
        juce::StringArray si; for (int i : n.shownIns) si.add (juce::String (i));
        e->setAttribute ("showIns", si.joinIntoString (","));
    }
    if (n.parent >= 0) e->setAttribute ("parent", n.parent);
    if (! n.lockedParams.empty())
    {
        juce::StringArray lk; for (int i : n.lockedParams) lk.add (juce::String (i));
        e->setAttribute ("lock", lk.joinIntoString (","));
    }
    for (const auto& [type, state] : n.universalStates)
    {
        auto* u = e->createNewChildElement ("UniversalState");
        u->setAttribute ("type", juce::String (type));
        u->setAttribute ("state", juce::String (state));
    }
    if (n.node == nullptr) return;
    if (n.node->bypassed.load()) e->setAttribute ("bypass", 1);
    {
        juce::StringArray amts;
        for (int i = 0; i < n.node->numInputStates(); ++i)
            if (n.node->inAmountUsed (i)) amts.add (juce::String (i) + ":" + juce::String (n.node->inAmount (i), 4));
        if (! amts.isEmpty()) e->setAttribute ("amt", amts.joinIntoString (";"));
    }
    // v39: small files - only parameters that differ from their default, written as the shortest exact number
    e->setAttribute ("sparse", 1);
    for (int i = 0; i < n.node->numParams(); ++i)
    {
        const auto& ps = n.node->spec.params[(size_t) i];
        const float v = n.node->p (i);
        if (v == ps.defV) continue;
        auto* pe = e->createNewChildElement ("P");
        pe->setAttribute ("n", juce::String (ps.name));
        pe->setAttribute ("v", juce::String (sg::shortFloat (v)));
    }
    sg::ExtraData ex;
    n.node->saveExtra (ex);
    for (auto& [k, arr] : ex.arrays)
    {
        auto* xe = e->createNewChildElement ("Extra");
        xe->setAttribute ("key", juce::String (k));
        xe->setAttribute ("data", floatsToBase64 (arr));
    }
    for (auto& [k, s] : ex.strings)
    {
        auto* xe = e->createNewChildElement ("ExtraS");
        xe->setAttribute ("key", juce::String (k));
        xe->setAttribute ("value", juce::String (s));
    }
}

static sg::PatchNode* readNode (const juce::XmlElement& e, sg::Patch& p, int forcedId, float dx, float dy, juce::StringArray* errors)
{
    auto type = e.getStringAttribute ("type").toStdString();
    bool migratedCpp = false;
    if (type == "cpp_code")
        for (auto* x : e.getChildWithTagNameIterator ("ExtraS"))
            if (x->getStringAttribute ("key") == "cppsource")
            {
                if (const auto* replacement = nativeReplacementForCpp (x->getStringAttribute ("value")))
                {
                    type = replacement;
                    migratedCpp = true;
                }
                break;
            }
    auto* n = p.add (type, (float) e.getDoubleAttribute ("x") + dx, (float) e.getDoubleAttribute ("y") + dy, forcedId);
    if (n == nullptr)
    {
        if (errors) errors->add ("Unknown module type: " + juce::String (type));
        return nullptr;
    }
    n->global = e.getIntAttribute ("global", n->global ? 1 : 0) != 0 || n->node->spec.forceGlobal;
    n->label = e.getStringAttribute ("label").toStdString();
    n->expanded = e.getBoolAttribute ("expanded", false);
    n->userW = (float) e.getDoubleAttribute ("w", 0.0);
    n->userH = (float) e.getDoubleAttribute ("h", 0.0);
    {
        juce::StringArray si; si.addTokens (e.getStringAttribute ("showIns"), ",", "");
        for (auto& t : si) if (t.trim().isNotEmpty()) n->shownIns.push_back (t.getIntValue());
    }
    n->parent = e.getIntAttribute ("parent", -1);
    {
        juce::StringArray lk; lk.addTokens (e.getStringAttribute ("lock"), ",", "");
        for (auto& t : lk) if (t.trim().isNotEmpty() && t.getIntValue() >= 0 && t.getIntValue() < n->node->numParams()) n->lockedParams.push_back (t.getIntValue());
    }
    const bool sparse = e.getIntAttribute ("sparse", 0) != 0;   // v39: parameters not listed are at their default
    if (sparse) for (int i = 0; i < n->node->numParams(); ++i) n->node->setParam (i, n->node->spec.params[(size_t) i].defV);
    if (! sparse && type == "mseg" && e.getChildByName ("P") != nullptr)
    {
        bool hasSus = false;
        for (auto* pe : e.getChildWithTagNameIterator ("P")) hasSus |= pe->getStringAttribute ("n") == "Sustain Point";
        if (! hasSus) for (int i = 0; i < n->node->numParams(); ++i) if (n->node->spec.params[(size_t) i].name == "Sustain Point") n->node->setParam (i, 0.0f);
    }
    for (auto* pe : e.getChildWithTagNameIterator ("P"))
    {
        const auto name = pe->getStringAttribute ("n").toStdString();
        for (int i = 0; i < n->node->numParams(); ++i)
            if (n->node->spec.params[(size_t) i].name == name) { n->node->setParam (i, (float) pe->getDoubleAttribute ("v")); break; }
    }
    sg::ExtraData ex;
    for (auto* xe : e.getChildWithTagNameIterator ("Extra"))
        ex.arrays[xe->getStringAttribute ("key").toStdString()] = base64ToFloats (xe->getStringAttribute ("data"));
    for (auto* xe : e.getChildWithTagNameIterator ("ExtraS"))
        ex.strings[xe->getStringAttribute ("key").toStdString()] = xe->getStringAttribute ("value").toStdString();
    if (migratedCpp)
    {
        const auto values = ex.arrays.find ("pvals");
        const auto names = ex.strings.find ("pnames");
        if (values != ex.arrays.end() && names != ex.strings.end())
        {
            juce::StringArray keys;
            keys.addLines (juce::String (names->second));
            for (int i = 0; i < n->node->numParams(); ++i)
            {
                const int j = keys.indexOf (juce::String (n->node->spec.params[(size_t) i].name));
                if (j >= 0 && (size_t) j < values->second.size()) n->node->setParam (i, values->second[(size_t) j]);
            }
        }
    }
    else if (! ex.empty()) n->node->loadExtra (ex);
    n->node->bypassed.store (e.getIntAttribute ("bypass", 0) != 0);
    n->node->snapSmoothing();
    if (const auto* active = sg::Registry::get().find (n->type); active && !active->universalFamily.empty())
        for (auto* u : e.getChildWithTagNameIterator ("UniversalState"))
        {
            auto key = u->getStringAttribute ("type").toStdString();
            if (const auto* t = sg::Registry::get().find (key); t && t->universalFamily == active->universalFamily && key != n->type)
                n->universalStates[key] = u->getStringAttribute ("state").toStdString();
        }
    return n;
}

static void applyAmounts (const juce::XmlElement& e, sg::Patch& p, int id)
{
    auto* n = p.find (id);
    if (n == nullptr || n->node == nullptr || ! e.hasAttribute ("amt")) return;
    for (auto& t : juce::StringArray::fromTokens (e.getStringAttribute ("amt"), ";", ""))
        n->node->setInAmount (t.upToFirstOccurrenceOf (":", false, false).getIntValue(), t.fromFirstOccurrenceOf (":", false, false).getFloatValue());
}

bool addInitSynth (sg::Patch& patch)
{
    const auto* osc = patch.add ("saw", 80, 160);
    const auto* filter = patch.add ("svf", 320, 160);
    const auto* env = patch.add ("adsr", 560, 160);
    const auto* out = patch.add ("audio_out", 800, 160);
    return osc && filter && env && out && patch.connect (osc->id, 0, filter->id, 0)
        && patch.connect (filter->id, 0, env->id, 5) && patch.connect (env->id, 2, out->id, 0);
}

std::unique_ptr<juce::XmlElement> patchToXml (const sg::Patch& p)
{
    auto xml = std::make_unique<juce::XmlElement> ("SpectraGridPatch");
    xml->setAttribute ("version", 1);
    xml->setAttribute ("name", juce::String (p.name));
    auto* s = xml->createNewChildElement ("Settings");
    s->setAttribute ("voices", p.settings.voices);
    s->setAttribute ("audioVoices", p.settings.audioVoices);
    s->setAttribute ("mode", (int) p.settings.mode);
    s->setAttribute ("glide", p.settings.glideMs);
    s->setAttribute ("glideMode", p.settings.glideMode);
    s->setAttribute ("glideType", p.settings.glideType);
    s->setAttribute ("bend", p.settings.bendRange);
    s->setAttribute ("wheelVib", p.settings.wheelVibrato);
    s->setAttribute ("wheelVibRate", p.settings.wheelVibRate);
    s->setAttribute ("mpe", p.settings.mpe);
    s->setAttribute ("mpeBend", p.settings.mpeBendRange);
    s->setAttribute ("block", p.settings.blockSize);
    s->setAttribute ("threads", p.settings.threads);
    s->setAttribute ("mt", p.settings.multiThreaded ? 1 : 0);
    s->setAttribute ("guard", p.settings.cpuGuard ? 1 : 0);
    s->setAttribute ("gridMode", (int) p.settings.gridMode);
    s->setAttribute ("midiThru", p.settings.midiThru ? 1 : 0);
    s->setAttribute ("feedback", p.settings.feedbackMode);
    s->setAttribute ("mtsEsp", p.settings.mtsEsp ? 1 : 0);
    if (! p.settings.tuningScl.empty() || ! p.settings.tuningKbm.empty())
    {
        auto* t = xml->createNewChildElement ("Tuning");
        t->setAttribute ("name", juce::String (p.settings.tuningName));
        if (! p.settings.tuningScl.empty()) t->createNewChildElement ("Scl")->addTextElement (juce::String (p.settings.tuningScl));
        if (! p.settings.tuningKbm.empty()) t->createNewChildElement ("Kbm")->addTextElement (juce::String (p.settings.tuningKbm));
    }
    for (auto& n : p.nodes) writeNode (*xml, n);
    for (auto& m : p.ccMaps)
    {
        auto* e = xml->createNewChildElement ("CcMap");
        e->setAttribute ("cc", m.cc); e->setAttribute ("ch", m.channel); e->setAttribute ("n", m.node); e->setAttribute ("p", m.param);
        e->setAttribute ("lo", m.lo); e->setAttribute ("hi", m.hi);
    }
    for (auto& m : p.macroMaps)
    {
        auto* e = xml->createNewChildElement ("MacroMap");
        e->setAttribute ("m", m.macro); e->setAttribute ("n", m.node); e->setAttribute ("p", m.param);
        e->setAttribute ("lo", m.lo); e->setAttribute ("hi", m.hi);
    }
    for (auto& c : p.cables)
    {
        auto* e = xml->createNewChildElement ("Cable");
        e->setAttribute ("s", c.srcNode); e->setAttribute ("sp", c.srcPort);
        e->setAttribute ("d", c.dstNode); e->setAttribute ("dp", c.dstPort);
    }
    if (! p.panelData.empty())
        if (auto panel = juce::parseXML (juce::String (p.panelData)))
            xml->addChildElement (panel.release());
    return xml;
}

//==============================================================================
// v16.10: the old Resynth was replaced by Resynth X. Old patches are converted when they load:
// the module type, the knobs (by name), the loaded sounds (A and B) and the cables (input ports matched by name).
static juce::String portName (const sg::NodeSpec& sp, int idx) { return idx >= 0 && idx < (int) sp.ins.size() ? juce::String (sp.ins[(size_t) idx].name) : juce::String(); }

static void migrateLegacy (juce::XmlElement& xml)
{
    auto* oldT = sg::Registry::get().find ("resynth");
    auto* newT = sg::Registry::get().find ("resynth_x");
    if (oldT == nullptr || newT == nullptr) return;
    std::map<int, bool> converted;
    for (auto* e : xml.getChildWithTagNameIterator ("Node"))
    {
        if (e->getStringAttribute ("type") != "resynth") continue;
        converted[e->getIntAttribute ("id")] = true;
        e->setAttribute ("type", "resynth_x");
        for (auto* pe : e->getChildWithTagNameIterator ("P"))
        {
            const auto n = pe->getStringAttribute ("n");
            const double v = pe->getDoubleAttribute ("v");
            if (n == "Playback" && v > 1.5) pe->setAttribute ("v", 3.0);                       // Scan moved from 2 to 3
            if (n == "Harmonics") { pe->setAttribute ("n", "Partials"); pe->setAttribute ("v", juce::jlimit (1.0, 1024.0, v * 8.0)); }
            if (n == "Unison") pe->setAttribute ("v", juce::jlimit (1.0, 4.0, v));
        }
        // sounds: old keys -> Resynth X keys (it analyses them again, the net learns them)
        auto renameKey = [e] (const char* tag, const char* from, const char* to)
        { for (auto* xe : e->getChildWithTagNameIterator (tag)) if (xe->getStringAttribute ("key") == from) xe->setAttribute ("key", to); };
        renameKey ("Extra", "mono", "rxA_mono"); renameKey ("Extra", "sampleRate", "rxA_sr"); renameKey ("ExtraS", "name", "rxA_name");
        renameKey ("Extra", "monoB", "rxB_mono"); renameKey ("Extra", "sampleRateB", "rxB_sr"); renameKey ("ExtraS", "nameB", "rxB_name");
        // knob amounts (per input) are dropped: the input layout differs
        e->removeAttribute ("amt");
        e->removeAttribute ("showIns");
    }
    if (converted.empty()) return;
    std::vector<juce::XmlElement*> drop;
    for (auto* c : xml.getChildWithTagNameIterator ("Cable"))
    {
        if (! converted.count (c->getIntAttribute ("d"))) continue;
        auto name = portName (oldT->spec, c->getIntAttribute ("dp"));
        if (name == "Formant") name = "Formant Shift";
        int np = -1;
        for (int i = 0; i < (int) newT->spec.ins.size(); ++i) if (juce::String (newT->spec.ins[(size_t) i].name) == name) { np = i; break; }
        if (np < 0) drop.push_back (c); else c->setAttribute ("dp", np);
    }
    for (auto* c : drop) xml.removeChildElement (c, true);
}

bool patchFromXml (const juce::XmlElement& xmlIn, sg::Patch& p, juce::StringArray* errors)
{
    juce::XmlElement xml (xmlIn);
    migrateLegacy (xml);
    if (! xml.hasTagName ("SpectraGridPatch")) return false;
    p.clear();
    p.name = xml.getStringAttribute ("name", "Untitled").toStdString();
    if (auto* s = xml.getChildByName ("Settings"))
    {
        p.settings.voices = s->getIntAttribute ("voices", 8);
        p.settings.audioVoices = s->getBoolAttribute ("audioVoices", false);
        p.settings.mode = (sg::VoiceMode) s->getIntAttribute ("mode", 0);
        p.settings.glideMs = sg::boundedGlideMs ((float) s->getDoubleAttribute ("glide", 0));
        p.settings.glideMode = juce::jlimit (0, 1, s->getIntAttribute ("glideMode", 0));
        p.settings.glideType = juce::jlimit (0, 1, s->getIntAttribute ("glideType", 0));
        p.settings.bendRange = (float) s->getDoubleAttribute ("bend", 2);
        p.settings.wheelVibrato = (float) s->getDoubleAttribute ("wheelVib", 0.3);
        p.settings.wheelVibRate = (float) s->getDoubleAttribute ("wheelVibRate", 5.5);
        p.settings.mpe = s->getBoolAttribute ("mpe", false);
        p.settings.mpeBendRange = (float) s->getDoubleAttribute ("mpeBend", 48);
        p.settings.blockSize = s->getIntAttribute ("block", 32);
        p.settings.threads = juce::jlimit (-1, 64, s->getIntAttribute ("threads", -1));   // v72: bounded
        p.settings.multiThreaded = s->getIntAttribute ("mt", 1) != 0;
        p.settings.cpuGuard = s->getIntAttribute ("guard", 1) != 0;
        p.settings.gridMode = (sg::GridMode) juce::jlimit (0, 2, s->getIntAttribute ("gridMode", 0));
        p.settings.midiThru = s->getIntAttribute ("midiThru", 0) != 0;
        p.settings.feedbackMode = juce::jlimit (0, 1, s->getIntAttribute ("feedback", 0));
        p.settings.mtsEsp = s->getIntAttribute ("mtsEsp", 1) != 0;
    }
    // v72 security: a crafted patch cannot exhaust memory / CPU with absurd module or cable counts
    constexpr int kMaxPatchNodes = 4096, kMaxPatchCables = 32768;
    int nodeCount = 0, cableCount = 0;
    for (auto* e : xml.getChildWithTagNameIterator ("Node"))
    {
        if (++nodeCount > kMaxPatchNodes) { if (errors) errors->add ("patch has more than " + juce::String (kMaxPatchNodes) + " modules - the rest was not loaded"); break; }
        readNode (*e, p, e->getIntAttribute ("id"), 0, 0, errors);
    }
    p.refreshAllGroups();      // Macro ports exist before their cables are restored
    for (auto* e : xml.getChildWithTagNameIterator ("Node")) applyAmounts (*e, p, e->getIntAttribute ("id"));
    for (auto* e : xml.getChildWithTagNameIterator ("Cable"))
    {
        if (++cableCount > kMaxPatchCables) { if (errors) errors->add ("too many cables - the rest was not loaded"); break; }
        p.connect (e->getIntAttribute ("s"), e->getIntAttribute ("sp"), e->getIntAttribute ("d"), e->getIntAttribute ("dp"));
    }
    for (auto* e : xml.getChildWithTagNameIterator ("MacroMap"))
        if (p.find (e->getIntAttribute ("n")) != nullptr)
            p.macroMaps.push_back ({ e->getIntAttribute ("m"), e->getIntAttribute ("n"), e->getIntAttribute ("p"),
                                     (float) e->getDoubleAttribute ("lo", 0.0), (float) e->getDoubleAttribute ("hi", 1.0) });
    // v17: MIDI learn maps and microtuning
    p.ccMaps.clear();
    for (auto* e : xml.getChildWithTagNameIterator ("CcMap"))
        if (p.find (e->getIntAttribute ("n")) != nullptr)
            p.ccMaps.push_back ({ juce::jlimit (0, 127, e->getIntAttribute ("cc")), juce::jlimit (-1, 15, e->getIntAttribute ("ch", -1)),
                                  e->getIntAttribute ("n"), e->getIntAttribute ("p"),
                                  (float) e->getDoubleAttribute ("lo", 0.0), (float) e->getDoubleAttribute ("hi", 1.0) });
    p.settings.tuningScl.clear(); p.settings.tuningKbm.clear(); p.settings.tuningName.clear();
    if (auto* t = xml.getChildByName ("Tuning"))
    {
        p.settings.tuningName = t->getStringAttribute ("name").toStdString();
        if (auto* x = t->getChildByName ("Scl")) p.settings.tuningScl = x->getAllSubText().toStdString();
        if (auto* x = t->getChildByName ("Kbm")) p.settings.tuningKbm = x->getAllSubText().toStdString();
    }
    p.panelData.clear();
    if (auto* panel = xml.getChildByName ("SGPanel")) p.panelData = panel->toString().toStdString();
    return true;
}

std::unique_ptr<juce::XmlElement> nodesToXml (const sg::Patch& p, const std::vector<int>& ids)
{
    auto xml = std::make_unique<juce::XmlElement> ("SpectraGridClip");
    std::vector<int> all = ids;
    for (int id : ids) if (auto* n = p.find (id)) if (n->type == "group") { auto d = p.descendants (id); all.insert (all.end(), d.begin(), d.end()); }
    auto has = [&] (int id) { return std::find (all.begin(), all.end(), id) != all.end(); };
    for (auto& n : p.nodes) if (has (n.id)) writeNode (*xml, n);
    for (auto& c : p.cables)
        if (has (c.srcNode) && has (c.dstNode))
        {
            auto* e = xml->createNewChildElement ("Cable");
            e->setAttribute ("s", c.srcNode); e->setAttribute ("sp", c.srcPort);
            e->setAttribute ("d", c.dstNode); e->setAttribute ("dp", c.dstPort);
        }
    return xml;
}

std::vector<int> pasteNodes (const juce::XmlElement& xmlIn, sg::Patch& p, float dx, float dy, int parentLevel)
{
    juce::XmlElement xml (xmlIn);
    migrateLegacy (xml);
    std::map<int, int> remap;
    std::vector<int> created;
    std::map<int, int> oldParent;
    for (auto* e : xml.getChildWithTagNameIterator ("Node"))
    {
        if (auto* t = sg::Registry::get().find (e->getStringAttribute ("type").toStdString()))
            if (t->spec.isAudioOut && std::any_of (p.nodes.begin(), p.nodes.end(), [] (const sg::PatchNode& n) { return n.node && n.node->spec.isAudioOut; }))
                continue;   // only one output module
        const bool inner = e->getIntAttribute ("parent", -1) >= 0
                           && xml.getChildByAttribute ("id", e->getStringAttribute ("parent")) != nullptr;
        if (auto* n = readNode (*e, p, -1, inner ? 0.0f : dx, inner ? 0.0f : dy, nullptr))
        {
            remap[e->getIntAttribute ("id")] = n->id;
            oldParent[n->id] = e->getIntAttribute ("parent", -1);
            created.push_back (n->id);
        }
    }
    // modules inside a pasted Macro stay inside it; everything else lands on the current level
    std::vector<int> top;
    for (int id : created)
    {
        auto* n = p.find (id);
        auto it = remap.find (oldParent[id]);
        n->parent = it != remap.end() ? it->second : parentLevel;
        if (it == remap.end()) top.push_back (id);
    }
    p.refreshAllGroups();
    for (auto* e : xml.getChildWithTagNameIterator ("Node"))
        if (auto it = remap.find (e->getIntAttribute ("id")); it != remap.end()) applyAmounts (*e, p, it->second);
    for (auto* e : xml.getChildWithTagNameIterator ("Cable"))
    {
        auto s = remap.find (e->getIntAttribute ("s")), d = remap.find (e->getIntAttribute ("d"));
        if (s != remap.end() && d != remap.end())
            p.connect (s->second, e->getIntAttribute ("sp"), d->second, e->getIntAttribute ("dp"));
    }
    return top;
}

} // namespace sgio
