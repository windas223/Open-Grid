<p align="center">
  <img src="Resources/Icon/open_grid_icon_256.png" width="88" alt="Open Grid">
</p>

<h1 align="center">Open Grid</h1>

<p align="center">
  Build synths, effects and MIDI tools with <strong>361 built-in modules</strong>.<br>
  Play standalone or load Open Grid as a VST3 in your DAW.
</p>

<h2 align="center"><a href="https://github.com/windas223/Open-Grid/releases/download/Vst3/OpenGrid-Setup-0.1.2.exe">↓ Download Open Grid for Windows x64</a></h2>
<p align="center">
  <strong>Pre-alpha</strong> &nbsp;·&nbsp; Windows 10 / 11 &nbsp;·&nbsp; Standalone + VST3 &nbsp;·&nbsp; Free and open source
</p>

<p align="center">
  <a href="#make-your-first-sound">Installation</a> &nbsp;·&nbsp;
  <a href="Docs/Open_Grid_User_Manual_EN.md">User manual</a> &nbsp;·&nbsp;
  <a href="Docs/Open_Grid_Module_Catalog_EN.md">Archived module catalog</a> &nbsp;·&nbsp;
  <a href="https://github.com/windas223/Open-Grid/issues">Report a bug</a>
</p>

![Open Grid with the module browser, patch cables and Inspector](Docs/Images/open_grid_main.png)

## Make your first sound

1. On the [Releases page]([https://github.com/windas223/Open-Grid/releases](https://github.com/windas223/Open-Grid/releases/download/Vst3/OpenGrid-Setup-0.1.2.exe)), open **Assets** for the newest build and download the **OpenGrid-Setup** file ending in `.exe`. Run it and choose **Standalone**, **VST3** or both.
2. Open **Open Grid** from the Start menu or rescan VST3 plugins in your DAW.
3. Open **Preset Browser**, load a patch and play a few notes. Select a module to explore its controls in the Inspector.

> [!IMPORTANT]
> This is a pre-alpha. Keep backups of your patches. File formats may change, and testing across DAWs and audio interfaces is still limited.

## Explore Open Grid

Combine wavetable, FM and physical modelling. Stretch a loop, edit its partials or morph between sounds. Sequence notes in the piano roll or play with MPE.

| Find a sound | Revisit a patch |
| --- | --- |
| ![Factory patches in the Preset Browser](Docs/Images/open_grid_presets.png) | ![Edit history for restoring an earlier patch](Docs/Images/open_grid_history.png) |
| **Preset Browser** · Find a starting sound and generate variations. | **History** · Double-click an edit to restore an earlier patch. |
| ![DSP Lab research workspace](Docs/Images/open_grid_dsplab.png) | ![Build Studio with the exported instrument panel](Docs/Images/open_grid_build.png) |
| **DSP Lab** · Test oscillator and filter designs on the CPU or an optional Vulkan GPU. | **Build Studio** · Design a panel and export your patch as a plugin or standalone app. |

Press **F1** for searchable help, or open the [user manual](Docs/Open_Grid_User_Manual_EN.md).

<details>
<summary><strong>Synthesis, sampling and modulation</strong></summary>

- **Oscillators** include band-limited virtual analog, phase distortion, physical models and Matrix 10 with ten FM operators.
- **Spectral tools** support up to 2,048 additive partials, spectral morphing and FFT processing.
- **Sampling** includes tempo and key detection, time stretching, resynthesis and polyphonic transcription.
- **Processing** includes ladder, SVF, diode and comb filters, circuit distortion, dynamic EQ and linear-phase EQ.
- **Performance** includes Voice Stack unison, an arpeggiator, chord and strum tools, MIDI Learn and 1,024 automatable macros.
- **Routing** supports audio, pitch, gate, modulation and phase connections. Host VST3 and CLAP plugins inside a patch.

[Browse the archived catalog of 228 registrations (November 2026)](Docs/Open_Grid_Module_Catalog_EN.md)

</details>

<details>
<summary><strong>Installation paths and system requirements</strong></summary>

Open Grid runs on **Windows 10 or 11 x64**. The installer includes both components. No separate MSVC runtime or compiler is required to play patches.

| Component | Default location |
| --- | --- |
| Standalone | `C:\Program Files\Open Grid\Open Grid.exe` |
| VST3 | `C:\Program Files\Common Files\VST3\Open Grid.vst3` |

Vulkan acceleration is optional. Compiling custom C++ modules and exporting products requires a compiler toolchain.

</details>

<details>
<summary><strong>Build from source and develop modules</strong></summary>

Open Grid supports Script and native C++ modules. Use the CPU profiler and debugger to inspect a patch. Build Studio can export a VST3 or standalone product, with optional CLAP and LV2 targets.

Use Visual Studio 2026 with the C++ desktop workload, and [JUCE](https://juce.com) 9. The project finds JUCE
through the `JUCE_DIR` environment variable, the Projucer global path, or the usual install folders (see
`Builds/VisualStudio2026/Directory.Build.props`).

1. Open `Builds/VisualStudio2026/Spectra_grid.sln`.
2. Choose an x64 configuration.
   - **Debug**: for development.
   - **Release**: the optimised Standalone and VST3, copied to `Output/Release/`.
   - **Release EXE**: Release plus the Windows installer in `Output/Installer/`. It needs
     [Inno Setup 6](https://jrsoftware.org/isinfo.php).
3. Build the solution.

Engine tests (no JUCE needed) are in `Tools/` (`Tools/run_tests.bat`). They run in CI through
`.github/workflows/engine-tests.yml`.

The project is also set up for the Zed editor with CMake and Ninja. See the [Zed setup guide](Docs/Zed_Windows_Setup.md).

[Module development manual](Docs/Module_Development_Manual.md) · [Patch format](OPEN_PRESET_FORMAT.md)

</details>

## License and credits

Open Grid is licensed under the [GNU AGPLv3](LICENSE) and built with [JUCE](https://juce.com) under its AGPLv3 licence.
See [third-party notices](THIRD_PARTY_NOTICES.md) for other components. VST is a trademark of Steinberg Media Technologies GmbH.

Open Grid was developed with the help of Claude by Anthropic.
