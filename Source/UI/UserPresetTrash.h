#pragma once
#include <JuceHeader.h>

namespace sgui
{
inline void trashUserItems (juce::Component& owner, const juce::Array<juce::File>& files,
                           std::function<void()> onTrashed)
{
    if (files.isEmpty()) return;
    juce::Component::SafePointer<juce::Component> safe (&owner);
    const auto item = files.size() == 1 ? "\"" + files[0].getFileName() + "\""
        : juce::String (files.size()) + " selected items";
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete saved items",
        "Move " + item + " to the trash?", "Move to Trash", "Cancel", &owner,
        juce::ModalCallbackFunction::create ([safe, files, onTrashed = std::move (onTrashed)] (int result)
        {
            if (safe == nullptr || result != 1) return;
            juce::StringArray failed;
            for (const auto& file : files)
                if (file.existsAsFile() && !file.moveToTrash()) failed.add (file.getFullPathName());
            if (onTrashed) onTrashed();
            if (!failed.isEmpty())
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    "Could not move some files to trash", failed.joinIntoString ("\n"));
        }));
}

// Call only with files discovered in an editable user library.
inline void trashUserPreset (juce::Component& owner, const juce::File& file,
                             std::function<void()> onTrashed = {})
{
    if (! file.existsAsFile()) return;
    juce::Component::SafePointer<juce::Component> safe (&owner);
    juce::AlertWindow::showOkCancelBox (
        juce::MessageBoxIconType::QuestionIcon, "Delete saved item",
        "Move \"" + file.getFileName() + "\" to the trash? Copies already loaded in a patch are kept.",
        "Move to Trash", "Cancel", &owner,
        juce::ModalCallbackFunction::create ([safe, file, onTrashed = std::move (onTrashed)] (int result)
        {
            if (safe == nullptr || result != 1) return;
            if (file.existsAsFile() && ! file.moveToTrash())
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    "Could not move file to trash", file.getFullPathName());
                return;
            }
            if (onTrashed) onTrashed();
        }));
}
} // namespace sgui
