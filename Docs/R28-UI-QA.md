# R28 UI QA
Rebuild standalone and VST3 together. Start a fresh Module Structure Test or Full QA. IPC version 3 and checkpoint schema 7 prevent mixing R27 measurements.

Grid compact, expanded and resized views use the same local hit routing and knob/menu setters as production. The probe checks the centre target, writes an alternate value and restores it in the worker. JSON case attributes include targetsReached, writesRestored and constantControls. This does not open popup windows, simulate pointer drags or verify audio changes.

Fullscreen geometry uses three sizes and three text scales. Pixel analysis additionally samples unpatched editors at 900x600/100%, 1280x800/150%, 1920x1080/200%. LARGE_QUIET_AREA marks a contiguous low-detail rectangle covering at least 18% of the preview. Intentional canvases or inactive scopes may qualify. POINTER_BLOCKED means nine sample points missed an enabled standard control in its local container. Both are warnings, never automatic repair targets. Custom actions and controls drawn entirely in paint need dedicated fixtures.

Shared panels exercise synchronous JUCE callbacks and verify restoration. The Step Seq editor also tests Steps, Rate and Clock. A missing mutable binding is reported as incomplete coverage.

Automatic layout changes run at resize time, require no file rewrite and preserve patch settings. Sparse shelves are centred when at least 96 px and 20% of width remain free. Partial Grid rows distribute the remaining knobs and choices across the available width. No automatic edits to DSP or arbitrary custom actions.
