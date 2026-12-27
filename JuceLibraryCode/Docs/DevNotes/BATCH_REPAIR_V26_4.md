# V26.4 partial candidate
Base: V26.3 Batch Candidate. Not a complete implementation of Log #3.
- Compressor fullscreen: engine/detector controls merged into Dynamics; horizontal meter uses existing measured gain in dB. UI not compiled.
- Distortion: 20 additional original static transfer curves appended after the existing Custom index; existing indices retained. These are not measured Serum/Saturn emulations, nor full dynamic tape/amplifier models. Existing oversampling and DC removal reused. Curve editor follows selected model.
- Band Split and M/S Band Split: appended Band Solo selection, applied after processing to keep filter states running. Solo mutes other output bands; no independent monitoring bus or click-free switching yet.
- Port audit: source declares audio input on left and split audio outputs on right, as expected; crossover modulation inputs are automatically generated. Reported visual issue not reproduced or fixed.
- Not implemented: universal category modules, Pro EQ consolidation, natural phase / 96 dB slopes, live splitter spectrum / direct graph crossover editing, dedicated new distortion modules, multiband distortion, compact compressor GR meter.
- Validation: GCC C++20 syntax-only for SGModulesFX.cpp and SGModulesV23.cpp passed. No full JUCE build, runtime/audio/patch regression or performance testing.
