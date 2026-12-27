# Open Grid V29.12 - BPM sync = one stretch factor (attack smearing)

Cause: on the first analysis of every sample the Sampler editor placed warp markers on the detected attacks
(ModuleEditors.cpp, placeAutoWarpMarkers (false)). Even unmoved (source = target), they switched playback into
segment-by-segment marker mode, where the engine had no elastic attack handling (before V29.11) - attacks smeared.
Changes:
- No automatic markers on load. BPM sync = one factor x = speed x host BPM / sample BPM (SamplerNode::processWarp).
- The BPM estimate is separate and only sets x: Sample BPM knob > file metadata / name > learned correction >
  neural + DSP hybrid detector (V29.8/V29.9).
- Markers only switch the player into marker mode when at least one actually moves time (WarpMarkerSet::moves), so
  identity markers in existing projects are ignored. Auto Warp button / hand-placed markers still work.

Measured (Tools/sg_eval_stretch.cpp smear, drum loop, attack = energy first 15 ms vs 15-60 ms, higher = sharper):
| | x2 | x4 | x8 |
|---|---|---|---|
| V29.10 with the automatic markers: attack | -4.6 dB | -12.0 dB | -9.5 dB |
| V29.12 one factor: attack | -2.0 dB | -2.5 dB | -3.0 dB |
| pre-echo (lower = better) | -21.2 -> -24.6 dB | -15.5 -> -15.7 dB | -9.2 -> -13.4 dB |
Regression: sg_test_sampler_warp and sg_test_stretch fail the same checks as before. UI change not compiled here.
