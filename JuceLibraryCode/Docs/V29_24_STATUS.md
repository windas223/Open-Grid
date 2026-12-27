# Open Grid V29.24

1. **Sampler render carries its warp markers.**
   - **Writing:** the rendered WAV gets one cue point per warp marker, labelled "OG Warp n", at the marker's position in the rendered (warped) audio. It also gets an ACID tempo chunk set to the output tempo.
   - **Loading:** loading such a file into the sampler brings the markers back (when no remembered markers exist for that audio).
2. **The mode list stayed reachable after an engine change: arrows ◀ ▶ in the header of every Universal module** (Filter, Distortion, OSC, Spectra).
   - They step to the previous or next engine directly.
   - The mode menu's "Engine (N)" submenu (V29.23) is still there.
   - After an engine switch, the arrows remain even when the new engine has no mode selector on its face.
3. **Global glide is limited to 0 to 35 ms.**
   - Covers the top-bar slider, the keybed GLIDE knob (shown in 0.1 ms steps under 10 ms) and the engine.
   - Older patches with a longer glide are clamped.
4. **Small peaks get warp markers.**
   - **The onset detector** keeps quieter attacks such as ghost notes and soft hats: threshold 2.5 % of the peak flux (was 6 %), local margin 0.25 sd (was 0.4). The analysis cache version is bumped so files are re-analysed.
   - **The marker density** reaches the weak attacks sooner. The strength floor follows (1 − density)²: the default 60 % keeps the strongest 84 % of attacks (was 40 %).
5. **Analysed loops follow the host transport tempo automatically.** When the analysis finds a clear tempo (confidence ≥ 0.5) and the sample is at least about two bars long, Warp is switched on and Sync is set to Host Tempo. One-shots and unclear material are left alone.
6. **Detected tempos outside 70 to 180 BPM are folded by octaves** (this includes older cached analyses): 60 becomes 120 and 200 becomes 100. The beat grid follows; a tempo from the file's metadata or name is kept as it is.

## Tests
- groove: ALL OK. The swung-16ths loop is now found at the right tempo (100 BPM, 16ths, 59 %) instead of double tempo.
- sampler_v166, sampler_warp and stretch: the same failure lines as before this change.

## Not compiled here
Items 1, 2, 3 (UI), 4 (density) and 5 are JUCE UI code.
