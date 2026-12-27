# Open Grid V29.14 - alias-free sync, LUT ADAA, filter stability, shimmer reverb

All measured with Tools/sg_test_antialias.cpp (ALL OK). New parameters are appended; defaults keep the old sound
(patches store parameters by name).

## 1. Alias-free oscillator sync without oversampling (Source/Core/SGSpectralSync.h)
After Roth, Keller, Castaneda & Studer, "Alias-Free Oscillator Synchronization via Additive Synthesis", DAFx 2026.
Sine / Saw / Pulse / Triangle (built-in and drawn waves): new "Sync Mode" - Edge (the classic PolyBLEP reset, default),
Spectral Hard, Mirrored (follower reflects at each reset, period 2x leader), Pulsar (one follower cycle, then silence).
The follower's harmonics (FFT of its own cycle) are mapped to the synchronised waveform's Fourier series in closed
form (sinc sums, +-24 window), cut at Nyquist, played as a band-limited cycle at the leader's rate; rebuilt when the
ratio changes, crossfaded. Leader period from the sync edges, phase-locked (edges from a band-limited leader jitter
+-0.2 samples: averaged over ~50 edges, phase nudged 1/20; jumps reset at once). Per-voice state (~36 KB) on the UI thread.
| Alias / signal (leader 1046.5 Hz, follower +16 st) | Edge | Spectral Hard | Mirrored | Pulsar |
|---|---|---|---|---|
| sine leader, saw / pulse / triangle follower | -26 / -26 / -28 dB | -81 / -81 / -81 dB | -77 / -78 / -93 dB | -80 / -80 / -80 dB |
| band-limited saw leader (its own edge jitter included) | -20 / -21 / -22 dB | -40 / -42 / -43 dB | -41 / -42 / -47 dB | -43 / -43 / -42 dB |
Not in the spectral modes: the PM input (phase offset) and the unison stack (both keep the Edge behaviour).

## 2. LUT antiderivative anti-aliasing (Source/Core/SGLutADAA.h)
After Gabrielli & Squartini, "Simplifying ADAA with Lookup Table Integration", DAFx 2025; second order after Bilbao,
Esqueda & Valimaki. Distortion (27 static models + the drawn curve) and Wavefolder: Quality "ADAA (1x)". F and F2
tabulated once per model (shared, Hermite-interpolated); the drawn curve's tables are rebuilt on the UI thread when
it is redrawn. Dry path delayed by the same sample. Stateful models (Flux Memory, Ember Sag, Iron Inertia) keep 8x.
| Sine 3520 Hz, drive +18 dB | Normal 1x | ADAA 1x | HQ 2x | Ultra 8x | CPU % (1x / ADAA / 2x / 8x) |
|---|---|---|---|---|---|
| Tanh | -18.0 | -28.8 | -35.2 | -35.4 dB | 0.6 / 0.9 / 1.5 / 2.2 |
| Hard Clip | -16.1 | -27.2 | -32.3 | -34.1 dB | |
| Sine Fold | -3.6 | -10.7 | -19.1 | -19.1 dB | |
| Tri Fold | -0.8 | -11.2 | -19.5 | -42.6 dB | |
| Tube (bias) | -21.2 | -32.2 | -38.2 | -38.8 dB | |
| Digital Steps | -18.5 | -29.2 | -33.9 | -35.5 dB | |
| Wavefolder | +4.3 | -5.1 | -15.3 | -15.3 dB | |
ADAA at 1x: ~10-11 dB cleaner than plain 1x at ~40 % of Ultra 8x's CPU; at this extreme setting oversampling stays cleaner.

## 3. Filter stability under audio-rate modulation
After McClellan, "Stability Analysis of Time-Varying Virtual Analog Filters", DAFx 2026 (trapezoidal SVF / ladder).
Stress test of every filter module and mode: noise in, resonance at maximum, a 3.1 kHz sine on the FM input at full
depth (exponential, +11..+14 dB output change), 2 s, then 1 s without FM: 42 of 42 modes stayed bounded and recovered.
Open Grid's filters are zero-delay-feedback trapezoidal designs (the structure the paper proves stable), so no DSP
change was needed; the stress test is kept as a regression test.

## 4. Shimmer reverb (SGFXPro.h ReverbNode)
After Dal Santo, Pi, Prawda, Schlecht & Valimaki, "Shimmer Reverberation with Nonlinear Feedback Delay Networks",
DAFx 2026. New "Shimmer" (0..1, modulatable) and "Shimmer Pitch" (+12, +7, +19, +24, -12): a two-tap delay-line pitch
shifter inside the feedback loop of 8 of the 16 lines (equal-power Hann taps, at most 35 % of a line's power shifted
per pass). The stage is held power-neutral (50 ms): the shifted read is correlated with the line at low frequencies,
and without that guard the tail ran away at long decays.
- 440 Hz burst, decay 6 s, Shimmer 0.7: tail at 1.5 s 880 / 1760 Hz +22 / +38 dB relative to 440 Hz vs no shimmer.
- Shimmer 1 + decay 30 s, every interval: the tail never exceeds its level when the input stops (no runaway).
- Shimmer 0: unchanged.

## Regression
19 existing tests that use these modules (declick, dsp_products, engines_v42, fx_quality, graph_compiler, lab_neural,
math_v1613, modports, nsr, paramtext, random_search, sampler_v166, stress, universal_registry, universal_research,
v167, v16_dsp, v17, v18) run against V29.13.2's oscillator / FX code: identical results (same failing checks where
any). UI not compiled here (no JUCE).
