#pragma once
#include <JuceHeader.h>

namespace sgui::layoutaudit
{
inline juce::String rect(juce::Rectangle<int> r)
{
    return juce::String(r.getX()) + "," + juce::String(r.getY()) + "," +
           juce::String(r.getWidth()) + "," + juce::String(r.getHeight());
}
inline void finding(juce::XmlElement& test, const char* severity, const char* code,
                    const juce::String& source, const juce::String& control,
                    const juce::String& expected, const juce::String& actual,
                    const juce::String& fix, juce::Rectangle<int> bounds = {})
{
    auto* f = test.createNewChildElement("finding");
    f->setAttribute("severity", severity); f->setAttribute("code", code);
    f->setAttribute("source", source); f->setAttribute("control", control);
    f->setAttribute("expected", expected); f->setAttribute("actual", actual);
    f->setAttribute("repair", fix); f->setAttribute("bounds", rect(bounds));
}
inline void checkBounds(juce::XmlElement& test, const juce::String& source, const juce::String& name,
                        juce::Rectangle<int> bounds, juce::Rectangle<int> container)
{
    if (bounds.isEmpty() || !container.expanded(1).contains(bounds))
        finding(test, "FAIL", "BOUNDS", source, name, "Non-empty inside " + rect(container),
                rect(bounds), "Reflow the control using the available width/height; keep it reachable.", bounds);
}
inline bool hasFailure(const juce::XmlElement& test)
{
    for (auto* f : test.getChildIterator())
        if (f->hasTagName("finding") && f->getStringAttribute("severity") == "FAIL") return true;
    return false;
}
inline bool hasWarning(const juce::XmlElement& test)
{
    for (auto* f : test.getChildIterator())
        if (f->hasTagName("finding") && f->getStringAttribute("severity") == "WARN") return true;
    return false;
}
}
