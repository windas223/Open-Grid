# Open Grid V29.17: Morph Engine (phases 1 + 2 of the Alchemy + Morphine plan)

A new module: **Spectral > Morph Engine**. Code is in Source/Core/SGMorphEngine.h/.cpp; the right-click menu hooks are in GridCanvas.cpp.

## Limits removed

| | Alchemy | Morphine | Morph Engine |
|---|---|---|---|
| Sources | 4 | 4 | any number (up to 1024) |
| Partials | — | 128 | up to 1024 per source |
| Morph | XY over 4 corners | square over 4 | 2D plane; each source placed anywhere; smooth inverse-distance weights with Sharpness |
| Element morph | yes | no | separate planes for Timbre, Freq and Noise (Link makes them follow Timbre) |
| Frequency morph | crossfade-like | crossfade | each partial glides (geometric mean of the ratios); inharmonic partials move instead of fading |
| Time | per source | breakpoints | each source plays its own timeline: One Shot / Loop / Freeze, Speed, Position, Absolute or Common Length |
| Unison | VA-style | PWM filters | per-partial Spectral Detune / Additive Unison (V29.16 engine) |

## Sources (right-click the module)
- **Add source from audio:** resynthesis with the Spectra X partial tracker. It produces partial timelines with frequency ratio and amplitude for each partial, at about 100 frames per second, plus 32 noise bands.
- **Add waveform source:** Saw, Square, Triangle, Sine, Organ, Bell (inharmonic), Vowel A, Vowel O.
- **Remove source.**
- Sources are saved with the patch. New sources are placed on a spiral; moveSource() exists, but there is no pad UI yet.

## Tests (Tools/sg_test_morphengine.cpp): ALL OK
- **Saw corner:** h2 is -6.2 dB and h5 is -15.2 dB relative to h1 (an ideal saw gives -6 and -14).
- **Frequency morph** halfway between partial 2 at 2.0× and partial 2 at 2.76×:
  - one peak at 515.6 Hz, where the geometric mean is 516.9 Hz;
  - nothing left at either source frequency (below -90 dB).
- **Resynthesised darkening tone:** the spectral centroid goes 310 -> 264 Hz in the source and 309 -> 261 Hz in the engine.
- **Save/load:** energy matches within 1%.
- **CPU:** one note at C3 costs 2.6% of a core; with 4-voice unison it costs 8.7%.
- **V29.16 tests:** still ALL OK. The partial cap was raised to 1024.

## Not done yet (the next phases)
- Morph pad / timeline editor UI.
- Marker-based alignment of the sources' attacks.
- Per-partial modulation field (envelopes and LFOs over harmonic × time).
- Resonator bank.
- Keyboard and velocity zones.
- Partials kept at the pitch they had in the recording. Today they follow the played note, which flattens any melody in the recording.
