# Open Grid 0.14 R22 — Module Integrity & Layout Audit

Baseline: Open_Grid_0.14_R21_Mutator_Fix(1).zip (preserved unchanged). R22 is a new source archive, not a compiled Windows build.

## Actual changes

- Shared Grid layout: visible input count derives from actual visibility, pinned envelope inputs remain visible, growing ports no longer decrement twice, compact face index/type bindings are validated, universal title icons reserve their space, and port labels have distinct left/right columns and scale-aware height. Choice labels remain choices rather than being misrendered as knobs.
- Shared ParamPanel: per-group cell sizing, compact choice rows, scrollable content, correct parameter notification and patch version updates, stale asynchronous menu identity guard, same-type node rebind following undo/replacement. A long selector in one group no longer stretches every knob group.
- Fullscreen module overlay: responsive wrapping toolbar, actual content-height panels rather than fixed empty portions; display, draw area and hit testing use the same body boundary. Sampler, granular, ADSHR/AD, filter, dynamics and generic module panels use the new geometry. Spectral Filter and Curve editors expose their registered controls below the editor; Step Sequencer exposes Gate Len and Glide without duplicating graph-edited steps.
- Delay has its real response/monitor in the previously blank view; Scope, Scope 4, Spectrum, XY and readout use the existing native module display rather than an inappropriate empty output history. Read-only scopes can open fullscreen.
- Modern and MSEG editors avoid artificially tall sparse parameter sections.
- Sequencer/Piano Roll: compact wrapping toolbars, Settings panel exposes existing playback, humanization, swing, pitch/chord and generation parameters; preset/import/undo changes refresh the visible notes through pattern revision tracking.
- DSP correctness: Scale Quantize and Sequencer shared previously reversed bit indexing and mislabeled Mixolydian/Lydian masks. Both now use one tonic-first scale definition shared with Piano Roll, preserving existing choice indices. Sequencer quantization stays within MIDI note bounds; Scale Quantize preserves its broader pitch domain.
- Native Module Structure Test expanded: checks shared knob/selector callbacks using actual JUCE synchronous notifications in the isolated QA helper, restores values afterward, checks scrollable panel content and checks pinned inputs. It reports skipped custom action fixtures explicitly. A binding test verifies a UI write, not whether a DSP algorithm responds under every possible mode.

## Tests executed in Linux

- Portable core registry: 496 IDs (includes hidden/alias variants), schema and parameter-range checks for each. 468 processed 4096 samples at 48 kHz and 64 samples/block. No non-finite output or process failures. 47 previously silent modules became active with a second typed input fixture. 54 still silent require mode, file, signal or dedicated semantic fixtures; do not treat as passed functional features. 28 context-dependent modules were excluded from direct render (MIDI, FFT, code/graph/host context).
- Scale Quantize: 15,360 real DSP input cases across all ten scales and twelve roots. Sequencer: 1,080 external-clock patterns, including low/high note bounds. Passed. Step Sequencer: real clock/gate length/glide/Run tests passed.
- Product geometry, module control policy, responsive toolbar arithmetic at 900..1920 px, 100/150/200% text: passed.
- Existing InstrumentAlgorithmTests: 78 graph configurations at two sample rates passed on baseline core before scale fix. See included log; targeted final-scale tests separately passed.
- Detailed registry results: Tests/ModuleRegistrySmokeResults.csv. Reproduce portable tests with Tests/Run-ModuleRegistrySmoke.sh (GCC, Bash, GNU timeout); JUCE-only Resonator registration stub is test-only and never part of production.

## Remaining verification / limitations

The environment lacks JUCE and Windows/MSVC, so standalone/VST3 and actual native rendered UI cannot be built/run here. No claim is made that every UI gap or every nonfunctioning feature has been repaired. Windows-only hosted plugins, JUCE DSP modules, Resonator, file-backed modules, FFT macro and custom editor actions need their proper runtime fixtures. Run the application after rebuilding, then **Module Structure Test** and **Run Full QA**. Verify compact and expanded Grid, fullscreen views and text scaling, plus drag/drop, import/export, and real playback in FL Studio and Reaper. Review the 54 silent candidates individually; silence alone does not establish a defect. The included CSV is based on actual isolated core invocations, not a fabricated complete QA report.

No Windows executable or plugin binary is provided. No third-party SDK was downloaded or bundled.
