# Open Grid v44 (cumulative drop-in: includes v38-v43)

## Neural Voice engine (Pitch Shifter + Formant Shifter)
You chose the neural route over PSOLA and phase-vocoder methods; the PSOLA prototype was removed.

- **Where to find it:** Pitch Shifter → Mode = **Neural Voice**. Formant Shifter → Engine = **Neural Voice**. A new **Breath** control sets the level of the noise part (air, consonants).
- **Method (DDSP-style):** pitch and loudness are measured continuously. A recurrent network (Dense + GRU) predicts the levels of up to 64 harmonics and 32 noise bands. A harmonic oscillator bank plus band-limited noise rebuilds the voice at the new pitch.
  - Formants move independently of pitch.
  - There are no frames in the output: pitch and amplitudes glide sample by sample.
  - Latency is 1280 samples (27 ms at 48 kHz) and is reported to the host.
- **Models:** `.ognn` is an open binary format. The engine is `Core/SGNeuralVoice.h`, with its own tiny inference runtime (no ONNX or Torch at run time).
  - Drop an `.ognn` file on the module, or on the grid to create a Pitch Shifter for it.
  - The model is stored inside the patch (base64).
  - Corrupt or wrong files are refused with a reason; they never crash.
- **Training your own:** `Tools/neural/neural_voice_train.py` (PyTorch). It needs 10-30 minutes of dry, monophonic recordings of one voice or instrument. The synthesiser and features in the script mirror the C++ engine. `ognn.py` writes models and holds a NumPy reference forward pass.
- **No model loaded:** the same synthesiser is driven by controls measured from the input (exact DFT at every harmonic, noise from the non-harmonic spectrum, formant envelope warp), so the mode works out of the box.
- **Pitch continuity:** octave slips snap back to the running pitch, and short unvoiced gaps hold it (breathy voices).

## What this version does not include
- **A trained model.** I couldn't train one here (no PyTorch, no voice data); the training script has not been run.
- **élastique Pro.** zplane licenses it commercially as an SDK. It can't be downloaded or shipped in this project without a licence from them.
- **Time-stretch / tempo engine:** unchanged. `SGStretch` is already frameless and gapless (ERB analytic filterbank, sample-accurate BPM and beat grid). All its tests pass.

## Tests
- New: `sg_test_neural_voice` (31 checks).
  - The C++ runtime matches the NumPy reference within 1.3e-6.
  - Pitch is exact within 1% for ±7 / ±12 st.
  - Formants stay within 15%, and formant shifts land within 15%.
  - Noise passes through, glides are continuous, the module works through the engine, and the model is saved in the patch.
- Fixed an old out-of-bounds read in `sg_test_v16_dsp`'s `rms()` helper. It made that test fail depending on memory layout.
- All 35 suites pass, and the stress test passes.

**Caveat:** UI changes (drop `.ognn` on the grid and modules, Help topic) can't be compiled here because JUCE isn't available.
