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

// v29.27: factory presets are compiled into the app, so "deleting" one hides it from that browser.
// One small text file per browser (scope): <user app data>/SpectraGrid/HiddenFactory/<scope>.txt
namespace hiddenfactory
{
inline juce::File fileFor (const juce::String& scope)
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("SpectraGrid")
        .getChildFile ("HiddenFactory").getChildFile (juce::File::createLegalFileName (scope) + ".txt");
}
inline juce::StringArray load (const juce::String& scope)
{
    juce::StringArray lines; lines.addLines (fileFor (scope).loadFileAsString());
    lines.trim(); lines.removeEmptyStrings(); lines.removeDuplicates (false);
    return lines;
}
inline bool isHidden (const juce::StringArray& hidden, const juce::String& name) { return hidden.contains (name); }
inline void hide (const juce::String& scope, const juce::StringArray& names)
{
    auto lines = load (scope);
    for (auto& n : names) lines.addIfNotAlreadyThere (n);
    auto f = fileFor (scope); f.getParentDirectory().createDirectory();
    f.replaceWithText (lines.joinIntoString ("\n"));
}
inline void restore (const juce::String& scope) { fileFor (scope).deleteFile(); }
inline int count (const juce::String& scope) { return load (scope).size(); }

// asks first, then hides; onDone runs after the change
inline void confirmHide (juce::Component& owner, const juce::String& scope, const juce::StringArray& names, std::function<void()> onDone = {})
{
    if (names.isEmpty()) return;
    juce::Component::SafePointer<juce::Component> safe (&owner);
    const auto what = names.size() == 1 ? "\"" + names[0] + "\"" : juce::String (names.size()) + " factory presets";
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete factory preset",
        "Remove " + what + " from this list? It stays in the app - \"Restore factory presets\" brings it back.",
        "Delete", "Cancel", &owner,
        juce::ModalCallbackFunction::create ([safe, scope, names, onDone = std::move (onDone)] (int r)
        {
            if (safe == nullptr || r != 1) return;
            hide (scope, names);
            if (onDone) onDone();
        }));
}
} // namespace hiddenfactory
} // namespace sgui
