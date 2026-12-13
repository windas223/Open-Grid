# Open Grid V29.7 - spectral stretch, beat detection, stretch resynthesis

Reference: Cubase 16 (Nov 2026) - Spectral AudioWarp (extreme stretch / pitch) and a new Tempo Detection algorithm.

## Changes (Source/Core/SGStretch.cpp/.h)
1. Tempo detection - tonal onset function (SuperFlux, Boeck & Widmer 2013): log magnitude at 1/4 semitone
   (60 Hz..5 kHz, 85 ms window), compared with a maximum-filtered frame mu frames back (ignores vibrato / beating).
   Fused with the critical-band flux (each mean-normalised, weighted by peakiness). Both grids are tracked; the
   fused grid replaces the band grid only when its confidence is >= 0.55 and 0.1 above the band grid's.
2. Stretch resynthesis - coherence compensation: overlapping filterbank bands lose their cross-energy once their
   phases are turned independently (-1.8..-3 dB on noise-like content). Per band, the source's neighbourhood power
   is compared with the output's (current phase corrections + noise blend), smoothed 25 ms, +-6 dB. Exactly 1 at 1:1.
3. Slow-stretch noise blend is equal-power (the linear blend dipped up to 3 dB mid-way).
4. Analysis cache version 67 -> 68 (cached beat grids are re-analysed).

## Measured (Tools/sg_eval_stretch.cpp, synthetic, deterministic)
| Metric | V29.6 | V29.7 |
|---|---|---|
| Tempo exact (+-2 %), 80 loops | 81.2 % | 97.5 % |
| Tempo incl. octave relatives | 83.8 % | 100 % |
| Sustained chords (no drums) | 7/20 | 20/20 |
| Pad stretch 1.5-32x, spectral deviation | 0.48 dB | 0.20 dB |
| Pad level error | -0.5 dB | -0.1 dB |
| Drums stretch 1.5-32x, spectral deviation | 1.04 dB | 0.91 dB |
| Drums level error at 4x / 8x / 32x | -0.8 / -1.8 / -1.8 dB | +0.4 / -0.7 / -0.7 dB |
| 1:1 playback | exact | exact (0.01 dB) |
| Analysis time per loop | 304 ms | 372-428 ms |

No new test failures: sg_test_stretch, sg_test_sampler_warp, sg_test_v23, v27, v167 fail the same checks before and
after (pre-existing). sg_test_dsp_discovery does not compile (pre-existing, untouched).

## Not done / open
- Spectra X (ResynthX) unchanged: its benchmark mean (LSD 5.11 dB) did not improve with any setting; noise items are
  near the metric's floor for random-phase material.
- A fast synthetic kick sweep still loses 3-5 dB in the 125-200 Hz third-octaves at 1.5x (residual path).
- Two fast loops (>147 BPM) still read as half time (same as before).
- Not listened to; no Windows / JUCE build here.
