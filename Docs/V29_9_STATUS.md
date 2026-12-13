# Open Grid V29.9 - neural percussive/tonal separation + SELEBI-style percussive sharpening

## 1. Neural percussive / tonal separation (SGBeatNet.h: percussiveMask, weights SGSepNetWeights.inc)
Dilated TCN (32 channels, dilations 1..16 = +-0.3 s context) on the same 100 fps features as the beat net, one sigmoid
per band (55 bands, 6/oct): the percussive share of each band's magnitude. Trained (numpy, Tools/beatnet/train_sep.py)
on 1500 generated mixtures rendered as separate drum / tonal stems (exact targets), energy-weighted.
Validation (150 unseen mixtures), weighted mean absolute mask error: neural 0.041, classic median-filter HPSS 0.351.
Drives the engine in two places:
 a) SELEBI-style sharpening (below) - only where the mask says percussion (soft knee 0.35..0.75);
 b) elastic attacks only on percussive onsets (onset share < 0.3 = tonal start: plain stretch, no tempo stutter).

## 2. SELEBI-style percussive sharpening (SGStretch.cpp: sharpenPercussion)
After Akaishi, Holighaus & Yatabe (arXiv 2602.16421, Feb 2026): smearing comes from time-smeared magnitudes under
newly generated, localised phase. The narrow low filterbank bands (< 2 kHz, time kernel > 3 short windows) get their
magnitude re-shaped to the 5 ms envelope of their frequency region, divided by that envelope smoothed over the band's
own kernel (phase untouched, gain band-limited to the band's baseband rate). Stored as a separate copy of only those
bands (Analysis::zS); played whenever time or pitch is changed; 1:1 keeps the exact decomposition.
Switch: sg::stretch::percussiveSharpening().

## 3. Fix: networks are sample-rate independent
Features were computed with a power-of-two window: 2048 at 44.1 kHz but 4096 at 48 kHz (twice the trained length).
Audio is now resampled to 44.1 kHz for the networks (19 kHz 8th-order low-pass above 44.1 kHz, cubic interpolation).
This also fixed sg_test_stretch "174 BPM loop, 8 bars" (failing in every earlier version).

## Measured (Tools/sg_eval_stretch.cpp smear / stretch, drum loop 48 kHz, transients on)
| Stretch | Pre-echo before hits (low band) off -> on | Attack sharpness off -> on | Spectral error off -> on |
|---|---|---|---|
| x2 | -18.8 -> -23.3 dB | -3.4 -> -2.2 dB | 1.20 -> 0.61 dB |
| x4 | -14.2 -> -14.7 dB | -4.4 -> -1.9 dB | 1.05 -> 0.82 dB |
| x8 | -13.2 -> -12.0 dB | -6.1 -> -1.9 dB | 1.08 -> 1.04 dB |
Pad (tonal) stretch unchanged (mean spectral error 0.20 dB). Drums 1.5-32x mean spectral error 0.91 -> 0.83 dB.
Beat tracking unchanged on the 44.1 kHz held-out set (F 0.964); tempo test 97.5 %.
Regression: sg_test_stretch 6 failures (was 7: the 174 BPM case now passes); sampler_warp, v23, v27, v167 identical.
Analysis time per ~10 s loop: ~0.8 s (V29.8 0.7 s). Extra memory: the low bands' copy (small; they are decimated).

## Limits
- Trained on generated material only (fine-tuning on real loops planned).
- Pre-echo at 8x is limited by the low bands' baseband rate (slightly worse: -13.2 -> -12.0 dB) while attacks get much
  sharper; a band-split of the attack itself would be the next step.
- Not listened to; no JUCE / Windows build here. Analysis cache version 70.
