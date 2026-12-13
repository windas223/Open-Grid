# Open Grid v41 (cumulative drop-in: includes v38, v39 and v40)

## Fixes
1. **Crackle: an effect between per-voice modules** (e.g. Sampler -> Compressor -> ADSR VCA Out).
   - **Cause:** effects start as global modules. A global Compressor in the middle mixed every voice into each voice's ADSR one block late, so the envelopes cut the wrong audio.
   - **Fix:** such a module now runs per voice automatically, and a warning explains it. Modules that can only run globally keep a clearer "delayed by one block" warning.
2. **Crackle: voice stealing and retriggers.** This covers more notes than voices, Mono mode (including going back to a held note) and a new note on a voice that is still releasing.
   - A restarted voice now continues from where the old waveform was heading, and the difference fades out in about 4 ms.
   - **Measured** (2nd difference): steal 0.38 -> 0.026, Mono retrigger 0.31 -> 0.026, Compressor chain 0.82 -> 0.004.
3. **Warnings shown in the app and the VST3.**
   - A new warning appears in the status bar.
   - Click the warnings counter (bottom right) or the status dot to list all warnings, copy them or open the Debugger.
4. **Audition buttons in the full-screen editors:** a click now plays for 2 s, and holding plays until release.
   - **Before:** releasing the button, or even moving the mouse over it, cut the note at once.
   - **Applies to:** the Modern, Osc, Resynth, ResynthX, Wavetable, Resonator and Partial editors.
5. **PANEL: double code icon** fixed. A module card shows one `</>` icon for everything inside it.
6. **PANEL: component browser** (left side):
   - The mouse wheel scrolls the list again. Before, it was swallowed, so only the top part could be seen.
   - Component categories start open. Before, everything started collapsed.
   - Each tab (Components / Parameters / Layers) keeps its own search text. Before, a module name typed under Parameters left Components empty.

## Tests
- New: `sg_test_declick`.
- All 32 suites pass, and the stress test passes.

**Caveat:** the UI and Plugin files can't be compiled here because JUCE isn't available.
