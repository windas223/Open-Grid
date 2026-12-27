# V26.6 incremental candidate
- Band Split and M/S Band Split: per-voice, per-band 5 ms exponential solo gain smoothing, shared across stereo channels, for both IIR and FFT modes. No allocations added.
- M/S Band Split clamps band count to four even for malformed parameter values, matching its eight output ports.
- Updated splitter help to include existing 96 dB/oct option.
- GCC C++20 syntax-only check passed for SGModulesV23.cpp. No full JUCE build or runtime audio tests.
- Remaining items from V26.5 are not completed: Natural Phase, direct crossover editing, live analyzer, reported port UI issue, other Universal categories, Pro EQ consolidation, dynamic distortion and multiband distortion.
