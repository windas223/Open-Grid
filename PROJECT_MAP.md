# PROJECT_MAP — Spectra Grid / Open Grid
Advanced node-based app + VST3 plugin (JUCE, C++) for building new instruments and DSP, from scratch or from modules.
Map for saving tokens: open the file you need, don't scan the whole repo. Updated 2026-12-13.

## Root
- `Source/` code: `Core/` (DSP, engine, modules), `Plugin/` (processor/editor/host), `UI/` (editors, panels), `ThirdParty/Vulkan`
- `Tools/` engine tests (CMake, no JUCE), reports `*_report_*.txt`
- `Docs/` manual, module catalog, V29_x status notes
- `Presets/` `.sgpatch` | `OPEN_PRESET_FORMAT.md` = patch format
- `Builds/` VS projects + Zed/Ninja | `Output/` exe/VST3
- `Resources/Icon/` app icon (SVG sources, `open_grid.ico`; wired via `Builds/VisualStudio2026/icon.ico` + `resources.rc`) | installer plan: `Docs/Installer_Plan_Windows.md`
- `Backup_{BPM,Engines,Filters,Shapers}_2026-12-12/` snapshots (not part of the build)
- Root notes: `README_v38..v47.md`, `BATCH_*.md`, `V27_4/V29_2..V29_6_STATUS.md`, `PRO_EQ_V27_5.md`
- `Spectra_grid.jucer` (Projucer), `compile_commands.json` + `.clangd` (Zed), `.github/workflows/engine-tests.yml` (CI)

## Engine / core (Source/Core)
- `SGEngine.h/.cpp` graph engine + module registry; **also #includes** `SGModulesV27/V33/V44/Matrix10/Graph.cpp` (no .jucer re-save needed)
- `SGNode.h` Node base, NodeSpec, ports | `SGCore.h` basics | `SGNodesExt.h`, `SGNodesV5.h`, `SGModulesV16.h`, `SGModulesV44.h` node classes
- `SGGraphRuntime.h`, `SGGraphUniversal.h` runtime/graph | `SGModMatrix.h` mod matrix | `SGFaultGuard.*` NaN/fault protection
- Registration: `void registerXxxModules(Registry&)` at the end of each `SGModules*.cpp`; pattern `mk(id,name,Category,desc)` + `reg<NodeT>(r,s)`
- Shared DSP: `SGBandLimited.h` (BLEP), `SGLutADAA.h`, `SGPolyADAA*.h` (ADAA), `SGDcBlock.h`, `SGCurve.h`, `SGOscTools.h`, `SGSpectral.h` (STFT), `SGTransient.h`, `SGCompressorCurve.h`, `SGTuning.*`, `SGParamText.h`

## Modules by category (file -> content)
- **Oscillators**: `SGModulesOsc.cpp` (VA, PD, FM, physical), `SGOscillatorModules.h` (large osc pack), `SGModulesV4.cpp` (Complex Osc), `SGModulesV24.cpp` (Phase Shaper etc.), `SGModulesV27.cpp` (ADAA Warp Osc), `SGSingleCycle.h`, `SGOscillatorDiscovery.h`/`SGOscillatorDocs.h`, `SGUnison.cpp`
- **Spectral/additive/wavetable**: `SGModulesSpectral.cpp` (2048 partials, additive, wavetable), `SGSpectralNodes.h`, `SGPartialField.h`, `SGPartialDetune.h`, `SGSpectralSync.h`, `SGSpectralComp.h`
- **FFT**: `SGModulesFFT.cpp` (shared STFT), `SGModulesV18.cpp` (FFT Bins In/Out, Frame Delay)
- **Filters**: `SGModulesFilter.cpp` (SVF, ladder, comb, formant, EQ; V29.35 on circuit models), `SGAnalogFilters.h` (shared circuit models), `SGUltimateFilters.h`, `SGFilterLab.h`, `SGModulesV18.cpp` (Analog Filter, Tilt/Dynamic EQ), `SGModulesV19.cpp` (Linear Phase EQ, Allpass Delay), `SGProEQ.h`, `SGProEQSeparator.h`
- **Shapers/FX**: `SGModulesFX.cpp` (shapers + studio FX), `SGAnalogShapers.h` (shared shaper models), `SGModulesV22.cpp` (Shape Filter), `SGFXPro.h`, `SGSuppressor.h`, `SGResonator.*`
- **Sampler + BPM**: `SGModulesExt.cpp` (`SamplerNode`, Modal, Spectral Filter, Resynth, FM3; tempo/BPM ~l.415, 692, 2214); detection: `SGBeatNet.h` + `SGBeatNetWeights.inc`, `SGTempoRank.h` + `...Weights.inc` (public, generated data; a local git-ignored `...Weights.private.inc` wins if present), `SGKeyDetect.h`, `SGGroove.h`
- **Stretch (gapless, partials-based)**: `SGStretch.h/.cpp` (~169 KB)
- **Resynthesis**: `SGResynthX.h/.cpp`, `SGModel.h` (OG Model, noise layer V29.33), `SGPolyTranscribe.h`, `SGPitchImport.h`, `SGPluckMatch.h`, `SGHoldModel.h`
- **Pitch shift / note tools**: `SGModulesV23.cpp` (Pitch Shifter, phase vocoder), `SGModulesV33.cpp` (Arp, Chord, Strum, Humanize, pitch tracking)
- **Matrix 10**: DSP `SGMatrix10.h`; registration `SGModulesMatrix10.cpp`; UI `UI/Matrix10Editor.h/.inc`
- **Granular**: `SGModulesGranular.cpp`, `SGGranular.h`
- **Modulation**: `SGModulesMod.cpp` (phase, LFO, env), `SGChronoflow.h`
- **Seq/MIDI**: `SGModulesSeq.cpp`, `SGSequencer.h`, `SGModulesV17.cpp` (MIDI CC, Table Rec/Read), `SGModulesV5.cpp` (Code node, Trance Gate, MPE), `SGModulesV8.cpp` (Macro, Voice Stack, MIDI Out)
- **I/O, math, low-level**: `SGModulesBasic.cpp` (I/O, notes, math, mixing), `SGModulesCore6.cpp` (z^-1, Delay Line, Integrator ...)
- **Others**: `SGModulesV16.cpp`, `SGModulesV44.cpp` (Neural Net, XYZH), `SGNeuralVoice.h`, `SGMorphEngine*`, `SGBeyondPhysics.h`, `SGTrueBlackBox.h`

## DSP Lab / discovery / scripting
- `SGDsp*.h` (Discovery, Evolution, Genome, Inverse, Research, Lab...), `SGGraphInvention.h`, `SGModulesGraph.cpp`, `SGMutator*.h`, `SGPatchMutator.h`, `SGLocalML.h`, `SGMlp.h`, `SGLabNeural.h`
- Vulkan GPU: `SGVulkan*.h` | Script: `SGScript.*`, `SGCppNode.*`, `SGCppAbi.h`, `SGCodeAssist.*`
- Analysis/bench: `SGAnalyzer.h`, `SGBench.h`

## Plugin (Source/Plugin)
- `PluginProcessor.*`, `PluginEditor.*`, `StandaloneApp.cpp`, `PatchIO.*` (patch save/load)
- `HostedPlugin.*`, `ClapHost.*`/`ClapAbi.h` (hosting VST3/CLAP), `JuceDspModules.*`, `FileModules.*`

## UI (Source/UI)
- Canvas: `GridCanvas.cpp` (~254 KB), `Inspector.*`, `ParamPanel.*`, `QuickAdd.h`, `ModuleBrowser.h`, `ModuleIcons.h`, `Theme.h`
- Module editors: `ModuleEditors.cpp` (~263 KB), `ModuleGraphs.*`, `ModernEditor.*`/`ModernFaces.cpp`, `OscEditor.*`, `OscPreview.*`, `WavetableEditor.*`, `PartialEditor.*`, `MsegEditor.*`, `SequencerEditor.*`, `ResonatorEditor.*`, `ResynthEditor.*`, `ResynthXEditor.*`, `Matrix10Editor.*`, `ProEqLimiterEditor.inc`, `TransientEditor.inc`, `SpectralLutEditor.h`, `ChronoflowEditor.h`
- Other: `PanelDesigner.*` (~326 KB), `DspLab.h` (~268 KB), `CodeEditorPanel.*`, `BuildPanel.*`/`BuildSystem.*`/`FreeToolchain.*`/`Exporter.*`, `PresetBrowser.*`, `HelpPanel.h`, `UserManualTopics.inc`, `KeybedSide.*`, `DebugPanel.*`

## Build
- Projucer: `Spectra_grid.jucer` -> `Builds/VisualStudio2026/` (Spectra_grid.sln; SharedCode / StandalonePlugin / VST3 .vcxproj; x64/Release)
- Test variants: `Builds/FiltersTest/`, `Builds/ShapersTest/`, `Builds/Matrix10Test/` (separate .sln)
- Zed + Ninja: `CMakePresets.json` (zed-debug / zed-release -> `Builds/Zed/{Debug,Release}`), root `CMakeLists.txt` = targets Standalone/VST3/AllFormats -> `Tools/ZedWorkspace.ps1` (MSBuild). Setup: `Docs/Zed_Windows_Setup.md`
- Output: `Output/Release/Spectra_grid.exe` + `Spectra_grid.vst3`; tests in `Output/{Filters,Shapers,Matrix10}-test/`, `Output/DSP-Discovery/`, `Output/vocoder-check/`
- Engine tests: `Tools/CMakeLists.txt`, `Tools/run_tests.bat|.sh`, `Tools/sg_test_*.cpp` (sampler: `sg_test_sampler_*`, stretch: `sg_test_stretch.cpp`, `sg_eval_stretch.cpp`, resynth: `sg_test_resynthx.cpp`, OG Model: `sg_test_ogmodel.cpp`, filters: `sg_test_ultimate_filters.cpp`, aliasing: `sg_test_antialias.cpp`); subfolders `beatnet/`, `localml/`, `neural/`, `tests/`. Don't add new tools/benchmarks to Tools/.

## Docs / status
- `Docs/Open_Grid_User_Manual_EN.md` (166 KB, read in parts), `Docs/Open_Grid_Module_Catalog_EN.md` (60 KB), `Docs/Module_Development_Manual.md` (how to write a module)
- Status: `Docs/V29_7..V29_25_STATUS.md`; **`Docs/V29_26_STATUS.md` = rolling log V29.26+ (newest)**; older ones in root (V27_4, V29_2..6) + `README_v38..v47.md`
- Topics: `Docs/Filter_Expansion_V25_*.md`, `Ultimate_Filters_V25.md`, `PolyADAA.md`, `DSP_Lab_*.md`, `UI_Lab_V*.md`, `MIDI_MPE_V22.md`, `Generative_V2x.md`, `THIRD_PARTY_NOTICES.md`
