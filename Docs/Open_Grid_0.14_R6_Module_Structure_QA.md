# Open Grid 0.14 — R6 Module Structure QA

Base: Open_Grid_0.14_Product_Random_R5.zip. The existing project tree and DSP source files are preserved.

## Changes
- Shared native face renderer moved from GridCanvas into ModuleDisplay.cpp without changing the existing drawing implementation. Grid, Builder Panel and exported product Panel now use it. The product export revision has changed to OG_PRODUCT_RENDERER_014_R6_STRUCTURE.
- Compact faces no longer allocate a second display for editor tags with no secondary renderer (including generic JUCE DSP/filter lab/delay tags). FX audio visualization remains available where it has a real renderer.
- The SVF's Character/Quality settings stay in the Inspector, saved patch and DSP; they are excluded from generated native module faces and fullscreen parameter panels. FM Amount/Mode are available on native filter faces only when the explicit external FM input is wired. The FM socket remains reachable. Attaching/detaching a cable never resets the parameter. Ordinary modulation knobs and all unrelated engine settings remain editable.
- ParamPanel excludes hidden parameters before assembling the automatic More group; connection changes refresh the existing editor. Compact groups stop stretching horizontally. Choice-only rows do not reserve knob-height space. Label/cell metrics follow text scale. Filter/ADHSR graph and parameter panel use coordinated geometry.
- Auto-generated Panel cards include connected FM controls without replacing other controls; extra rows enlarge the card. Only actual visual widgets reserve display space. Manually positioned widgets and existing custom panel design documents are retained. The renderer does not automatically delete existing user-authored widgets.

## Run
1. Open the updated Spectra_grid.jucer in Projucer and re-save/regenerate the VisualStudio2026 solution (two new C++ source units).
2. Build the matching Open Grid Standalone in the desired configuration. Run it at least once so the matching helper is registered.
3. In Open Grid QA Suite, select **Module Structure Test** for the geometry-only suite, **Run Full QA** for DSP/graph + structure, or **Run QA** for the original quick DSP/graph mode.
4. Save TXT + JSON manually at any point, or let QA finish/cancel to save automatically. Reports appear in Documents/Open Grid QA. **Copy AI repair instructions** copies grouped findings and the QA log; attach the JSON for complete cases.

## What is actually measured
- Actual GridCanvas layout in compact/expanded normal and resized faces; actual native fullscreen JUCE editors at 900x600, 1280x800, 1920x1080.
- 100%, 150%, 200% text-scale layout; nonempty bounds, sibling/control overlap, label width, excessive vertical/bottom gaps, actual filter/envelope graph-to-control gap, connected-port visibility, duplicate bindings and known redundant controls.
- Disconnect, attach and detach a matching source for a filter's FM input or one representative mirrored/modulation port, when supported.
- The QA worker remains isolated, IPC/heartbeat/cancellation/checkpoints retained. No user patch or audio device is used. External hosted plugins and script/C++ fixtures are explicitly skipped. Modules without a usable native fullscreen route have that scenario skipped.
- JSON includes the raw diagnostic tree, flat issues with module/view/cable/size/scale/source/expected/actual/bounds/repair, counts, status, worker identity metadata and common log. TXT groups repeated findings to simplify repair. Suggested repairs are not automatically applied.
- Geometry diagnostics do not prove pixel-perfect rendering, user interaction, or correct DSP. Actual compiled VST3/Standalone product execution is a separate test. Specialized painted visuals without instrumentation are not exhaustively audited. Custom static user-authored product widgets are intentionally not dynamically deleted based on cable changes.

## Local verification
Portable C++ tests in Tests/ModuleStructurePortableResults.txt were executed. Projucer XML/source registration and export exclusion of QA code were checked. The extracted native drawing function was compared byte-for-byte (body) with R5. No Source/Core files changed.
Windows/MSVC/JUCE GUI build, live QA worker operation and exported DAW product execution have not been run in the current environment. No fabricated QA findings are included; run the new suite to obtain actual runtime results.
