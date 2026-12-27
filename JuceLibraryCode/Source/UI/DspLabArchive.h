#pragma once

#include "../Core/SGDiscoveryFingerprint.h"
#include "../Core/SGDspProduct.h"
#include "../Plugin/PatchIO.h"

namespace sgui::labarchive
{
inline juce::String describePatch (const sg::Patch& patch)
{
    const auto mode = patch.settings.gridMode;
    juce::String text = mode == sg::GridMode::AudioFX ? "Audio effect that processes the incoming signal."
        : mode == sg::GridMode::NoteFX ? "Note processor that transforms incoming note events."
        : "Playable instrument that turns notes into sound.";
    juce::StringArray modules;
    bool spectral = false, frameMemory = false, state = false;
    for (const auto& node : patch.nodes)
    {
        if (!node.node || !std::any_of (patch.cables.begin(), patch.cables.end(),
            [&](const auto& cable) { return cable.srcNode == node.id || cable.dstNode == node.id; })) continue;
        spectral |= node.type == "fft_bins_in";
        frameMemory |= node.type == "fft_frame_delay";
        if (const auto* script = dynamic_cast<const sg::ScriptNode*> (node.node.get()))
        {
            if (const auto program = script->getProgram())
                state |= std::any_of (program->sampleCode.begin(), program->sampleCode.end(),
                    [](const auto& step) { return step.op == sg::script::SVAR || step.op == sg::script::SBUF; });
        }
        else if (node.type != "audio_in" && node.type != "audio_out" && node.type != "group"
                 && node.type != "fft_bins_in" && node.type != "fft_bins_out" && modules.size() < 5)
            modules.addIfNotAlreadyThere (juce::String (node.node->spec.name));
    }
    if (spectral) text += " It processes the sound in FFT frequency bins.";
    if (frameMemory) text += " Earlier spectral frames contribute to the current output.";
    else if (state) text += " The signal can depend on previous samples.";
    if (!modules.isEmpty()) text += " Connected modules include " + modules.joinIntoString (", ") + ".";
    return text;
}

inline juce::String parameterNotes (const sg::Patch& patch)
{
    juce::StringArray notes;
    for (const auto& module : patch.nodes)
    {
        if (!module.node) continue;
        const auto& spec = module.node->spec;
        for (size_t i = 0; i < spec.params.size(); ++i)
        {
            const auto& parameter = spec.params[i];
            const juce::String name (parameter.name);
            const auto control = name.toLowerCase();
            juce::String effect;
            if (control.contains ("cutoff")) effect = "Moves the filter's transition frequency.";
            else if (control.contains ("resonance")) effect = "Changes emphasis around the filter frequency.";
            else if (control == "trim" || control == "gain" || control == "level") effect = "Scales the signal level.";
            else if (control == "mix") effect = "Adjusts the blend between dry and processed signals.";
            else if (control.contains ("drive")) effect = "Changes the level driving the processing stage.";
            else if (control.contains ("feedback")) effect = "Changes how much prior signal is recirculated.";
            else if (module.type == "fft_frame_delay" && control == "frames") effect = "Sets how many STFT frames back to read.";
            else if (module.type == "fft_frame_delay" && control == "bin shift") effect = "Offsets the frequency-bin index of the stored frame.";
            else if (control.startsWith ("param") || control.startsWith ("edge")) effect = "Changes an internal graph coefficient. Its audible effect depends on its connections.";
            else if (parameter.isChoice()) effect = "Selects the processing mode for this module.";
            else effect = "Adjusts this module's " + control + " setting. Its isolated audible effect was not measured.";
            juce::StringArray choices;
            for (const auto& choice : parameter.choices) choices.add (juce::String (choice));
            const auto range = parameter.isChoice()
                ? choices.joinIntoString (", ")
                : juce::String (parameter.minV, 4) + " to " + juce::String (parameter.maxV, 4) + " " + juce::String (parameter.unit);
            notes.add (juce::String (spec.name) + " #" + juce::String (module.id) + " / " + name
                + " (" + range.trimEnd() + ", patch value " + juce::String (module.node->p (int (i)), 4) + "). " + effect);
        }
    }
    return notes.isEmpty() ? "This patch has no module parameters." : notes.joinIntoString ("\n");
}

inline juce::String technicalNotes (const juce::String& measurements)
{
    juce::StringArray lines, selected;
    lines.addLines (measurements);
    for (auto line : lines)
    {
        line = line.trim();
        if (line.startsWith ("PASS  ") || line.startsWith ("WARN  ") || line.startsWith ("FAIL  ") || line.startsWith ("info  "))
        {
            const auto fact = line.substring (6);
            if (fact.startsWith ("Latency:") || fact.startsWith ("CPU:") || fact.startsWith ("Stability:")
                || fact.startsWith ("Aliasing (") || fact.startsWith ("DC offset:"))
                selected.addIfNotAlreadyThere (fact + " [" + line.substring (0, 4) + "]");
        }
    }
    return selected.isEmpty() ? "No recorded DSP Bench measurements for latency, CPU, stability, DC or aliasing."
                              : selected.joinIntoString ("\n");
}

inline bool readValidated (const juce::String& text, sg::Patch& patch, const juce::String& script = {})
{
    const auto xml = juce::parseXML (text);
    juce::StringArray errors;
    if (! xml || ! sgio::patchFromXml (*xml, patch, &errors) || ! errors.isEmpty()) return false;
    int nodes = 0, cables = 0;
    for (auto* e : xml->getChildWithTagNameIterator ("Node"))
    {
        ++nodes;
        if (e->getStringAttribute ("type") != "script") continue;
        const auto* restored = patch.find (e->getIntAttribute ("id"));
        const auto* actual = restored ? dynamic_cast<const sg::ScriptNode*> (restored->node.get()) : nullptr;
        juce::String stored;
        for (auto* item : e->getChildWithTagNameIterator ("ExtraS"))
            if (item->getStringAttribute ("key") == "source") stored = item->getStringAttribute ("value");
        if (! actual || stored.isEmpty() || actual->getSource() != stored.toStdString()) return false;
        const auto program = actual->getProgram();
        if (! program || ! program->ok()) return false;
    }
    for (auto* e : xml->getChildWithTagNameIterator ("Cable")) { juce::ignoreUnused (e); ++cables; }
    if (nodes != int (patch.nodes.size()) || cables != int (patch.cables.size())) return false;
    const auto sink = std::any_of (patch.nodes.begin(), patch.nodes.end(), [&](const auto& node)
    {
        return node.type == "audio_out" && std::any_of (patch.cables.begin(), patch.cables.end(),
            [&](const auto& cable) { return cable.dstNode == node.id; });
    });
    if (! sink) return false;
    if (script.isEmpty()) return true;
    for (const auto& n : patch.nodes)
        if (const auto* node = dynamic_cast<const sg::ScriptNode*> (n.node.get()))
            if (node->getSource() == script.toStdString()) return true;
    return false;
}

inline uint64_t hash (std::string_view text)
{
    uint64_t result = 14695981039346656037ull;
    for (unsigned char c : text) result = (result ^ c) * 1099511628211ull;
    return result;
}

inline std::string sourceTokens (const std::string& text)
{
    std::string result;
    bool quoted = false, escaped = false, space = false;
    for (const char c : text)
    {
        if (! quoted && (c == ' ' || c == '\t' || c == '\r'))
        {
            space = ! result.empty();
            continue;
        }
        if (space) { result += ' '; space = false; }
        result += c;
        if (c == '"' && ! escaped) quoted = ! quoted;
        escaped = quoted && c == '\\' && ! escaped;
    }
    return result;
}

inline juce::String canonical (const juce::XmlElement& xml)
{
    std::map<int, uint64_t> labels;
    struct Link { int a, b, ap, bp; };
    std::vector<Link> links;
    for (auto* n : xml.getChildWithTagNameIterator ("Node"))
    {
        auto value = n->getStringAttribute ("type") + "|" + n->getStringAttribute ("global") + "|"
            + n->getStringAttribute ("bypass") + "|" + n->getStringAttribute ("amt");
        juce::StringArray properties;
        for (auto* item : n->getChildIterator())
        {
            if (item->hasTagName ("P"))
                properties.add (item->getStringAttribute ("n") + "=" + juce::String (item->getDoubleAttribute ("v"), 6));
            else if (item->hasTagName ("ExtraS"))
                properties.add (item->getStringAttribute ("key") + "="
                                + juce::String (sourceTokens (item->getStringAttribute ("value").toStdString())));
            else if (item->hasTagName ("Extra"))
                properties.add (item->getStringAttribute ("key") + "=" + item->getStringAttribute ("data"));
        }
        properties.sort (true);
        labels[n->getIntAttribute ("id")] = hash ((value + "|" + properties.joinIntoString ("|")).toStdString());
        if (n->hasAttribute ("parent")) links.push_back ({ n->getIntAttribute ("parent"), n->getIntAttribute ("id"), -1, -1 });
    }
    for (auto* e : xml.getChildWithTagNameIterator ("Cable"))
        links.push_back ({ e->getIntAttribute ("s"), e->getIntAttribute ("d"), e->getIntAttribute ("sp"), e->getIntAttribute ("dp") });
    for (size_t step = 0; step < std::min<size_t> (labels.size(), 12); ++step)
    {
        auto updated = labels;
        for (const auto& [id, label] : labels)
        {
            std::vector<std::string> neighbourhood;
            for (const auto& e : links)
                if (e.a == id || e.b == id)
                {
                    const auto other = labels.find (e.a == id ? e.b : e.a);
                    if (other != labels.end())
                        neighbourhood.push_back (std::to_string (e.a == id) + ":" + std::to_string (e.ap) + ":"
                            + std::to_string (e.bp) + ":" + std::to_string (other->second));
                }
            std::sort (neighbourhood.begin(), neighbourhood.end());
            auto combined = std::to_string (label);
            for (const auto& edge : neighbourhood) combined += "|" + edge;
            updated[id] = hash (combined);
        }
        labels = std::move (updated);
    }
    std::vector<uint64_t> sorted;
    for (const auto& entry : labels) sorted.push_back (entry.second);
    std::sort (sorted.begin(), sorted.end());
    const auto* settings = xml.getChildByName ("Settings");
    std::string combined = settings ? settings->toString().toStdString() : "";
    for (const auto v : sorted) combined += "|" + std::to_string (v);
    return juce::String::toHexString (static_cast<juce::int64> (hash (combined)));
}

inline bool safePreview (const sg::Patch& patch)
{
    return std::none_of (patch.nodes.begin(), patch.nodes.end(), [](const auto& n)
    { return ! n.node || n.type == "cpp_code" || n.node->spec.cat == sg::Category::Plugin; });
}

inline juce::String encode (const sg::research::AudioFingerprint& fp)
{
    juce::StringArray numbers;
    for (const double value : fp) numbers.add (juce::String (value, 8));
    return numbers.joinIntoString (" ");
}

inline sg::research::AudioFingerprint decode (const juce::String& str)
{
    const auto parts = juce::StringArray::fromTokens (str, " ", "");
    sg::research::AudioFingerprint fp {};
    if (parts.size() == int (fp.size()))
        for (int i = 0; i < parts.size(); ++i) fp[size_t (i)] = parts[i].getDoubleValue();
    return fp;
}
}
