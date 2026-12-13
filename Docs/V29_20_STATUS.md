# Open Grid V29.20: oscillator bug fixes

## Fixed
1. **CPU with 32 unison voices and 2 or more notes**
   - **Cause:** the Spectral Osc and Additive used one full copy of the module per unison voice. Every copy rebuilt the same spectral table (an FFT) on every update.
   - **Fix:** they now have a fast unison stack, like the basic oscillators. One table is built per note, and every unison voice reads it at its own pitch and pan.

   32 unison voices, 4 notes, time per 5.33 ms block:

   | Module | Before | After |
   |---|---|---|
   | Spectral Osc | average 2.97 ms, p99 6.36 ms (dropouts) | average ~1.0 ms, p99 1.4-2.7 ms |
   | Additive | — | average ~1.0 ms |

   With the Additive's per-partial Spectral Detune engine active, that engine is the unison instead.
2. **Free vs Reset sounded the same**
   - **Cause:** an idle voice keeps its frozen phase, so continuing it sounded like a reset. Reset also drew new random unison phases on every note.
   - **Now:**
     - Reset gives the same start phases on every note (identical attacks).
     - Free gives a free-running oscillator caught at a random moment: a new random phase per note, for every unison voice.
     - Basic oscillators, Spectral Osc, Additive, unison stack and unison copies all behave this way.
   - **Supersaw** ignored Note Reset; it now honours it.
   - **Wavetable:** Unison Phase Reset now repeats exactly with Unison > 1.
   - **Unison copies on the very first note** now get the note-on.
   - **Test** (Tools/sg_test_oscfixes.cpp, two notes on one voice): Reset differs between the notes by -31 to -61 dB (the same attack); Free differs by +2 to +13 dB.
3. **Random button made sound sources very quiet**
   - For a sound source (audio out, no audio in), Random renders the module before and after.
   - If the new settings are more than 6 dB quieter, it re-rolls up to 7 times and keeps the loudest.
   - If the result is still quieter, it raises Level to match, up to 4×, within Level's range.
   - Code: UI/ModuleEditors.cpp. Not compiled here.

## Not reproduced
"Two notes while turning a pitch control, the right one plus a very high one."

Measured in the engine with 1 and 2 notes, unison 1/8/32, single and multi-threaded, sweeping Tune, Fine and Uni Detune every block, also with patch rebuilds mid-note, and with modulation amounts on the Pitch input:
- no extra high note in any engine render;
- the OscScope preview runs its own engine and has no audio path.

So the cause is likely in the plugin or UI layer. Details needed: which module, which control, how it is changed, and whether it also happens with Uni Voices = 1.

Regression: partialdetune, morphengine, partialfield, pluckmatch and antialias are ALL OK.

# V29.20 (part 2): sampler loop and metronome

1. **The first and last part of a looped or Infinite-play sample was cut.**
   - **Cause:** a forward loop crossfades by starting the next pass X early, which needs material before Loop Start. For a loop from the sample start (the usual case, and what Infinite preview uses) there is none:
     - **Warp player:** the jump was clamped to the start. Every pass lost X (at least 10 ms), and the first and last X were faded.
     - **Repitch:** the crossfade read silence before the sample, so the last part of every pass faded out.
   - **Fix:** the crossfade is limited to the pre-roll that exists. With none, the loop wraps exactly at Loop End: sample-accurate, no fades, exact length. Loops with pre-roll still crossfade as before.
2. **The editor metronome drifted against the sample.**
   - **Cause:** it ran on its own clock, started when the preview began. The shortened passes made it drift further.
   - **Fix:** the previewed sampler now reports the exact sample time of its note start and of every loop wrap. The processor restarts the click on beat 1 at that sample.
   - Code: SamplerNode::markPreviewSync, Engine::sampleCounterNow, PluginProcessor.

## Test (Tools/sg_test_samplerloop.cpp): ALL OK, Repitch and Warp
A 2 s click loop (beats every 0.5 s) played for 7 s:
- clicks stay within 0.04 ms of the 0.5 s grid;
- the end of each pass is at -0.1 dB (not faded);
- loop starts are reported at 0 / 2 / 4 / 6 s.

## Regressions
sg_test_sampler_v166, sg_test_sampler_warp and sg_test_stretch show the same failure lines before and after this change. Those failures were already there and are unrelated to this change.
