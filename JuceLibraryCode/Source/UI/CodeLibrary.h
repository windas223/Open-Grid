// =============================================================================
//  Spectra Grid - "My Code": your own Code-node scripts and C++ modules, saved
//  as plain text files (readable / editable / shareable outside the app)
//      Documents/Spectra Grid/Code/<name>.sgscript   Spectra Script (Code node)
//      Documents/Spectra Grid/Code/<name>.cpp        C++ Code module
//      Documents/Spectra Grid/Code/<Category>/...    v16.13: saved into a category (shown there in both browsers)
//  Listed in the module browser ("My Code"), the code editor's Library menu,
//  and dropped on the grid like any module.
// =============================================================================
#pragma once
#include <juce_core/juce_core.h>
#include "../Plugin/LegacyNativeModules.h"

namespace sgui::codelib
{
inline juce::File folder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Spectra Grid").getChildFile ("Code");
}

inline bool isCppFile (const juce::File& f) { return f.hasFileExtension ("cpp;cc;cxx;sgcpp"); }
inline bool isScriptFile (const juce::File& f) { return f.hasFileExtension ("sgscript;sgs;txt"); }

inline juce::String oscillatorNotes (const juce::File& file)
{
    if (file.getParentDirectory() != folder().getChildFile ("DSP Lab") || file.getSize() > 2*1024*1024) return {};
    const auto source = file.loadFileAsString();
    const juce::String marker ("// Oscillator Research: ");
    if (! source.contains (marker)) return {};
    // multi-line documentation: every following comment line, without the "//" (stops at the first code line)
    juce::String notes;
    for (const auto& line : juce::StringArray::fromLines (source.fromLastOccurrenceOf (marker, false, false)))
    {
        const auto t = line.trim();
        if (notes.isNotEmpty() && ! t.startsWith ("//")) break;
        notes << (notes.isEmpty() ? t : "\n" + t.fromFirstOccurrenceOf ("//", false, false).trim());
    }
    return notes.trim();
}

// all saved code: the Code folder and one level of category sub-folders
inline juce::Array<juce::File> list()
{
    auto files = folder().findChildFiles (juce::File::findFiles, true, "*.sgscript;*.cpp");
    juce::Array<juce::File> out;
    for (auto& f : files)
    {
        const auto parent = f.getParentDirectory();
        if (parent != folder() && parent.getParentDirectory() != folder()) continue;
        if (isCppFile (f) && f.getSize() <= 8192 && sgio::nativeReplacementForCpp (f.loadFileAsString()) != nullptr) continue;
        out.add (f);
    }
    out.sort();
    return out;
}

// the category declared in the code (@category "X" / SG_CATEGORY ("X")), empty if none
inline juce::String declaredCategory (const juce::String& src, bool cpp)
{
    juce::StringArray lines; lines.addLines (src);
    for (auto& l : lines)
    {
        const auto t = l.trim();
        if (cpp && t.startsWith ("SG_CATEGORY")) return t.fromFirstOccurrenceOf ("(", false, false).upToLastOccurrenceOf (")", false, false).unquoted().trim();
        if (! cpp && t.startsWith ("@category")) return t.fromFirstOccurrenceOf ("@category", false, false).trim().unquoted().trim();
    }
    return {};
}

// v16.13: the browser category of a saved file = its sub-folder (Code/<Category>/name.cpp); files in Code itself use the
// category written in the code, else "My Code"
inline juce::String categoryOf (const juce::File& f)
{
    if (f.getParentDirectory() != folder()) return f.getParentDirectory().getFileName();
    const auto c = declaredCategory (f.loadFileAsString(), isCppFile (f));
    return c.isNotEmpty() ? c : juce::String ("My Code");
}

// the categories in use (sub-folders), sorted
inline juce::StringArray userCategories()
{
    juce::StringArray c;
    for (auto& d : folder().findChildFiles (juce::File::findDirectories, false)) c.add (d.getFileName());
    for (auto& f : list()) c.addIfNotAlreadyThere (categoryOf (f));
    c.sort (true);
    return c;
}

// "My Filter" in "Filter" -> Documents/Spectra Grid/Code/Filter/My Filter.cpp (replaces a file of that name)
inline juce::File save (const juce::String& name, const juce::String& source, bool cpp, const juce::String& category = {})
{
    auto dir = folder();
    const auto cat = juce::File::createLegalFileName (category.trim());
    if (cat.isNotEmpty() && cat != "My Code") dir = dir.getChildFile (cat);
    if (! dir.createDirectory()) return {};
    auto f = dir.getChildFile (juce::File::createLegalFileName (name.trim().isEmpty() ? juce::String ("My Code") : name.trim()) + (cpp ? ".cpp" : ".sgscript"));
    // the same name saved under another category moves there
    for (auto& old : list()) if (old != f && old.getFileName() == f.getFileName()) old.deleteFile();
    return f.replaceWithText (source, false, false, nullptr) ? f : juce::File();      // the text exactly as written (no line-ending conversion)
}

// the module name declared in the code (SG_NAME / @name), for a default file name
inline juce::String declaredName (const juce::String& src, bool cpp)
{
    juce::StringArray lines; lines.addLines (src);
    for (auto& l : lines)
    {
        const auto t = l.trim();
        if (cpp && t.startsWith ("SG_NAME")) return t.fromFirstOccurrenceOf ("(", false, false).upToLastOccurrenceOf (")", false, false).unquoted().trim();
        if (! cpp && t.startsWith ("@name")) return t.fromFirstOccurrenceOf ("@name", false, false).trim().unquoted().trim();
    }
    return {};
}
} // namespace sgui::codelib
