<p align="center">
  <img src="Resources/Icon/open_grid_icon_256.png" width="128" alt="Open Grid icon">
</p>

<h1 align="center">Open Grid</h1>

<p align="center">
  <b>A node-based modular environment for building instruments, effects and note processors.</b><br>
  Standalone app and VST3 plugin for Windows. Free and open source (AGPLv3).
</p>

<p align="center">
  <a href="https://github.com/windas223/Open-Grid/releases/latest">Download</a> ·
  <a href="Docs/Open_Grid_User_Manual_EN.md">User manual</a> ·
  <a href="Docs/Open_Grid_Module_Catalog_EN.md">Module catalog</a> ·
  <a href="Docs/Module_Development_Manual.md">Write your own module</a>
</p>

![Open Grid GRID workspace: module browser, patch graph, inspector and DSP compiler panel](Docs/Images/open_grid_main.png)

## What it is

Open Grid is a patching workspace for sound design and DSP. A patch is a graph of modules joined by typed cables
(audio, pitch, gate, modulation, phase). You can play it right away in the standalone app or in any VST3 host. You
can also design a performance panel for it and export it as a standalone instrument or effect.

Every module is original DSP written for this project, from single-sample building blocks (z⁻¹, delay lines,
integrators, math) up to complete synthesis engines.

## Highlights

- **368 modules in 20 categories:** oscillators, spectral and additive, FFT, filters, shapers, FX, envelopes, LFOs,
  sequencing, MIDI, math, logic and utilities.
- **Oscillators:** virtual analog with band-limited (BLEP) and anti-aliased (ADAA) waveforms, phase distortion, FM,
  complex and physical models, wavetables, and **Matrix 10**, a 10-operator FM matrix with a full-screen editor.
- **Spectral engine:** additive synthesis with up to 2048 partials, partial fields, spectral morphing and filtering,
  and FFT bin processing with a shared STFT.
- **Sampler with time-stretch and resynthesis:** a gapless, partials-based stretch engine. It also includes tempo
  and key detection, resynthesis into an editable model, and polyphonic transcription.
- **Analog-modelled filters and shapers:** shared circuit models (ladder, SVF, diode, comb, formant), circuit
  distortion, linear-phase and dynamic EQ.
- **Granular, modal, resonator and physical modelling** modules.
- **Performance:** polyphony with Voice Stack unison, MPE, a piano-roll step sequencer and arpeggiator, chord, strum
  and humanize tools, 1024 host-automatable macros and MIDI Learn.
- **PANEL designer:** build a playable front panel for a patch.
- **BUILD / export:** turn a patch into its own standalone app or plugin.
- **Code it yourself:** script nodes and C++ DSP nodes, compiled with an optional free toolchain that the app can
  download for you.
- **DSP Lab:** oscillator and filter discovery, patch mutation and evolution, and small local neural models.
- **Plugin hosting:** load VST3 and CLAP plugins inside a patch.
- **Stability and diagnostics:** NaN and fault guards, DC blocking, a live CPU profiler and a debugger panel.

## Workspaces

Open Grid has four main workspaces, plus a global preset browser and an edit history.

| | |
|---|---|
| **GRID**: the patch graph. Browse 368 modules by category, connect typed ports and tune each module in the Inspector. The DSP compiler panel shows compile time, live modules, buffers and feedback paths in real time.<br><br>![GRID](Docs/Images/open_grid_main.png) | **DSP LAB**: autonomous DSP research on CPU, GPU or both. Benchmark a graph, browse discoveries, mutate patches with a neural mutator and load results back into the grid.<br><br>![DSP LAB](Docs/Images/open_grid_dsplab.png) |
| **BUILD**: Build Studio. Exports the current patch with its panel as its own VST3 or Standalone product (CLAP and LV2 are optional targets), shows a build monitor and manages the compiler toolchain. Building needs a C++ toolchain, which the app can download.<br><br>![BUILD](Docs/Images/open_grid_build.png) | **Preset Browser**: a global library of 28 factory patches plus your own, with categories, favourites, search, random pick and the Intelligent Mutator for new variations.<br><br>![Preset Browser](Docs/Images/open_grid_presets.png) |
| **History**: the edit history of the current patch, with timestamps. Double-click a step to restore the patch to that state.<br><br>![History](Docs/Images/open_grid_history.png) | **PANEL**: the front-panel designer. Drag components and module parameters onto a canvas with snapping, guides and layers, then switch to PLAY to perform with it. The panel is what BUILD embeds in an exported product (see the BUILD screenshot). |
## Project status

Open Grid is an early public release made by one developer. Please read this before you rely on it:

- **Windows only.** The code base has macOS and Linux paths, but only the Windows 64-bit build is built and used.
- **Tested on one machine.** The Standalone and VST3 are developed and tested on the author's Windows 11 PC. Other hosts, audio
  interfaces and GPUs have seen little or no testing.
- **Not every module is equally mature.** Core modules (oscillators, filters, envelopes, sampler) get the most use.
  Experimental parts such as the DSP Lab and the neural tools can change or misbehave.
- **Patch format may still change** between versions.
- **Documentation trails the code.** The user manual describes the source and may lag behind the latest features.

Bug reports with steps to reproduce are very welcome in [Issues](https://github.com/windas223/Open-Grid/issues).

## Download and install

Get the latest `OpenGrid-Setup-<version>.exe` from **[Releases](https://github.com/windas223/Open-Grid/releases)**.

| Component | Installed to |
|---|---|
| Standalone app | `C:\Program Files\Open Grid\Open Grid.exe` |
| VST3 plugin | `C:\Program Files\Common Files\VST3\Open Grid.vst3` |

Requirements: Windows 10 or 11 (64-bit). No extra runtime is needed, because the binaries link the MSVC runtime
statically. A GPU with Vulkan is optional and accelerates some DSP Lab features.

## Build from source

Requirements: Visual Studio 2026 with the C++ desktop workload, and [JUCE](https://juce.com) 9. The project finds JUCE
through the `JUCE_DIR` environment variable, the Projucer global path, or the usual install folders (see
`Builds/VisualStudio2026/Directory.Build.props`).

1. Open `Builds/VisualStudio2026/Spectra_grid.sln`.
2. Pick a configuration:
   - **Debug**: for development.
   - **Release**: the optimised Standalone and VST3, copied to `Output/Release/`.
   - **Release EXE**: Release plus the Windows installer in `Output/Installer/`. It needs
     [Inno Setup 6](https://jrsoftware.org/isinfo.php).
3. Build the solution.

Engine tests (no JUCE needed) are in `Tools/` (`Tools/run_tests.bat`). They run in CI through
`.github/workflows/engine-tests.yml`.

The project is also set up for the Zed editor with CMake and Ninja; see `Docs/Zed_Windows_Setup.md`.

## Documentation

- [User manual](Docs/Open_Grid_User_Manual_EN.md)
- [Built-in module catalog](Docs/Open_Grid_Module_Catalog_EN.md)
- [Module development manual](Docs/Module_Development_Manual.md)
- [Patch file format](OPEN_PRESET_FORMAT.md)
- In the app: press **F1** for searchable help. The Inspector shows a description of every module.
  download open grid pre alpha installer https://github.com/windas223/Open-Grid/releases/download/DSP/OpenGrid-Setup-0.1.0.exe
## License

Open Grid is free software, licensed under the **GNU Affero General Public License v3**
<!-- TODO: state "or (at your option) any later version" or "version 3 only" once decided -->
(see [LICENSE](LICENSE)). It is built with [JUCE](https://juce.com), used under its AGPLv3 licence.

Third-party components and their licences are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
VST is a trademark of Steinberg Media Technologies GmbH.

## Acknowledgements

Open Grid was developed with the help of Claude by Anthropic.
