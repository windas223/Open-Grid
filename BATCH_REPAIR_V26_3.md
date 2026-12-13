# V26.3 partial batch candidate
Base: V26.2. Core syntax checked with g++ C++20 (SGModulesFX, SGModulesExt, SGModulesMod, SGStretch, SGEngine). No JUCE UI build or runtime tests performed.
- BUG-004: not fixed; compiler explicitly inserts a block delay for forced-global to voice edges. Existing envelope domain setting is available; forced-global analysis nodes have shared state and were not made poly blindly.
- FEATURE-006: compact header domain popup for eligible modules; compiler still resolves dependencies.
- FEATURE-005: appended absolute threshold -96..0 dB (default bypass floor), smoothed DSP gate, fullscreen draggable line and reset; compact knob via existing parameter mechanism, not compact draggable line.
- BUG-005: cache display bin mapping; FFT frame burst remains, no measured performance claim.
- BUG-006: cache tempo ratio per process; no profiling or demonstrated peak fix.
- BUG-007: atomic ring samples, sequence-based repaint, transient display no longer restricted to voice zero; per-voice smoothing state. Loop behavior untested.
- BUG-008/010: live left-channel voice-zero capture for FX with first audio output; generic fullscreen spectrum and compact fallback for empty/juce_dsp editor. Specialized views, all-module audit, poly aggregate and secondary displays remain incomplete. FFT runs on UI thread, not shared between views. Capture adds overhead.
- BUG-009: compact Multiband Dynamics group widths.
- BUG-011: Character controls moved into Dynamics in fullscreen compressor panel; compact face has no equivalent grouping change.
