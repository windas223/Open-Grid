# Open Grid V29.18: partial field, attack alignment, Spectra X upgrades

## 1. Per-partial modulation field (Source/Core/SGPartialField.h)
Used by the Morph Engine and by Spectra X (14 new parameters, appended at the end of each module).
Every partial has its own envelope and its own LFO, set from curves over harmonic number:
- **Attack and Attack Tilt:** high partials can start later (or earlier) than low ones.
- **Decay and Decay Tilt:** with tilt 0.5, partial k decays k times faster than the fundamental. Sustain sets the floor.
- **LFO:** Rate, Rate Spread (each partial gets its own speed), Phase Spread (a ripple that travels through the spectrum), Amp LFO (tremolo) and Pitch LFO (vibrato, in cents).
- **Where it acts:** Focus/Width (a region of the spectrum) and Odd/Even.
- **Field Amount 0** switches it off, and the sound is identical to before.

## 2. Attack alignment
- **Morph Engine:** Time Mode now has a third option, "Align Attacks".
  - Each source's attacks are detected by the analysis.
  - The morph builds a reference timeline from the weighted average of those attack times.
  - Each source is warped piecewise-linearly so that its n-th attack lands on the n-th reference attack.
  - Attacks are saved with the source.
- **Spectra X:** new "Align Attacks" option. B's frame now follows A through their detected attacks, for both the neural/feature morph and the partial morph.

## 3. Spectra X: Morph Engine features added
- **Morph Mode = "Partials (glide)":**
  - A's partials take B's level at the aligned frame.
  - Each partial glides to B's frequency (geometric interpolation).
  - In Harmonic synthesis mode, harmonics that only B has are added as well.
  - In tracked mode they are not.
- **Unison:**
  - Detune Random: an offset per partial.
  - Beat Lock: 0 is cents (high partials beat faster), 1 means every partial beats at the same rate.
  - Detune Tilt: puts more detune on the low or the high partials.
  - With all three at 0, the old unison is kept unchanged.
- **Partial field** as in section 1.

## Tests: Tools/sg_test_partialfield.cpp ALL OK

**Morph Engine**
- **Decay field:** h1 -4.2, h2 -8.4, h4 -16.8 dB, matching the expected -4.2 / -8.4 / -16.8.
- **Odd/Even +1:** even partials drop by more than 98 dB, odd partials are unchanged.
- **Pitch LFO focused on partial 8:** partial 8 moves 94 Hz, partial 1 moves 0 Hz.
- **Attack alignment:** the unaligned morph has 4 hits (0.30, 0.62, 0.91, 1.20 s). The aligned morph has 2 hits (0.45, 1.05 s), against an expected 0.47 / 1.08 s.

**Spectra X**
- **Partial morph halfway:** partial 2 at 418.9 Hz, against a geometric mean of 420.4 Hz. Nothing left at the old frequency (-62 dB) or the new one (-54 dB).
- **Field:** h1 -4.2 dB, h3 -12.6 dB.
- **Unison spread, h1 / h3:** in cents mode 2.6 / 7.3 Hz; with Beat Lock 2.7 / 3.1 Hz.

**Regression:** sg_test_resynthx ALL PASS, sg_test_morphengine ALL OK, sg_test_partialdetune ALL OK.
