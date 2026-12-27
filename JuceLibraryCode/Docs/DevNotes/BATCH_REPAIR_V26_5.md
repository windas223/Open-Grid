# V26.5 incremental candidate (not complete)
- Band Split and M/S Band Split: appended 96 dB/oct LR16 slope; eight cascaded SVF sections per branch, four allpass sections for lower-band phase compensation; linear FFT mask order 16. Existing slope indices retained.
- Universal Distortion: new registry entry sharing existing DSP and parameters. Twenty dedicated fixed-model modules reuse the same engine; fixed model parsed only at construction, not on audio thread. These are the previous candidate's static curves, not new dynamic analog emulations.
- Compact compressor already has a horizontal GR meter in GridCanvas; unchanged.
- GCC C++20 syntax-only check passed for both modified translation units. No full JUCE build or audio validation.
- Still pending: Natural Phase, direct crossover editing, live splitter analyzer, reported port UI issue, smooth solo, other Universal categories, Pro EQ consolidation, dynamic distortion models and multiband distortion. No claim of completion.
