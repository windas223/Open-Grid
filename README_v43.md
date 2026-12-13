# Open Grid v43 (cumulative drop-in: includes v38-v42)

## Wavetable import: pitch detection (Serum 2 + Vital + Phase Plant ideas combined)
New `Core/SGPitchImport.h` (header-only, tested):
- **Pitch contour over the whole sound:** YIN every 512 samples instead of a single guess.
- **Octave errors removed:** a Viterbi path over the octave candidates (f/3, f/2, f, 2f, 3f) weighs continuity against the sound's median register. Unvoiced gaps are bridged and a 5-point median smooths the result.
- **Frequency estimation per frame** (the idea behind Serum 2's "Frequency Estimation" import): the harmonic-energy maximum is searched within ±35 cents and refined twice with a parabola. The result is a fraction of a cent: 261.6256 Hz is found within 0.02 ct.
- **Import modes, chosen from a menu when you drop a sample on a Wavetable:**
  - *Dynamic pitch* (Serum "Dynamic Pitch Follow"): each frame is one exact period at the local pitch.
  - *Pitch average* (Serum "Constant Framesize, Pitch Avg"): identical cycles for steady notes.
  - *Zero snap* (Serum "Dynamic Pitch Zero Snap"): raw cycles cut at rising zero crossings, with an exact loop fix.
  - *Vocode* (Vital "Vocode"): harmonic magnitudes with fixed phases, for smooth formant-like morphs.
  - *Root note* (Phase Plant style): type a note or Hz.
  - *Raw slices*: no pitch detection.
- **Unpitched material** (noise, drums) is detected and falls back to raw slices.
- **After import:** Scan is set to One Shot over the sound's own length.

## Measured
- **Glide 180→300 Hz with vibrato:** the worst harmonic error per frame went from 92.7% (old importer, 67 frames) to 5.5% (new, 137 frames).
- **A fundamental that fades out for a second:** the contour stays at 220 Hz. Plain YIN also coped with this case; the octave path is a safety net for harder material.

## Tests
- New: `sg_test_pitchimport` (11 checks).
- All 34 suites pass.

**Caveat:** `UI/ModuleEditors.cpp` (the import menu) and `HelpPanel.h` can't be compiled here because JUCE isn't available.
