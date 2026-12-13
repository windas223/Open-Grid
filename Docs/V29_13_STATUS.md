# Open Grid V29.13 - Unified Continuous Warp Engine

On top of V29.12 (BPM sync = one factor X). One continuous player: rate = X x local marker slope; no spectral restart,
no phase reset at marker boundaries (phases accumulate continuously), transient protection active across segments.
- Identity marker sets (every source == target) are detected once per published set and play the plain-ratio path:
  bit-identical output (max |diff| = 0 at 2x / 4x / 8x).
- Real markers: the rate glides between segment slopes (20 ms one-pole) instead of jumping; the debt (exact piecewise
  map minus actual position) pulls the position back, and its catch-up settles before the next marker.
- Stereo: the slow-stretch band noise now carries the source's per-band L/R coherence (complex, 30 ms smoothed):
  right noise = conj(c) * left noise + sqrt(1 - |c|^2) * independent noise. (All earlier versions decorrelated it.)
Manual Warp, Auto Warp, BPM Sync, host sync and patch format unchanged.

## Benchmark (Tools/sg_eval_stretch.cpp warp; stereo drum loop, source L/R correlation 0.861; noise texture)
| | x2 | x4 | x8 |
|---|---|---|---|
| attack (none / identity / displaced) V29.10 engine | -2.4 / -5.1 / -4.7 | -3.9 / -11.1 / -11.3 | -4.3 / -9.3 / -9.6 |
| attack V29.13 | -2.3 / -2.3 / -1.9 | -3.2 / -3.2 / -3.7 | -4.7 / -4.7 / -4.6 |
| pre-echo V29.13 (lower better) | -23.7 / -23.7 / -24.7 | -15.5 / -15.5 / -17.5 | -13.3 / -13.3 / -13.6 |
| whistle (spectral noise, source 10.5) V29.10 -> V29.13 | 13.5 -> 13.4 | 15.2 -> 12.7 | 17.1 -> 11.4 |
| L/R correlation (source 0.861) V29.10 -> V29.13 | 0.40 -> 0.885 | 0.10 -> 0.889 | 0.09 -> 0.892 |
| identity == none (max abs diff) V29.10 -> V29.13 | 3.29 -> 0 | 2.6 -> 0 | 2.65 -> 0 |
V29.12 results kept: pad / drums / noise stretch numbers unchanged. Regression: sg_test_stretch, sampler_warp, v23,
v27, v167 fail exactly the same checks as V29.12. Not listened to; no JUCE build here.

## V29.13.2
- Warp markers are detected automatically again on the first analysis of a sample (identity markers: since V29.13
  they play bit-identically to the plain factor) and are written to the per-file marker memory (rememberMarkers),
  not only to the patch. Core save / load round trip verified (markers survive saveExtra -> loadExtra -> analysis).
- Clicks on vocal loops at extreme ratios: not reproduced. Sampler + BPM Sync + loop, stereo 44.1 kHz vocal loop,
  host 15 / 30 / 60 / 240 / 480 BPM (x8 .. x0.25): 0 clicks except 2 in 10 s at x2, both at the loop wrap; the
  stretch player shows the same loop-wrap clicks with the V29.10 engine (older issue). Tools/sg_eval_stretch.cpp vocal.
