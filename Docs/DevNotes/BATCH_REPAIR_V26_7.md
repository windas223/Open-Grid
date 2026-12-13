# V26.7 incremental candidate
- Band Split and M/S Band Split: shared modern face/editor with real input spectrum (first channel, voice zero; M/S shows Mid), logarithmic crossover handles, ordered crossover constraints, compact Band Solo selector. FFT runs in UI paint, not audio processing. No measured filter-response curves yet.
- GridCanvas: output port row origin now matches input row origin, correcting a general layout offset. Port direction and IDs unchanged; the reported splitter-specific direction issue was not reproduced in source.
- Distortion: three new original stateful models Flux Memory, Ember Sag, Iron Inertia, with oversampled-rate envelope and memory states in double precision; available in Universal Distortion and dedicated modules. These are generic dynamic nonlinearities, not calibrated analog emulations. Existing model indices retained.
- Universal Distortion compact face now includes quality and bias controls.
- GCC C++20 syntax-only check passed for SGModulesFX.cpp and SGModulesV23.cpp. JUCE UI not compiled; no audio quality or CPU benchmarks performed.
- Remaining: Natural Phase, Unified Pro EQ, other Universal categories, multiband distortion, comprehensive analog models, measured crossover curves, runtime validation.
