// =============================================================================
//  Spectra Grid - plugin project exporter
// =============================================================================
#include "Exporter.h"
#include "ProductLayout.h"
#include "../Core/SGCppNode.h"
#include <set>
#include <cstdio>
#include <functional>

namespace sgui
{
static juce::String randomId()
{
    static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    juce::Random r;
    juce::String s;
    for (int i = 0; i < 6; ++i) s += juce::String::charToString ((juce::juce_wchar) chars[r.nextInt (62)]);
    return s;
}

static juce::String sanitize (juce::String n)
{
    n = n.retainCharacters ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_ ").trim().replaceCharacter (' ', '_');
    return n.isEmpty() ? juce::String ("GridPlugin") : n;
}

// The product uses its own editor. SGEngine, SGModulesSpectral and HostedPlugin
// already include the implementation files in the second row.
static const juce::StringArray& skippedProductUnits()
{
    static const juce::StringArray names {
        "PluginEditor", "BuildPanel", "CodeEditorPanel", "DebugPanel", "GridCanvas", "Inspector", "ModuleStructureQA",
        "SGModulesV27", "SGModulesV33", "SGModulesV44", "SGModulesMatrix10", "SGModulesGraph", "SGMorphEngine", "ClapHost"
    };
    return names;
}

juce::String Exporter::makeJucer (const ExportOptions& o, const juce::StringArray& relFiles, const juce::String& resourceFile)
{
    static const char* modules[] = { "juce_audio_basics", "juce_audio_devices", "juce_audio_formats", "juce_audio_plugin_client",
                                     "juce_audio_processors", "juce_audio_processors_headless", "juce_audio_utils", "juce_core",
                                     "juce_data_structures", "juce_events", "juce_graphics", "juce_gui_basics", "juce_gui_extra", "juce_opengl" };
    juce::StringArray formats;
    if (o.vst3) formats.add ("buildVST3");
    if (o.standalone) formats.add ("buildStandalone");
    if (o.au) formats.add ("buildAU");
    if (o.lv2) formats.add ("buildLV2");
    const juce::String chars = juce::String (o.isSynth ? "pluginIsSynth,pluginWantsMidiIn" : "pluginWantsMidiIn") + ",pluginProducesMidiOut";
    const auto name = sanitize (o.name);

    juce::XmlElement root ("JUCERPROJECT");
    root.setAttribute ("id", randomId());
    root.setAttribute ("name", name);
    root.setAttribute ("projectType", "audioplug");
    root.setAttribute ("useAppConfig", "0");
    root.setAttribute ("addUsingNamespaceToJuceHeader", "0");
    root.setAttribute ("jucerFormatVersion", "1");
    root.setAttribute ("companyName", o.company);
    root.setAttribute ("version", o.version);
    root.setAttribute ("pluginName", o.name);
    root.setAttribute ("pluginDesc", o.name + " - built with Open Grid");
    root.setAttribute ("pluginManufacturer", o.company);
    root.setAttribute ("pluginManufacturerCode", "SpGr");
    root.setAttribute ("pluginCode", o.code.substring (0, 4).paddedRight ('x', 4));
    root.setAttribute ("pluginFormats", formats.joinIntoString (","));
    root.setAttribute ("pluginCharacteristicsValue", chars);
    root.setAttribute ("pluginVST3Category", o.noteFx ? "Instrument,Generator" : o.isSynth ? "Instrument,Synth" : "Fx");
    root.setAttribute ("cppLanguageStandard", "20");
    root.setAttribute ("defines", o.vulkanFFT ? "SG_EMBEDDED_PATCH=1 SG_VULKAN_FFT=1" : "SG_EMBEDDED_PATCH=1");

    auto* main = root.createNewChildElement ("MAINGROUP");
    main->setAttribute ("id", randomId());
    main->setAttribute ("name", name);
    std::map<juce::String, juce::XmlElement*> groups;
    for (auto& f : relFiles)
    {
        const auto folder = f.upToLastOccurrenceOf ("/", false, false);
        auto*& grp = groups[folder];
        if (grp == nullptr)
        {
            grp = main->createNewChildElement ("GROUP");
            grp->setAttribute ("id", "{" + juce::Uuid().toDashedString().toUpperCase() + "}");
            grp->setAttribute ("name", folder);
        }
        auto* fe = grp->createNewChildElement ("FILE");
        fe->setAttribute ("id", randomId());
        fe->setAttribute ("name", f.fromLastOccurrenceOf ("/", false, false));
        const auto stem = f.fromLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf (".", false, false);
        fe->setAttribute ("compile", f.endsWith (".cpp") && ! skippedProductUnits().contains (stem) ? "1" : "0");
        fe->setAttribute ("resource", "0");
        fe->setAttribute ("file", f);
    }
    auto* res = main->createNewChildElement ("GROUP");
    res->setAttribute ("id", "{" + juce::Uuid().toDashedString().toUpperCase() + "}");
    res->setAttribute ("name", "Resources");
    auto* rf = res->createNewChildElement ("FILE");
    rf->setAttribute ("id", randomId());
    rf->setAttribute ("name", resourceFile.fromLastOccurrenceOf ("/", false, false));
    rf->setAttribute ("compile", "0");
    rf->setAttribute ("resource", "1");
    rf->setAttribute ("file", resourceFile);

    auto* mods = root.createNewChildElement ("MODULES");
    for (auto* m : modules)
    {
        auto* me = mods->createNewChildElement ("MODULE");
        me->setAttribute ("id", m); me->setAttribute ("showAllCode", "1"); me->setAttribute ("useLocalCopy", "0");
        me->setAttribute ("useGlobalPath", o.juceDir.isDirectory() ? "0" : "1");
    }
    auto* opts = root.createNewChildElement ("JUCEOPTIONS");
    opts->setAttribute ("JUCE_STRICT_REFCOUNTEDPOINTER", "1");
    opts->setAttribute ("JUCE_VST3_CAN_REPLACE_VST2", "0");
    opts->setAttribute ("JUCE_PLUGINHOST_VST3", "1");          // exported patches may contain hosted plugins
    auto* ex = root.createNewChildElement ("EXPORTFORMATS");
    auto* vs = ex->createNewChildElement ("VS2026");
    vs->setAttribute ("targetFolder", "Builds/VisualStudio2026");
    vs->setAttribute ("extraCompilerFlags", "/bigobj");
    auto* cfgs = vs->createNewChildElement ("CONFIGURATIONS");
    for (bool dbg : { true, false })
    {
        auto* c = cfgs->createNewChildElement ("CONFIGURATION");
        c->setAttribute ("isDebug", dbg ? "1" : "0");
        c->setAttribute ("name", dbg ? "Debug" : "Release");
        c->setAttribute ("targetName", name);
        if (! dbg) { c->setAttribute ("optimisation", "3"); c->setAttribute ("linkTimeOptimisation", "1"); }
    }
    auto* mp = vs->createNewChildElement ("MODULEPATHS");
    if (o.juceDir.isDirectory())
        for (auto* m : modules)
        {
            auto* e = mp->createNewChildElement ("MODULEPATH");
            e->setAttribute ("id", m);
            e->setAttribute ("path", o.juceDir.getChildFile ("modules").getFullPathName());
        }
    auto* xc = ex->createNewChildElement ("XCODE_MAC");
    xc->setAttribute ("targetFolder", "Builds/MacOSX");
    auto* xcfg = xc->createNewChildElement ("CONFIGURATIONS");
    for (bool dbg : { true, false })
    {
        auto* c = xcfg->createNewChildElement ("CONFIGURATION");
        c->setAttribute ("isDebug", dbg ? "1" : "0"); c->setAttribute ("name", dbg ? "Debug" : "Release"); c->setAttribute ("targetName", name);
    }
    xc->createNewChildElement ("MODULEPATHS");
    return root.toString();
}

juce::String Exporter::targetName (const ExportOptions& o) { return sanitize (o.name); }

// CMake project: lets the in-app compiler build the plugin with any toolchain (MSVC, clang, gcc)
juce::String Exporter::makeCMake (const ExportOptions& o, const juce::String& resourceFile)
{
    const auto t = sanitize (o.name);
    juce::StringArray formats;
    if (o.vst3) formats.add ("VST3");
    if (o.standalone) formats.add ("Standalone");
    if (o.au) formats.add ("AU");
    if (o.lv2) formats.add ("LV2");
    if (formats.isEmpty()) formats.add ("VST3");
    juce::StringArray products = formats;
    if (o.clap) products.add ("CLAP");
    auto q = [] (const juce::String& x) { return "\"" + x.replace ("\\", "/").replace ("\"", "'") + "\""; };
    const auto code = o.code.retainCharacters ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789").substring (0, 4).paddedRight ('x', 4);
    juce::String s;
    s << "# Generated by Open Grid - builds " << products.joinIntoString (" + ") << " with any CMake toolchain.\n"
      << "#   cmake -S . -B build -DSG_JUCE_DIR=<path to JUCE>\n"
      << "#   cmake --build build --config Release\n"
      << "cmake_minimum_required(VERSION 3.22)\n"
      << "project(" << t << " VERSION " << o.version << " LANGUAGES C CXX)\n\n"
      << "set(CMAKE_CXX_STANDARD 20)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
      << "if(MSVC)\n  set(CMAKE_MSVC_RUNTIME_LIBRARY \"MultiThreaded$<$<CONFIG:Debug>:Debug>\")\nendif()\n\n"
      << "set(SG_JUCE_DIR " << q (o.juceDir.getFullPathName()) << " CACHE PATH \"JUCE 9 folder (contains CMakeLists.txt and modules/)\")\n"
      << "option(SG_WITH_OPENGL \"GPU-accelerated UI (juce_opengl)\" " << (o.openGL ? "ON" : "OFF") << ")\n"
      << "option(SG_LTO \"link-time optimisation (smaller / slightly faster binaries, much slower links)\" OFF)\n"
      << "set(SG_EXTRA_DEFINITIONS \"\" CACHE STRING \"extra compile definitions (;-separated)\")\n"
      << "if(NOT EXISTS \"${SG_JUCE_DIR}/modules/juce_core\")\n"
      << "  message(FATAL_ERROR \"JUCE not found at '${SG_JUCE_DIR}'. Pass -DSG_JUCE_DIR=<path to JUCE>.\")\nendif()\n"
      << "add_subdirectory(\"${SG_JUCE_DIR}\" \"${CMAKE_BINARY_DIR}/JUCE\")\n\n"
      << "juce_add_plugin(" << t << "\n"
      << "    ICON_BIG Resources/Icon/ProductIcon.png\n"
      << "    ICON_SMALL Resources/Icon/ProductIcon.png\n"
      << "    COMPANY_NAME " << q (o.company) << "\n"
      << "    PRODUCT_NAME " << q (o.name) << "\n"
      << "    VERSION " << o.version << "\n"
      << "    IS_SYNTH " << (o.isSynth ? "TRUE" : "FALSE") << "\n"
      << "    NEEDS_MIDI_INPUT TRUE\n    NEEDS_MIDI_OUTPUT TRUE\n    IS_MIDI_EFFECT FALSE\n"
      << "    PLUGIN_MANUFACTURER_CODE SpGr\n"
      << "    PLUGIN_CODE " << code << "\n"
      << "    FORMATS " << formats.joinIntoString (" ") << "\n"
      << "    VST3_CATEGORIES " << (o.noteFx ? "Instrument Generator" : o.isSynth ? "Instrument Synth" : "Fx") << "\n"
      << "    LV2URI \"urn:spectragrid:" << t.toLowerCase() << "\"\n"
      << "    BUNDLE_ID \"com.spectragrid." << t.toLowerCase() << "\"\n"
      << "    COPY_PLUGIN_AFTER_BUILD FALSE)\n\n"
      << "juce_generate_juce_header(" << t << ")\n"
      << "file(GLOB SG_SOURCES CONFIGURE_DEPENDS Source/Core/*.cpp Source/Plugin/*.cpp Source/UI/*.cpp)\n"
      << "list(FILTER SG_SOURCES EXCLUDE REGEX \"/(" << skippedProductUnits().joinIntoString ("|") << ")[.]cpp$\")\n"
      << "target_sources(" << t << " PRIVATE ${SG_SOURCES})\n"
      << "target_include_directories(" << t << " PRIVATE Source)\n"
      << "juce_add_binary_data(" << t << "_Data SOURCES " << resourceFile << ")\n\n"
      << "target_compile_definitions(" << t << " PUBLIC\n"
      << "    SG_EMBEDDED_PATCH=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0\n"
      << "    SG_VULKAN_FFT=" << (o.vulkanFFT ? "1" : "0") << "\n"
      << "    JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1\n"
      << "    ${SG_EXTRA_DEFINITIONS})\n"
      << "if(UNIX AND NOT APPLE)\n"
      << "  find_package(ALSA QUIET)\n"
      << "  if(NOT ALSA_FOUND)\n    target_compile_definitions(" << t << " PUBLIC JUCE_ALSA=0)\n  endif()\n"
      << "endif()\n"
      << "target_link_libraries(" << t << "\n"
      << "    PRIVATE " << t << "_Data juce::juce_audio_utils juce::juce_audio_processors juce::juce_gui_extra juce::juce_dsp\n"
      << "    PUBLIC juce::juce_recommended_config_flags)\n"
      << "if(SG_LTO)\n  target_link_libraries(" << t << " PUBLIC juce::juce_recommended_lto_flags)\nendif()\n"
      << "if(SG_WITH_OPENGL)\n  target_link_libraries(" << t << " PRIVATE juce::juce_opengl)\n"
      << "else()\n  target_compile_definitions(" << t << " PUBLIC SG_NO_OPENGL=1)\nendif()\n"
      << "if(MSVC)\n  target_compile_options(" << t << " PRIVATE /bigobj /MP /wd4100 /wd4244 /wd4267 /wd4305)\n"
      << "else()\n  target_compile_options(" << t << " PRIVATE -Wno-unused-parameter -Wno-shadow -Wno-sign-conversion -Wno-conversion -Wno-float-conversion -Wno-implicit-float-conversion)\nendif()\n"
      << "# free LLVM Clang (llvm-mingw) / MinGW: link libc++, libunwind and winpthreads statically - the plugin needs no extra DLLs\n"
      << "if(MINGW)\n  target_link_options(" << t << " INTERFACE -static)\n"
      << "  if(CMAKE_CXX_COMPILER_ID STREQUAL \"GNU\")\n    target_compile_options(" << t << " PRIVATE -Wa,-mbig-obj)\n  endif()\nendif()\n";
    // v21 CLAP: clap-juce-extensions (MIT) wraps the same plugin as a .clap (target <name>_CLAP)
    const juce::String features = o.noteFx ? "note-effect" : o.isSynth ? "instrument synthesizer" : "audio-effect";
    s << "\n# CLAP plugin (clap-juce-extensions, MIT): builds the target " << t << "_CLAP\n"
      << "option(SG_CLAP \"Also build a CLAP plugin\" " << (o.clap ? "ON" : "OFF") << ")\n"
      << "set(SG_CLAP_EXTENSIONS " << q (o.clapExtDir.getFullPathName()) << " CACHE PATH \"clap-juce-extensions folder\")\n"
      << "if(SG_CLAP)\n"
      << "  if(NOT EXISTS \"${SG_CLAP_EXTENSIONS}/CMakeLists.txt\")\n"
      << "    message(FATAL_ERROR \"CLAP SDK missing. Build with CLAP selected in Open Grid to download it automatically, or pass -DSG_CLAP_EXTENSIONS=<path>.\")\n"
      << "  endif()\n"
      << "  add_subdirectory(\"${SG_CLAP_EXTENSIONS}\" \"${CMAKE_BINARY_DIR}/clap-juce-extensions\" EXCLUDE_FROM_ALL)\n"
      << "  clap_juce_extensions_plugin(TARGET " << t << "\n"
      << "      CLAP_ID \"com.opengrid." << t.toLowerCase() << "\"\n"
      << "      CLAP_FEATURES " << features << ")\n"
      << "endif()\n";
    return s;
}

juce::String Exporter::writeProject (const ExportOptions& o, const juce::File& sourceRoot, const juce::File& destParent,
                                     const juce::String& patchXml, juce::File& outJucer)
{
    if (! isSourceRoot (sourceRoot)) return "The selected folder is not an Open Grid source project (Source/Core/SGEngine.h not found).";
    // A remembered SDK/source directory can point at an earlier release.
    // Refuse to build a mismatched renderer instead of silently publishing it.
    if (! sourceRoot.getChildFile ("Source/UI/ProductLayout.h").loadFileAsString()
               .contains (productlayout::rendererRevision))
        return "The selected source folder contains an older product renderer. Select the updated Open Grid Sources folder.";
    if (! sourceRoot.getChildFile ("Source/Core/SGParameterRamp.h").loadFileAsString().contains ("milliseconds = 1.5")
        || ! sourceRoot.getChildFile ("Source/Core/SGNode.h").loadFileAsString().contains ("advanceParameterRamps")
        || ! sourceRoot.getChildFile ("Source/Core/SGRampSimd.h").existsAsFile()
        || ! sourceRoot.getChildFile ("Source/Core/SGNode.h").loadFileAsString().contains ("bypassGlobalSmoothing"))
        return "The selected source folder lacks the R32 parameter ramp. Select updated Open Grid Sources.";
    auto product = juce::parseXML (patchXml);
    if (! product || ! product->hasTagName ("SpectraGridPatch"))
        return "Invalid product graph snapshot.";
    const auto name = sanitize (o.name);
    auto dest = destParent.getChildFile (name);
    if (dest.exists() && ! dest.isDirectory()) return "Destination exists and is not a folder.";
    if (! dest.createDirectory()) return "Could not create " + dest.getFullPathName();

    // Export the vendored headers used by the Vulkan discovery code.
    const auto thirdParty = sourceRoot.getChildFile ("Source/ThirdParty");
    if (thirdParty.isDirectory())
    {
        for (const auto& file : thirdParty.findChildFiles (juce::File::findFiles, true, "*"))
        {
            const auto target = dest.getChildFile ("Source/ThirdParty")
                                    .getChildFile (file.getRelativePathFrom (thirdParty));
            if (target.existsAsFile() && target.hasIdenticalContentTo (file)) continue;
            if (! target.getParentDirectory().createDirectory() || ! file.copyFileTo (target))
                return "Copy failed: " + file.getFullPathName();
        }
    }

    juce::StringArray rel;
    // PluginEditor.cpp includes this asset relative to Source/Plugin.
    {
        const juce::String iconPath = "Resources/Icon/OpenGridSmallPng.inc";
        const auto icon = sourceRoot.getChildFile (iconPath);
        const auto target = dest.getChildFile (iconPath);
        if (! icon.existsAsFile()) return "Missing source file: " + icon.getFullPathName();
        if (! (target.existsAsFile() && target.hasIdenticalContentTo (icon))
            && (! target.getParentDirectory().createDirectory() || ! icon.copyFileTo (target)))
            return "Copy failed: " + icon.getFullPathName();
    }
    {
        const auto icon = sourceRoot.getChildFile ("Resources/Icon/open_grid_icon_256.png");
        const auto target = dest.getChildFile ("Resources/Icon/ProductIcon.png");
        if (! icon.existsAsFile()) return "Missing default product icon: " + icon.getFullPathName();
        if (! (target.existsAsFile() && target.hasIdenticalContentTo (icon)) && ! icon.copyFileTo (target))
            return "Could not copy product icon";
    }
    for (auto sub : { "Source/Core", "Source/Plugin", "Source/UI" })
    {
        auto srcDir = sourceRoot.getChildFile (sub);
        auto dstDir = dest.getChildFile (sub);
        dstDir.createDirectory();
        for (auto& f : srcDir.findChildFiles (juce::File::findFiles, false, "*.h;*.cpp;*.inc"))
        {
            // Export public include fragments, never local training overrides.
            if (f.getFileName().endsWithIgnoreCase (".private.inc")) continue;
            const auto target = dstDir.getChildFile (f.getFileName());
            // unchanged files keep their timestamps so rebuilds are incremental
            if (! (target.existsAsFile() && target.getSize() == f.getSize() && target.hasIdenticalContentTo (f)))
                if (! f.copyFileTo (target)) return "Copy failed: " + f.getFullPathName();
            rel.add (juce::String (sub) + "/" + f.getFileName());
        }
    }
    // C++ Code modules are compiled into the plugin (no compiler needed where it runs)
    {
        juce::String gen;
        gen << "// generated by Open Grid: the C++ Code modules of the exported patch\n"
            << "#include \"SGCppAbi.h\"\n"
            << "#include <cmath>\n#include <cstdint>\n#include <cstddef>\n#include <cstring>\n#include <cstdlib>\n#include <algorithm>\n#include <array>\n"
            << "#include <vector>\n#include <complex>\n#include <limits>\n#include <numeric>\n#include <random>\n#include <utility>\n#include <new>\n\n";
        juce::StringArray regs;
        std::set<uint64_t> done;
        std::function<void (const juce::XmlElement&)> walk = [&] (const juce::XmlElement& x)
        {
            if (x.hasTagName ("Node") && x.getStringAttribute ("type") == "cpp_code")
                for (auto* xe : x.getChildWithTagNameIterator ("ExtraS"))
                    if (xe->getStringAttribute ("key") == "cppsource")
                    {
                        const auto src = xe->getStringAttribute ("value").toStdString();
                        const auto d = sg::cpp::parse (src);
                        const auto h = sg::cpp::sourceHash (src);
                        if (! d.ok() || ! done.insert (h).second) continue;
                        gen << juce::String (sg::cpp::generate (src, d, true)) << "\n";
                        char hx[32]; std::snprintf (hx, sizeof (hx), "%016llx", (unsigned long long) h);
                        regs.add ("    sg::cpp::registerStatic (0x" + juce::String (hx) + "ull, &sgu_" + juce::String (hx) + "::sgAbi);");
                    }
            for (auto* c : x.getChildIterator()) walk (*c);
        };
        if (auto xml = juce::parseXML (patchXml)) walk (*xml);
        gen << "namespace sg\n{\nvoid sgRegisterStaticCppModules()\n{\n" << regs.joinIntoString ("\n") << (regs.isEmpty() ? "" : "\n") << "}\n}\n";
        auto f = dest.getChildFile ("Source/Core/SGCppStatic.cpp");
        if (! (f.existsAsFile() && f.loadFileAsString() == gen) && ! f.replaceWithText (gen))
            return "Could not write generated C++ modules: " + f.getFullPathName();
    }
    rel.sort (true);
    const juce::String resource = "Resources/EmbeddedPatch.sgpatch";
    dest.getChildFile ("Resources").createDirectory();
    auto writeIfChanged = [] (const juce::File& f, const juce::String& text)
    {
        if (f.existsAsFile() && f.loadFileAsString() == text) return true;
        return f.replaceWithText (text);
    };
    const auto embedded = dest.getChildFile (resource);
    if (! writeIfChanged (embedded, patchXml) || embedded.loadFileAsString() != patchXml)
        return "Could not verify the embedded product snapshot.";

    outJucer = dest.getChildFile (name + ".jucer");
    if (! writeIfChanged (outJucer, makeJucer (o, rel, resource))) return "Could not write " + outJucer.getFullPathName();
    if (! writeIfChanged (dest.getChildFile ("CMakeLists.txt"), makeCMake (o, resource))) return "Could not write CMakeLists.txt";

    juce::String readme;
    readme << o.name << " - exported from Open Grid\n\n"
           << "1. Open " << name << ".jucer in the Projucer (JUCE 9) and press 'Save' to generate the IDE project.\n"
           << "   (Modules use the Projucer global JUCE path - set it in Projucer > Global Paths.)\n"
           << "2. Open Builds/VisualStudio2026/" << name << ".sln, choose Release | x64 and build.\n"
           << "3. Outputs: " << name << ".vst3 (VST3) and " << name << ".exe (Standalone).\n\n"
           << "Or with CMake (this is what Open Grid's BUILD tab runs):\n"
           << "   cmake -S . -B build -DSG_JUCE_DIR=<path to JUCE>\n"
           << "   cmake --build build --config Release\n"
           << "   Products are in build/" << name << "_artefacts/Release/\n\n"
           << "The current patch is embedded as Resources/EmbeddedPatch.sgpatch (SG_EMBEDDED_PATCH=1) and loads on start.\n";
    dest.getChildFile ("README.txt").replaceWithText (readme);
    return {};
}

void Exporter::run (SpectraGridProcessor& proc, juce::Component* parent)
{
    juce::Component::SafePointer<juce::Component> safeParent (parent);
    auto* aw = new juce::AlertWindow ("Compile patch as plugin",
                                      "Exports a complete JUCE project (VST3 + Standalone) that embeds this patch.\n"
                                      "Next you choose the Open Grid source project (the folder containing Source/Core) and the destination.",
                                      juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("name", juce::String (proc.patch.name).replaceCharacter (' ', '_'), "Plugin name");
    aw->addTextEditor ("company", "Open Grid", "Company");
    aw->addTextEditor ("code", "Sgp" + juce::String (juce::Random::getSystemRandom().nextInt (10)), "4-char plugin code");
    aw->addComboBox ("type", { "Instrument (synth)", "Audio effect" }, "Type");
    aw->addButton ("Export...", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([&proc, aw, safeParent] (int r)
    {
        if (r != 1) return;
        auto opts = std::make_shared<ExportOptions>();
        opts->name = aw->getTextEditorContents ("name");
        opts->company = aw->getTextEditorContents ("company");
        opts->code = aw->getTextEditorContents ("code");
        opts->isSynth = aw->getComboBoxComponent ("type")->getSelectedItemIndex() == 0;
        const auto patchXml = proc.productPatchToString();

        auto chooseDest = [&proc, opts, patchXml] (juce::File srcRoot)
        {
            auto fc = std::make_shared<juce::FileChooser> ("Choose destination folder for the exported project", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
            fc->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [fc, opts, patchXml, srcRoot] (const juce::FileChooser& c)
            {
                const auto d = c.getResult();
                if (d == juce::File()) return;
                juce::File jucer;
                const auto err = writeProject (*opts, srcRoot, d, patchXml, jucer);
                if (err.isNotEmpty()) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", err);
                else
                {
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Export complete",
                        "Project written to:\n" + jucer.getParentDirectory().getFullPathName() + "\n\nOpen the .jucer in the Projucer, save, then build the VST3 / Standalone targets.");
                    jucer.getParentDirectory().revealToUser();
                }
            });
        };

        const juce::File remembered (proc.sourceFolderForExport);
        if (isSourceRoot (remembered)) { chooseDest (remembered); return; }
        auto fc = std::make_shared<juce::FileChooser> ("Locate the Open Grid source project (the folder containing Source/Core)", juce::File());
        fc->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [fc, &proc, chooseDest] (const juce::FileChooser& c)
        {
            const auto f = c.getResult();
            if (! isSourceRoot (f))
            {
                if (f != juce::File()) juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Wrong folder", "Source/Core/SGEngine.h was not found in that folder.");
                return;
            }
            proc.sourceFolderForExport = f.getFullPathName();
            chooseDest (f);
        });
    }), true);
    (void) safeParent;
}

} // namespace sgui
