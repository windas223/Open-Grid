# Open Grid V29.16: Spectral Detune (Spectral Osc) and Additive Unison (Additive)

Both modules have 8 new parameters, appended at the end so old patches load unchanged. There is also a new "Spectral Detune" mod input.
When every control is at its default the engine is off and the module runs exactly as in v29.15.

## Controls
- **Detune Voices (1-8)**
  - 1 gives Harmor-like spectral detune: each partial gets its own offset.
  - More than 1 gives additive unison: that many copies of every partial.
- **Spectral Detune:** 0 to 100 cents, on a squared curve.
- **Randomness:** 0 gives an even power-law spread of the voices; 1 gives a random offset per partial and per copy.
- **Beat Lock:** 0 means cents (harmonic k beats k times faster); 1 means all partials beat at the same rate. It is continuous between the two.
- **Detune Tilt:** weights the detune towards the low or the high harmonics, up to 16x.
- **Drift:** a slow random walk for each partial and each copy, up to about ±12 cents.
- **Stretch:** + gives piano-like stretched partials; - gives compressed partials.
- **Width:** equal-power stereo pan for each partial-copy.

## Engine (Source/Core/SGPartialDetune.h)
- **How it renders:** a detuned partial set isn't periodic, so the oscillator renders its partials directly instead of using its table. It keeps the same amplitudes and phases (warps, mask, filter, formant, morph) and the same gain.
- **Fast path:** complex rotators, with frequencies and gains updated every 32 samples. The inner loop is written in 8 lanes so it vectorises.
- **Exact path:** used when PM or FM is active; it runs per sample.
- **Limits:** at most 512 partials and 2048 partial-copies per note. Partials fade out between 0.46 and 0.48 × sample rate.
- **Not available in this mode:** the Mutator is not applied, because it works on the table.

## Tests (Tools/sg_test_partialdetune.cpp): ALL OK
| Check | Spectral Osc | Additive |
|---|---|---|
| Engine on with no detune vs table | -41 dB | -55 dB |
| Engine off: L and R identical | yes | yes |

- **Spectral Osc difference:** the -41 dB is the 0.46-0.48 × sample-rate fade.
- **Detune, 7 voices at 25 cents:**
  - Cents mode: harmonic 1 spreads 2.5 Hz, harmonic 8 spreads 18 Hz.
  - Beat Lock 1: harmonic 1 and harmonic 8 both spread 2.5 Hz.
- **Level:** within 4 dB of a single voice.
- **Width:** L/R correlation is 0.33 for Additive and 0.77 for a Spectral Osc saw (its fundamental dominates).
- **Aliasing:** at C7 with 8 voices and full detune, stretch and drift, nothing below the fundamental rises above -114 dB.

## CPU (worst case)
- **Setup:** C2 (low notes have many partials), 8 voices × 256 partials = 2048 sines per note.
- **Per note:** about 11% of one core with SSE2, 7.7% with AVX2.
- **8-note chord:** about 1-2× real time on this machine, so heavy.
- **Higher notes cost less:** C4 with 8 voices is about 3% per note.
- **Build tip:** enable /arch:AVX2 in Visual Studio (Project → C/C++ → Code Generation → Enable Enhanced Instruction Set).
