#pragma once
#include "Theme.h"
namespace sgui {
class CompilerLogText : public juce::TextEditor
{
public:
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu()) { juce::TextEditor::mouseDown (e); return; }
        juce::PopupMenu menu;
        menu.addItem (1, "Copy", getHighlightedText().isNotEmpty());
        menu.addItem (2, "Copy All");
        menu.addItem (3, "Copy Errors");
        menu.addItem (4, "Copy Warnings");
        menu.addSeparator();
        menu.addItem (5, "Select All");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
            [safe = juce::Component::SafePointer<CompilerLogText> (this)] (int choice)
            {
                if (! safe || choice == 0) return;
                if (choice == 5) { safe->selectAll(); return; }
                auto text = choice == 1 ? safe->getHighlightedText() : safe->getText();
                if (choice == 3 || choice == 4)
                {
                    juce::StringArray filtered;
                    for (auto& line : juce::StringArray::fromLines (text))
                        if (line.containsIgnoreCase (choice == 3 ? "error" : "warning")) filtered.add (line);
                    text = filtered.joinIntoString ("\n");
                }
                juce::SystemClipboard::copyTextToClipboard (text);
            });
    }
};
}
