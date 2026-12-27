# Open Grid v40 (cumulative drop-in: includes v38 and v39)

## New in v40: code icon on PANEL components
- In PANEL edit mode, module components show the same "</>" code icon as the module header on the GRID.
  - **Always shown on:** module cards (frames), module displays, and drawn wave tables (`ui wavedraw`).
  - **Shown on hover or selection:** knobs, sliders, meters and other controls bound to a module.
- **Spectra Script / C++ Code modules:** the icon opens the code editor, and the module updates live as you type.
- **Built-in modules:** the icon gives the grid's two choices: "Edit as code (fork)" or "View / edit the C++ source".
- **No icon:** Macros, hosted plugins and the audio output, same as on the grid.
- **Help:** the What's new section covers it.

Changed files:
- `UI/PanelDesigner.h/.cpp`
- `UI/GridCanvas.h`
- `Plugin/PluginEditor.cpp`
- `UI/HelpPanel.h`

**Caveat:** these files can't be compiled here because JUCE isn't available.

## Update: the PANEL code editor is the full grid editor
- **Same editor, with all its tools.** Opening code from PANEL (the </> icon) docks the code editor on the right of the panel. You get autocomplete, live diagnostics, the test bench, Apply (F5), examples and the C++ source view, exactly as beside the grid. The panel stays live and playable.
  - Before this fix, the editor opened with no space in PANEL mode, so it couldn't be seen.
- **"Edit as code" (fork) keeps every connection** from the grid and from PANEL:
  - cables
  - macro links and MIDI-learn (CC) links
  - locked parameters
  - shown mod inputs
  - every PANEL and product UI control bound to the module, which now drives the new Code module instead of disappearing
- **Changed files:** `UI/CodeEditorPanel.cpp` (forkToCode), `Plugin/PluginEditor.cpp` (docking in PANEL), `UI/HelpPanel.h`.
