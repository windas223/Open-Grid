# Open Grid V29.23: bug fixes

1. **Dragging the rendered (warped) WAV out of the sampler did nothing.**
   - **Cause:** the OS drag was started from the button's click, after the mouse was released, and the OS ignores that.
   - **Fix:** clicking renders the WAV. Then you drag the "Drag WAV" button itself; the drag starts while the mouse button is held.
2. **The playhead stopped when a warp marker was added (UI only).**
   - **Cause:** adding a marker ran the marker-learning step on the message thread while holding the patch lock. That step copies the sample and extracts features over the whole file, so the editor froze.
   - **Fix:** it now runs on a worker thread.
3. **CPU peaks with polyphony (unison, chords, most filters).**
   - **Cause:** the engine runs voices in parallel in 32-sample sub-blocks. Between sub-blocks idle workers went to sleep after about 50 µs, so every sub-block paid an OS wake-up (0.1 to 1+ ms on Windows). Those wake-ups were the peaks.
   - **Fix:** workers now keep spinning while the host block is being processed and sleep only between host blocks.
   - **Measured, 8 notes, max block time:**

     | Module | Before | After |
     |---|---|---|
     | allpass | 3.2 ms | 0.28 ms |
     | analog_filter | 3.0 ms | 0.26 ms |
     | dyn_eq | 4.5 ms | 0.40 ms |
     | lp_eq | p99 1.36 ms | — |
     | tilt_eq | p99 1.0 ms | — |

     Averages are unchanged. This machine has only 2 cores, so expect more on yours.
4. **Random changed tuning.** Random now keeps every pitch-related setting: Tune, Octave, Semi, Cents, Coarse, Ratio, Pitch, Transpose, Glide, Bend, Key Track, all unison and detune settings, Beat Lock, Stretch, Drift, Voices and Root. Only the sound's shape is randomised.
5. **Clicks in the filtered signal when the frequency moves.** Swept 40 Hz to 10 kHz:
   - **Biquad:** coefficients jumped once per block (a click on every move). They are now interpolated across the block. The worst click went from 13.9× to 2.3× the signal's normal level (≈1.4× is a clean signal).
   - **Dynamic EQ:** frequency and gain stepped every 16 samples. Both now glide (~3 ms) and are updated every 4 samples. The worst click went from 27.8× to 2.4×.
   - Other filters measured clean (SVF, ladder, analog, one-pole, comb, allpass, EQs, tilt, split, spectral filter).

**Tests:** oscfixes, samplerloop, partialdetune, morphengine and antialias are ALL OK.

**Not compiled here:** the UI fixes (1, 2) and the random fix (4) are in UI or header code used by the UI.

# V29.23 (part 2)
6. **SAFETY: a host re-sending note-ons (FL on a looping pattern) multiplied the signal.**
   - **Cause 1:** a note-on for a key that was still sounding started a new voice on top of the old one.
     - **Fix:** it now retriggers that key's voice (engine noteOn, Poly mode).
     - **Test:** 11 repeated note-ons give level 0.478 against 0.460 for one note (uni 1) and 0.418 against 0.417 (uni 8).
   - **Cause 2:** in a patch with no gate-driven envelope (an oscillator wired straight to the output), released notes never ended.
     - **Fix:** they now fade out over 30 ms after note-off and the voice is freed. Patches with an envelope, sampler or pluck keep their own release (tested: ADSR release unchanged).
7. **Resonance limited to 80 %** on every module: knob, automation and modulation alike (engine-side ceiling).
   - Applies to all "Resonance / Reso / Emphasis" controls, Biquad Q (max 16) and Comb feedback (±0.8).
   - EQ bandwidth Q is not a resonance and is unchanged.
8. **Universal Filter / Universal Distortion / Universal OSC / Universal Spectra engines.** The module face's mode menu now also has an "Engine (N)" submenu listing every engine of the family. Before, engines were only reachable through right-click > Synthesis / DSP engine. Counts:
   - Filter: 59
   - Distortion: 31, plus the 31 Type models
   - OSC: 28
   - Spectra: 5
9. **The CPU pill on the module header has a fixed width.** The module name no longer shrinks and grows with signal activity.

## Not reproduced / need details
- A module disappears when you connect its node.
- The two-notes / high-note bug.

## Tests
oscfixes (incl. the new safety tests), samplerloop, partialdetune, antialias, pluckmatch and resynthx are ALL OK.
