# Open Grid v38 (cumulative drop-in: copy Source/ and Tools/ over your project)

## New in v38
1. **Bug fix:** module UIs and visualisations kept running while you edit native or custom module code.
   Every code editor (Spectra Script, C++ Code, native source view) now docks on the right, so the grid stays live.
2. **Copy log** moved onto the same line as the Build tab's "Product UI" tab.
3. **Preset browser (main):**
   - Double-click a user preset to rename it. Factory presets still load on double-click.
   - Right-click a preset for Load, Rename, Delete, and Move to category (including New category).
   - "+ New category" in the sidebar. Empty categories still show.
   - Right-click your own category to rename or delete it. Deleting moves its presets to User, so nothing is lost.
4. **Module presets panel:**
   - Double-click to rename.
   - Right-click for Load, Rename, Delete, Move to category, and New category.
   - Subfolders act as categories, and the category name is shown dimmed on the right.
5. **Macros and MIDI CC in code:**
   - Spectra Script: `macro1` .. `macro16` (0..1, read-only) and `cc(74)` (any channel, 0..1; needs a whole number 0..127).
   - C++ Code: `ctx.macro[0..15]` and `ctx.cc(74)`. Older compiled modules still load.
6. **Controls for macros or other modules, declared from code:**
   - `ui knob macro3` / `SG_UI (knob, macro3)`: a Panel knob that drives host macro 3.
   - `ui slider Filter1.Cutoff "Cut"` / `SG_UI (slider, Filter1.Cutoff)`: controls another module's parameter.
     The module is matched by its label first, then its type name. Case, spaces and punctuation are ignored.
   - `ui value Env.Out`: shows another module's output.
   - `ui xy Level Osc.Pitch`: an XY pad mixing local and outside axes.

## Tests
- New: `sg_test_macrocc`.
- All 30 suites pass, and the stress test passes.

**Caveat:** the UI files (PresetBrowser, ModuleEditors, PanelDesigner, BuildPanel, PluginEditor, Theme.h) can't be compiled here because JUCE isn't available. Only the Core and the tests were built.
