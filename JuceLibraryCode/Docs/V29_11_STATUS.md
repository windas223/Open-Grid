# Open Grid V29.11 - extreme slow-down artefacts (slow BPM sync)

1. Real band noise: noisy bands in slow stretches were one random-walk phasor each (chirping whistles). Now complex
   white noise through two cascaded one-poles at the band's half width (-12 dB/oct, exact unit power), on the
   band's centre carrier, independent for L / R.
2. Partial gate: below 1/2 speed a partial track shorter than 5 frames x ratio/2 (max 20 frames, 107 ms) fades out -
   noise-born blips became whistles when stretched; its energy goes to the band noise.
3. Partial frequency smoothing proportional to the stretch (jitter would become slow vibrato).
4. Elastic attacks also while following warp markers (BPM sync); the catch-up settles before the next marker.
Analysis::trackLen (rebuilt on cache load). Not done: separation-network tonal/noise decision (fix 4 of the plan).

Measured (Tools/sg_eval_stretch.cpp noise / stretch / smear):
- Whistles in stretched noise (strongest bin above local median; source 10.5 dB): x4 15.0 -> 12.8, x8 17.2 -> 11.6,
  x16 19.2 -> 11.8 dB. Noise spectral error x16 0.47 -> 0.59 dB.
- Drums 1.5-32x mean spectral error 0.83 -> 0.90 dB; pad unchanged (0.19 dB).
- Drum smear x2 / x4 / x8: pre-echo -24.6 / -15.7 / -13.4 dB, attack -2.0 / -2.5 / -3.0 dB (V29.9: -23.3/-14.7/-12.0,
  -2.2/-1.9/-1.9).
- Regression: same failing checks in sg_test_stretch (values within 1 dB), sampler_warp, v23, v27, v167.
Not listened to; no JUCE build here.
