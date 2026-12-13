# Open Grid V29.8 - neural beat + downbeat tracking

Replaces the 2007-2013-era DSP beat tracker as the primary beat grid. Isolated: Source/Core/SGBeatNet.h (+ weights
SGBeatNetWeights.inc), wired into Analysis::analyze / detectBeats (SGStretch.cpp). Off switch: sg::stretch::neuralBeats().

## Pipeline
1. Features: 100 fps, log-filtered spectrum (6 bands/oct, 30 Hz-16 kHz) + positive flux (110 values/frame).
2. Network: non-causal dilated TCN (input 1x1, 10 residual blocks, kernel 3, dilation 1..512 frames = ~10 s context,
   20 channels, ~20k weights), sigmoid P(beat), P(downbeat). Trained here with numpy on 2000 generated clips (6.5 h:
   7 styles incl. four-on-floor, breakbeat, trap, dnb, dembow, no-drums, percussive; 3/4 + 4/4; tempo ramps / steps;
   swing; random kits, bass, chords, arps, filtering, noise, off-beat starts), early-stopped at the best validation loss.
3. Decoder: bar-pointer HMM (Krebs/Boeck/Widmer 2015), Viterbi for 3 and 4 beats/bar, tempo may change each bar.
4. Metrical level: re-decoding around x2, x1/2, x3/2, x2/3 scored by how well the beats explain the activation peaks;
   hybrid with the DSP tracker, which decides the level when its tempo is a 2:1 / 3:2 relative.
5. Sample accuracy: sub-frame activation peak, then snap to the sample-accurate onset within 25 ms. When both trackers
   agree on a steady tempo and phase, the DSP grid (sub-sample fit on all onsets) is kept and the network adds bars.
6. BeatInfo: new downbeats, beatsPerBar, neural, steadyTempo (tempo-varying music keeps the tracked beats).
   Analysis cache version 68 -> 69.

## Measured
Held-out generated music (150 clips, unseen seed; Tools/beatnet/eval_beats.cpp):
| | DSP (V29.7) | V29.8 |
|---|---|---|
| Beat F-measure (+-70 ms) | 0.543 | 0.964 |
|  - steady / ramp / step tempo | 0.553 / 0.573 / 0.471 | 0.965 / 0.969 / 0.957 |
| Downbeat F-measure | none | 0.847 |
| 3/4 recognised | 0 / 34 | 29 / 34 |
| Tempo exact, steady clips | 52.6 % | 89.5 % |
| Timing error at matched beats, median / p90 | 8.9 / 49.7 ms | 2.2 / 18.4 ms |
Independent tempo test (Tools/sg_eval_stretch.cpp, different generator): 97.5 % exact, 100 % incl. octave - unchanged.
Regression: sg_test_stretch, sg_test_sampler_warp, sg_test_v23, v27, v167 fail exactly the same checks as V29.6.
Analysis time per ~10 s loop: ~0.37 s -> ~0.68 s (background thread).

## Caveats
- Trained and evaluated on generated music only; the held-out set comes from the same generator family. Real loops
  (the FL Cloud library) are the next step: fine-tune on them with file-name BPM as labels (Tools/beatnet).
- A file-name / learned tempo hint still uses the DSP grid (no neural downbeats then).
- Not listened to in the UI; no JUCE / Windows build here. Nothing in the UI shows downbeats yet.

## Retraining
  g++ -O2 -std=c++20 -DSG_BEATNET_FEATURES_ONLY -I Source/Core Tools/beatnet/gen_data.cpp -o gen_data
  ./gen_data train.bin 2000 101 ; ./gen_data val.bin 200 999 ; ./gen_data /dev/null 150 4242 testdir
  python3 Tools/beatnet/train.py Source/Core/SGBeatNetWeights.inc 40 train.bin --val val.bin
