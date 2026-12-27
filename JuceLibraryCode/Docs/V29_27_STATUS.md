# V29.27 status - preset deletion everywhere

- Main preset browser: Ctrl+A then Delete removes everything selected. User presets go to the trash;
  factory presets are hidden from the browser (right-click a category > Restore factory presets).
- Save dialog: the Category list includes your own categories; re-saving keeps the preset's category;
  typing an existing category in different letter case uses the existing folder.
- Per-module preset browser: multi-select (Ctrl+A, Shift, Ctrl-click), Delete / Backspace key and
  "Delete selected..." in the right-click menu. "Default (init)" is the module reset and stays.
- MSEG / function presets (MSEG editor and the curve editor overlay): factory shapes can be deleted
  (Delete submenu, marked "(factory)") and restored.
- Resonator presets: factory bodies can be deleted and restored the same way.
- Hidden factory lists: <user app data>/SpectraGrid/HiddenFactory/<browser>.txt and
  SpectraGrid/hidden_factory_presets.txt (main browser). Deleting these files restores everything.
