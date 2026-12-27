#pragma once

#include "Theme.h"
#include "UserPresetTrash.h"

namespace sgui
{
class UserLibraryList final : public juce::Component, private juce::ListBoxModel, private juce::KeyListener
{
public:
    using OpenItem = std::function<void(const juce::File&)>;
    using RenameItem = std::function<bool(const juce::File&, const juce::String&)>;
    using ItemName = std::function<juce::String(const juce::File&)>;
    static void show (const juce::String& title, juce::Component& owner, juce::Array<juce::File> files,
                      OpenItem open, std::function<void()> changed = {}, ItemName name = {}, RenameItem renameItem = {})
    {
        juce::DialogWindow::LaunchOptions options;
        auto* panel = new UserLibraryList (std::move (files), std::move (open), std::move (changed), std::move (name), std::move (renameItem));
        options.content.setOwned (panel);
        options.dialogTitle = title;
        options.dialogBackgroundColour = col::panel;
        options.componentToCentreAround = &owner;
        options.escapeKeyTriggersCloseButton = false;
        options.useNativeTitleBar = true;
        options.resizable = true;
        options.launchAsync();
        panel->list.grabKeyboardFocus();
    }

    void resized() override { list.setBounds (getLocalBounds().reduced (8)); }

private:
    UserLibraryList (juce::Array<juce::File> entries, OpenItem open, std::function<void()> changed, ItemName name, RenameItem renameItem)
        : files (std::move (entries)), onOpen (std::move (open)), onChanged (std::move (changed)),
          describe (std::move (name)), onRename (std::move (renameItem)), scale (textScaleRef())
    {
        list.setModel (this);
        list.setMultipleSelectionEnabled (true);
        list.enableMarquee = true;
        list.setRowHeight (juce::roundToInt (27 * scale));
        list.addKeyListener (this);
        list.setTitle ("Saved user items");
        addAndMakeVisible (list);
        refreshNames();
        setSize (620, 380);
    }

    void refreshNames()
    {
        anchor = -1;
        names.clear();
        for (const auto& file : files) names.add (describe ? describe (file) : file.getFileName());
        list.updateContent();
        list.repaint();
    }

    int getNumRows() override { return files.size(); }
    void backgroundClicked (const juce::MouseEvent& e) override { if (!e.mods.isCtrlDown() && !e.mods.isShiftDown()) { list.deselectAllRows(); anchor = -1; } }
    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow (row, names.size())) return;
        if (selected) g.fillAll (col::outline);
        g.setColour (col::text);
        const ScopedTextScale useScale (scale);
        g.setFont (uiFont (14.0f));
        g.drawFittedText (names[row], 9, 0, juce::jmax (0, width - 18), height, juce::Justification::centredLeft, 1);
    }

    juce::Array<juce::File> selectedFiles() const
    {
        juce::Array<juce::File> selected;
        for (int row = 0; row < files.size(); ++row)
            if (list.isRowSelected (row)) selected.add (files[row]);
        return selected;
    }

    void open (const juce::File& file)
    {
        auto callback = onOpen;
        juce::Component::SafePointer<UserLibraryList> safe (this);
        if (callback && file.existsAsFile()) callback (file);
        if (safe != nullptr)
            if (auto* dialog = safe->findParentComponentOfClass<juce::DialogWindow>()) dialog->exitModalState (0);
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent& event) override
    {
        if (!event.mods.isPopupMenu() && !event.mods.isCtrlDown() && !event.mods.isShiftDown()
            && juce::isPositiveAndBelow (row, files.size())) open (files[row]);
    }

    void remove (const juce::Array<juce::File>& selected)
    {
        juce::Component::SafePointer<UserLibraryList> safe (this);
        trashUserItems (*this, selected, [safe]
        {
            if (safe == nullptr) return;
            safe->list.deselectAllRows();
            for (int i = safe->files.size(); --i >= 0;)
                if (!safe->files[i].existsAsFile()) safe->files.remove (i);
            safe->refreshNames();
            if (safe->onChanged) safe->onChanged();
        });
    }

    static void copyPaths (const juce::Array<juce::File>& selected)
    {
        juce::StringArray paths;
        for (const auto& file : selected) paths.add (file.getFullPathName());
        if (!paths.isEmpty()) juce::SystemClipboard::copyTextToClipboard (paths.joinIntoString ("\r\n"));
    }

    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* old) override
    { return browserSelectionRow (list, *this, anchor, row, selected, old); }
    void listBoxItemClicked (int row, const juce::MouseEvent& event) override
    {
        if (!juce::isPositiveAndBelow (row, files.size())) return;
        if (!event.mods.isPopupMenu()) return;
        if (!list.isRowSelected (row)) list.selectRow (row, false, true);
        const auto selected = selectedFiles();
        const auto target = files[row];
        juce::PopupMenu menu;
        menu.addItem (1, "Open", selected.size() == 1 && bool (onOpen));
        menu.addItem (2, "Show in Explorer");
        menu.addItem (3, "Copy paths");
        menu.addItem (5, "Rename...", selected.size() == 1);
        menu.addItem (6, "Duplicate", !selected.isEmpty());
        menu.addSeparator();
        menu.addItem (4, "Delete...", !selected.isEmpty());
        juce::Component::SafePointer<UserLibraryList> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, selected, target] (int item)
        {
            if (safe == nullptr) return;
            if (item == 1) safe->open (target);
            if (item == 2) target.revealToUser();
            if (item == 3) copyPaths (selected);
            if (item == 4) safe->remove (selected);
            if (item == 5) safe->rename (target);
            if (item == 6) safe->duplicate (selected);
        });
    }

    void rename (const juce::File& file)
    {
        juce::Component::SafePointer<UserLibraryList> safe (this);
        askText (this, "Rename", "New name:", describe ? describe (file) : file.getFileNameWithoutExtension(), [safe, file] (const juce::String& name)
        {
            if (safe == nullptr || name.trim().isEmpty()) return;
            if (safe->onRename)
            {
                if (safe->onRename (file, name.trim())) { safe->refreshNames(); if (safe->onChanged) safe->onChanged(); }
                else juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Rename", "Name already used, invalid, or discovery currently busy.");
                return;
            }
            if (juce::File::createLegalFileName (name) != name) return;
            const auto target = file.getSiblingFile (name + file.getFileExtension());
            if (target.exists() || ! file.moveFileTo (target)) return;
            const int index = safe->files.indexOf (file);
            if (index >= 0) safe->files.set (index, target);
            safe->refreshNames(); if (safe->onChanged) safe->onChanged();
        });
    }
    void duplicate (const juce::Array<juce::File>& selected)
    {
        for (const auto& file : selected)
        {
            const auto target = file.getParentDirectory().getNonexistentChildFile (file.getFileNameWithoutExtension() + " Copy", file.getFileExtension());
            if (file.copyFileTo (target)) files.add (target);
        }
        refreshNames(); if (onChanged) onChanged();
    }

    bool keyPressed (const juce::KeyPress& key, juce::Component*) override
    {
        if (key.getModifiers().isCtrlDown() && (key.getKeyCode() == 'A' || key.getKeyCode() == 'a'))
        {
            juce::SparseSet<int> all;
            all.addRange ({ 0, files.size() });
            list.setSelectedRows (all);
            return true;
        }
        if (key.getModifiers().isCtrlDown() && (key.getKeyCode() == 'C' || key.getKeyCode() == 'c'))
        {
            copyPaths (selectedFiles());
            return true;
        }
        if (key.getKeyCode() == juce::KeyPress::F2Key && list.getNumSelectedRows() == 1) { rename (files[list.getSelectedRow()]); return true; }
        if (key.getModifiers().isCtrlDown() && (key.getKeyCode() == 'D' || key.getKeyCode() == 'd')) { duplicate (selectedFiles()); return true; }
        if (key.getKeyCode() == juce::KeyPress::escapeKey && list.getNumSelectedRows() > 0) { list.deselectAllRows(); return true; }
        if (key.getKeyCode() == juce::KeyPress::deleteKey) { remove (selectedFiles()); return true; }
        if (key.getKeyCode() == juce::KeyPress::returnKey && list.getNumSelectedRows() == 1)
        {
            open (files[list.getSelectedRow (0)]);
            return true;
        }
        return false;
    }

    juce::Array<juce::File> files;
    juce::StringArray names;
    OpenItem onOpen;
    std::function<void()> onChanged;
    ItemName describe;
    RenameItem onRename;
    float scale;
    int anchor = -1;
    WindowsBrowserList list;
};
}
