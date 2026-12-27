# Open Grid User Manual

**Product:** Open Grid modular audio instrument, effect, and note-processing environment  
**Project/source folder:** Spectra Grid  
**Applies to:** Open Grid standalone application, Open Grid VST3, and patches exported from the BUILD workspace

> This manual describes the application represented by the current source tree. Module controls and editor gestures can differ by module and may change as the project evolves. For exact parameter names and signal requirements, use the module's live description in the Inspector or search for it in the in-app Help (F1).

**Edition:** Complete Autonomous DSP Intelligence — MSVC compatibility source revision.

**Verification status:** This edition describes the source implementation. Windows compilation, runtime behavior, audio quality and GPU performance have not been verified for this revision.

## Contents

1. [What Open Grid is](#1-what-open-grid-is)
2. [First launch and quick start](#2-first-launch-and-quick-start)
3. [The main window](#3-the-main-window)
4. [Building a patch in GRID](#4-building-a-patch-in-grid)
5. [Modules, ports, and signal flow](#5-modules-ports-and-signal-flow)
6. [Parameters, modulation, and performance](#6-parameters-modulation-and-performance)
7. [Specialized editors](#7-specialized-editors)
8. [Designing a PANEL](#8-designing-a-panel)
9. [Saving, presets, and patch files](#9-saving-presets-and-patch-files)
10. [Building a plugin or standalone product](#10-building-a-plugin-or-standalone-product)
11. [Using Open Grid in a VST3 host](#11-using-open-grid-in-a-vst3-host)
12. [CPU, audio quality, and debugging](#12-cpu-audio-quality-and-debugging)
13. [Keyboard and mouse reference](#13-keyboard-and-mouse-reference)
14. [Troubleshooting](#14-troubleshooting)
15. [Glossary](#15-glossary)
16. [DSP Lab current workflow](#dsp-lab-current-workflow)
17. [Oscillator Discovery](#oscillator-discovery)
18. [Filter experiment](#filter-experiment)
19. [Neural architecture evolution](#neural-architecture-evolution)
20. [Sample-accurate control modulation](#sample-accurate-control-modulation)

## 1. What Open Grid is

Open Grid is a node-based environment for building instruments, audio effects, and MIDI/note processors. A patch is a graph of modules connected by typed ports. The GRID workspace is where you build and inspect that graph. The PANEL workspace lets you create a playable control surface for the patch. A patch can be saved as a project file or exported through BUILD as its own product.

Open Grid is available as a standalone application and a VST3 plugin. The editor and patching model are shared. Standalone is useful when selecting an audio device directly; inside a host, the host manages audio, MIDI, transport, and project state.

There are three related things to keep distinct:

- **Open Grid application/plugin:** the general-purpose environment used to create and run patches.
- **Patch file:** an editable graph and its saved state, including supported panel and editor data.
- **BUILD product:** a separately exported instrument, effect, or Note FX product containing the patch as it was at export time. Export it again after changing the patch if you want the product updated.

## 2. First launch and quick start

1. Open **Options** and choose **New patch from template** to start from a suitable example, or create a blank patch.
2. Go to **GRID**. Press **Tab** or **Space** to open Quick Add, search for a module, and press **Enter** to add the highlighted result. You can also use the left module browser.
3. Add an output module appropriate to the patch role. For an instrument, create a sound source and connect it to an audio output. For Audio FX, use an Audio In source and an audio output. For Note FX, connect note-processing modules to a MIDI Out module.
4. Connect compatible ports by dragging from an output port to an input port. A port highlights when the connection is accepted.
5. Select a module to inspect its description and controls on the right. Double-click a module's body, header, or supported display to open its specialized editor.
6. Audition the patch using the host's MIDI keyboard or the on-screen keybed. Check the audio device and patch mode if there is no sound.
7. Save the patch from **Options**. To create a distributable plugin or standalone product, open **BUILD**, select the targets, and build/export.

The exact template names and available modules depend on the current build. Use the Help search or module browser to discover the installed catalog.

## 3. The main window

### Top bar

The top bar provides the main workspaces, patch and performance controls, preset navigation, CPU/voice readouts, Help, and emergency stop/resume. Available controls can be compacted or hidden at narrow editor sizes.

- **GRID** opens the node graph.
- **PANEL** opens the control-surface designer/player.
- **BUILD** configures and exports a patch as a separate product.
- **Options** contains patch actions and settings, including patch mode, audio/engine options, and MPE settings.
- **Preset bar** selects the current preset and navigates/favourites presets.
- **Help / F1** opens searchable application and module help.
- **Emergency stop** immediately silences and resets the running patch; activate it again to resume.

### GRID side panels

The left browser searches and categorizes modules and other available content. The right **Inspector** shows the selected module's category, processing domain, description, parameters, and module-specific actions. The Debugger provides signal probes, engine status, warnings, and diagnostic information.

### Help and live module reference

Press **F1** and search for a workspace, feature, or module. The module reference is populated from the registered module catalog in the running application, so it is the best source for the exact current description of each built-in module. Select a module in GRID and read the Inspector description for its input requirements, parameter behavior, and editor gestures.

## 4. Building a patch in GRID

### Add, move, and select modules

- Open Quick Add with **Tab** or **Space**, type a search, and press **Enter** to add the selection.
- Use the left browser to browse module categories and search available modules.
- Drag a module header to move it.
- Select a module to show its details in the Inspector.
- Double-click a supported module or display to open its full editor.
- Right-click a module, port, cable, or supported editor surface for context actions.
- Drag an output into empty canvas space to invoke connected-module quick-add where supported.

### Navigate a large graph

- **F** fits all modules in view.
- **+ / -** zoom the graph.
- The mouse wheel pans; **Ctrl+wheel** or a trackpad pinch zooms.
- Middle-button drag or **Alt-drag** pans the view.
- Use the minimap to move around a large patch.
- **Tidy** arranges modules according to signal flow. **Pan** mode changes how empty-canvas dragging behaves; with Pan enabled, drag empty canvas to move the view. With it disabled, drag to make a selection box.

### Selection and editing

Use the selection box to select multiple modules. Standard editing actions include delete, duplicate, copy/paste, select all, and undo/redo. Context menus expose additional module and graph operations. When a module is inside a macro/group, double-click the group to open it; the Inspector also describes group operations.

## 5. Modules, ports, and signal flow

### Port types

Open Grid distinguishes signal types visually and by label. The current DSP API defines **Audio**, **Pitch**, **Gate**, **Mod**, and **Phase** signals; MIDI-capable modules also exchange note events. Always check port labels and the Inspector if a connection is rejected or a patch is silent.

### Connect and disconnect

- Drag from an output to a compatible input.
- When an input supports summing, multiple connections can feed it. **Shift-drag** adds another cable where supported; without it, dragging an existing input connection can replace/change the cable.
- Double-click or **Alt-click** a cable to remove it.
- Right-click a cable or port to send it to a Debugger probe.
- A cable carries a signal; its color and the port label identify the signal family.

Not every module processes every sample in the same way. Some modules are event/MIDI sources, some are control-rate or modulation sources, and some perform audio-rate DSP. An unconnected module may still display activity or generate internally, but it only affects an audible output when it is in the active signal path or is otherwise used by the engine.

### Processing domains and graph activity

The Inspector identifies whether a module is per-voice/polyphonic, pre-voice/global, or post-voice/mono. Some modules allow changing their domain. A module marked **PRUNED** is not currently connected to a live output path and may not be evaluated as part of the audible graph. Connect its result to a live destination when you expect it to affect audio.

### Module categories

The current catalog groups modules into categories such as I/O, Note, Phase, Oscillator, Spectral, Granular, LFO, Envelope, Filter, Shaper, FX, Mix, Math, Logic, Utility, Plugins, and FFT. The exact module list depends on the build and the browser's hidden/replaced module policy. Search by name or use the in-app reference rather than relying on a fixed catalog printed in this document.

## 6. Parameters, modulation, and performance

### Parameters

The Inspector displays the selected module's parameters. Continuous parameters use sliders; discrete choices use menus. A slider can generally be dragged, fine-adjusted with **Shift-drag**, reset with double-click, or edited numerically where text entry is available. Parameter controls also appear in the panel designer's binding library.

### Modulation

Modulation is routed by connecting a modulation output to a compatible modulation input. Some parameter inputs accept modulation and combine it with a base parameter value. The module's own description explains how its modulation ports are interpreted, including whether the signal is added, replaces a value, or acts as an offset. Envelopes, LFOs, step/sequence sources, MIDI expression, and other control modules can be used as sources when their ports are compatible.

For reliable patches, begin with a static value, connect one modulation source, and inspect the destination response. Keep modulation depth and feedback paths controlled, especially when modulating gain, resonance, feedback, or pitch.

### Polyphony, voice mode, glide, and MPE

- The top bar sets the voice limit (up to 128 voices in the current interface), **Poly**, **Mono**, or **Legato** behavior, and glide.
- Poly allocates voices to notes. Mono reuses one voice; Legato changes retrigger behavior for connected notes.
- MPE can be enabled under **Options > Settings > MPE**. An MPE-capable routing module can expose per-note bend, pressure, and slide/timbre signals.
- The on-screen keybed can audition notes. The voice readout shows activity and the configured limit.
- Some oscillators expose their own unison/detune voice count, with a current engine ceiling of 32 unison voices where supported. This is separate from patch polyphony and can multiply CPU use.

The host or standalone audio device must deliver MIDI for a MIDI-played instrument. A sequencer or other event source may generate notes internally, according to that module's design.

### MIDI controllers, learn and program changes (v17)

- **MIDI Learn:** right-click any knob, choose **MIDI Learn**, then move a knob, fader or wheel on your controller. Use **Remove MIDI CC** in the same menu to undo it. Learned maps are saved with the patch, and they respond on any channel.
- **MIDI CC In** turns any controller (0-127, channel Any or 1-16) into a smoothed signal, a gate (on at 64 and above) and a trigger each time a value arrives.
- **Program In** outputs the last program change number. Use it to drive a Switch, Router or XFade.
- **MIDI Ctrl Out** sends a signal to the host as a Control Change, Pitch Bend (14-bit), Channel Pressure or Program Change. It only sends when the value changes.
- **64 macros** are now host-automatable (they were 16). The Map to macro menu groups them by 16.

### Microtuning (v17)

**Options > Settings > Tuning** loads a Scala scale (.scl) and, optionally, a keyboard mapping (.kbm). Every oscillator and pitch module follows the tuning. Keys marked `x` in the .kbm stay silent. The tuning is saved inside the patch.

MTS-ESP support is built in when you compile with ODDSound's free MTS-ESP client source:
1. Copy `libMTSClient.h` and `libMTSClient.cpp` from github.com/ODDSound/MTS-ESP (the Client folder) into `Source/Core`.
2. Add `SG_WITH_MTS_ESP=1` to the preprocessor definitions.

When an MTS-ESP master plug-in is loaded, it takes priority over the patch's own tuning. You can switch this off in the Tuning menu.

### Delay compensation (v17)

The engine adds up the latency of the slowest path to Audio Out and reports it to the host. That includes the limiter's look-ahead, every FFT module (latency = FFT size) and the Spectral Filter. The host then keeps the patch in time with other tracks. The value updates automatically when an FFT Size changes, and it is shown in the status line.

### Shared tables: Table Rec / Table Read (v17)

There are 32 numbered stereo tables that any number of modules can use.
- **Table Rec** writes into a table, up to 60 s each. **Once** records one take while Rec is high. **Loop** keeps overwriting. **Overdub** is a looper: the first take sets the loop length, then Rec adds the input on top, scaled by Feedback.
- **Table Read** reads a table in one of four modes:
  - **Phase 0..1**: scan it like a wavetable with a Phasor or LFO.
  - **Seconds** or **Samples**: read at a time position.
  - **Play**: play it at Speed. Pos sets the start point, and each Restart gate starts it again. In the per-voice domain this makes it a sampler of the live recording.

Tables stay intact when the patch is recompiled. They are not saved with the patch.

### Spectral Macro: build your own FFT effects (v18)

Add **Spectral Macro** (FFT category) and double-click it to go inside. Inside, the modules process a spectrum instead of a signal:
- Every frame, **FFT Bins In** outputs the spectrum one bin per sample: bin 0 = DC up to bin N/2 = Nyquist.
  - **Re** and **Im** are the complex value as two stereo signals. **Mag** and **Phase** are the same in polar form.
  - **Bin** is the bin number and **Hz** its frequency.
- Any modules process the bins. A filter acts *across frequency*, so a 1-pole smooths the spectrum. Compare + Multiply makes brick-wall filters and gates. Complex does complex maths.
- **Frame Delay** gives each bin's value from 1-16 frames ago, optionally shifted and with feedback. Use it for spectral delays, freezes and smearing, and phase-vocoder maths (phase difference between frames).
- **FFT Bins Out** resynthesises, from Re/Im or Mag/Phase.
- Every Macro In becomes a spectrum input; choose it with Bins In's **Port**. That means two inputs give cross-synthesis. Every Macro Out is an output port.
- **Settings:** FFT size 256-8192 and overlap 2/4/8x are on the Macro. The latency equals the FFT size and is reported to the host.
- **Domain:** the inside runs once (post-voice). Put a Spectral Macro after the voices, or in an audio-effect patch.
- **Multiply note:** Multiply's B knob (default 1) is added to its B input. Set it to 0 when a gate or mask drives B.

### More modules (v18)

| Group | Modules |
|---|---|
| Filters | **Analog Filter** with seven circuit models (Smooth SVF, Sallen-Key, Diode Ladder, Diode SVF, Transistor Ladder, OTA Cascade, CMOS SVF) (LP/BP/HP/Notch, 2x to 8x oversampled, nonlinear) · **Tilt EQ** · **Dynamic EQ** (band or sidechain detector; cut or boost) |
| Delays and space | **Long Delay** (30 s, sync, freeze, ping-pong, tape glide) · **Diffuser** (modulated allpass chain) · **Pitch Delay** (shimmer: pitch shifter in the feedback) |
| Rhythm | **Probability** · **Gate Repeat** (ratchets) · **Gate Length** · **Clock Quantize** · **Clock Multiply** · **Euclid** · **Shift Register** (Turing-machine style) · **Burst** |
| Analysis | **Pitch Track** (YIN: sing into a synth) · **Onset** · **Loudness** (BS.1770 LUFS + gain to target) · **Zero Cross** |
| Voices and wireless | **Voice Select** (one voice: index / newest / stack index) · **Send / Receive**: 64 wireless channels with no cable. They work across Macros and from voices into post-voice modules, and loops become feedback automatically. |

Delays now tell the engine how long their echoes can take, so a single hit into a long Delay is no longer cut off by the idle-module sleep. This also fixes the existing Delay and Delay Line.

### v19 additions

- **1024 macros:** every macro is host-automatable and drives any number of targets. **Map to macro > Next free macro** picks the first unused one. The Inspector only shows the macros a patch uses. (VST3 needs a fixed parameter list, so 1024 is the practical "unlimited".)
- **Linear Phase EQ:** low/high cut (12/24/48 dB), two shelves and two peaks. It's applied as a zero-phase curve, so there's no phase shift, only a constant delay equal to the FFT size, which is reported to the host.
- **Swing:** delays gates that start on an off-beat 1/8, 1/16 or 1/32 by Amount of a step. Gates that would merge are retriggered.
- **Allpass Delay:** a Schroeder allpass up to 1 s with modulation and flat magnitude. Use it to build diffusers, reverbs and dispersion.
- **Displays on the grid:**
  - **Spectrum:** log frequency with peak hold, plus Range, Tilt and Smooth.
  - **XY / Goniometer:** a stereo image with a correlation readout, or Lissajous.
  - **Scope 4:** four traces with a time base, range and trigger.
- **File Player** streams audio from disk with background read-ahead, so it never blocks audio.
  - Start it with the Play switch, with a Play gate (which restarts at Start), or with Host sync (it follows the song position).
  - It has Loop and Speed, and plays any file sample rate.
  - Choose the file in the Inspector.
- **File Recorder** writes 24-bit or 32-bit-float WAV in the background.
  - It starts a new file every time Rec goes high, or records continuously with "Always record".
  - Choose the folder in the Inspector; the default is Documents/Open Grid Recordings.
- **To Voice / From Voice:** feed a post-voice signal into **Voice Select** to deliver it to one voice. Sum Voice Select into a post-voice module to read one voice.

## 7. Specialized editors

Open an editor from the Inspector action button or by double-clicking the module's supported display. Editors are module-specific; use the labels and status text shown in that editor.

### Envelopes and editable curves

Envelope and curve modules may offer a larger editor for drawing control shapes. Select and move points, adjust segment behavior, or use the available context actions. The module help identifies what the curve controls and whether it is a conventional envelope, multi-segment curve, or another shape. Curves are saved with the patch when the module supports editable curve state.

### Sequencers and note editing

Sequencer modules may provide a piano-roll or step/lane editor. Use the visible lane tools and timing grid to add, move, resize, or edit events. Module parameters control the available timing, length, playback, swing, and synchronization behavior. Some sequencers accept MIDI-file import by dropping a `.mid` file onto the supported editor. Connect the sequencer's note output to a compatible instrument or MIDI destination. Since sequencer types differ, check that module's live description for lane meanings and event output.

### Oscillators, partials, and spectral tools

Oscillator editors can expose waveform drawing, partial/harmonic editing, wavetable frames, phase shaping, or spectral controls. Double-click the waveform or use the Inspector action to open the correct editor. Drawing tools and gestures are shown in the editor itself; some editors distinguish draw, line, smooth, and erase tools. A wavetable is a sequence of frames and can be imported, generated, processed, morphed, and exported using the controls provided by the Wavetable Editor. Supported wavetable WAV files use 2048 samples per frame in the current editor.

Spectral and phase-distortion modules have different synthesis models. Read each module description before routing it: a spectral oscillator can expose partial controls and masks, while a phase-distortion oscillator shapes oscillator phase. Higher detail, more voices, and intensive spectral operations can increase CPU load.

### Sampler and time stretching

The sampler editor provides audio loading and waveform-based navigation, with transport and warp functions where available. The current Help describes placing warp markers by clicking and removing a marker by double-clicking it; verify the editor's live tooltip/status text for the exact supported gesture in your sampler build. Warp points relate source positions to the timeline/beat grid and can introduce artifacts if placed inconsistently. Set the source/tempo relationship first, audition changes, and avoid unnecessarily dense marker placement.

### Granular editor

The granular module can use an audio source or a connected live input, depending on its mode. The full editor exposes its waveform and granular controls; the exact set depends on the selected granular module. Source position, grain size/density, pitch, window, and mix commonly define the behavior, but parameter availability and units are module-specific. Load or drop a supported sound file if the editor accepts it, then check that the source mode and audio/note trigger requirements match your patch. If output is silent, see [Troubleshooting](#14-troubleshooting) and the Inspector description before changing many controls at once.

### Resynthesis and Spectra X

Resynthesis editors analyze an audio source and reconstruct or transform it from partials, noise, or spectral frames. Spectra X also accepts image sources and a second morph source (B); the editor's drop zones and buttons indicate where each source goes. Allow analysis or loading to complete before judging the sound. Controls can trade detail, time-domain behavior, and CPU cost. The current module description states its supported synthesis/detail modes and limits.

### Resonator

The Resonator editor exposes its resonant bodies and modes for visualization and editing. **B Solo** isolates resonator body B when the selected structure supports it. In the module's structure choice, **B only** routes excitation through body B alone. Use the editor's mode display and Inspector to confirm the selected structure and available controls.

### Script and C++ code modules

The code editor supports editing code modules, completion, diagnostics, examples, saving reusable code, and applying/building the current code. Spectra Script sections and C++ module macros are documented in the editor and source distribution. Use the code editor's **Problems** list to jump to compiler/language diagnostics. A failed compile may leave a last working C++ module active; check the status before assuming the edited code is running.

Code modules can create custom DSP behavior and, where declared/supported, expose controls and displays in PANEL. The exact API and real-time restrictions belong in a separate developer reference; this user manual does not prescribe undocumented function names or code interfaces. Never assume arbitrary code may safely allocate memory, perform file I/O, or call UI functions in real-time audio processing.

## 8. Designing a PANEL

PANEL is both a designer and a playable control surface. Switch to edit mode to add and arrange widgets; switch to play mode to operate the controls. The panel is stored in the patch and is used as the front panel of exported products where supported.

### Add and arrange controls

The component library includes controls and displays such as knobs, horizontal/vertical sliders, buttons, switches, XY pads, labels, groups, keyboards, meters, value displays, LEDs, dropdowns, number boxes, LCD/spectrum/module views, wheels, shapes, pads, images, page-tab widgets, snapshots, and supported code-module displays. Drag a component from the library to the canvas or use the library's add action.

Select one or more widgets to move, resize, align, distribute, duplicate, copy/paste, change stacking order, or lock them. The canvas supports grid snapping, zoom/pan, selection, smart guides, and keyboard nudging. The Properties area edits position/size, label, colors, font, style, value display, tooltip, and parameter mapping. Layers help select and reorder overlapping items.

### Bind a control to a parameter or macro

Widgets can bind to host macros, module parameters, or read-only module outputs/watched values where supported. Select a widget and choose its binding in Properties. Mapping options can set the target range, curve, inversion, and quantization steps. Test the binding in play mode and save the patch. A widget mapped to a read-only output is for display and will not change the module parameter.

### Pages, tabs, and responsive layout

- Pages are separate panel layouts. Use the page selector and **+** to add a page; the page controls/menu support renaming, reordering, duplicating, and deleting pages. Widgets can be assigned to a particular page or shown on every page.
- A **Page Tabs** widget provides another way to organize groups of widgets on a page. Its tabs are independent of the panel page list. Use its **+** and **×** controls in edit mode to add or remove tabs; widgets can be assigned to a tab group/index.
- Panel widgets have horizontal/vertical anchor modes: start, end, center, or stretch. Minimum and maximum dimensions constrain resizing. Use anchors and constraints to make a layout adapt better to different panel sizes.
- Shared appearance themes include custom, dark, light, high contrast, and warm, alongside per-widget styling.

Always preview the panel at more than one editor size if the exported product will be resized by a host. Responsiveness depends on widget anchors/constraints and the available editor viewport.

## 9. Saving, presets, and patch files

Use **Options > Save** to save the current patch and **Save As** to choose a different file. The **Preset Browser** button in the toolbar (or **Options > Preset browser**, Ctrl+P) opens the preset browser, where you select, search, filter by category, step through and favourite presets. A patch/preset can include its modules, cables, parameter values, supported editable curves and source data, and panel layout.

**Additive: drawing keeps all 2048 partials (v77).** Drawing a wave on the oscilloscope ("Draw on scope...") turned the frame into at most 256 partials and threw the rest away. Now the drawing has 4096 points and starts from the frame's own partials. A stroke changes only what it touches, and partials it doesn't touch keep their exact values up to partial 2048. Cycles from other sources (library waves, drawn cycles sent to the module) keep as many partials as their resolution holds: n samples give up to n/2 - 1 partials, at most 2048.

**Additive editor redesign (v77).** The Additive full-screen editor has a clear layout now. The header holds the title, a short description of the current tab, and Audition / Module Presets / Close. Below it is a tab strip (Partials | Warp | Curves, with the active tab underlined) plus the preview note, Show / Hide preview and Draw on scope. On the Partials tab a labelled toolbar follows: FRAME (A | B | Frames), MORPH, EDIT (Presets, Operations), VIEW (Linear / dB, Other frame). It wraps into two rows on narrow windows instead of overlapping. Lanes and preview sit in two framed cards: the amplitude lane names the frame you are editing and shows its scale, the visible-range read-out and zoom sit in the card header, and the oscilloscope has its own "Sound preview" card with the band info. A status bar keeps the hover read-out (left) and the mouse help (right) apart. Every button has a tooltip.

**Additive editor tabs and lower memory use (v76).** The Additive oscillator's full-screen editor now has **Partials | Warp | Curves** tabs next to the frame controls, so warps and curves no longer need a second window. **Warp** shows Warp 1 / Warp 2 with their amounts, Mask Amt, the spectral shape (Tilt, Odd/Even, Cutoff, Resonance, Slope), Comb & formant and Partials / Harm Shift / Phase Spread. **Curves** lets you draw the spectral mask and the custom spectral warp map (Draw, Smooth, Reset). Drawing the warp map switches Warp 1 to Custom; drawing the mask raises Mask Amt. The oscilloscope stays visible on every tab. "Draw on scope..." still opens the oscillator editor for drawing straight on the oscilloscope. **Memory:** Spectral Osc, Additive and Resynth kept full synthesis buffers for all 128 possible voices in every instance, about 55 MB each, even in the editor's preview renders that run on every edit. They now keep them only for the voices the patch can play: a patch with one of each at 8 voices dropped from 175 MB to 18 MB, with bit-identical sound. Oscillator previews render with one voice. Undo history snapshots are now stored compressed, with a 48 MB budget.

**Security (v72).** Native C++ code that arrives inside a patch, preset or DAW session is no longer compiled and run automatically: the module stays silent and shows "Code from a file - open to review and trust"; opening it asks before building (trust is remembered per code on this computer; your own code is trusted automatically). A patch can no longer make Open Grid load a plugin from an arbitrary path: hosted plugins load only if they are in your own scanned plugin list. Patches are limited to 4096 modules and 32768 cables, the thread setting is bounded, and analysis cache files are fully bounds-checked before use. Script code stays sandboxed (its native build is generated from the checked program, never from your text).

**Module header: MF (v69).** The badge that opens a module's extra controls now reads "MF n" (More Functions, n = how many controls are hidden; "MF -" when they are shown) with the tooltip "More functions". Hovering the module icon at the left of the header shows what the module does. **Local ML data pipeline (v69).** SGLocalML now has one dataset format, one trainer and one deployment gate for onset, tempo, downbeat, pitch and tone/noise (Tools/localml/pipeline.cpp): MIDI-aligned renders with exact labels, controlled DSP transformations, confidence-weighted user corrections and DSP teacher labels (weak, training only), with deduplication, source-separated validation, hard-example mining, calibration, an active-learning queue (the least certain rows) and automatic rejection. No model is deployed yet: the gate needs real annotated validation audio, which is not available locally.

**Hybrid DSP / ML onset analysis (v68).** The local ML layer (Source/Core/SGLocalML.h) now makes hybrid decisions: strong flux peaks and sharp broadband or high-frequency attacks are protected and always kept; the network output is calibrated (Platt scaling, 0.3 % calibration error on held-out data) and may only remove a weak candidate it is confident about, with a stricter threshold in dense, loop-like material; inputs outside the training range fall back to the DSP decision. Tempo and the beat grid always use the classical detector. Training now mixes synthetic material with real-audio positives (grid-aligned hits from real loops) and hard-example mining. Local learning: a warp marker you add is stored as a confident onset label, a marker you delete only as weak evidence (and not at all on a clear transient); every 16 corrections the model is fine-tuned in the background and kept only if it is better on your held-out corrections and not worse on a built-in anchor set; a kept model is used from the next start. Still off by default (Options > Analysis): on real loops it no longer removes real hits, but its benefit is only proven on synthetic material so far.

**Local ML analysis layer (v67, experimental).** All learned decisions of the sample engines now live in one place (Source/Core/SGLocalML.h): tiny embedded networks (a few hundred weights, microseconds per decision, no files, no GPU) that only decide what the analysis sees - the sound is always rendered by the deterministic DSP engine - each with its own feature extractor shared with the training tools (Tools/localml) and a DSP fallback. First model: an onset classifier that removes onset candidates that are not real hits or note starts (vibrato, tremolo, bow changes, swells, legato pitch moves) from the transient set the Stretch / Granular player reacts to; tempo and beat grid still use every candidate. Turn it on in Options > Analysis > Neural onset analysis. It is off by default: on synthetic test material it keeps 98 % of real onsets and removes about 90 % of the false ones, but on real dense drum loops it still drops real hits, so it is meant for expressive solo material (vocals, strings, winds) for now.

**Lighter granular, Spectral Osc custom mutator, Cloud reverb (v66).** The Sampler's Stretch and Granular modes need much less CPU: the steady bands of the resynthesis are now computed together (identical sound, verified to -150 dB), the grain crossfade overlaps at most half of the grain interval and the second engine stops as soon as its fade is over - a pitched granular voice dropped from 16.7 % to 9.9 % of a core in the test. **Spectral Osc**: new **Mutator** (Off / Custom Phase / Custom Shape) with **Mutator Amt**. Draw it in the editor's curve list under \"Custom mutator\" (next to the spectral mask and the \"Custom spectral warp\" map used by Warp = Custom): Custom Phase bends the phase inside every cycle (x = phase in, y = phase out), Custom Shape is a drawn transfer curve. Both are applied to the band-limited cycle and cut at the note's band limit, so even a jagged drawing does not alias. Module editors with several knob sections lay them out on one balanced shelf when that is shorter, and spread free width over all sections (the Sampler in Granular mode no longer shows a wide empty knob area). **Vocoder** editor: a live spectrum analyser (modulator dim, output bright) behind the bands, on the bands' own Low - High axis. **Reverb > Type > Cloud**: a modulated allpass inside every line of the 16-line network - a diffuse, slowly drifting cloud with no early reflections. Diffusion sets the density, Modulation the drift, Decay stays accurate.

**Even brightness on every note (v65).** Fixed oscillators that sounded darker on some notes than on their neighbours. Band-limited wavetables are stored at several resolutions and the right one is picked per note; with one table per octave, some notes in every octave lost the whole top octave of their harmonics. Now: the classic Saw / Triangle tables use one level per semitone (the top harmonic always within about 6 % of Nyquist), drawn waves (Wave Source = Drawn, Super Saw, Vector Synth...) also use semitone levels, and wavetables (Wavetable, Vector Synth, Macro Osc) use quarter-octave levels with a smooth crossfade between them, so the brightness follows the pitch without steps. Every note from MIDI 36 to 108 was measured at 44.1 and 48 kHz.

**Smart Module Resize (v64).** Every module on the Grid can be resized: hover or select it and drag the small grip in its bottom-right corner (Shift = no 4 px snap). The face reflows on its own: more width gives more knob columns (knobs keep their size, the spacing spreads evenly) and puts menus side by side; more height goes entirely to the module's graph or display (analysers, scopes, waveforms, curves), so knobs never balloon and no empty space appears. Modules without a visual only resize in width. Each module has a minimum that keeps its title, header buttons and controls readable - narrower faces simply use more knob rows. Ports, cables and click areas follow instantly; text scaling, expanded / simplified faces and hidden controls work as before. Sizes are saved per patch (also in copy / paste, duplicate and undo); double-click the grip to restore the default size. Old patches open with their classic layout.

**Glide fixed (v63).** The keyboard glide (top bar and keybed GLIDE knob) now behaves like Phase Plant, Pigments or Avenger: every note slides from the pitch the last note is at right now, also when you play during a slide, and the slide no longer jumps when the pitch wheel or the mod-wheel vibrato is in use (the old start point contained the bend). All voices of a stacked (unison) note glide together. Right-click the keybed GLIDE knob for **Always** (every note after the first slides) or **Legato** (slides only while another key is held), and **Constant time** (Glide = slide length) or **Constant rate** (Glide = time per octave, so big jumps take longer). The **Glide** module (Note category) is the same idea as a patchable module with one Glide knob: in poly every new note slides from the last played note (not from whatever that voice played before), bend and vibrato on its input pass straight through, plus Mode (Always / Legato), Type (Time / Rate per octave) and Curve (Linear or Exponential). For pitch portamento use Glide rather than Slew / Lag (Rise / Fall), which stays a general smoother for modulation signals.

**Transient / sustain EQ and the premium Transient Shaper (v62).** **Pro EQ > Target**: every band can act on **All** (normal EQ), only the **Transients** (attacks) or only the **Sustain** (tails and steady tone) of its own frequency region. A band-limited onset detector (fast peak against slow power, level independent) decides moment by moment, so you can brighten only a snare's crack, cut only the boom of a kick's tail or tame only the pick attack of a bass. **T/S Sensitivity** sets how strong an onset must be, **T/S Release** how long a hit counts as transient. In the editor the node shows a **T** or **S** badge and a ring that lights while the band is acting; right-click > Target switches it. **Transient Shaper** rebuilt: **Attack**, **Body** and **Sustain** are shaped separately in dB. Every hit restarts a smooth envelope clock: Attack covers the first **Attack Time** ms, Body the next **Body Time** ms (a drum's tone, a note's bloom), Sustain the tail and every steady part. Detection is level independent with stereo **Link** and a detector **Focus** high-pass (e.g. 150 Hz so a bass line does not trigger it); **Lookahead** (reported as latency) puts the attack gain on the very first cycle; **Clip Guard** tames boosted peaks; **Mix** for parallel shaping. Full-screen editor: drag the A / B / S dots up or down for gain and the two borders sideways for the times (Shift = fine, double-click = reset); the live history colours every hit red (attack) and yellow (body) and draws the applied gain. Note: Attack and Sustain are now in dB, so an old patch's Transient Shaper (values -1..1) plays almost neutral and needs to be set again.

**Mid/Side tools, spectral compressor, Pro EQ and true-peak limiter (v61).** **M/S Band Split** (Filter) is the Band Split crossover run in the Mid/Side domain: every band has a Mid and a Side output, so lows, mids and highs can get separate mid and side processing; **M/S Band Merge** (Mix) joins them again with a gain per part and a Width control and decodes to L/R (minimum phase: flat magnitude within 0.1 dB; linear phase: exact reconstruction, latency = FFT size). **M/S Tool** (Mix): Mid and Side gain, Width, Bass Mono (removes the side below the frequency, 24 dB/oct; 20 Hz = off), Solo Mid/Side, Balance and Output. **Compressor > Engine > Spectral (1024 bands)**: 1024 independent dynamic bands, each with its own program-dependent release. **Adaptive** sets every band's threshold relative to the material's own long-term spectrum, so the tonal balance stays and only each band's dynamics are compressed (0 % = one threshold for all bands). Latency 2048 samples, reported to the host. **Pro EQ** (Filter, replaces Channel EQ for new patches): 8 bands of Bell, Low/High Shelf, Low/High Cut (24 dB/oct), Notch, Band Pass or Tilt, each on Stereo, Mid, Side, Left or Right. **Dyn Range** turns a band dynamic: once the band's own level passes **Dyn Thr**, its gain moves by up to that amount (negative = tame, positive = bring out). In the full-screen editor: live pre/post spectrum analyser, double-click empty space to add a band, drag a node to set frequency and gain, use the wheel for Q, double-click a node to reset its gain, right-click for type, channel, listen and remove, **Alt + drag** to listen while you sweep, click the **S** on a band chip to solo it. The white curve is the stereo sum; yellow and pink curves show the Mid and Side sums when they differ. **Limiter** rebuilt: transparent look-ahead brickwall limiting with **True Peak** detection (inter-sample peaks found by 2x/4x **Oversampling**), stereo **Link**, **Lookahead** 0.5 - 10 ms, and **Release Mode** Auto (fast on transients, slower on dense material) or Manual. The editor shows input, output and gain-reduction history against the ceiling, plus IN/OUT meters.

**Unison free-run, sampler memory and smart tempo (v60).** Oscillators: with unison active, Note Reset = Free now really lets every unison voice keep running across notes (no phase reset, no new random start phases); Reset restarts them on each note - before, both restarted and sounded the same. The unison stereo Spread knob is on the normal face of oscillators and spectral generators, next to Voices and Detune. Sampler: every analysis is cached on disk (Open Grid / AnalysisCache in your user application data folder, keyed by the audio content, so renamed or moved files are recognised; loading a cached 14 s loop takes 0.03 s instead of about 4 s; the cache is kept under 4 GB, oldest first). The tempo is read from the file's metadata (WAV ACID chunk and similar) or from its name ('155bpm', '155 BPM', 'BPM128', a lone 60 - 200 number like 'drums-174-full') before any detection, and the load message says where it came from. Learning: when you correct a detected tempo (Sample BPM button), the correction is remembered; two or more consistent corrections near the same detected tempo become a rule the detector applies to new files. Warp markers you place or move are remembered per audio file and come back when the same audio is loaded in any patch, and your usual marker density becomes the default.

**Fixes and guides (v59).** Code editors: oscillators (modules with FM / PM / Sync audio inputs) are benched as generators again (a Saw was measured as an effect and its aliasing reported as FAIL), the code / drawer split is stable (the drawer takes 45 %, the bench 55 %, and the code keeps at least 180 px), the analyzer tabs are larger, every analyzer page shows a one-line guide on what it measures and how to read it, and the empty bench explains the three steps (signal, Run test, Bench). Sampler: the formant mini graph is removed from the full-screen view; in Granular mode a grain never cuts the previous one, a pitch change without Spray crossfades in place, and the outgoing grain keeps its own pitch during the crossfade. Grid: modules that are not connected no longer get a dashed border (only the note under them), and oscillators show their unison Voices and Detune on the normal face.

**Granular playback mode in the Sampler (v58).** The Granular module is no longer offered in the browser (old patches still load it). Instead the Sampler's Warp menu has a third mode, **Granular**, played by the same spectral engine. Its own group of knobs appears only while this mode is selected: Grain Size (crossfade length of each grain), Density (grains per second), Spray (random jump around the play position), Spread (random stereo placement), Grain Pitch Rand and Grain Quant (random pitch per grain, optionally snapped to semitones, octaves or octaves + fifths) and Freeze (a living spectral freeze). The BPM knob sets how fast the grains move through the sample; the region, loop, pitch and formant controls work as in Stretch.

**Granular v57: Stretch mode and fixes.** New Mode **Stretch**: the grains are played by the Sampler's spectral engine (partials + residual filterbank, analysed in the background when the mode is chosen). Scan is the speed through the sample (0 = a living spectral freeze), every grain event (Density) jumps to Position + Spray with a crossfade of Size and may take a new pitch (Pitch Rand, Rand Quant), and Pitch / Key Track transpose without changing the speed. Reverse, Window, Skew and the pan settings apply to the Classic and Spectral modes only. The granular editor now draws the sample like the Sampler. Fixes: the Play button of one sample player no longer starts the others (while an editor previews a Sampler or Granular, every other one is silent); the preview no longer stops right away (it started from a stale seek position); very large Size x Density no longer makes the cloud 10 dB quieter (the gain counts only the grains that can sound); long, pitched-up grains in Live mode are shortened instead of reading through the write head (clicks); the 'More' group with the FM knobs is gone from the granular editor.

**Sampler stretch engine v56 (tested on user loops).** Tempo detection: a loop cut to a whole number of bars (8 - 512 beats) now gets the tempo its length implies when that tempo fits the attacks (a 140 BPM lead loop was read as 195 BPM; a 150 BPM drum loop stays 150). Loop clicks: forward loops in Stretch mode are now crossfaded. From (loop end - X) a copy of the player finishes the loop while the main player already plays from the same distance before the loop start, and the two are crossfaded with equal power (X = the Crossfade knob, at least 10 ms, at most 45 % of the loop). The loop wrap clicks on the test loop are gone (at 1.016x, 0.7x and 0.36x). A loop that is loud at its end is also analysed circularly, so its residual continues seamlessly across the wrap. Slow tempos: noisy content (hats, cymbals, breath, the top of supersaws) switches to freshly generated noise from 0.7x (fully at 0.35x; was 0.4x / 0.15x), with its level smoothed over each band's own fluctuation time, so only the real envelope is stretched. On a 150 BPM loop played at 50 BPM the bubbly / phasey high-frequency texture is gone: its roughness went from 7.37 dB to 6.39 dB, against 6.24 dB in the original. The tempo / key / formant badges no longer show the small caption text.

**Sampler preview and editor fixes (v55).** Loop preview (the endless preview button) now restarts the preview at Loop Start and plays only the loop area, endlessly. The Pencil button is removed from the sampler editor. A module's full-screen editor now stays open when Open Grid's window is minimised or closed and reopened in the DAW or standalone; it is reopened automatically (as long as the module still exists) and is forgotten only when you close it.

**Sampler editor layout and markers (v54).** The tempo, key and formant badges now sit in the top button row after the marker density bar, followed by Close. The big tempo value follows the BPM knob (the playback tempo; the sample's own tempo is shown under it), and double-clicking the BPM knob resets it to the detected tempo. Marker density now works on one fixed 1/16 grid: raising it only adds markers for weaker attacks and never moves the markers already placed.

**Sampler bug fixes (v53).** **Volume run-away with loop / region knobs**: when the loop jumped quickly (a short loop, or Loop Start / End / Crossfade being moved) each jump multiplied the residual bands' level again (up to 20x per jump) before it could ease back; on gated material the level climbed to 4x the source. The splice gain is now bounded (0.25 - 4x), never compounds, eases back within half a loop, and a loop end moved behind the playhead lands inside the loop. A soft ceiling at +6 dBFS also guards the stretch output. Regression test: Tools/tests/sampler_loop_level_test.cpp (old engine: peak 1.56 for a 0.63 source; now 0.97). **Warping changed along the file**: Auto warp accepted attacks up to 25 % of a step (60 ms) off the grid and let each marker bend the tempo by up to 25 %. Markers now only take attacks within 12 % / 30 ms of their beat and never change the local tempo by more than 6 %, so they fix drift without bending the groove; the engine gives identical output from any start position. **Slow tempos (phasing, smeared / soft attacks)**: below 0.85x, attacks that come out of near silence (gates, plucks, drum hits) now get the elastic transient pass even when they are only 60 ms apart (was 120 ms); held notes are not affected. On a gated supersaw at 0.6x the attacks are now as sharp as the original (from 8 to 135 dB/ms rise) and the gap leakage fell from -12 to -23 dB; the stutter / wobble regression test still passes. **One tempo control**: the Sample BPM knob is removed; BPM is the only tempo knob. The sample's own tempo is detected; if the detector is wrong, the **Sample BPM** button corrects it (re-detect, half / double time, or type it) without changing your playback tempo. Also: broken button / label characters on Windows (for example the Infinite preview button) are fixed; the button is now 'Loop preview'.

**Sampler time stretch: phasing, x2 / /2 and tempo drift fixed (v52).** Gated, plucked or arpeggiated material (trance gates, supersaw leads) sounded phasey and washed out when stretched: the long analysis windows that resolve low partials (up to 186 ms) averaged each partial over several notes, and the residual held the opposite smear, which no longer cancels once stretched. Every partial's amplitude is now reshaped by the short-time (11.6 ms) envelope of its own frequency region wherever that envelope really moves (more than 8 dB under the window); steady and beating partials are left alone. On a gated 7-voice supersaw stretched to 1.2x length, sound leaking into the gate gaps dropped from -12.5 dB to -20.2 dB below the notes. Beat detection: on very regular material (a steady 1/16 gate) the beat tracker could lock onto a wrong spacing (a 155 BPM loop read as 170); the tempo validated by the grid fit is now kept. **x2 / /2** now do what they say: double time / half time of the playback (the BPM knob doubles or halves, within 50 - 200 BPM); before they changed the sample's own BPM, which with the tempo kept made x2 slower. **Auto warp** always builds its markers on the detected beat grid. A typed Sample BPM that is not a double / half of the detected tempo (for example 160 for a 155 BPM loop) used to stretch the grid, which drifted against the audio, so the markers bent the tempo differently at every playhead position. Now such a value only sets the playback speed; the stretch engine itself was verified to give identical output from any start position.

**Spectral Suppressor, Vocoder and Compressor upgrades (v51).** **Spectral Suppressor** (FX, new): an adaptive resonance suppressor in the class of soothe and Ozone Stabilizer. It splits the sound into up to 2048 dynamic bands (STFT 1024 / 2048 / 4096 points, 4x overlap, perfect reconstruction: -139 dB null error at Depth 0) and, frame by frame, compares every band with the smooth spectral envelope around it (an ERB-scaled window that leaves the band itself out, so a resonance cannot raise its own reference). Only what rises above the envelope is cut, with per-band attack and release, smoothed across neighbouring bands so it never sounds watery. Psychoacoustic weighting follows the ear's sensitivity (most in the 1-5 kHz harshness zone, least in the deep bass and the top octave), and quiet bins that are masked are left alone. Controls: Depth, Max Cut, Sharpness (how narrow a resonance must be), Selectivity (how far above the envelope), Mode Soft / Hard, Attack, Release, Psychoacoustic, Focus Low / High, Stereo (Linked, Stereo, Mid, Side, Mid + Side), Resolution, Delta (hear only what is removed), Mix, Output; every knob can be modulated. Measured: a 3 kHz resonance 20 dB above pink noise is cut by 13.6 dB while the noise around it changes by less than 0.5 dB; about 1.3 % of one core. Latency = the FFT size (reported to the host). The module face shows the live spectrum with the cut hanging from the top; the full-screen editor shows input, output and the per-band cut, with focus edges you drag directly on the analyser. **Vocoder**: the analysis filters are now 6th order (3 stages) and the synthesis body comes from 4th / 6th-order carrier bands, so bands no longer bleed into each other; new **Flatten** (carrier whitening: weak carrier bands are lifted and dominant ones tamed, up to +-12 dB, so the voice and not the carrier shapes the spectrum) and **Smooth** (a ripple filter on each band's envelope that removes buzz without slowing the high bands); decayed filter states are flushed (no denormal slowdown). On a synthetic speech test with a saw carrier, envelope tracking correlation rose from 0.67 to 0.81. **Compressor**: new **Modern** engine (default; Engine = Classic keeps the old detector): per-channel log-domain smooth branching gain smoothing (Giannoulis, Massberg & Reiss) with the existing adaptive attack and program-dependent release, plus **Stereo Link** (0-100 %) and **Lookahead** (0-10 ms, reported as latency). Measured: distortion while riding an 80 Hz tone with 1 ms attack drops from 0.147 % to 0.003 %, and Peak Limit with 5 ms lookahead holds a +20 dB step at the threshold (classic: 6 dB over). Mix and Makeup are now smoothed (no clicks when moved). The editor has a transfer-curve panel with the live level dot beside the level / gain history, and the module face shows the transfer curve with the live level next to the gain-reduction meter.

**Built-in plugin doctor in the code editors (v50).** Both code editors (Script and C++) now have the same Test and Bench tools, and the native C++ editor (Edit C++ source of a built-in module) gets them too: it opens with the Bench drawer, Test renders the module with the chosen test signal, and Bench measures the built-in module as it is compiled into this Open Grid (saved source changes apply after a rebuild). The full Bench adds Plugin Doctor style analyzer sweeps, with graph tabs over the report: **THD / freq** (THD at -6 dBFS from 50 Hz to 10 kHz), **Transfer** (output level vs input level from -60 to +6 dBFS at 1 kHz, with THD+N vs level), **Aliasing** (fold-back vs input frequency at 0 dBFS; for oscillators vs note across the keyboard), **IMD** (CCIF 19 + 20 kHz twin-tone spectrum) and **Tuning** (cents error across the keyboard). New results: gain linearity, THD+N at -60 / 0 dBFS, SNR, IMD SMPTE (60 Hz + 7 kHz) and CCIF, aliasing sweep, harmonic signature (even / odd), aliasing and tuning across the keyboard, harmonic-to-noise ratio. The live quick re-test after Apply skips the sweeps. **Code quality** checks scan the code for real-time and DSP problems and give a score out of 100: heap allocation, vector growth, strings, locks, console / file I/O, exceptions, threads, sleep, rand(), static state shared by voices, float equality, divisions and pow per sample, saturation without oversampling (when aliasing was measured), naive saw / square without polyBLEP, and feedback state without a denormal guard (when the slowdown was measured). Each item has a fix; click it to jump to its line. In the native C++ editor only the module's own class and its member functions are checked. **Module displays follow changes.** Grid module displays (oscillator cycle, spectrum, filter / shaper curves) now redraw from the values the module actually hears: a knob modulated by a cable (for example an LFO on an oscillator's Shape) moves the display live, and drawn data (drawn cycles, partials, curves) is included, so the display updates as soon as it changes.

**Granular engine rewritten (v49).** The Granular module has a new grain engine aimed at the sound of Kilohearts Granular and VPS Avenger. Grains are read with a 16-tap band-limited (Kaiser-windowed sinc) interpolator from a mip-mapped copy of the sample (1/2, 1/4, 1/8, 1/16 versions built when the sample loads), so pitching up no longer aliases (a 15 kHz tone pitched +12 st: from 0.8 dB to -75.6 dB of fold-back; Live In mode -9 to -32 dB) and pitching down stays clean. Grains start between samples (no timing grit at high densities), use click-free table windows that always start and end at zero, and fade out over 4 ms when a new note retriggers instead of being cut. Up to 128 grains per voice (was 64). Level stays even from sparse to dense clouds: coherent grains (same spot, same pitch) are summed by amplitude and scattered ones by power (measured -24.5 / -21.7 / -22.0 / -21.8 dB at 5 / 20 / 100 / 400 grains/s). In Sample mode a grain is centred on its position, so attacks stay where you place them. **Scan** is now the playback speed through the sample (1 = original speed, 0.5 = half, 0 = frozen, negative = backwards); before it moved 10 % of the sample per second whatever the length, so older patches scan at a different speed. **Key Track** is on by default for new modules. New controls: **Skew** (moves the window's peak towards the start or the end of the grain), **Rand Quant** (Pitch Rand snaps to semitones, octaves or octaves + fifths) and **Quality** (HQ Sinc, or Eco with the cheaper Hermite reads). CPU: HQ about 4x the old engine (about 5 % of one core for one voice with 20 overlapping grains), Eco about 2.5x.

**Sampler: BPM knob, marker density and formant engine (v48c).** In the Warp section, Speed is now a **BPM** knob that shows and sets the real playback tempo from 50 to 200 BPM, like warping in Ableton Live, Studio One or Nuendo: the sample plays at the tempo you set, whatever its own tempo (the typed Sample BPM, else the detected one). Correcting the sample's BPM (typing it, x2, /2, Auto BPM or a new analysis) keeps the tempo you set and changes only the internal speed. Patches stay compatible: the stored value is still the speed ratio. **Marker density** (the bar next to Auto warp, default 60 %) sets how many detected attacks get a warp marker: low keeps only the strongest attacks and pulls them to beats; above 50 % more attacks are used on a 1/8 grid; above 80 % nearly every attack is used on a 1/16 grid. The markers update while you drag, and one drag is one undo step. **Formant engine.** **Formant Shift** (-12 to +12 st) moves the spectral envelope (the vowel / body of the sound) independently of the pitch; with Keep formants on it moves from the original position, with Keep off it moves on top of the pitch change. **Formant Amt** (0 - 1) blends between the natural (pitch-following) envelope and the corrected one. Both are modulatable (Formant input). A live formant view under the KEY badge shows the sample's average spectral envelope (grey) and where the engine moves it now (violet), redrawn as you turn Pitch, Keep formants, Formant Shift or Formant Amt. Measured on the test loop: +5 st moves the spectral centroid from 573 to 645 Hz, -5 st to 475 Hz, with pitch jitter unchanged (0.6 ct).

**Sampler and spectral stretch (v48b).** The Sampler editor no longer shows Sync, the Engine, Fragments / Cycles and Bell sections or Transients (their values stay as they are and can still be automated). Keep formants: the spectral envelope now runs through the harmonics (peak envelope over the harmonic spacing, smoothed in frequency and over 30 ms, correction limited to +-12 dB), so lowered pitches no longer get forced back onto the original harmonic positions. Extreme slow-down: below 0.4x of the original speed, noise bands blend into fresh band-limited noise with the band's level (fully below 0.15x) instead of turning into slow warbles. More partials: a 4th, longer analysis window below 380 Hz, a 6 dB prominence threshold (was 9), up to 1200 peaks per frame and 2048 simultaneous partials (was 512); the test loop goes from 2632 to 4088 partials. The output mini scope refreshes at 60 fps.

**Time stretch: stutter and pitch wobble fixed (v48).** Tested with a dense, tonal sample where the old engine stuttered and wobbled. Elastic attacks (the attack at the original speed, the time made up afterwards) are now used only for clear, isolated attacks (at least 120 ms apart, at least half as strong as the strongest) in a real stretch (more than +-3 %); the lost time is made up gently until the next attack (rate within 0.6 - 1.6 x instead of 0.2 - 3 x within 40 ms). Phase resets at attacks only touch the partials and bands the attack actually raises; sustained notes keep their phase. Phase changes slide over 4 ms with constant level instead of crossfading two phasors (which dipped and clicked), also across very short ticks. Auto warp markers only pull attacks that are within a quarter beat (max 60 ms) of their beat, with no segment faster or slower than 1.25 x. Measured on the supplied sample: clicks 52 -> 6 (same tempo) and 172 -> 17 (0.8 x); pitch jitter back to the source's 0.6 ct; CPU unchanged.

**Key, tuning and transients.** The Sampler analysis now also finds the key: a KEY badge under the BPM badge shows the key (for example A min), the confidence and the tuning of the material in cents (a sample tuned to 432 Hz shows about -32 ct and is still read correctly). Above each attack tick the note of that hit is shown (with its key when there is room). Method: spectral peaks with parabolic interpolation, tuning from the circular mean of the peak deviations, a 36-bin harmonic pitch class profile (harmonics vote for their root), and correlation with blended Temperley / EDMA key profiles; the bass of the first and last 0.6 s helps to tell relative keys apart. Attack positions are now sub-sample accurate (where the waveform crosses the attack threshold). Progressions that are equally valid in a major key and its relative minor (for example Em-C-G-D, which is also vi-IV-I-V in G) may be reported as either.

**Long samples and unlimited warp markers.** The Sampler loads and analyses (tempo, attacks, warp) up to 1 hour of audio when the RAM allows it: up to 45 % of the physical RAM minus what Open Grid already uses, at roughly 2.4 MB per second of audio; with less RAM the limit shrinks, but never below 60 s for loading and 30 s for analysis. Warp markers have no limit: the player reads them from a pre-built list with a binary search, so thousands of markers cost the same as a few. Patches still embed only the first 60 s of the sample audio.

**Sampler: automatic warp markers and tempo.** In the full-screen Sampler editor the detected tempo is shown at once in a BPM badge on the waveform ("analysing tempo" while the analysis runs, "set" when you typed a BPM). As soon as a sample is analysed, warp markers are placed on the detected attacks: each attack within 35 % of a beat gets a marker pulled to that beat (the strongest attack per beat, any number), so with Warp = Stretch the attacks sit on the grid. Auto warp places them again (after you change the BPM, for example); right-click Auto warp to clear all markers. Markers you placed yourself are never replaced automatically.

**Visual consistency.** Help categories have their own colours (header bar, icon, page count and article dots) and long titles are clipped instead of ending in "..."; widen the list with its splitter. The DSP LAB button is a toggle that lights only while the DSP Lab dock is open (click it again to close the dock). Secondary text is brighter for readability. The Module Presets browser uses the new card layout: a Presets list with a count and FACTORY chips, a Preview panel, and Load as the highlighted action.

**Latest cleanup.** The Debugger bar no longer shows Terminal, Pause, Step, Step x10 and Recompile (the terminal opens from "+N more" in the Compiler view). In BUILD the order is Product UI, Problems, Source, Edit layout, Output Folder; the terminal opens by itself on a failed build or Run standalone and has a Hide button. The preset browser has a splitter between categories and preset names. Octave / Semi / Cents appear only on sound sources (oscillators, spectral, granular and phase generators), never on filters or effects.

**Resizing panels.** In GRID and PANEL, drag a splitter: a turquoise line follows the mouse and the panels resize when you release (no redraw flicker while dragging). In BUILD and Help the column resizes live. Double-click any splitter to reset it. **PANEL toolbar.** The edit tools sit in rounded clusters: Layout | Undo Redo | Align | Snap Guides Grid | Zoom | Pages, with Clear on the right; switched-on tools light up turquoise and every tool has a tooltip.

**PANEL components (current).** The Components browser starts with every section collapsed; sections are colour-coded with the same palette as the Grid modules, in the docked browser and in the quick-add popup. Pro components: Ring, Stepped and Flat pointer knobs; Scale slider and fader; Power and LED buttons; Outline and Pill buttons; Segmented selector (click a segment to choose, for choice parameters); VU and Thin meters; Progress bar; Heading, Caption, Badge and Centred labels (Text section); Card, Inset well and Glass panels. Every style can also be changed later in Properties > Style. The Macros group lists the macros your panel already uses plus one New macro knob (the next free macro). The Pan and Map buttons are hidden in PANEL (M still toggles the minimap). In GRID, the Fits selected switch beside the Modules search is removed. Help categories show their page count (matching pages while searching).

**Workspace and Help (current layout).**

**Audio to MIDI (V29.5).** Options > Analysis > **Audio to MIDI (polyphonic notes)...** detects the notes in an audio file, chords included, and saves them as a .mid file. Choose the sensitivity, the note range (full, bass, melody / keys) and the tempo to write into the file. Detection runs locally with no model files. It splits repeated notes, sets velocities from the attack and reports the recording's tuning.

- **Plugin transport, presets, MIDI out (V29.4).** Hosted plugins (VST3 and CLAP) now follow the grid's tempo, position and play state. CLAP-only instruments receive aftertouch, pitch bend and CC74 / 7 / 10 / 11 as CLAP note expressions. The plugin window has a **Presets** menu: CLAP presets are found through the plugin's preset discovery, VST3 programs are listed too. With **MIDI Out = To grid**, notes the plugin plays go into the grid like a sequencer's output. Latency and port changes a CLAP plugin reports now take effect straight away (silent for one block).

- **CLAP plugins (V29.3).** The plugin module ("Plugin (VST3 / CLAP)") now also hosts CLAP plugins natively. They are found by the same automatic, crash-proof scan in a helper process (standard CLAP folders and CLAP_PATH), or you can drop a .clap file on the grid. State is saved in the patch, the 4 Mod inputs map to CLAP parameters, MIDI arrives as CLAP notes or MIDI, and the plugin window is embedded (otherwise a generic editor opens). A CLAP plugin that crashes, whether while loading, playing, saving or showing its window, is switched off instead of taking Open Grid or the DAW down.

- **Build Studio.** The BUILD tab has two columns. Left: product name and type, output formats (VST3, Standalone, CLAP, LV2, AU), build profile, **Build Product** and **Stop**, and a **Toolchain Ready** status next to the heading. Everything else sits in collapsed sections (one open at a time): **Advanced Build Settings** (generator, architecture, jobs, Clean, LTO, Install plugins, Run after build), **Project & Output Paths**, **Compiler & Toolchain** (detected CMake, compiler and JUCE, Re-detect, Get free compiler) and **Developer Tools** (Update both, Export project only, Run standalone / Stop app, Create .sln, Open in Visual Studio). Right: the **Build Monitor** (status, progress, targets, threads, errors, warnings, elapsed time; a dash means not available yet), then **Product UI â Problems â Source â Output Folder â >_ (Terminal)** and **Edit layout**. Output Folder opens the folder that holds the built products. The Terminal starts collapsed, opens by itself when a build fails, shows the full **Build log** or the **Run / Debug** console and has **Copy Log**.
- **Help Center.** F1 or Options > Help opens it; with one module selected, F1 opens that module's reference. The home page has quick cards (Create a Patch, Design a Panel, Discover DSP, Build a Plugin); categories on the left fold open; articles are rendered with headings, lists, tables, links, quotes and code blocks with **Copy Code**. Search covers every article and highlights matches; breadcrumbs, **<** / **>** (Alt+Left / Alt+Right), **Home** and an **On this page** list help you move around. A- / A+ or Ctrl+wheel change the text size.
- **Module browser colours.** Category headers in the Modules panel and the quick-add browser use the same colours as the modules on the Grid.
- **Minimap.** Options > Grid > **Show Minimap** (also the Map button or M) shows or hides it; the choice is remembered and a hidden minimap is not rendered.
- **Resizable panels.** Drag the thin splitters beside the Modules panel and the Inspector to resize them; widths are remembered. Double-click a splitter or use Options > Grid > **Reset Layout (panel widths)** to restore the defaults.

**Toolbar layout.** The **Voices** section (polyphony, voice mode and glide) sits on the second toolbar row, left-aligned under the **Grid** tab. The **Modules** panel and **GPU (OpenGL) accelerated rendering** are switched in **Options > Appearance**; the module browser, search, drag-and-drop and insertion are unchanged. DSP Lab Vulkan settings stay in **DSP LAB > GPU Compute**.

**Tuning.** Pitched oscillators and generators without their own tuning controls get **Octave** (-4 to +4), **Semi** (-12 to +12) and **Cents** (-100 to +100) on their compact grid face. Modules that already have tuning controls (for example **Tune**, **Fine**, **Transpose**, **Octave**) keep only their own, shown once on the face, so no control appears twice and pitch is never processed twice. The new controls default to 0, so existing patches sound the same; **Cents** has a modulation input that moves the pitch sample by sample. Script and C++ code modules declare their own tuning parameters. Ports sit slightly outside the module edge, so cables are easier to grab. In the toolbar, Undo and Redo follow History, and Panic (the emergency stop) sits right before the volume knob. The CPU meter shows the active voices, and Update is in the Build tab. In the Panel editor, right-click an align button for the Arrange menu, click the zoom percentage to fit the panel (double-click for 100%) and right-click the page selector to rename, reorder, duplicate or remove pages. Manufacturer, plugin code and version keep their saved values in the build settings, but the Build tab no longer shows them.

**Selecting your own items.** In the Modules panel and in the quick-add browser (double-click the grid), your own items (My Code, DSP Lab discoveries and Macros) use Windows-style selection. Ctrl+click adds or removes an item, Shift+click selects a range, and dragging on empty space (left or right button) or right-dragging from an item draws a selection rectangle. Right-click opens the item menu: Add to Grid, Rename, Duplicate, Delete (to the trash), Show in Explorer, Copy name, and in the quick-add browser also Select all. Delete moves the selected items to the trash.

Use undo/redo while editing. Before replacing a patch or making a broad change, save a new copy if you want to preserve the previous state. When working in a DAW, also save the host project: the host stores the plugin instance state in its project. Saving a patch file and saving the DAW project serve different purposes.

An exported BUILD product represents the patch at export time. Changing the source patch does not silently rewrite an already-built plugin; build/export again to include updates.

## 10. Building a plugin or standalone product

The **BUILD** workspace exports the current patch as a separate product. Its product role follows the patch mode and the product preview displays the designed UI.

### Choose a product

Available product roles include **Instrument (synth)**, **Audio effect**, and **Note FX (MIDI out)**. The plugin formats exposed depend on the operating system and build configuration; the current Build page offers VST3 and Standalone targets, with AU available on macOS and LV2 where supported by the configured toolchain.

### Configure and build

1. Set the product name, company, plugin code, and version.
2. Check the product role and plugin format targets.
3. Choose an output path. The Windows Build SDK supplies the Open Grid and JUCE sources automatically when bundled with the installer. For a development checkout, use the source and JUCE path controls as needed. Use toolchain detection if the compiler or generator is not recognized.
4. Choose Release for an optimized product or Debug when symbols and debugging are needed.
5. Start **Build** and watch the **Build log** and **Problems** tabs. The log is the authoritative record of export/compiler steps.
6. Use **Open** to reveal the resulting product. Enable install/run options if desired and available.

The export-only action writes the project without compiling. A configure-only solution action may generate project files for Visual Studio on Windows. The **Product UI** tab previews the output interface; **Run / Debug** shows output from a launched standalone. Use the build log's first meaningful error to diagnose failures rather than relying only on the final summary error.

### Packaging the Windows Build SDK

Stage a Build SDK using the same JUCE checkout and Open Grid revision used for the release. Run this from the Open Grid project root with a new destination folder.

```powershell
.\Tools\StageBuildSdk.ps1 -JuceRoot 'C:\SDKs\JUCE' -Destination '.\package\Build SDK'
```

In the installer, copy the contents of the staged folder into `%ProgramData%\Open Grid\Build SDK`. Both Standalone and VST3 discover it there. For a portable Standalone installation, put the entire `Build SDK` folder next to the executable. The SDK supplies source files for BUILD. CMake and a compatible C++ toolchain are still needed to compile a product. For an offline installation, stage the toolchain separately using the layout below.

For Inno Setup, add this entry to the installer's `[Files]` section. The Windows installer needs administrator privileges to install the shared SDK.

```ini
[Files]
Source: "package\Build SDK\*"; DestDir: "{commonappdata}\Open Grid\Build SDK"; Flags: ignoreversion recursesubdirs createallsubdirs
```

The staged SDK is a build payload. Include the release's corresponding source, build scripts and licence notices as required by the licences used for distribution.

### Free compiler (no Visual Studio needed)

Code nodes and BUILD can use a free, open-source toolchain instead of Visual Studio: **LLVM Clang** (llvm-mingw: Clang, LLD, libc++ and the mingw-w64 runtime) plus **CMake** and **Ninja** for BUILD.

- Open it with **Options > Free C++ compiler (LLVM Clang)...** or **BUILD > TOOLCHAIN > Get free compiler**.
- **Download and install** fetches the latest official GitHub releases, checks each archive against the SHA-256 digest GitHub publishes, unpacks it, then builds, loads and runs a test module. Without internet, use **Install from .zip...** with archives downloaded elsewhere.
- It is installed once to `%LOCALAPPDATA%\OpenGrid\Toolchain` and shared by the standalone app and the VST3. A copy in a `Toolchain` folder next to the app .exe, or in `<plugin>.vst3/Contents/Resources/Toolchain`, is found as well (for installers that ship it), and the `OPEN_GRID_TOOLCHAIN` environment variable overrides all of these.
- On Windows, BUILD also checks `%ProgramData%\Open Grid\Toolchain` and the process PATH for the target-prefixed llvm-mingw compiler, CMake and Ninja. If a required free tool is missing, **Build Product** opens the free toolchain setup. Use **Re-detect** after changing the toolchain files.
- On Windows, BUILD defaults to **Free LLVM Clang + Ninja**. **Auto** prefers that toolchain when it supports the selected architecture and falls back to a compatible **Visual Studio** installation with CMake. Use **Get free compiler** to install LLVM, CMake and Ninja. Explicit generator selections are preserved, and **Create .sln** still uses Visual Studio. Code nodes retain their own compiler selection.
- Plugins built with it link their C++ runtime statically, so they need no extra DLLs. If you distribute them, keep the runtime licence notices; see `LICENSES.txt` in the toolchain folder.

## 11. Using Open Grid in a VST3 host

Insert Open Grid as a VST3 instrument, audio effect, or MIDI processor as appropriate for the host and patch. The host controls audio device access, sample rate, MIDI input, transport, and plugin routing. Select the corresponding patch mode under **Options** and connect the patch for that role.

Save the host project to preserve the plugin instance and its state. Save a separate patch file when you also want an editable patch outside the host project. If the host's plugin scan does not find a newly built product, use BUILD's install location, rescan plugins, and verify that the host scans the correct VST3 directory.

## 12. CPU, audio quality, and debugging

### Reading performance indicators

The top bar provides a CPU load indication and a voice count/limit. The Debugger and system/CPU views expose additional engine diagnostics and peak/load information. A high or spiky readout can come from a short, expensive operation or from steady DSP cost; inspect the patch and change one contributor at a time.

### Reduce load while diagnosing

- Lower patch polyphony and oscillator unison voices.
- Reduce oversampling, spectral detail, FFT size/quality, grain density, or other expensive settings when a module offers them.
- Disable or disconnect modules that are not needed, and check whether the Inspector marks modules as pruned/unconnected.
- Avoid unnecessarily dense modulation and feedback loops.
- Reduce UI/editor visual detail if a particular visualization is the source of display load; UI redraw work is distinct from audio DSP load.
- Compare the CPU/peak readout before and after each change at the same sample rate, buffer size, and playback workload.

Do not judge DSP cost while the patch is idle if its workload is voice- or input-dependent. Test representative playing conditions and check that the sound remains acceptable after lowering a costly setting.

### Debug signal flow

Right-click a port or cable to probe it in Debugger. Confirm that a source is producing a signal, that the intended cable reaches a compatible input, and that the destination lies on a live path to the output. If a module processes MIDI/events rather than audio, connect its note output to a note-aware destination. Check the patch role, host/device routing, levels, and emergency stop state.

### v24 oscillators: Phase Shaper, Feedback FM, Loop Osc, Chaos Osc, Wave Terrain, Scanned, Pulsar

All seven have the usual Pitch, PM and FM inputs, Tune / Fine / Level / Note Reset, and the unison / drift section. Quality = internal oversampling where it matters.

- **Phase Shaper** (vector phase shaping): a sine whose phase is bent at a movable point.
  - **D** sets where in the cycle the bend sits; **V** sets how many cycles are squeezed in before it.
  - V 0.5 / D 0.5 is a pure sine. Raising V grows a formant-like resonance (vocal, nasal, sync-like sweeps without sync); D near the edges gives buzzy pulses.
- **Feedback FM:** the sine modulates its own phase.
  - Feedback 1 is a bright saw (1 radian); above that it growls, then turns to noise. **Square** gives a hollow square.
  - A second operator (Ratio, Index, Op2 Feedback) adds metallic, bell and bass tones.
- **Loop Osc:** a feedback waveguide tuned to the note. Its loop filters are pitch-compensated, so it stays in tune within a few cents from 55 Hz to 1.76 kHz.
  - **Pluck:** a noise burst through a pick-position comb (Position).
  - **Bow:** a real two-line bowed string. Position = bow position, Drive = bow pressure, Excite = bow speed. It sustains while the gate is held.
  - **Breath:** noise blows the loop (whistles, flutes, wind).
  - **Self:** the loop feeds back above unity and saturates (singing, screaming feedback; Drive = harder).
  - **Decay** = ring time, **Damping** = darker loop, **Stiffness** = stretched partials (piano and bell-like; it also sharpens the very top notes, as stiff strings do). The **Exciter** input lets any audio pluck or drive the loop.
- **Chaos Osc:** five dynamical systems solved every sample and time-scaled to the note.
  - **Van der Pol:** sine to relaxation buzz, in tune.
  - **Rossler:** clean at low Chaos, then period doubling, then chaos.
  - **Lorenz:** the butterfly. Use Out Z for the pitched rotation.
  - **Chua:** single scroll, then the double scroll above Chaos 0.5.
  - **Duffing:** a driven double well that locks exactly to the note, then breaks into chaos.
  - **Character** is each system's second parameter. Every note starts from a slightly different point, so no two notes are identical.
- **Wave Terrain:** an elliptical orbit is traced over a surface once per period; the height is the waveform.
  - Terrains: Ripple, Egg Crate, Saddle, Spiral, Peaks, Chebyshev.
  - **Radius** = brightness, **Centre X / Y** = where on the surface, **Ellipse / Rotation** = orbit shape, **Warp** = surface detail. Modulate them for evolving tones.
- **Scanned:** a ring of 64 masses and springs is struck on each note (Shape, Width) and left to move; its shape is the waveform.
  - **Stiffness**, **Damping**, **Centering** and **Speed** (physics rate) set how the timbre evolves.
  - **Excite** keeps pushing it while the gate is held; the **Force** input pushes it with any signal.
  - It's played additively up to Nyquist, so there's no aliasing at any pitch. **Harmonics** caps the brightness.
- **Pulsar:** every period fires a pulsaret (Cycles periods of the formant under a Window), then silence.
  - The **Formant** in Hz stays put while the pitch moves (vocal, talking); in Ratio mode it follows the note.
  - **Formant 2 / F2 Mix** add a second resonance. **Mask** skips pulses at random: rhythms at low rates, rough and breathy at audio rates.

### v23 modules: Pitch Shifter, Formant Shifter, Band Split, Band Merge

- **Pitch Shifter (FX):** ±24 semitones plus Fine (cents).
  - **Spectral mode** is a phase-locked vocoder. Every harmonic peak moves together with its surrounding bins, so the sound stays clear rather than "phasey".
    - Left and right are analysed together, so the stereo image stays stable.
    - **Transients** resets the phases on attacks, keeping drums and plucks sharp.
    - **Keep Formants** holds the voice or body resonances in place (no chipmunk effect); **Formant** shifts them on top.
    - **Window:** 1024 gives tighter timing, 4096 a smoother tone on bass or dense material. The latency equals the window and is reported to the host.
  - **Granular mode** has zero latency for live use, but no formant control.
  - **Track = Note** adds the played note above C4 to Pitch (harmonizer).
- **Formant Shifter (FX):** moves the spectral envelope while the pitch stays.
  - + sounds smaller and brighter, - bigger and darker.
  - **Detail** sets how closely the envelope follows the spectrum.
  - At 0 it passes the signal through exactly (latency = Window).
- **Band Split (Filter):** a multiband crossover splitter with 2 to 5 bands, up to 4 crossovers and one output per band.
  - **Minimum Phase** uses Linkwitz-Riley 12 / 24 / 48 dB crossovers with allpass compensation. It has zero latency and the bands sum back flat.
  - **Linear Phase** uses FFT bands with no phase shift that sum back to the exact input (latency = FFT size).
- **Band Merge (Mix):** joins up to 5 bands, with Gain, Mute and Solo per band. You can solo several bands at once.
- **A multiband lane:** Band Split, then any modules on each band output, then Band Merge.
  - If one band gets a module with latency (Pitch Shifter, Linear Phase EQ, an FFT module...), the bands drift out of time when merged.
  - To avoid that, give every band the same latency-adding module, or put it before the split.

### v22 modules: Shape Filter, Reverser, AM / RM, Stutter, Mangler

- **Shape Filter (Shaper):** a waveshaper with a 16-shape table and a filter table, combined in one oversampled kernel.
  - **Shape** morphs smoothly between neighbouring shapes: Soft, Tube, Hard Clip, Diode, Foldback, Sine Fold, Cheby 3, Cheby 5, Full / Half Rectify, Bit Crush, Wrap, Tape, Fuzz, Stairs, Chaos.
  - **Character** reshapes each shape (asymmetry, knee, fold width, bit depth). **Bias** adds even harmonics.
  - **Filter table:** LP / HP 12 and 24 dB, Band, Notch, Peak (+12 dB), Formant (vowels a-e-i-o-u along the cutoff) and Allpass. Route puts it Pre, Post or around the shaper. **Key Track** makes the cutoff follow the note.
  - **Oversample:**
    - **Auto** runs 1x, 2x, 4x or 8x depending on how hard the shape is pushed, and steps down at 96 / 192 kHz. Switches crossfade. Auto keeps a constant 89-sample latency, so host delay compensation never changes.
    - **Off / 2x / 4x / 8x** fix the factor (latency 0 / 79 / 86 / 89 samples).
    - **Mix** stays sample-aligned with the dry signal in every mode.
- **Reverser (FX):**
  - **Chunk** is a reverse delay: each chunk plays backwards. Time is in ms, or a note value when Sync is set and the host is playing. **Speed** sets the pitch; **Feedback** gives reversed echoes.
  - **Gate Rewind** runs the audio backwards from the moment Gate goes high.
  - **Backspin** is a turntable spin-back on Gate; Time sets how long it takes.
- **AM / RM (FX):**
  - The **AM-RM** knob morphs from amplitude modulation (the input stays, sidebands are added) to ring modulation (only sum and difference tones remain).
  - **Shift Up / Shift Down** turn it into a single-sideband frequency shifter.
  - **Carrier:** sine, triangle, saw or square (band-limited), or the Carrier input. **Track = Key Ratio** makes the carrier frequency the note frequency x Ratio.
  - **Stereo** offsets the right channel's carrier phase. **Oversample Auto** runs 2x for bright carriers (79-sample latency).
- **Stutter (FX):** a tempo-synced beat repeat. The slice starting at the trigger plays live once, then repeats.
  - **Mode:** Gate repeats while Gate is high; Random rolls Chance on every Length step; Always repeats on every step.
  - Each repeat can be pitched (**Pitch**, semitones per repeat), shortened (**Shrink** = accelerating rolls), reversed (**Reverse** = chance), made quieter (**Decay**) and chopped (**Gate**).
- **Mangler (FX):** on every Step, **Chaos** decides whether to mangle it, then picks one effect, weighted by its knob.
  - The effects are Stutter, Reverse (the previous step backwards), Crush, Tape Stop, Pitch jump, Dropout pattern, Filter sweep and Ring mod.
  - **Intensity** sets how extreme each effect gets. **Enable** gates the whole module.
- **Seed** (Stutter, Mangler): 0 = new random choices every run. Any other number repeats the same pattern at the same song position.

### CLAP and ARM64 builds (v21)

**CLAP:**
- Tick **CLAP** under BUILD > FORMATS. BUILD then also makes a `.clap` and installs it to the per-user CLAP folder (Windows `%LOCALAPPDATA%\\Programs\\Common\\CLAP`, macOS `~/Library/Audio/Plug-Ins/CLAP`, Linux `~/.clap`).
- It needs the **CLAP SDK** once: **Get free compiler** (or Options > Free C++ compiler) > tick **CLAP SDK** > Download and install.
  - The SDK is the MIT-licensed `clap-juce-extensions` with `clap` and `clap-helpers`, downloaded from GitHub and pinned to exact commits.
  - It's a few MB and works on every platform.
- CLAP is available for CMake builds only, not "Create .sln". If JUCE later supports CLAP natively, the exported project can switch over.

**ARM64:** choose the target CPU with the **Arch** box under BUILD:
- **Windows ARM64** (Snapdragon / Windows on ARM) uses Visual Studio's *MSVC ARM64 build tools*, an optional component in the Visual Studio Installer.
  - Without that component, BUILD cross-compiles with the free LLVM Clang toolchain, which includes the ARM64 compilers. This route is experimental.
- **macOS Universal** builds one binary for Apple silicon and Intel. **ARM64** or **x64** on a Mac builds just one of the two.

**Open Grid itself on ARM64:** the engine has no x86-only code.
- Denormals are flushed through the ARM64 FPCR, spin-waits use `yield`, and the CPU name comes from Windows or macOS.
- To build Open Grid for Windows ARM64, add an ARM64 platform in Visual Studio's Configuration Manager (copy the settings from x64).
- Code nodes then compile ARM64 modules, with the free Clang (ARM64 package) or Visual Studio's ARM64 tools.

### Engine tests (for contributors)

The engine (`Source/Core`) is tested without JUCE:
- **Windows:** run `Tools\run_tests.bat`.
- **Linux / macOS:** run `Tools/run_tests.sh`.

Both build every `Tools/sg_test_*.cpp` with CMake and run them with CTest. The same tests run on every push through `.github/workflows/engine-tests.yml`.

- The suites check measured DSP results: aliasing, noise floor, timing, latency, tuning, loudness and so on, not just that nothing crashes.
- `sg_test_stress` does four things:
  - Builds hundreds of random patches from every module and checks that every output sample is finite.
  - Recompiles patches while the audio thread runs.
  - Tests 44.1-192 kHz with host blocks of 1-2048 samples.
  - Checks for denormal slowdowns, and that oversampling delay is reported correctly.

  Failures print the seed, so they can be reproduced with `sg_test_stress <iterations> <seed>`.
- CPU-time limits print a warning by default. Set `OPEN_GRID_STRICT_PERF=1` to make them fail (use it on a known machine).
- `ctest -L long` (with `-DOG_LONG_TESTS=ON`) runs the 3000-patch stress test.

## 13. Keyboard and mouse reference

### Application

| Action | Shortcut |
|---|---|
| Open Help | F1 |
| Close an open editor/browser | Esc |
| Save patch | Ctrl+S |
| Open patch | Ctrl+O |
| Open preset browser | Ctrl+P |
| Switch GRID/PANEL | Ctrl+Tab |
| Build current patch (standalone app) | Ctrl+B |
| Emergency stop/resume | Ctrl+. or F12 |

### GRID

| Action | Shortcut / gesture |
|---|---|
| Quick Add | Tab or Space |
| Fit all modules | F |
| Zoom | + / - or Ctrl+wheel |
| Pan | Wheel, middle-button drag, or Alt-drag |
| Delete selection | Delete |
| Duplicate | Ctrl+D |
| Copy / paste | Ctrl+C / Ctrl+V |
| Select all | Ctrl+A |
| Undo / redo | Ctrl+Z / Ctrl+Y |
| Context actions | Right-click |

### Controls and text size

| Action | Gesture |
|---|---|
| Adjust a knob/slider | Drag |
| Fine adjustment | Shift-drag |
| Reset parameter | Double-click or Ctrl-click (where supported) |
| Resize text in supported browsers/Inspector/Help | Ctrl+mouse-wheel over that component |
| Open supported module editor | Double-click its display/body or use Inspector action |

Editor gestures vary. Follow the tool strip, tooltip, and on-screen instructions in the specific editor. For example, a waveform display may distinguish drawing from line/smoothing tools; don't assume one gesture applies to every module.

## 14. Troubleshooting

### No sound

1. Confirm that the emergency stop is not active.
2. Confirm the patch mode: Instrument, Audio FX, or Note FX.
3. For standalone Audio FX, select/enable audio input channels in the audio-device settings and add/connect Audio In.
4. For an instrument, send MIDI notes from the host or keybed and confirm that the voice limit is not zero.
5. Check source, gain, gate/trigger, output, and cable connections. Probe cables in Debugger.
6. Select the silent module and read its Inspector description for required input/source mode.

### A module appears to run but has no audible effect

Inspect its output connection and destination. A module may generate internal data or display activity without affecting an audio output. Check signal type compatibility, processing domain, and whether the Inspector reports the module as **PRUNED**.

### Crackles or CPU peaks

Check the CPU and peak readouts while reproducing the issue. Lower polyphony/unison, oversampling, spectral detail, grain density, or other expensive module settings one at a time. Check feedback and look for unusually heavy modules duplicated across voices. Ensure comparisons use the same host buffer and sample rate.

### A sampler, granular, or resynthesis module is silent

Verify that the source file finished loading, the correct source mode is selected, and the module has the required trigger, gate, note, or audio input. Check the module level and downstream cable. Start with moderate settings and change one control at a time. Consult the live module reference because the sampler and granular modules have different source and playback requirements.

### A curve or waveform cannot be edited

Confirm that the correct full editor is open and the expected tool is selected. Some views are previews, not editable canvases. Read the editor's status/help line and Inspector description, then try the documented mouse gesture for that editor.

### A code module does not apply

Open the Problems list, jump to the first error, and correct the code. Press Apply/Build or enable live apply where supported. Confirm the status reports a successful compile. For C++ modules, verify that the configured source/toolchain paths are valid.

### BUILD fails

Read the Build log and Problems tabs, starting at the first specific error. Confirm compiler, JUCE, generator, and output paths. Toolchain detection can help identify missing configuration. A successful export-only operation creates project files but does not compile them. If a host cannot find a built VST3, confirm installation path and rescan.

### Host does not preserve the patch

Save the host project after changing plugin state. Also save a standalone patch file if you want an independently editable copy. Rebuilding an exported product is a separate action from saving the host project or patch file.

## 15. Glossary

| Term | Meaning |
|---|---|
| **Patch** | The modules, cables, settings, and supported panel/editor state that make one instrument/effect/processor. |
| **Module** | A node that generates, transforms, routes, or displays audio, note, or control signals. |
| **Port** | A typed module input or output. |
| **Cable** | A connection carrying a signal between compatible ports. |
| **GRID** | The node graph workspace. |
| **PANEL** | The user-facing control surface designer/player. |
| **Inspector** | The selected module's description, parameters, and editor actions. |
| **Processing domain** | Whether a module is evaluated pre-voice, per-voice, or post-voice. |
| **Macro** | A named/top-level control that can be mapped to module parameters and panel widgets. |
| **MPE** | MIDI Polyphonic Expression, providing per-note expression such as bend, pressure, and slide. |
| **BUILD product** | A separately exported plugin or standalone application containing a patch snapshot. |
| **Pruned module** | A module outside the active path to a live output, and therefore not contributing to that output. |

---

For module-specific behavior, open **Help (F1)** and search by the module's exact name, or select it in GRID and read its Inspector description. These live descriptions are generated from the current module registry and may be newer than this overview.

## 16. v27 — ADAA Warp Osc, exact hard sync, free draw everywhere

**ADAA Warp Osc** (Oscillators). It plays a basic wave (Sine, Triangle, Saw, Square or Drawn) through a curve you draw, and stays alias-free without oversampling. It uses 2nd-order anti-derivative anti-aliasing plus mip levels.
- **Mode Warp:** the *Phase Warp* curve bends time inside each cycle. Amount blends from straight to the full curve.
- **Mode Fold:** the *Fold Shape* curve is a transfer curve that the wave is folded through, mirrored past ±1. Amount is the drive.
- **Inputs:** Pitch, PM and Sync. Sync is exact and alias-free as well.
- **Limit:** a very steep drawn curve at high notes still leaves some aliasing near Nyquist. Lower Amount or soften the curve.

**Exact hard sync (minBLEP).** A sync edge now restarts the oscillator at its exact position between two samples, and the jump is band-limited. Sync sweeps stay clean. This applies to:
- Wavefolder Osc, Supersaw, FM Operator, FM3 (all operators restart together) and Cross Mod.
- In Cross Mod: the external Sync input, plus the internal Hard Sync modes (B synced to A).
- Basic Osc already had this.

**Free draw on every oscillator.** Draw a wave in the oscillator's full editor and **Wave Source** switches to *Drawn*. Drawn waves are band-limited and saved with the patch. What the drawing replaces depends on the module:

| Module | The drawn wave becomes |
|---|---|
| Wavefolder, Supersaw, FM Operator, Complex Osc (principal osc), ADAA Warp | the oscillator wave |
| FM3 | operator wave "Drawn" (drawing puts it on Op 1) |
| Cross Mod | Wave A/B "Drawn" (drawing puts it on A) |
| Vector Synth | corner source "Drawn" (drawing puts it on corner A) |
| Phase Shaper | the wave read at the bent phase |
| Feedback FM | the carrier wave |
| Pulsar | the pulsaret carrier |
| Pluck, Loop Osc | one cycle of the drawn shape replaces the noise burst |
| Scanned | the strike shape |
| Modal | Exciter "Drawn" (one cycle as the strike) |
| Wave Terrain | a surface built from the drawn profile |
| Chaos Osc | a transfer curve on the output |

Set Wave Source back to *Built-in* to return to the original sound. The drawing is kept.

## DSP Lab current workflow

The compact research status panel uses an animated activity bar for open-ended experiments, with generation, published discoveries and recovery counters. Details opens the latest result; Diagnostics opens the recent diagnostic history. Self Error Correction regenerates invalid or incomplete typed populations, retries incomplete generations on CPU up to twice, and preserves the last saved checkpoint if recovery fails. Voice, effect and filter research also retries unstable candidates with reduced feedback, modulation and parameter excursions. Repair strategies are ranked by successful revalidation during the session. Repaired candidates must pass the original evaluation and publication checks. Publication and storage errors are not silently ignored.

**Layout (Next Gen).** The DSP Lab dock shows, top to bottom: the heading, **Research objective**, a segmented **Compute backend** selector (Auto, CPU, GPU, Hybrid; on narrow docks it becomes a dropdown, and GPU is disabled with the reason in its tooltip when a Vulkan probe found no device), a large **Start Research** button with compact **II** (Pause) and **■** (Stop) buttons, and the **Research Monitor**. After a pause the large button becomes **Resume Research**. The monitor shows the real worker state (Idle, Running, Stopping, Paused, Stopped, Completed, Failed), the current stage text, a chart of the worker's Published counter per generation (last 240 generations) and the Discoveries, Generation and Published counters; values that are not reported show a dash. Below are **Browse Discoveries (N)**, then **Audition**, **Source Code** and **Load to Grid**. **Advanced Research** and **Diagnostics & Details** are collapsed sections; Diagnostics & Details opens by itself with Details when research fails. The current destination and the **...** button (Discovery Location menu) sit at the bottom.

Open **DSP LAB** and choose **DSP Algorithm**, **Autonomous DSP from Scratch**, **Instrument**, **Effect**, **Oscillator**, **Filter**, or **Free Exploration**. Select the destination and format under **Discovery Location**, choose **CPU**, **GPU**, or **Hybrid**, and click **Start**. The main experiments run until paused or stopped. **Pause** saves completed progress; **Resume** or **Start** with the same experiment resumes it. Stop the saved session before switching experiments. **Stop** ends the session and keeps its discoveries. **Advanced** contains specialist experiments, custom budgets, imports, exports and diagnostics.

The discovery browser lists recently updated checkpoints first. Choosing a generated discovery loads it immediately into the active Standalone or VST3 instance and shows its measurements. Keep DSP Lab open while playing instruments with MIDI or feeding audio into effects. Use **Undo** to restore the prior graph. **Load to Grid** also opens manually saved checkpoints and saves a recovery checkpoint before switching. **Audition** renders the selected patch in an isolated offline engine and opens a WAV in the system audio player. Pause a running session before using offline audition.

The discovery card shows **Algorithm Name**, **Description**, **DSP Principle**, **Sound Character**, **Parameters**, **Suggested Applications**, **Technical Specifications** and **Source Code** in English. Names combine a processing family with a stable checkpoint suffix. Technical specifications list recorded DSP Bench results. The **Source Code** button opens the original Script or C++ when available and can export editable copies into My Code. Discoveries made from existing modules remain editable as grid patches. Older checkpoints retain their original names and show the information available from the saved patch and report.

Discovery names are readable English descriptions. Select one discovery and press F2 or choose Rename from its context menu. Renaming changes its display name without changing the research ID or checkpoint path. Existing exported source files are independent.

Use **Browse Discoveries** to select saved results in bulk. **Advanced → Manage Exported Code** lists files in the DSP Lab code library. In the code editor, **Library → My Code Browser** lists your saved Script and C++ files. Ctrl-left-click or Ctrl-right-click toggles individual entries; Shift-left-click or Shift-right-click selects a range. Ctrl+A selects all. Plain right-click preserves an existing selection and opens the context menu. Right-click for Open where available, Show in Explorer, Copy paths and Delete. Delete asks for confirmation and moves selected files to the system trash.

Choose **Autonomous DSP from Scratch** in Experiment and press **Start** to evolve new audio processors directly from mathematical operators, state and feedback. The local research policy learns which operators succeed. When the neural ranking model passes its validation gate, it can favor a mathematical or neural starting graph. CPU and Vulkan use the existing backend selector. Graphs unsupported by Vulkan continue on CPU.

The worker checks the raw graph with impulse, DC and alternating full-scale probes and rejects nonfinite output, excessive gain and persistent tails in this processor mode. Exported Script and C++ both include a DC blocker and a soft output ceiling of 0.85. Accepted Script candidates still pass DSP Bench and reference comparisons before publication.

**Discovery Location** selects the Shared Research Archive, the User Module Library, the User Preset Library or a folder of your choice. The User Module Library publishes Script or C++ source under **My Code → DSP Lab**. The User Preset Library publishes editable Open Grid patches under the **DSP Lab** category in the preset browser. Under **User-specified locations**, select **Add folder** to choose a directory. Saved folders appear in that menu and can be removed from the list without deleting files. **Open selected folder** opens the current destination.

A shared checkpoint remains in the Lab archive for browsing and recovery. Formats that the current experiment cannot produce stop publication with an error. **Reject duplicate candidates** defaults to **Standard**, which checks both canonical graphs and similar rendered audio across automatic discoveries. **Exact only** keeps exact matching. Automatic publication also compares effects against a dry render and instruments against Init Synth.

Checkpoints are stored in **Documents / Spectra Grid / DSP Lab** and can be imported in another instance. A capture includes the patch data supported by Open Grid's existing patch format. The format keeps a checkpoint identifier and its parent branch identifier. Keep your original external asset files available.

Select a built-in module and click **DSP Bench** to test a fresh instance at the selected module's knob values. This measures an isolated module at the current sample rate. Use the existing code editor Bench for Script and C++ modules. Results are shown in the dock and can be copied.

### Advanced tools and historical research notes

The following sections document specialist Advanced tools and earlier research milestones. Historical budgets and measurements are not current-build guarantees; use the main experiment selector and the current Oscillator/Filter sections for continuous graph research.

### Evolve an audio graph

Click **Evolve audio graph** in DSP LAB. The search builds audio chains from compatible built-in module ports, compiles them with the existing graph compiler, and measures them in a separate engine instance on a background worker. It tries up to six distinct chains over two generations. When viable parents are available, it tries inserting, replacing, removing, or crossing over stages. **Stop** ends the search after the current measurement.

The score prefers fewer Bench failures and warnings, then lower measured alias residual and CPU time. It is an audio-effect quality heuristic and may reject intentionally distorted, quiet, or specialized results. Each viable candidate is saved as its own checkpoint with its report, seed, generation, and sample rate. Select a saved candidate to read its measurements. Use **Load to Grid** to audition it in the active project. CPU timing can change the rank across runs, even at the same seed.

Automatic search currently covers serial stereo audio processing with one to four stages. Existing patches and custom code remain editable through the ordinary Grid and code editors. The search worker accepts eligible registry modules and uses the native patch format for its results.

### Discover equations

Click **Discover equations** in DSP LAB. **Open-ended equation discovery** explores different output activity, complexity, and feedback behavior. **Match a soft response** fits a supplied-in-code soft-saturation reference, 0.82x - 0.23x³, and measures RMS error on a separate sample grid.

The native C++ search evolves a forward-only computational graph. Operators include addition, subtraction, multiplication, sine, hyperbolic tangent, and magnitude. Its terminals include the current input, two constants, and a bounded previous output. It uses Cartesian genetic programming, grammar-constrained mutation and crossover, and a MAP-Elites archive indexed by operation count, output activity, and feedback use. The soft-response search fits an output coefficient by least squares. The budget is 1,024 proposed genomes and up to five full Bench measurements per run.

The worker deduplicates emitted programs, compiles shortlisted Script candidates, checks their runtime behavior, and uses DSP Bench to screen them before saving. **Stop** stops between candidates. Accepted results are saved in independent checkpoints with their measurements and editable Script and C++ source. **Load to Grid** loads the Script graph for audition. **Export code** publishes the selected equation under **My Code / DSP Lab**. Each export has a unique filename. C++ source can be opened in the normal C++ editor and built with the configured toolchain.

The fixed-seed fixture at 48 kHz produced the following expression, before output clamping and Trim:

    0.417691010539 * (tanh(sin(x)) + tanh(x))

Its RMS residual against the reference was 0.00394012, compared with 0.03484589 for the best fitted straight line. DSP Bench measured -42.07 dBc alias residual for this candidate. These are fixture measurements, not a claim of scientific novelty or broad audio quality.

This discovery grammar operates on scalar audio expressions with one bounded delay. Its search archive is in memory. Saved checkpoints preserve accepted results, while ongoing populations, user sound ratings, and reference audio fitting are outside this implementation.

### Generate instruments, FX and presets

In **DSP LAB**, open **Generate instruments, FX & presets**. Warm and Bright instrument search build note-driven instruments from compatible registry modules. The search varies the voice source, envelope and effect chain, then renders a short polyphonic MIDI phrase in a private Open Grid engine. Its score combines level, a brightness proxy, and processing time. It retains improvements across brightness and release-energy bins. Saved results are ordinary editable patches.

To generate a hybrid instrument, select a saved equation discovery and choose **Generate hybrid instruments from selected equation**. The equation is compiled and checked before insertion. Use **Generate audio effects** for the existing Bench-driven serial graph search, or **Generate reusable DSP** for equation discovery and source export.

Preset-bank generation uses a copy of the current built-in instrument or effect. It preserves the routing, panel definition and locked parameters and evaluates variations before saving them. Bank candidates share a parent checkpoint. This release stores them as individual patch checkpoints rather than as an exportable bank file. Choosing a generated candidate loads it into the active instance. After loading a candidate, use Panel, Options and Build normally.

The product search uses short offline render checks for audibility, peak level, and a provisional CPU limit. These are workload-specific checks. Genre, reference audio, subjective ratings, simultaneous audition, and generated panel layouts are outside this release.

### Export a DSP Lab package

Select a Lab checkpoint and choose **Generate instruments, FX & presets → Export selected checkpoint or preset bank**. Selecting a generated bank member or its parent includes the bank source and sibling presets in a single .sglabpack file. **Import** validates the package, assigns fresh checkpoint IDs, and preserves links among imported members. The package carries available graph, report and source data. Carry any separately referenced assets with the package.

### Native Filter Lab

- **SVF Next Gen** uses the trapezoidal state-space realization covered by McClellan's 2026 common-Lyapunov stability proof. Cutoff and damping stay within positive finite bounds during modulation. [DAFx paper](https://dafx26.mit.edu/assets/papers/DAFx26_paper_28.pdf)
- **WDF Circuit Filter** is a passive series RLC circuit with power-normalized waves. Its response control interpolates capacitor, resistor and inductor voltage taps.
- **Fractal Resonance** uses five octave-spaced complex resonators. Each radius is below one and the output mix is normalized.
- **Temporal Morph** uses the difference between fast and slow envelope estimates to open the filter during attacks. Morph controls both attack sensitivity and tap selection.
- **Phase Dimension** pairs a normalized all-pass lattice with a separately controlled low-pass blend.

The new filters accept audio-rate modulation and use independent FP64 state per voice and channel. The Grid and full editor reuse Open Grid's response displays. The shared C++ core is in Source/Core/SGFilterLab.h. The static FP64 RLC versus state-space fixture measured -311.63 dBr. That result measures agreement between two realizations at fixed coefficients. See the modulation and Bench log for separate results.

### Neural Intelligence

Open **DSP LAB → Neural Intelligence**. Learning is enabled by default for **Evolve audio graph**. The options menu controls training steps per measured graph and the frequency of unranked exploration trials. **Start continuous graph research** repeats the existing bounded search rounds on the background worker. **Stop** ends the run after the current measurement. The settings apply at the start of each round.

The existing Open Grid MLP and Adam implementation learns four targets from local DSP Bench reports: acceptance, warning burden, normalized alias score, and log CPU time. A learned message layer pools node and directed edge descriptors alongside the original graph features. Mathematical discovery also learns from typed expression connections. Ranking is experimental and off by default. To try it, enable **Allow experimental guidance after validation**. The model must also meet the acceptance threshold on the domain’s replay validation split before it can rank proposals. Every selected proposal still goes through the existing compiler and Bench. Exploration rounds continue even after the model starts ranking.

The model checkpoint stores weights, Adam state, and a capped 512-record replay dataset. A fingerprint split reserves records for validation. **Model statistics** reports the mean absolute error over that held-out split. The primary model and one validated recovery copy are in Documents / Spectra Grid / DSP Lab. Import and export use the versioned .oglabmodel format. Reset keeps a recovery copy.

This implementation prioritizes serial audio graph search on one CPU worker. The training data currently covers serial graphs and equation programs. Raw audio and user ratings are outside this build. The hold-out fixture covers a small measured corpus; prediction error is distinct from the number of viable graphs found.

#### Unified equation and graph experience

Equation discovery and serial graph search share one neural model and replay file. Equation search preserves its leading analytical candidate. Once held-out evidence supports ranking in that domain, the model prioritizes the other Bench slots. On graph exploration trials, the worker selects underrepresented feature neighborhoods and near-boundary predictions. Graphs already present in the local replay file at the same sample rate are skipped.

The Neural Intelligence menu offers experience limits of 512, 4,096 and 16,384 records. Training uses batches of 16, mixing error-prioritized and uniform replay. Version 3 checkpoints store learned messages and embeddings alongside the weights, optimizer state and experience. Version 1 and 2 checkpoints remain readable. Entries held out by fingerprint remain excluded from replay training. The domain-specific ranking gate requires at least 12 validation records and a higher pass yield than unranked selection on those records. A passing gate is local evidence, not a guarantee of generalization.

#### Fit an effect from aligned recordings

Open **DSP LAB → Discover equations** and choose automatic alignment or pre-aligned mode. Select the dry recording, then the processed one. The worker uses the left channel and reads at most 262,144 frames from each file. Automatic mode supports different sample rates between 8 and 192 kHz and estimates a signed fractional offset within ±250 ms from a normalized cross-correlation. Ambiguous or weak matches are rejected. The report shows the removed offset and correlation. The exported filter represents the aligned response, so any removed transport delay must be added separately if needed. Pre-aligned mode uses the original sample pair and requires matching lengths and rates. Use it for phase-changing systems when alignment is already known.

The FP64 fit compares 2-, 4-, 8-, 16- and 32-tap linear FIR models, a bounded one-pole IIR, and parallel Hammerstein models with linear, quadratic and cubic branches and 4 or 8 taps per branch. Each nonlinear branch applies a power to the input before its FIR filter. The first 60% of the excerpt fits the coefficients, the next 20% selects the model, and the final 20% measures residual against the unprocessed input and determines whether the fit improves the reference match. The result then runs through the existing Script compiler, runtime check and DSP Bench. Accepted files are editable Audio FX checkpoints with Script and Custom C++ source. In exported FIR and Hammerstein models, `T1_0` is the current-sample linear coefficient, `T2_0` is quadratic, and `T3_0` is cubic. The number after the underscore gives the delay in samples. **Load to Grid** and **Export code** use the existing workflows.

The synthetic IIR fixture measured -152.18 dBr on the FP64 fit and -143.38 dBr in the emitted Script. The central-difference gradient comparison had 8.83e-11 maximum relative error. These are results for a reference generated by the fitted model family.

#### Autonomous Research

Open **DSP LAB → Autonomous Research**. Choose **Level-dependent processing** to look for behavior that changes with input amplitude, or **Spectral contrast** to look for differences between low- and high-frequency excitation. Choose 1, 4 or 12 rounds. No audio files are needed. Each round generates equations with Cartesian genetic programming and evolves typed audio chains from the module registry. It runs up to five equation candidates and six chains through DSP Bench.

Bench passes are measured against two internally generated multitone scenarios. Selection and validation use different frequencies and phases. A candidate needs at least 0.5 dB of measured gain contrast in both scenarios. Silent, nonfinite or excessively loud probe renders are rejected. The session groups eligible candidates by contrast and normalized residual after gain matching. The checkpoint list contains discoveries that improve a behavior cell. This archive compares behavior within the experiment.

Use **Pause** to stop between measurements. **Resume saved session** restarts the unfinished round. **End saved session** closes the session and keeps discoveries already written. The report shows the seed, round count, measurement count and occupied cells. **Load to Grid** opens a discovery as an editable patch. For equation discoveries, **Export code** also publishes Script and C++ source to **My Code / DSP Lab**.

#### Free Exploration

Open **DSP LAB → Autonomous Research → Free Exploration**. Select 16, 64, 256 or 1,024 candidates and 1, 4 or 12 generations. **Continuous** uses a 32,768-generation ceiling and can be paused at any time. The search generates its own probes. It alternates level-dependent processing and spectral contrast hypotheses without asking for audio files.

The population evolves causal graphs with arithmetic, protected division, logarithm and exponential, wavefolding, periodic activations, phase conversion, one-sample delay, time differencing and a leaky filter with a signal-driven coefficient. Mutations can change connections, active paths, gain and feedback. Signal and phase connections use separate types. Vulkan batches independent graphs when selected by the configured backend. Stateful graphs preserve sequential processing on the CPU. Shortlisted discoveries must pass the Script runtime check, DSP Bench and separate program renders before they are saved.

**Pause** leaves the most recent completed generation and its population intact. **Resume saved session** restarts any unfinished generation. **End saved session** retains discoveries already saved. Select an accepted checkpoint to see its hypothesis, genome and parent IDs and measured behavior. **Load to Grid** opens the patch for audition. **Export code** publishes the editable Script and C++ source.

#### Instrument Discovery

Open **DSP LAB → Autonomous Research → Instrument Discovery** and choose a population and generation budget. The same genome research evolves a nonlinear synthesis graph driven by a note-tracking phase source. A voice envelope follows gate and velocity. After ranking, the worker renders independent notes and checks the fundamental, level, release and numerical stability in addition to DSP Bench.

Choose an accepted checkpoint and use **Load to Grid** to play it with MIDI or the Open Grid keyboard. **Export code** publishes the editable Script and C++ source. This mode currently uses one pitch source and one gate envelope per voice.

Free Exploration saves trial and acceptance counts for its hypotheses and operators. The population still reserves exploration rounds. It can insert activation branches with variable depth, width and residual links, and searches for simpler equations on independent generated probes. If a smaller equation fails its probe or publication checks, the original is assessed instead.

New equation, Free Exploration and Instrument Discovery checkpoints include an editable Panel with a **Trim** knob and output scope. Instruments also include a keybed. The module exposes **TrimMod** for audio-rate modulation of the output trim. Candidates are simplified before selection, and the worker compares the raw Script against the FP64 genome across two sample rates and three trim settings before publication. DSP Bench measures the normal output path separately.

Evolved modules add **Drive** and **Feedback** with matching modulation inputs when independent probes show distinct behavior across their ranges. An instrument can also produce separate **Discovery preset** checkpoints if endpoint renders pass the note probes and DSP Bench and differ from the default timbre. **Export package** includes the instrument and its available preset checkpoints. Instruments must also match isolated references when two voices of the same Script instance are rendered in alternating blocks.

#### GPU Compute

Open **DSP LAB → GPU Compute → Device information** to query the Vulkan device on the research worker. **Benchmark equation workload** measures the same internally generated batch on FP64 CPU and FP32 Vulkan. The report shows the device, floating-point capabilities, dispatch timestamps where supported, workload throughput, audited numerical error, memory allocation and the driver-reported process budget where available.

Select **Backend → Auto, CPU, Vulkan or Hybrid**. Auto compares timings for eligible batches and keeps the faster path. CPU keeps research on the CPU. Vulkan attempts batched ranking for independent equations. Hybrid submits the eligible GPU batch while the worker evaluates other candidates on CPU. **Compute buffer budget** limits the Lab's mapped allocation and **Batch budget** limits the equations in one dispatch. A compatible system driver is sufficient for this kernel.

Run **Autonomous Research** to use Vulkan for second-stage equation scoring. In **Neural Discovery**, the same backend can evaluate 256-sample training batches and held-out inference for the temporal residual network. The CPU keeps the Adam optimizer and the recurrent IIR section. Auto samples GPU and CPU gradient timings before choosing the training path. Vulkan and Hybrid attempt GPU batches directly. Failed or unsupported GPU operations fall back to the CPU. The GPU context stays outside audio callbacks.

For Free Exploration and Instrument Discovery, Vulkan can also compute level-objective derivatives for Scale and Drive on batches of stateless graphs. Stateful and failed GPU batches use CPU backpropagation through bounded time windows. Auto uses the existing equation-batch calibration when deciding whether to attempt the additional gradient dispatch.

The research graphs also train individual connection weights on CPU. When two weights produce distinct results on independent probes and pass the combined range checks, their Panel shows **Graph weights XY**. A single qualifying weight uses a knob. Both layouts retain the corresponding audio-rate modulation inputs. If Drive and Feedback both qualify, a **Drive + Feedback** host macro sweeps both from their saved defaults.

The Script export check now lowers the saved genome through a typed CPU graph with explicit history. Distillation uses that graph to refine parameters before checking the smaller candidate on held-out probes. Existing research checkpoints and the Free Exploration workflow retain their current format and controls.

Free Exploration and Instrument Discovery now resume from a checkpointed typed population. Older research populations migrate when opened. The report lists scored graphs, occupied behavior cells and ancestry. New instrument graphs can connect two pitch-tracking signal sources. Load an accepted checkpoint to audition it in the Grid. The expanded population currently uses CPU scoring.

#### Neural Discovery

Open **DSP Lab → Advanced → Neural Discovery** and choose **Discover neural
architectures** or **Discover spectral algorithms**. Both experiments run on
internally generated signals. Pause and resume use the existing research
checkpoint. Accepted patches appear in Discovered Results, where you can
audition them or load their editable graph.

Neural architecture discovery evolves weighted nonlinear graphs with varying
layer shapes and trainable recurrent taps. When Vulkan is enabled, supported
graphs train by evaluating parallel weight perturbations, with each sequence
processed in temporal order. The worker checks GPU output against the CPU
reference and checks that every accepted update improves the CPU loss.
Unsupported graphs and failed GPU updates use CPU differentiation.

Spectral discovery evolves a frequency-dependent gain, phase rotation and
blend with earlier STFT frames. Open the generated Spectral Macro to edit
the Script module and the two Frame Delay nodes that store the real and
imaginary components. Set the same Frames, Bin Shift and Feedback values on
both nodes to move or feed back the complex signal together. The exported
C++ bin operator expects those delayed components as inputs. Use the complete
patch to save the STFT routing and frame memory.

Open **DSP LAB → Neural Discovery** and choose automatic alignment or pre-aligned recordings. Select the dry recording, then the processed one. The worker first fits the conventional models above. It then trains eight small hybrid candidates that combine a stable one-pole filter with a residual network. Each unit projects the current and a delayed input sample through a tanh or sine activation. The search compares one-, two- and four-unit variants with one- or four-sample delays.

The two best candidates by selection error seed four further trials with delay and activation mutations and weight crossover. For accepted models with enough held-out audio, the report includes a 256-point windowed spectrum of the Script render error and identifies the FFT backend. With a working Vulkan backend it also reports the evaluated residual-network output from a held-out inference batch.

The report shows the selected architecture and its training, selection and held-out residuals. A hybrid must improve on the conventional DSP model and the dry signal. Its exported Script must reproduce the improvement in an independent render and pass DSP Bench. If held-out comparison favours conventional DSP, the worker can save that fit through the existing workflow. **Stop** cancels training on the research worker. **Load to Grid** uses the Script implementation. **Export code** publishes editable Script and C++ source with the trained weights. The paired fit currently uses only the left channel. Training data is neither embedded in the module nor needed during playback.

### 4D Morph Matrix

Find **4D Morph Matrix** in **Mix**. It interpolates sixteen stereo signals over X, Y, Z and W. Each input label gives its corner in W Z Y X order. For example, **In 0001** is the X-only corner, and **In 1111** is the all-high corner. Each axis is normalized to 0–1, with an audio-rate modulation input. At a vertex the output is that corner; at the centre it is the average of all corners. The module interpolates signals with a convex weighted sum. To morph algorithms it can mix their already-rendered outputs; their internal states and latencies remain separate.

#### Extended graph research (experimental)
Autonomous Research can dispatch compatible stateless typed graphs through Vulkan; the generation report counts audited GPU candidates. Recursive or rejected graphs use CPU. Fresh instruments may use two to four weighted sources. Published graphs may expose additional screened controls, XY and a Graph morph macro; preset discovery probes intermediate parameter positions. These changes have not yet been compiled or runtime validated.

### Extended autonomous research budgets

Free Exploration and Instrument Discovery offer populations up to 4096 candidates. Continuous runs have no fixed generation quota and can be paused/resumed, subject to storage, memory and lineage identifier safety limits. Instrument discovery can seed up to eight sources with phase-derived harmonics and nonlinear waveshaping. GPU Compute buffer budget can be set up to 256 MiB; unsupported graphs continue on CPU. Larger populations and graphs may increase processing time and checkpoint size. These changes have not yet been runtime validated.

### Research Update 5
Typed stateless Vulkan candidates may contain up to 256 instructions. Generated controls are screened at intermediate values and arranged in rows. Instrument preset publication adds a second-rate bench gate. Research ranking includes spectral and temporal descriptors and learned operator acceptance evidence. These changes are experimental pending compilation and runtime validation.

## Oscillator Discovery

Open **DSP Lab**, select **Oscillator** in the experiment menu, choose **CPU**, **GPU** or **Hybrid**, then press **Start**. The worker continues through rejected generations. **Pause** preserves the population for **Resume**. **Stop** ends the session. Use **Discovery Location** to choose an additional destination or format.

The search breeds mathematical phase functions and causal state equations. It also renders networks of registered Open Grid modules, analyses their output and combines the recovered harmonic structures with evolved equations. Accepted genomes are available as parents in later sessions. The experiment runs locally and uses generated notes and modulation signals.

**Audition** plays a rendered discovery. **Load to Grid** restores the playable Grid patch and its generated panel. Under **My Code → DSP Lab**, insert the named Script or C++ version as a module. The Script is playable directly. The C++ version uses the normal Open Grid native-code build workflow. Search **Help** by the oscillator name for its synthesis principle, equations, measured behavior, controls and research ancestry. The same notes travel with the source.

Every accepted oscillator gets a name built from its structure (for example *Breathing Fold Loop*, plus a short unique tag) and an English description written from its actual genome, generated code and measurements: short description, synthesis principle, mathematical architecture, signal flow, internal state and feedback, parameters, modulation, suggested uses, known limitations and measured characteristics. Sections without data say so; nothing is estimated. The first sentence appears in the module browser; the full text in Help and as comments in both sources. A behavior cell is only replaced by a measurably better oscillator, also across generations.

### Live module graphs

Besides equation oscillators, the Oscillator experiment breeds **live graphs made of real Open Grid modules**. Nothing is captured as a single cycle: each candidate is a playable Grid voice in which every module keeps its own state and runs sample by sample. There is no fixed number of stages and no fixed chain. A graph can contain:

- several sources (any pitched registry module, an equation oscillator from the same session, or an oscillator you published earlier), mixed together or cross-modulating each other at audio rate;
- processors in series and in parallel branches that split and merge again;
- several modulation networks (LFOs, envelopes, Neural Net and other modulators, which can themselves be modulated);
- several explicit delayed feedback paths through Feedback modules;
- conditional routing: a level stage on a branch whose level is switched by a modulator;
- earlier discoveries embedded as subsystems.

Graph size adapts. It grows when large graphs are accepted and stay affordable, and shrinks when a candidate costs too much CPU. New registry modules join automatically. Graphs saved by earlier versions (linear architectures) are converted when loaded.

Candidates must pass the pitch, modulation, voice-isolation and two-rate probes, a six-second stability run that tolerates evolution but rejects runaway and dropouts, and the aliasing analysis. Knobs that audibly change the spectrum or its motion are found by sensitivity analysis and exposed on the generated panel with behavior names (for example *Spectral Motion*, *Harmonic Density*, *Evolution Rate*, *Routing Balance*), with an XY pad and an *Architecture morph* macro. The research learns how much time to give this strategy.

#### Aliasing analysis

A difference between sample rates is not treated as aliasing by itself. Each note is rendered at the host rate and at two reference rates (4x and 8x the host rate), after the attack transient and with the levels aligned. The content of the 4x render above the host Nyquist frequency is folded onto the host band exactly as sampling would fold it. Extra host-rate energy is then sorted into three results:

- **Aliasing**: energy that the folding prediction explains, in bands without competing legitimate content.
- **Uncertain**: energy that the prediction explains but that shares its bins with real content, or anything measured while the 4x and 8x references disagree.
- **Divergence**: energy the prediction does not explain (chaotic, recurrent or numerical differences).

The agreement of the two references is reported as a confidence value. Graphs with feedback, modulated modulators, noise or neural modules are evaluated as possibly chaotic, so different dynamics at different sample rates are reported as uncertain or divergence instead of causing a rejection. Only confident aliasing can reject a candidate. Three pitches are tested with and without audio-rate FM.

#### Adaptive oversampling

When confident aliasing is too high, DSP Lab measures several anti-aliasing configurations from the cheapest up and keeps the first one that passes within the CPU budget:

1. **Stage**: the *Oversample*, *Oversampling* or *Quality* setting of the modules themselves, one step at a time.
2. **Region**: a single stage, a processing chain or a feedback subsystem runs inside an *Oversampled Region* module at 2x, 4x or 8x. A region is used only when one signal enters it, everything leaves from its last node, no outside modulation reaches into it and no other path bypasses it, so phase relationships between branches stay intact.
3. **Whole graph**: the complete oscillator graph runs at 2x to 32x.

Resampling uses cascaded windowed-sinc half-band filters. Oscillator frequency, modulator rates, envelope and smoothing times stay the same because the modules run at the higher rate. Feedback timing stays the same because the internal block grows with the factor. The latency (at most 46 samples) is reported to the host for delay compensation. Levels are never nested: region and whole-graph oversampling start from the original module settings. Graphs with spectral, FFT or granular modules are not oversampled as a whole, and those modules are never put inside a region, because their frame sizes are tied to the sample rate.

#### Voice envelope

Discovered graph voices use the full **ADHSR** module (Attack 3 ms, Decay 60 ms, Sustain 1, Release 25 ms; Hold, Attack Shape and Velocity at their defaults), and every stage stays editable. The simple 3 ms research envelope is still available: **GPU Compute > Graph voice envelope**. Graphs discovered with the previous version keep the simple envelope they were measured with. Live playback and generated code always use the same envelope.

#### Generated code (Script and C++)

DSP Lab produces up to three code forms, and the documentation's *Generated code* section says which ones were made, or the exact reason when one could not be:

- **Composed Script**: produced when every node has a faithful Script form (Script equations, Feedback, the ADHSR envelope and built-in modules with a complete code version). It is accepted only when it reproduces the live graph sample by sample. A self-contained **C++ Code module** is generated from its compiled register program.
- **Native C++ composition (needs Open Grid)**: a C++ Code module that embeds the exact graph and runs the registered Open Grid modules themselves. Native and anti-aliased oscillators, spectral, neural and equation modules, filters, resonators, feedback networks, oversampled parts, subsystems and Script modules all behave as in the discovery. The module is declared `SG_STEREO`, so one instance per voice processes both channels together and stereo interactions (cross-channel feedback, mid/side, stereo modulation and spectral processing) are preserved. It runs only inside Open Grid (plug-in, standalone or an exported plug-in). With **C++** selected as the output format, patches from every experiment that have no code form get this module too.
- **Standalone C++ project (runs without Open Grid)**: a folder `<name> Standalone` with `OpenGridGraph.h/.cpp`, `CMakeLists.txt` and a README, written next to the publication when the output format is C++. It builds the graph with the Open Grid engine compiled from its own sources (set `OPEN_GRID_SOURCE`) and offers `prepare`, `noteOn`, `noteOff`, `setControl`, `process` (stereo) and `latencySamples`. Graphs that use modules from the plug-in layer (hosted plug-ins, file players, JUCE dsp modules, Resonator, C++ Code modules) are not exported this way, and the reason is documented.

Script export is restricted to supported, checked graphs. Native composition requires the Open Grid host; standalone source requires the engine source and supported modules. The editable checkpoint remains available even when a requested code format is unsupported.

#### Real-time safety

A native composition never builds anything on the audio thread. When the module is prepared or gets more voices, Open Grid builds and compiles one graph instance per voice on the message thread and publishes them without locks. During playback a voice only takes a prepared instance, resets it without allocating, plays it and gives it back. Replaced instance sets are freed later, outside the audio thread, once nothing uses them. Memory use is fixed by the number of voices. If a module plays before its instances exist, it stays silent instead of building them.

#### Execution backends

Registered modules have no GPU kernels, so real-time voices run on the CPU. Research uses Vulkan wherever the existing kernels apply:

- **Equation nodes** (discovered mathematical primitives, stateless or stateful) inside graph candidates: the whole proposal batch is pre-screened in one Vulkan pass before any CPU rendering.
- **Spectral analysis** of candidate renders.
- **Equation populations, recurrent parameter refinement and neural training**, as before.

Initial equation batches are checked against CPU references; subsequent trusted batches use sampled verification. Mismatches trigger CPU fallback. Final candidates undergo CPU evaluation. GPU acceleration applies only to supported research kernels, not arbitrary live modules. Reports state how many nodes and transforms actually ran on each backend.

### Shared graph research

Graph evolution now runs in every experiment:

- **Oscillator and Instrument** evolve playable voices.
- **DSP Algorithm, Effect, Free Exploration and Autonomous DSP from Scratch** evolve **effect graphs** that process the input. **Filter** evolves recursive equations and filter graphs using its own response and stability probes.

Effect graphs are measured with stimuli generated inside Open Grid, so no recordings are needed: an impulse, decaying noise bursts, an inharmonic multitone, a logarithmic sweep and a synthetic chord with tremolo, each followed by silence. Candidates must stay bounded, must not run away in the tail, must not be silent and must differ from the dry signal. They are then described by impulse-response length, brightness shift, new partials (nonlinearity), time variance and novelty against everything found before. Results are spread over behavior cells, so the research invents new effects instead of copying known ones.

Knowledge builds up across sessions and experiments (saved in `Graph Knowledge.txt` in the DSP Lab folder):

- **Proposals**: a learned ranking model scores graph embeddings, proposals are favored for structural novelty, and an adaptive policy learns which mutations pay off.
- **Reuse**: recurring connections are distilled into motifs, and accepted voice and effect graphs become subsystems any experiment can embed (an effect graph is inserted after a voice's output).
- **Equations**: equations from the archive join graphs as *Equation* modules. Phase-domain equations act as sources and signal-domain equations as processors.

The **Graph voice envelope** option (GPU Compute menu) chooses between the full ADHSR module (default) and the simple research envelope.

Spectral and FFT modules can now be oversampled when their FFT, Resolution or Window size can grow by the same factor, which keeps the window duration and bin spacing in hertz. Otherwise they stay at the host rate. Granular modules are never oversampled.

### Filter experiment

**Filter** in the experiment selector invents filters. Each generation does two things:

1. **New mathematics.** It creates a population of recursive signal equations from scratch: a one-pole core plus random sums, products, saturation, folding and sine terms, with memory through one-sample history registers. It also mutates earlier accepted filter equations. The whole population is evaluated in one batch, on Vulkan when GPU or Hybrid is selected (checked against the CPU) or on the CPU.
2. **New architectures.** It proposes graphs built from Open Grid modules, feedback, equations and earlier filters.

The best candidates are measured with signals generated inside Open Grid:

- the impulse response (1 s), giving the frequency and phase response at 48 points, group delay, latency, resonance and Q, and decay;
- a multitone at a quiet and a loud level (level dependence and new partials);
- every tested knob at both extremes and under 7 Hz modulation;
- silence (unintended DC);
- a sine drive at three frequencies (aliasing, as in the oscillator experiment).

Filters that grow, run away, stay silent, add DC, alias, have a flat magnitude and phase, or repeat an earlier filter are rejected. Bounded self-oscillation is allowed and marked in the documentation. Controls are named from what they do to the measured response (*Frequency*, *Resonance*, *Damping*, *Drive*, *Morph*), and a control is kept only when a 40 Hz modulation of it causes no discontinuities. Accepted filters get a panel with knobs, an XY pad, snapshots (presets spanning the strongest dimensions) and a Signal Analyzer in Doctor view. Its Test output feeds the filter and its Return reads the filter output, so choosing a Signal shows the live frequency and phase response.

### Inventions become modules

Every accepted oscillator, effect and filter is published with its patch, a native C++ module and, where supported, a standalone C++ project. Each also gets an English name and a description built from the actual architecture, equations, measurements and lineage. Response shapes are reported as classifications of the measurements, never as claims of novelty. The description is embedded in the generated module (`SG_HELP`, shown in the module browser and Help), in the discovery result and in the source code. Generated C++ modules declare their own panel: knobs, XY, snapshots, spectrum and scope. Every control has a modulation input, applied sample by sample through the graph host ABI v2, including held samples in oversampled regions. Knob movements remain block-rate; older host ABI versions lack this modulation path.

Discovered equations become **Equation** modules with four coefficient knobs (A to D). Each knob has its own audio-rate modulation input. Equations evolve inside graphs. Recurring sub-expressions of the archive are distilled into new operator primitives, oscillator research adds freshly invented phase equations every generation, and Registry Neural Net modules can vary size, seeds, rate and morph; independently evolved recurrent networks with individual weights and activations run as Equation modules (see Neural architecture evolution). The shared research vocabulary (`Graph Vocabulary.txt`) records which modules took part in accepted discoveries, so successful modules are proposed more often. It also records which structures were already explored, so they are not measured twice.

Oscillator voices additionally have to end short (30 ms), medium and long notes cleanly, and every exposed control has to stay continuous under 40 Hz modulation.

### Neural architecture evolution

DSP Lab evolves small recurrent neural networks as DSP building blocks:

- **Structure:** each network is a chain of neurons. Every neuron reads the input (or, for oscillators, phase features) and any earlier neurons, has its own activation (tanh-like, sine, fold, magnitude or linear), and can feed back its previous output (state).
- **Mutation:** topology grows, connections are added and removed, activations change and recurrence is switched on and off.
- **Training:** weights, biases and recurrent weights are trained by an evolution strategy. Each step scores 15 weight variants in one batch, on Vulkan when GPU or Hybrid is selected, and the final result is confirmed on the CPU.
- **Reuse:** trained networks run in Equation modules. They are added to the shared vocabulary of every experiment (phase networks for voices, signal networks for effects and filters), keep evolving inside graphs, and their architecture is described in the documentation.

### Sample-accurate control modulation

Every control of a generated C++ module has a modulation input (-1 to 1 = the knob's full range). It reaches the module knob inside the graph sample by sample, including knobs inside oversampled parts, where each sample is held. Knob movements themselves are applied per block. Discovered controls must stay continuous when modulated at 5, 40 and 440 Hz, at moderate and full depth.

### Range testing and preset validation

**Voices** are played across eight octaves (pitch-checked within 50 cents for plain oscillators), under audio-rate FM at three ratios and two depths, under audio-rate phase modulation where a source has a phase input, and with every control modulated. **Filters** are tested over a grid of their two strongest controls at three input levels, with their feedback paths at +-0.95, and with every control modulated. Bounded chaos and self-oscillation are accepted. The generated snapshots are played before publication, and only those that stay bounded, are not silent and carry no DC are stored.

### Learning and progress

Accepted and rejected candidates both train the ranking model, the mutation policy and the module statistics. For every kind of discovery, each generation records how many candidates were measured and how many were accepted. The status line compares the acceptance rate of the first and the latest generations, so improvement is measured per candidate rather than per hour.

### Typed discovery metadata

Discoveries store their kind (voice, effect, filter) in the archive. Archives from the previous version are migrated once when they are loaded.

| Port or control | Use |
| --- | --- |
| Pitch | MIDI pitch with the voice note as its default input |
| FM / PM | Add frequency in hertz or phase in turns at audio rate |
| Sync | Restart the phase on a rising edge. Recurrent feedback continues |
| Out | Voice output with note gating and velocity |
| PhaseOut | Phase in turns on harmonic discoveries |
| Harmonics / Morph | Tilt the harmonic amplitudes or interpolate between two measured coefficient sets when Morph is present |
| Brightness, Darken or Shape | Change selected coefficients in recurrent discoveries. Help identifies each coefficient and its range |
| Trim | Set the output level |

Harmonic discoveries fade partials close to Nyquist. Recurrent discoveries retain per-voice history and use a filtered oversampled path. The report distinguishes off-harmonic power from the estimated folding power of a recurrent graph. Density of the partial spectrum and response to modulation influence selection. A passing result still needs a listening decision.

## Source distribution and build status

This source-only distribution excludes the generated Output directory and machine-specific compile_commands.json. Use the existing Projucer project or Windows Zed workflow to regenerate local build files; install/configure the required JUCE and compiler dependencies as described in the build documentation. No prebuilt VST3 or executable is included. The MSVC revision renames Windows-conflicting Script and fault-guard identifiers without intentionally changing DSP behavior.

The complete manual is embedded in Help (F1) as searchable User Manual topics. Existing module-specific help and generated discovery descriptions remain available. Use A-/A+ or Ctrl+mouse-wheel to change reader text size.


## Chronoflow

Chronoflow is a global stereo FX sequencer. Double-click to open the editor. Eight initial lanes contain built-in effects; + Add lane creates additional lanes without a fixed lane limit. Click the lane name to choose a compatible native processor or edit its parameters. Click the steps and direction label to select 1–128 steps and Forward, Reverse, Ping-Pong or Random independently for each lane. Drag cells for intensity, Shift-drag for probability, right-click to clear. Scroll vertically with the wheel; Ctrl-wheel scales text. Each lane has its own playhead. New lane steps in the Inspector sets the default for added lanes. Host or Free clock, Rate, Swing and Mix remain global. Patterns, directions, processor IDs and parameters are saved with the patch. Older patterns are migrated. Compatible library processors have one audio input and output and no dedicated editor. Library effects run serially after built-in effects; latency compensation is not implemented.

## Browser selection and recovery
Ctrl-right-click toggles selection; Shift-right-click selects a range in module, preset and saved-item lists. Right-click opens contextual actions. Saved-item lists support Rename, Duplicate, Delete, Copy paths and Show in Explorer. Recovery strategy statistics persist between sessions. Neural weight recovery compares CPU objectives; typed Vulkan batches are CPU verified and an empty batch following a Vulkan dispatch error triggers one device rebuild and retry before CPU fallback.

### Browser batch operations
Preset lists support Ctrl+A, Ctrl+D (duplicate user files), Ctrl+C (copy user paths), and Escape (clear selection). Context-menu deletion and duplication use the selected user files. Module browser duplication also supports multiple selected user files. Factory files are protected. Recovery history records invalid architectures and rejected corrections by family.

Browser selection: Ctrl toggles items, Shift selects a visible range, Ctrl+Shift adds a range. Category headings are excluded. Dragging a selected item preserves the selection; a plain click without dragging selects only that item. Background dragging selects intersected rows where the list receives background mouse events.

### Compiler workspace and tooltips
The Debugger is adaptive. Compiler shows a status row (DSP Ready, Compiled with warnings, or Compilation failed) with warning and error counts, four metrics (compile time, live/total modules, sample rate, DSP threads), a seven-stage completion bar and cables, buffers, feedback and parallel width. All values come from the last compile; missing values show a dash, and a failed compile never shows old numbers as current (the last valid graph is named separately). Real warnings and errors appear automatically below the metrics. The Terminal button on the Debugger bar, available on every tab, expands the full original compiler log (severity colours, monospace, selectable, last 16 compiles); Copy Log copies the selection, or the whole log when nothing is selected. The Terminal starts collapsed and remembers your choice. Profiler shows per-module time in us per block (all voices) as bars against the block budget; System / CPU groups engine, phase-time and system values as compact cards.

The main debugger starts collapsed on a fresh installation; open Debugger or the bottom status menu for the full compiler report. The code editor has a collapsible Problems, Output and DSP Bench drawer. Problems retain source navigation. Options > Appearance > Enable Tooltips toggles hover help for the editor and is remembered.

# Code: Script and C++ to their full potential

Open Grid has one **Code editor** with two modes, switched with the **Script | C++** buttons at the top left. Both share the same layout, the Problems / Output / DSP Bench drawer, Module UI and Module Presets.

## Which one to use

| | Script | C++ |
|---|---|---|
| Starts working | instantly, while you play | after a background build (seconds; instant when cached) |
| Needs | nothing | a C++ compiler (Options > C++ compiler setup, free LLVM Clang) |
| Crash safety | a fault falls back to the safe VM, the sound continues | guarded, but native code can fault |
| Best for | ideas, modulation, shapers, filters, small synths, teaching | finished modules, heavy DSP, large state, full control |
| Sharing | plays in every Open Grid | needs the compiled module (export with BUILD) |

Rule of thumb: **sketch in Script, finish in C++** when you need speed, big buffers or C++ libraries.

## Script workflow

1. Add a **Code** module (or open any module's Script draft) and press **Script**.
2. The header declares the module: `in audio In`, `out audio Out`, `param Cutoff 20 20000 1200 "Hz"`, `choice Mode "A" "B"`, `var` state, `buf line[96000]`, `ui xy Cutoff Res`.
3. `@sample` code runs once per sample per channel; `@global` makes the module run once instead of per voice. `srate`, `ch`, `pi`, `clamp`, `mix`, `exp2`, `tan`, `read (buffer, position)` and `len (buffer)` are built in.
4. **Live** applies every edit while you play; otherwise press **Apply**. The status next to Module UI says *compiled, applied*, the error count, or runtime warnings.
5. With a compiler installed the Script is also compiled to native code in the background (*native code* in the status) and the optimizer reports what it removed - the sound is identical, only faster.

Tips: keep per-sample work small (move constants out with the optimizer's help), use `var` only for state that must survive between samples, and smooth knob values that change the sound abruptly.

## C++ workflow

1. Press **C++**: a Script is converted into a new **C++ Code** module placed below it (the Script stays untouched). Built-in modules open their real source in C++ mode.
2. The module is declared with `SG_NAME`, `SG_INPUT`, `SG_OUTPUT`, `SG_PARAM`, `SG_CHOICE`; per-voice state lives in `struct Voice`; the sample loop is `process (Voice&, const Context&, const Inputs&, Outputs&, const Params&, int n)`. `ctx` gives the sample rate, tempo, note, gate, velocity, channel and macros.
3. Every edit is built in the background and swapped in while you play; errors appear in Problems with their line.
4. **Build** (BUILD tab) exports the module into a plugin; **Save** writes the source; the **Script** button opens a built-in module as an editable Script draft.

Converted code is a starting point: ports, knobs and state keep their names, `@sample` becomes the loop body, and anything the converter could not translate is listed as **TODO** at the end.

## The DSP Bench (both modes)

Open **DSP Bench** in the drawer and press **Bench**: response, latency, THD / THD+N, transfer curve, SNR, IMD, aliasing, tuning across the keyboard, DC, noise, denormals, knob zipper noise, clicks and CPU, plus code checks (real-time safety and DSP quality), each with a fix. Click a code item to jump to its line; Ctrl + wheel sizes the report text; the report re-runs by itself after every apply. Use it to compare a Script and its C++ conversion: the numbers should match, the CPU cost should drop.

## Getting the most out of both

- Prototype the sound in Script with Live on; freeze the design; press C++ and optimise there.
- Keep both: the Script as the readable reference, the C++ module as the fast one.
- Use **Module UI** to give either a full panel, and **Module Presets** to store versions.
- Bench after every bigger change; fix red items first (instability, clicks, DC), then yellow (aliasing, zipper noise).

### Intelligent Mutator V2 (experimental)
Open Preset Browser > Intelligent Mutator. Generate builds layered factory graphs with mixers, effects and optional modulation and macro mappings. Mutate parameters preserves topology; Mutate topology inserts audio stages and modulation; Explore evolves a ranked pool of six candidates with fresh immigrants. Choose character, complexity, search budget (8/24/64), tuning protection, macros, strength and seed. Click Cancel search to discard pending results. Offline screening measures RMS, peak, DC, brightness proxy, stereo difference, tail and render cost; feedback graphs are rejected. The best accepted candidate loads only if the current patch is unchanged. Undo and Save as remain available. Screening is not a guarantee of aliasing, stability or real-time performance. Hybrid crossover, learned preferences and custom candidate audition are not implemented.

### Intelligent Mutator V3 — neural-guided patch search
Open Intelligent Mutator in Preset Browser or Neural Patch Mutator in DSP Lab. Both open the same search controller. Clicking either entry while searching requests cancellation. Choose Adaptive neural search or Heuristic only. The local 24–16–1 MLP learns from measured candidate scores and rejected graphs during each run. After eight observations it ranks up to six proposals per iteration, with every fourth iteration reserved for exploration. Quick mode primarily collects training examples; Standard and Deep allow guided selection. The final candidate must still pass offline DSP validation; the measured score, not the prediction, selects the winner. Training is session-local and resets on each Run. No GPU or external API is required. The result reports proposals, training samples and accepted candidates. Undo restores the previous patch. Neural training has been unit-tested on synthetic data; musical quality improvements and full JUCE integration have not been verified.

### Intelligent Mutator V4
Open Intelligent Mutator from Preset Browser or Neural Patch Mutator in DSP Lab. Both use the same controller. Choose Neural balanced, novelty, exploitation, fresh session, or heuristic only. Research budget evaluates up to 128 candidates. Four independently initialized MLPs rank proposals using mean predicted fitness, disagreement and descriptor novelty. Every fourth iteration explores without neural preselection. Explore retains up to 16 parents and blends selected unlocked parameters of matching modules. All accepted candidates must pass offline tests at 48 kHz/MIDI 60 and 44.1 kHz/MIDI 72. Neural replay (up to 2048 measured examples) is saved in the user application data SpectraGrid/MutatorV4/replay.txt; networks retrain on recall, rather than storing weights. Fresh session does not read or write this file. Concurrent sessions in the same process fall back to session-only learning if the file is busy. Prediction MSE is an exponentially weighted pre-update error, not independent validation or musical preference. No GPU backend or subjective preference model is added. Full application build and audio integration require verification.

### Intelligent Mutator V5 — Vulkan inference and preferences (experimental)
Both existing entry points open the same controller. Neural backend: CPU never initializes Vulkan; Vulkan GPU and Hybrid request batched FP32 MLP inference, while training, novelty, preference ranking and offline audio validation remain CPU operations. Auto requests Vulkan for batches of eight or more. Every GPU prediction is checked against CPU output (absolute tolerance 0.0002); errors or unavailable devices fall back to CPU. The result reports actual GPU candidate count and backend status. This conservative parity check is not a speedup guarantee. Explore can splice up to three compatible donor filter/effect stages into an audio edge; this is bounded chain crossover, not arbitrary graph crossover. V5 descriptors include typed edge statistics; this is not a trainable GNN. V5 stores replay and exact MLP weights separately under SpectraGrid/MutatorV5. Like/Dislike in Preset Browser records explicit ratings of the unchanged generated patch; after four ratings a separate CPU MLP adds a small preference bonus to proposal ranking, never bypassing audio validation. Fresh session and heuristic mode do not use or save ratings. Ratings are bounded by file size. V5 uses a new memory directory because descriptor semantics changed. Full JUCE integration and physical GPU execution require local verification.

### Intelligent Mutator V6 — vendor-neutral neural training (experimental)
Both Preset Browser and DSP Lab open the same controller. Extended budget tests up to 256 candidates, with up to 24 proposals and 32 elite parents. The Vulkan FP32 gradient kernel computes all 417 MLP parameter derivatives per sample, up to 256 rows per dispatch; CPU checks each gradient and applies the averaged update. CPU fallback remains available; training is attempted after 32 observations. No CUDA or vendor-specific extension is required. Full CPU parity checks are deliberately conservative and may cost more than CPU-only training. Two rounds of fixed directed typed message passing add topology information to the MLP input; this is not a trainable GNN. Donor chains may contain up to six compatible filter/FX stages. Preference ranking requires both positive and negative ratings and also influences final selection among DSP-validated candidates. V6 uses a separate memory directory because descriptor semantics changed. GPU training rows are reported separately from inference rows. Physical GPU execution, full JUCE build and musical quality are not verified.

### Preset Mutator — Generator / Effect
Choose Preset type before Category. Generator creates MIDI-driven instruments; Effect creates an AudioFX patch with host audio input and one voice. Effect categories choose a first processing stage from a factory family; subsequent stages may vary. Mutations reject mismatched patch modes. Neural replay, weights and ratings are stored separately for generators and effects. Existing learning directories remain compatible; new installations use unversioned directory names. Offline effect validation uses stereo tones, impulses, deterministic noise, sweep, multitone and silence without MIDI; generator validation uses MIDI without external audio. Existing Vulkan inference and gradient backend remains shared. Category selection is not a guarantee of measured effect quality. Full JUCE build and hardware tests remain necessary.

### Mutator V8 / Debugger
Generated instrument FX stages are placed after pan and explicitly marked global. Candidates reporting compiler domain fallback or delayed post-to-voice edges are rejected. Ranking includes measured render cost. Existing patches are not automatically rewired. Compiler diagnostics, profiler rows and system statistics use read-only selectable text with Ctrl-wheel zoom and Ctrl+0 reset; active selections freeze live text updates. The compiler summary cards and system controls remain separate.


### Mutator V8.1 – streamlined results and debugger
Successful loads show SUCCESS and the actual CPU or CPU + GPU execution path. CPU always performs DSP validation; GPU is reported only when accepted inference or training rows exist. Detailed metrics remain in the Debugger terminal. Compiler, Profiler and System / CPU diagnostic text supports selection, copying and local Ctrl+wheel zoom; Ctrl+0 resets zoom. Each diagnostic text zoom is persisted in UI settings. V8 domain warning rejection and global FX placement remain unchanged.


### Preset Mutator — current interface
The responsive, scrollable two-section dialog uses Generator, Variations, Evolution and Mutate modes. Preset Mutator appears before Random in the Preset Browser toolbar. The browser has a single-line selection and preset-count footer; hover it for the user preset path and usage hints. The Save as button tooltip shows the save directory. Search budget (256 validation rounds), seed, mutation strength and macros are automatic. The existing two-rate validation remains active. Successful generation displays SUCCESS, the actual CPU or CPU + GPU execution path, Undo and Save Preset. Persistent neural modes request feedback after 60 seconds if the generated patch remains unchanged. Starting another generation archives the current generated patch in Mutated Presets without overwriting existing files. The Profiler shows measured budget bars alongside selectable diagnostics.

### Brass, Acoustic and ARP / SEQ research families
In DSP Lab, choose Brass, ARP / SEQ or Acoustic beside Preset Mutator, then open the shared search. These are native instrument/pattern graph research families; the separate autonomous equation discovery worker is unchanged. The same families and Algorithm selector are available directly in Preset Browser > Preset Mutator > Generator. Automatic explores the family's models. Variations and Mutate require an existing compatible patch; they never replace an incompatible instrument silently. Evolution can generate and evolve family candidates. The original effect categories keep their stored IDs and learning data.

Brass Model is a polyphonic, FP64 analytic periodic-flow / bore-radiation approximation, with Trumpet, Trombone, French Horn, Tuba, Brass Ensemble, Synth Brass and Hybrid Brass profiles. Ensemble generation activates three detuned unison layers; Hybrid uses a second bore resonance. This is not a full nonlinear lip-reed/waveguide simulation or a measured emulation of a specific instrument. Acoustic Model is a damped modal bank with stiffness, position-dependent excitation, frequency-dependent loss and body radiation. It has Piano, Acoustic Guitar, Harp, Bowed Strings, Mallets, Woodwind, Acoustic Percussion, Classical Guitar and Plucked Strings profiles. Sustained excitation is used for bow/wind profiles, rather than a full friction or reed solver. Both new modules have native pitch, gate, velocity and audio-rate timbre/level modulation ports; upper partials fade out before Nyquist by default. Rapidly modulated parameters can still generate sidebands; absolute alias-free output is not claimed.

ARP / SEQ constructs native editable Sequencer patterns with Euclidean, Markov Melody, Harmonic Arp, Generative Melody, Polyrhythmic, Motif Evolution, Bassline, Chord Progression, Rhythmic Mutation and Genre Adaptive algorithms. Genre Adaptive explores trance-, house- and DnB-inspired rhythm masks. Harmonic Arp follows held-key degrees; other patterns use Hold Keys and transpose relative to the played note. Playback is MIDI-gated and routes to grid voices. Automatic variants retain the existing pitch sequence when Preserve tuning is selected. Explicitly choosing a new musical algorithm can change its notes. Patterns serialize through the existing Sequencer format. The existing editor and generation menus are unchanged.

Each new family has its own persistent learning directory, ranker descriptors and the existing CPU/Vulkan backend selection. Candidates still need the two-rate offline render checks. Tests/InstrumentAlgorithmTests.cpp covers the production instrument kernels, patterns and graph renderer. Run-InstrumentAlgorithmCoreTests.sh is a core-only GCC test harness (not a Windows/JUCE product build); it links the relevant real modules and stubs only unrelated registrations / Script discovery. It exercises every profile/algorithm at all three complexity settings, both validation rates, seed reproducibility, pattern serialization, key-gated playback and cancellation. Hardware Vulkan and full Windows UI/plugin builds require separate testing.

### UI Lab navigation
The main toolbar places Preset Browser directly after DSP Lab. UI Lab opens the existing panel designer without creating a starter layout, with dedicated controls for autonomous design, evolving the current interface, continuous discovery, stopping research and opening the discovery library. The original Panel > Auto menu remains available. The lab is not included in exported products' main navigation.

## Beyond Physics (V13)
See [Beyond Physics](Beyond_Physics_V13.md) for the modal oscillator controls, excitation and limitations.

See [Musical Generator V19](Musical_Generator_V19.md) for the sequencer generators and Flam tool.

See [Generative V20](Generative_V20.md) for new modules and limitations.

### Sampler — Transcribe to MIDI
Open the sampler and choose Transcribe to MIDI in the tools row. Analysis uses the complete loaded source before warp, independent of loop selection. Adjust sensitivity, pitch range, maximum simultaneous pitches, minimum note duration and export BPM. Detect runs in the background and opens a MIDI save dialog when notes are found. Input is limited to 20 minutes. Options > Analysis still supports external audio files.

Tests/PolyTranscribeTest.cpp uses 42 synthetic harmonic examples at 44.1 and 48 kHz, with three tuning offsets. The original detector matched 95 of 126 reference notes with 11 additional events. The revised detector matched 114 with no additional events on this set. These are development fixtures, not a benchmark of full mixes. Closely spaced bass notes and overlapping harmonics can remain ambiguous. Additional checks cover silence, A4 and MIDI serialization at 44.1, 96 and 192 kHz.
