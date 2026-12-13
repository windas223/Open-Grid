# Open Grid V29.10 - Spectra X spectral lookup table (LUT)

After Kobayashi, "Lookup Table Based Audio Spectral Transformation" (DAFx 2025): a 2D map over (frequency, level),
like a colour-grading LUT, that gives every partial a gain and a pitch shift. Applied per partial inside Spectra X's
synthesis (no extra FFT, negligible CPU), bilinear between cells.

## Core (Source/Core/SGResynthX.h/.cpp)
- rx::SpectralLut: 32 columns (20 Hz-20 kHz, log) x 25 rows (-96..0 dB, 4 dB), gain dB + semitones per cell.
- The partial's place in the map = its output frequency and its level (dBFS); after formant / brightness, before the
  Nyquist guard. The "air" (noise) partials are not affected.
- Built-in maps: Off, Spectral Compressor (4:1 above -36 dB, +6 make-up), Upward Compressor, Expander / Gate,
  Smile EQ, Loud Up / Quiet Down (level-dependent pitch +-7 st), Octave Fold (> ~2 kHz down an octave),
  Inharmonic Stretch (+2 st per octave above 200 Hz), Quiet Shimmer (quiet partials +12 st, +9 dB), Custom.
- New parameters (appended; presets store by name, so old patches load unchanged): LUT, LUT Amount (with a mod
  input), LUT Freq Offset (+-4 oct), LUT Level Offset (+-48 dB).
- Custom map: setCustomLut / customLut (double buffer, the audio thread never locks), saved in the patch ("rxLut").

## UI (Source/UI/SpectralLutEditor.h, ResynthXEditor)
Spectra X editor: new "Spectral LUT" view next to Partials / Spectrogram. Colour grid (orange = up, blue = down),
Gain / Pitch layer, soft-brush painting (left raises, right / Alt lowers), "Edit current map" (copies the selected
built-in map into Custom), Smooth, Clear, hover readout. Any edit selects Custom; strokes are undoable.
UI code not compiled here (no JUCE).

## Tests
New Tools/sg_test_spectral_lut.cpp (24-harmonic tone), ALL OK:
- Spectral Compressor: level spread h1 vs h16 24.1 -> 9.4 dB
- LUT Amount 0: no change (0.00 dB)
- Octave Fold: 3-6 kHz energy removed (-43 -> -164 dB), total level kept (-26.5 -> -26.7 dB)
- Inharmonic Stretch: harmonic 8 moves exactly to 2529 Hz
- Expander / Gate: loud partials unchanged
- Custom map (+12 dB cell at 1.1 kHz): +11.8 dB there, 0.0 dB at 220 Hz; saved with the patch
sg_test_resynthx: ALL PASS. sg_eval_resynth benchmark with LUT off: unchanged (mean LSD 5.11 dB).
