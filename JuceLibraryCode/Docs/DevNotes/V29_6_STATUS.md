# Open Grid V29.6

## Octave / Semitones / Cents on every sound source
- All 64 sound-producing modules (oscillators, spectral, granular and phase generators) now show the same three pitch controls on their face: **Octave**, **Semitones** and **Cents**.
- A module that already had its own tuning (e.g. Tune / Fine) keeps it; those controls are shown as Semitones / Cents. Missing controls are appended and applied by the engine. For example, Octave was added to every module that only had Tune.
- Parameter indices of old patches are unchanged, and the new controls default to 0, so old patches sound the same.
- Display labels use the new `ParamSpec::label` (on module faces, in tooltips and in parameter panels). Internal parameter names are unchanged.
- Test: 64 of 64 sound sources carry the set. Octave +1 on Wavetable (own Tune, Octave added) gives a 1.978 frequency ratio (zero-crossing count).

## Level compensation: Freq Shifter, Pitch Shifter, Formant Shifter
- New **Level Comp** control (On by default, appended to the parameters). The output's slow RMS (~300 ms) follows the input's. The gain is limited to ±12 dB, frozen below about −70 dBFS input and glided per block (no zipper noise).
- Formant Shifter's own Output gain is kept: the compensation targets input × Output.
- Freq Shifter: the same gain is also applied to its Up / Down outputs.
- Measured over 2 s of steady harmonic input:

| Module | Setting | Without comp | With comp |
|---|---|---|---|
| Pitch Shifter | ±12 st | +0.64 / +0.85 dB | 0.00 / −0.01 dB |
| Formant Shifter | ±12 st | +0.93 / +0.92 dB | 0.00 dB |
| Freq Shifter | +3000 / −150 Hz | 0.00 dB | 0.00 dB |

  The Freq Shifter case shows no change without feedback; the compensation matters with Feedback and with the anti-alias cut on large shifts.
- A sudden knob move is levelled within about 0.3 s.

Not compiled in JUCE here (UI label changes); core built and tested.
