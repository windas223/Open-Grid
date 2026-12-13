# Open Grid v39 (cumulative drop-in: copy Source/ and Tools/ over your project)

## New in v39
1. **Build > Product UI: Edit layout.**
   - Click "Edit layout" to move, resize, add or delete the controls right in the Product UI tab.
   - Click "Done" to play the product UI again.
2. **Modules appear and disappear in Product UI as you add or remove them on the grid,** even while you edit the layout.
   - This includes patches saved before module tracking existed: those used to miss the first module you added.
3. **Right-click menu on every control in the full-screen editors:**
   - **Lock / Unlock:** a locked parameter keeps its value when you load a module preset, use Random or morph. It shows a padlock and an amber name, and it's saved with the patch.
   - **Copy value / Paste value:** works between controls and editors, and with text from other apps (e.g. "2.5 kHz").
   - **Type value...:** accepts units such as 440 Hz, 2.5k, 1.5 s, 120 ms, -6 dB, 50 %, a choice name, or a note number / Hz on pitch knobs.
   - **Reset to default, Lock all, Unlock all.**
4. **Colour-coded global preset categories:**
   - Generators (Bass, Lead, Pad, Keys...) have their own bright colours, FX is violet, Code is cyan and Init is grey.
   - Your own categories get a stable colour.
   - Colours show as dots in the sidebar and as chips in the list.
5. **Open and small presets:**
   - The format is plain XML, documented in OPEN_PRESET_FORMAT.md.
   - Patches and module presets now store only the values that differ from the default, as the shortest exact number. Old files still load.

Everything from v38 is included.

## Tests
- New: `sg_test_paramtext`.
- All 31 suites pass, and the stress test passes.

**Caveat:** the UI and Plugin files (ParamPanel, PanelDesigner, BuildPanel, PresetBrowser, ModuleEditors, PatchIO, Theme.h) can't be compiled here because JUCE isn't available.

## Update: Help
- The Help window now opens on a new **What's new** section, with one topic per new feature:
  - Locks, copy / paste and typed values
  - Product UI layout editing
  - Preset rename and categories
  - Code macros, CC and outside controls
  - The open preset format
  - Earlier additions
- The new topics come up in Help search.

## Update: Docs/Module_Development_Manual.md
- **New guide:** how to declare DSP together with its GUI, in Spectra Script and in C++ Code.
- **Covers:** ports, parameters, every widget, controls for macros and other modules, built-in values (macros and CC), animated displays, drawn tables, two complete examples, real-time rules and a side-by-side quick reference.
- **Every example compiles:** the Script examples with the real compiler, the C++ examples with the real code generator plus g++.
- **Help link:** the in-app Help already points to this file.
