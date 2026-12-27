#pragma once
#include <JuceHeader.h>
#include "ProductLayout.h"
#include "../Core/SGNode.h"
#include <map>

namespace sgui::qareport
{
inline juce::var element(const juce::XmlElement& xml)
{
    auto* out = new juce::DynamicObject();
    out->setProperty("kind", xml.getTagName());
    for (int i=0; i<xml.getNumAttributes(); ++i)
        out->setProperty(juce::Identifier(xml.getAttributeName(i)), xml.getAttributeValue(i));
    juce::Array<juce::var> children;
    for (auto* child : xml.getChildIterator())
        if (!child->isTextElement()) children.add(element(*child));
    if (!children.isEmpty()) out->setProperty("children", juce::var(children));
    return juce::var(out);
}
// A single normalized issue index for all export formats. Raw measurements are not repair authorizations.
inline juce::Array<juce::var> issueIndex(const juce::XmlElement& diagnostics)
{
    juce::Array<juce::var> rows;
    auto add = [&](const juce::XmlElement& module, const juce::XmlElement& finding, const juce::XmlElement* test, juce::String area) {
        auto* row = new juce::DynamicObject();
        const auto id = module.getStringAttribute("module");
        row->setProperty("module", id);
        const auto* type = sg::Registry::get().find(id.toStdString());
        row->setProperty("moduleName", type ? juce::String(type->spec.name) : id);
        row->setProperty("category", type ? juce::String(sg::categoryName(type->spec.cat)) : juce::String("Fixture / unknown"));
        row->setProperty("area", area);
        row->setProperty("result", module.getStringAttribute("result"));
        if(test) for(const auto* key : {"view","connection","width","height","textScale"}) row->setProperty(key,test->getStringAttribute(key));
        for(int i=0;i<finding.getNumAttributes();++i) row->setProperty(juce::Identifier(finding.getAttributeName(i)),finding.getAttributeValue(i));
        row->setProperty("autoRepair", area=="UI" && finding.getStringAttribute("severity")=="FAIL" && module.getStringAttribute("result")=="FAIL" ? "Eligible for verified repair" : "No - review only");
        row->setProperty("verification", "Not rerun");
        rows.add(juce::var(row));
    };
    for(auto* module:diagnostics.getChildIterator()) {
        if(module->hasTagName("score")) {
            const auto phase=module->getStringAttribute("phase");
            const auto area=phase=="UI"?juce::String("UI"):phase=="TIMING"?juce::String("Performance"):phase=="GRAPH"?juce::String("Graph"):juce::String("DSP");
            for(auto* f:module->getChildIterator()) if(f->hasTagName("finding")) add(*module,*f,nullptr,area);
            if(module->getStringAttribute("result")!="PASS" && (phase!="UI" || module->getStringAttribute("result")!="WARN")) {
                juce::XmlElement f("finding"); f.setAttribute("severity",module->getStringAttribute("result")); f.setAttribute("code","TEST_VERDICT"); f.setAttribute("control",phase); f.setAttribute("actual",module->getStringAttribute("summary","See detailed QA log; cause not verified")); add(*module,f,nullptr,area);
            }
        } else if(!module->hasTagName("moduleSummary")) {
            for(auto* test:module->getChildIterator()) for(auto* f:test->getChildIterator()) if(f->hasTagName("finding")) {
                const auto code=f->getStringAttribute("code");
                add(*module,*f,test,code=="LARGE_QUIET_AREA" || code=="POINTER_BLOCKED" ? "UX" : "UI");
            }
        }
    }
    return rows;
}
inline juce::String issueTable(const juce::XmlElement& diagnostics, bool csv=false)
{
    const juce::StringArray keys {"module","moduleName","category","area","result","severity","code","control","view","connection","width","height","textScale","expected","actual","bounds","source","line","repair","autoRepair","verification"};
    juce::String out;
    if(csv) out=keys.joinIntoString(",")+"\n";
    else out="\nMODULE DIAGNOSTICS (review evidence, not automatic repair commands)\n";
    for(const auto& row:issueIndex(diagnostics)) {
        juce::StringArray fields;
        for(const auto& key:keys) {
            auto value=row.getProperty(juce::Identifier(key),juce::var()).toString();
            if(csv) fields.add("\""+value.replace("\"","\"\"")+"\"");
            else if(value.isNotEmpty()) fields.add(key+"="+value);
        }
        out+=fields.joinIntoString(csv?",":" | ")+"\n";
    }
    return out;
}
inline juce::String repairText(const juce::XmlElement& diagnostics)
{
    juce::String result = "OPEN GRID - AI REPAIR INSTRUCTIONS\n"
        "Never auto-repair raw BENCH measurements, missing coverage or worker errors. Fix only the verified findings below in the shared native module UI. Preserve DSP, parameter IDs, values, custom product layouts, "
        "randomization, automation and dynamic text scaling. Do not treat skipped tests as passed. "
        "Re-run the same cable state, view, size and scale after each change. Do not modify the live patch.\n\n";
    int count = 0;
    struct RepairGroup { juce::String first; juce::String context; int occurrences = 0; };
    std::map<juce::String, RepairGroup> groups;
    for (auto* module : diagnostics.getChildIterator())
        for (auto* test : module->getChildIterator())
            for (auto* f : test->getChildIterator())
                if (f->hasTagName("finding") && f->getStringAttribute("severity")=="FAIL" && module->getStringAttribute("result")=="FAIL")
                {
                    ++count;
                    const auto key = f->getStringAttribute("severity") + "|" + f->getStringAttribute("code")
                        + "|" + module->getStringAttribute("module") + "|" + f->getStringAttribute("source")
                        + "|" + f->getStringAttribute("control");
                    auto& group = groups[key];
                    const auto context = test->getStringAttribute("view") + " | " + test->getStringAttribute("connection")
                        + " | " + test->getStringAttribute("width") + "x" + test->getStringAttribute("height")
                        + " | textScale=" + test->getStringAttribute("textScale");
                    if (group.occurrences++ == 0)
                    {
                        group.first = f->getStringAttribute("severity") + " " + f->getStringAttribute("code")
                            + " | module=" + module->getStringAttribute("module") + "\n"
                            + "Source: " + f->getStringAttribute("source") + "\n"
                            + "Control: " + f->getStringAttribute("control") + "\n"
                            + "Expected: " + f->getStringAttribute("expected") + "\n"
                            + "Actual (first occurrence): " + f->getStringAttribute("actual") + "\n"
                            + "Bounds (first occurrence): " + f->getStringAttribute("bounds") + "\n"
                            + "Suggested repair: " + f->getStringAttribute("repair") + "\n";
                    }
                    if (group.occurrences <= 6) group.context += "  - " + context + "\n";
                }
    if (count > 0) result += juce::String(count) + " findings in " + juce::String((int)groups.size()) + " repair groups. Complete case-by-case evidence is in JSON.\n\n";
    for (const auto& entry : groups)
    {
        const auto& group = entry.second;
        result += group.first + "Occurrences: " + juce::String(group.occurrences) + "\n" + group.context;
        if (group.occurrences > 6) result += "  - Additional cases in JSON\n";
        result += "\n";
    }
    if (count == 0) result += "No confirmed native UI failures. Check coverage and the ordinary QA log.\n";
    juce::String warnings;
    int warningCount=0;
    for(auto* module:diagnostics.getChildIterator())
        for(auto* test:module->getChildIterator())
            for(auto* f:test->getChildIterator())
                if(f->hasTagName("finding") && f->getStringAttribute("severity")=="WARN"){
                    ++warningCount;
                    warnings << "WARN " << f->getStringAttribute("code") << " | " << module->getStringAttribute("module")
                             << " | " << test->getStringAttribute("view") << " | " << test->getStringAttribute("connection")
                             << " | " << test->getStringAttribute("width") << "x" << test->getStringAttribute("height")
                             << " scale=" << test->getStringAttribute("textScale") << " | " << f->getStringAttribute("control")
                             << " | bounds=" << f->getStringAttribute("bounds") << " | " << f->getStringAttribute("actual")
                             << " | " << f->getStringAttribute("source") << "\n";
                }
    result << "\nUI WARNINGS FOR REVIEW ONLY - DO NOT AUTO-REPAIR (" << warningCount << ")\n" << warnings;
    return result + issueTable(diagnostics);
}
inline juce::String json(const juce::XmlElement& diagnostics, const juce::String& log,
                         int pass, int warn, int fail, int skip, int planned, const juce::String& phase,
                         const juce::File& worker, int incomplete=0, int review=0, int errors=0)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("schemaVersion", 3);
    root->setProperty("version", JucePlugin_VersionString);
    root->setProperty("rendererRevision", productlayout::rendererRevision);
    root->setProperty("generatedAt", juce::Time::getCurrentTime().toISO8601(true));
    root->setProperty("workerModified", worker.getLastModificationTime().toISO8601(true));
    root->setProperty("workerSizeBytes", worker.getSize());
    root->setProperty("phase", phase);
    root->setProperty("planned", planned); root->setProperty("passed", pass);
    root->setProperty("warnings", warn); root->setProperty("failed", fail); root->setProperty("skipped", skip);
    root->setProperty("incomplete", incomplete);
    root->setProperty("review", review);
    root->setProperty("testErrors", errors);
    root->setProperty("processed", pass+warn+fail+skip+incomplete+review+errors);
    root->setProperty("notRun", juce::jmax(0, planned-pass-warn-fail-skip-incomplete-review-errors));
    root->setProperty("diagnostics", element(diagnostics));
    root->setProperty("issues", juce::var(issueIndex(diagnostics)));
    root->setProperty("log", log);
    return juce::JSON::toString(juce::var(root), false);
}
}
