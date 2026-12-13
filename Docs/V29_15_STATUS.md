# Open Grid V29.15

## 1. Alias-free FM/PM, second-order ADAA on sin(phase), no oversampling
- FM Operator: new "Anti-alias" choice, Off / ADAA (PM). It only affects the output; feedback still uses the plain sine.
- Sine oscillator: new "PM Anti-alias" choice, Off / ADAA.
- Results at a 1760 Hz carrier with mod ratio 3.17: index 0.2 alias drops from -44 to -57 dB; index 0.6 from -10 to -22.5 dB. At a mod index of 2 or more no 1x method helps.
- The DC-corrected exponential FM correction was NOT added. It assumes a known sine modulator and would detune modular patches.
- Test: Tools/sg_test_antialias.cpp (fm section).

## 2. DDM (Distribution Derivative Method, order 5) in the Spectra X analysis
- Per-peak frequency now comes from frame-internal AM/FM estimation. The parabolic estimate is the fallback; set SG_NO_DDM=1 to disable DDM.
- Vibrato depth: input ±59.7 cents gave ±43.1 cents before and ±59.5 cents now.
- LSD and spectral convergence are unchanged. Analysis takes about 9% longer.
- Not yet applied to the stretcher.

## 3. Pluck "Match sample..." (right-click the Pluck module)
- Core: Source/Core/SGPluckMatch.h. It detects pitch with autocorrelation, then renders the real Pluck module and fits Damping, Burst, Decay and Brightness against a 32-band time-frequency envelope (grid search, then refinement). It takes about 1 s and is applied as one undo step.
- Test: Tools/sg_test_pluckmatch.cpp
  - Known Pluck: pitch +21 ct vs +20 ct; envelope error 1.3 dB².
  - Damping, Burst and Decay recovered closely. Brightness came back as 0.94 instead of 0.5: it is ambiguous with Damping and gives the same sound.
  - Non-Karplus string: mismatch 949 -> 90 dB². Pluck gets the closest it can, not an exact match.
- Modal / Beyond Physics matching: not done.
