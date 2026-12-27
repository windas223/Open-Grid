# V29.26
- Sampler Warp mode "One Shot (Spectral)": plays a one-shot as an instrument. Attack 1:1, then the spectral player freezes (0.03x) at the sustain point (envelope at half its peak) while the key is held; tail plays on release. Formants are kept, transients are on, there is no tempo sync and no loop. Test Tools/sg_test_oneshot.cpp: ALL OK (sustain held, attack corr 0.989, hold steady within 2.1 dB, +7 st ratio 1.507).
- 2x / half: also double or halve the warp markers. x2 adds midpoints only where neighbours are more than 2x the minimum gap apart (1/8 beat or 40 ms) and is capped at 4096 markers, so it stops by itself. /2 keeps every other marker and never goes below 2.

# V29.27: One Shot hybrid hold (Alchemy-style, inside the One Shot mode)
- When the sample loads, the analysis also models the sound at the sustain point: up to 512 partials (raised from 160 in V29.27b) (exact frequency, separate L/R level) plus a 40-band noise residual (SGHoldModel.h, header only).
- While a key is held, the note crossfades (150 ms, equal power) from the spectral player into that model. Pitch follows the key and formants are kept (partial levels follow the source's spectral envelope). The model has slow per-partial drift (Hold Motion). On release it fades back (250 ms) into the player, which plays the sample's real tail. The attack is still the original audio.
- New knobs in the "Hold" group (shown only in One Shot): Hold Resynth (0 = the V29.26 crawl, 1 = full resynthesis, default 1) and Hold Motion (default 0.3). Both are appended at the end of the parameter list, so old patches load unchanged.
- Tests: ALL OK. The hold is steady within 1.24 dB. The largest 20 ms level step at the handover is 1.44 dB. The attack correlation is 0.989. +7 semitones gives a ratio of 1.493. Worst case is about 10 % of one core per held voice with all 512 partials active; typical sounds use far fewer.

# V29.28
- Correction: Spectra X already had 1200 partial slots (its Partials knob goes to 1200). The 128-harmonic limit was in the older **Resynth** module, which now has 512 (`ResynthData::H`), with Harmonics 1..512 (default 512). Its wavetable synthesis keeps the CPU cost about the same. Old patches keep their saved Harmonics value.
  - Test: 55 Hz saw, 8–16 kHz balance against the source: Harmonics 128 gives -105.7 dB, 512 gives +0.2 dB.
- One Shot hold, new knobs in the Hold group:
  - Hold Point: 0 = automatic; otherwise the hold starts at 5..95 % of the sample. Models are pre-analysed on a 5 % grid.
  - Hold Partials: 8..512, keeps the loudest partials.
  - Hold Tilt: dB/oct around the fundamental.
  - Hold Odd/Even and Hold Stretch: per harmonic number, using the detected fundamental of the hold model.
- Tests (Tools/sg_test_hold28.cpp): ALL OK.
  - Odd/Even -1 takes even/odd energy from 2.8 to -51.8 dB.
  - 8 partials: 2–4 kHz goes from -17.5 to -55 dB.
  - Tilt -6: -36.8 dB.
  - Hold Point 60 %: held level 0.045 against 0.162 at the automatic point.
- Regressions: oneshot, samplerloop and the sampler suites are unchanged.

# V29.29: OG Model (resynthesis standard, step 1 + start of step 2)
- New Source/Core/SGModel.h (header only):
  - **Analysis:** one analysis per audio content, cached (in memory, last 16 samples). It produces three layers:
    - sines: up to 1024 concurrent tracked partials, harmonic and inharmonic, with L/R amplitude, born and ending smoothly;
    - noise: 64 bands, 30 Hz – 23.5 kHz, with short-frame time resolution and the long frame used for the low end;
    - transients: onsets, with the original audio replayed and pitched over the rebuild.
    It also stores a fundamental and a spectral envelope per frame.
  - **Player (shared engine):** any position, speed or pitch, formant keeping, a partial budget, tilt, odd/even, stretch, motion and freeze.
- Bench (Tools/sg_eval_ogmodel.cpp, same corpus and metrics as Spectra X's sg_eval_resynth):
  - OG Model: mean LSD 5.49 dB, SpecConv 0.332, playback about 1.4 % of one core per voice.
  - Spectra X today: LSD 5.12, SpecConv 0.395.
  - OG Model is better on mix, snare, hi-hat, flute and pluck spectral convergence. It is worse on the filter sweep, supersaw, white noise and piano.
- Migrated: the sampler One Shot hold now plays a frozen OG Model frame. Hold Point is now continuous (no 5 % grid). Tests sg_test_oneshot and sg_test_hold28: ALL OK. The sampler regressions are unchanged.
- Not done yet: moving Resynth and Spectra X onto the engine (rest of step 2), the macros and auto-setup (step 3), painting and multi-zone (step 4).

# V29.30: OG Model standard, steps 1–4 (part)
## Step 1: analysis accuracy (Tools/sg_eval_ogmodel.cpp; Spectra X itself measured with `sg_eval_resynth Synthesis=2`)
- Phase capture and phase-locked playback: at the original pitch and speed, partials follow the measured phases, so pulse-like waveforms keep their shape.
- Multi-resolution amplitudes: each partial's level is re-measured in a 21 ms frame inside the 85 ms analysis.
- The noise layer subtracts the partial lobes. Noise bands go up to 23.9 kHz, the low bands come from the long frame, and peaks shorter than 0.6 windows count as noise.
- Mean LSD / SpecConv on 15 sounds:

| Engine | Mean LSD | Mean SpecConv |
|---|---|---|
| Spectra X Tracked | 5.12 | 0.395 |
| OG Model (v29.29) | 5.49 | 0.332 |
| OG Model (now) | 4.66 | 0.269 |

- Better than Tracked on 10 of 15 sounds:
  - square 0.58 vs 1.34, FM bell 0.81 vs 1.15, pluck 1.30 vs 2.43, piano 0.84 vs 2.21;
  - bowed 5.81 vs 6.52, supersaw 6.33 vs 6.56, snare, hi-hat, white noise, mix 4.42 vs 6.10.
- Still worse on 5: filter sweep 6.89 vs 6.25 (the test signal has zipper clicks from the 64-sample coefficient steps), resonant noise sweep, flute, voice and whisper (all 0.1–0.6 dB).
## Step 2: modules on the shared engine
- Spectra X: Synthesis "OG Model". Mapped controls:
  - Tune / Fine / Root / Pitch Track, Position / Speed / Playback / Loop, Freeze;
  - Partials, Tonal, Noisiness, Transients, Formant / Formant Shift;
  - Brightness = tilt, Stretch, Drift = motion, Attack / Release, Level.
- Still Tracked/Harmonic only: Neural / Latent / Morph A/B, Unison / Detune / Stereo, LUT, Field, Blur, Harmonic Lock.
- Resynth: Mode "OG Model". Harmonics becomes the partial budget; Brightness, Stretch, Odd/Even, Formant and Pitch Track are mapped.
- Sampler One Shot hold already used it (V29.29).
## Step 3: macros and automatic setup
- Spectra X new params: Tone/Noise (-1..1), Real/Synthetic (0..1), Hold (Off / Hold / Freeze).
- Dropping or loading audio in the editor: Spectra X gets Synthesis = OG Model. A one-shot gets Hold + One-shot playback; a sustained sound gets Loop. Resynth gets Mode = OG Model.
## Step 4: painting (part)
- Paint / Erase / Clear paint tools in the Spectra X editor. The paint layer is a gain map of 512 time columns × 64 bands, applied to the partials and the noise, and saved with the patch. The first stroke switches Spectra X to OG Model.
- Multi-zone tracking is not done yet.
## Tests
- Tools/sg_test_ogmodel.cpp: ALL OK.
  - Cache hit: 0.16 ms against 93 ms for a full analysis.
  - Formants kept at +12 st.
  - Freeze steady within 0.01 dB.
  - Resynth and Spectra X OG Model play at the key's pitch.
  - Auto setup + Hold sustains.
  - Tone/Noise +1 removes the partials.
  - Paint erase: -91 dB at the painted partial, its neighbour unchanged.
- sg_test_resynthx: ALL PASS. oneshot, hold28, samplerloop and the sampler suites are unchanged.
- UI (ResynthXEditor paint tools and the ModuleEditors auto setup) is brace-checked only: not compiled here.

# V29.31
- **Multi-zone tracking:** the OG Model splits a played phrase into zones (onset to next onset, mostly voiced, with a median pitch per zone). Spectra X "Zones" On: each note starts in the zone nearest the key and is pitched from that zone's note. It holds at the zone end while the key is down.
  - Test: a 3-note phrase gives zones 57.0 / 64.0 / 69.0. Key 64 plays at 328.1 Hz (expected 329.6), key 66 at 372.1 Hz (expected 370.0).
- **Neural / Latent / Drift / Morph A/B now work in Synthesis = OG Model.** The net's per-band timbre gains, pitch offset and transient gain (`aspects()`) are applied to the shared engine: partials by source band, noise by band.
  - Test: Latent X -1 / 0 / +1 gives a spectral centroid of 663 / 788 / 871 Hz. Morph to a dark B moves it from 788 to 264 Hz.
- **Unison / Detune / Stereo in OG Model:** up to 4 players per voice, ±Detune × 35 cents, equal-power spread; the original attack plays once.
  - Test: side/mid 0.004 with 1 voice, 0.719 with 3.
- Still Tracked/Harmonic only: LUT, Field, Blur, Harmonic Lock, Morph Mode "Partials (glide)".
- **Gap on the 5 sounds:** the noise-split tuning sweep gained only 0.02 dB. Current figures, OG Model against Tracked:
  - filter sweep 6.89 vs 6.25;
  - resonant noise sweep 6.38 vs 6.07;
  - flute 5.94 vs 5.70;
  - voice 6.63 vs 6.58;
  - whisper 6.44 vs 6.15.
  Overall: OG Model 4.64 / 0.264, Tracked 5.12 / 0.395.
- Tests: sg_test_ogmodel, sg_test_resynthx, oneshot, hold28 and samplerloop all pass.

# V29.32: the rest of Spectra X on the OG Model; OG Model is the default
- **New controls on the OG Model engine,** through a per-partial hook (harmonic number, output Hz, level → gain, Hz factor):
  - Blur: level smearing; 70 % rise at 45 ms with Blur 1, against 0 ms with it off.
  - Harmonic Lock: a stretched 10th partial goes from 2285 to 2200 Hz.
  - Spectral LUT: all presets plus Custom, with Amount, Freq Offset and Level Offset; Smile EQ changes a partial by up to 3.2 dB.
  - Partial Field: the amp LFO gives 39.5 dB of level movement.
  Noisiness now also scales each partial's own noise part.
- **Per-partial noisiness (bandwidth enhancement):** implemented in the engine (noise-modulated sines) and in the analysis, but the analysis part is OFF. It made the bench worse: mean LSD 4.95, or 4.74 with a 50 % threshold, against 4.64. A piano hammer and a hi-hat over a pad leaked into the partials.
- **Adaptive windows for fast sweeps:** not done. The filter-sweep gap stays.
- **Default:** a new Spectra X now uses Synthesis = OG Model. Saved patches keep their setting.
  - Tracked / Harmonic stay as a fallback for images (no audio, so no OG Model) and for Morph Mode "Partials (glide)", the only control still not on the OG engine.
  - sg_test_resynthx pins Tracked, since it tests that engine.
- **Bench:** Spectra X default (OG Model + neural) mean LSD 4.62 / SpecConv 0.261, against Tracked 5.12 / 0.395.
- Tests: sg_test_ogmodel (LUT / Field / Blur / Lock added), sg_test_resynthx, oneshot, hold28 and samplerloop all pass.

# V29.33: intelligent noise layer (no noise-dominated output)
- **Analysis gate (SGModel.h).** A band's residual is kept as noise only when:
  - it stands well above the partial energy around that band (soft gate from -24 to -16 dB residual/partials) — below that it is only modelling error / lobe leakage;
  - it is persistent: present in at least 2 of ±2 frames. Lone bursts are dropped; attacks are carried by the transient layer.
- **Whole-sound switch:** a sound whose gated noise is under 0.1 % of its energy gets `noiseless = true`. The layer is off, costs no CPU and adds no hiss.
- **Playback noise guard:** on a mostly tonal sound (noise share < 50 %), the noise is scaled by the share of partial energy that survives the pitch (Nyquist, formant envelope, budget, shaping). High notes can't leave only noise. The user's own Tonal / Tone-Noise setting is not counted.
- **Bench, mean LSD (lower is better):** 4.64 → 4.54 (Spectra X default 4.52).
  - Big gains: pluck 1.31 → 0.52, piano 0.84 → 0.50, FM bell 0.81 → 0.46, square 0.58 → 0.44.
  - Small losses: flute 5.94 → 6.01, bowed 5.81 → 6.01 (soft breath / bow noise under strong partials is gated more).
- **Tests:**
  - noise layer OFF for a pluck, ON for white noise (94.9 %) and for saw + soft noise (0.9 %);
  - 5 octaves up, the noise/total ratio stays at 0.064 (0.076 at the root);
  - all suites pass (ogmodel, resynthx, oneshot, hold28, samplerloop).

# V29.34: engine upgrade after a 2025-2026 research pass (OG Model, Spectra X, stretch engine)
Originals: `Backup_Engines_2026-12-12`. Files: SGModel.h, SGResynthX.h / .cpp, SGStretch.cpp (shared by the app and the VST3).
- **Attack replay on the playback clock (SGModel.h).** The replayed original attack started with the 64-sample block (and 2 ms late at note start), so it ran up to 64 samples off the rebuild. It is now placed to the sample. This, not the window length, was the filter-sweep gap (40 onsets in that sound): 6.88 -> 1.73 dB.
- **Phase hand-over.** Just before a replayed attack fades out, every partial takes the phase the original has at the replay position. Re-pitched test notes in a prototype: mean level dip after the attack -3.0 -> -0.5 dB.
- **Partial analysis with the distribution derivative method, order 2.** Frequency, level and phase at the exact frame centre. Square 0.44 -> 0.19 dB, FM bell 0.46 -> 0.20 dB.
- **Window chosen per sound.** Dense sounds with few onsets are tried with a 171 ms window on an excerpt, played back and compared with the source; the better window is kept. Supersaw chord 6.25 -> 5.47 dB. The other bench sounds keep 85 ms.
- **Spectra X, OG Model: the net's attack gain works again.** It was overwritten by the Transients knob.
- **Morph Mode "Partials (glide)" on the OG Model.** Partials are paired by one-dimensional partial optimal transport relative to the fundamentals, and glide in pitch and level. Unpaired ones fade, B's own partials and noise come in, and A's original attacks fade with the morph (B's attacks are not replayed). Test tones: 400 Hz glides to 460 Hz, 600 to 720 Hz, at B's levels.
- **Stretch engine: glide-aware partials.** The same derivative method, used only where a partial moves by more than one window bin, so steady partials keep the previous estimate. Error against ideally stretched gliding / vibrato tones at 1.5x, 2x and 4x: 0.232 -> 0.058 on average. The analysis cache version is 76, so samples are analysed again once.
- **Bench:** OG Model mean LSD 4.54 -> 4.03 dB, SpecConv 0.264 -> 0.215. Spectra X default 4.52 -> 4.01 dB.
- **Metric floor:** two takes of white noise score 6.0 dB against each other, so whisper, white noise and breathy sounds at 6.0-6.5 dB have little left to gain on this metric.
- **Cost:** OG Model analysis is about 2 to 4 times slower (it runs in the background).
- **Tests:** ogmodel, resynthx, oneshot, hold28, samplerloop, sampler_v166, groove and morphengine pass. sg_test_stretch (5 checks) and sg_test_sampler_warp (4 checks) fail, with the same checks failing before this upgrade (beat position, loop and speed-change smoothness, 1 kHz purity at 0.5x / 0.25x).
- **sg_eval_stretch, before -> after:** drum attack ratio x2 -3.7 -> -3.3, x4 -7.4 -> -4.9, x8 -8.7 -> -5.2 dB (higher is sharper). Pre-echo x2 -22.2 -> -23.4 and x8 -12.0 -> -12.6 dB (better), x4 -15.9 -> -14.8 dB (worse). In the warp runs pre-echo without moved markers is 1.0 to 1.4 dB worse. Whistle 0.4 to 0.7 dB lower. Pad spectrum error 0.30 -> 0.36 dB (slightly worse).
- **Build:** the Release app and VST3 compile and link with these files. Not yet checked by ear or in a host.

# V29.35: Filter category rewritten (Spectral Filter untouched)
Originals: `Backup_Filters_2026-12-12`. New shared core: `Source/Core/SGAnalogFilters.h` (used by the app and the VST3).
- **Research used.**
  - Oyama, DAFx26 paper 29 (https://dafx26.mit.edu/assets/papers/DAFx26_paper_29.pdf): a transistor ladder needs a tanh in every stage. One tanh at the input, as the old Ladder had, is several times further from the circuit.
  - McClellan, DAFx26 paper 28 (https://dafx26.mit.edu/assets/papers/DAFx26_paper_28.pdf): how much feedback keeps ladder and diode ladder stable while the cutoff moves. Fast resonance moves above that limit glide over 2 ms.
  - Vicanek, matched second-order digital filters: EQ curves without cramping in the top octave.
- **Circuits.** Transistor ladder, diode ladder, OTA cascade, OTA / CMOS state variable, Sallen-Key, RC with diodes, saturating RLC, bridged-T and a triode stage. Each is solved per sample (trapezoidal rule, Newton), in double precision, left and right together.
- **SVF Filter:** new Character (Analog, Clean) and Quality (Normal, HQ 2x, Ultra 8x). **Analog Filter:** new models Transistor Ladder, OTA Cascade and CMOS SVF, and Quality (2x, 4x, 8x).
- **Universal Filter:** all 40 character filters and the 5 lab filters rewritten. The engine menu is grouped: analog circuits, clean and EQ, resonators / combs / formants, phase, adaptive and experimental.
- **Ladder, Comb, Formant, Allpass, 1-Pole, DC Blocker, EQ Band, Biquad, Tilt EQ, Dynamic EQ, TPT Filter** rewritten. Linear Phase EQ follows the analog curves; Band Split and M/S Band Split run in double precision; Pro EQ only got the new Drive.
- **Drive** is oversampled in every module and no longer clicks when turned.
- **Patches.** Module IDs, parameter names, defaults, ports and cables are unchanged; new parameters are added at the end. The sound does change:
  - SVF patches load with Character = Analog. Set it to Clean for the linear sound.
  - Resonance is stronger in the upper part of the knob (Q 10 at 0.8 on the state variable filters).
  - Levels moved on some character filters. Louder by 10 dB or more, because they were very quiet: Flux Mesh, Spectral Habitat, Acid Current, Diffusion Bloom, Morphogenic Bloom, Cascade Atlas. Quieter: Logic Venom (12 dB), Mobius Orbit (7 dB).
- **Measured, old to new** (48 kHz, 2.5 kHz tone, Drive +12 dB, aliasing below the tone): Silk Current 28 to 124 dB, Logic Venom 23 to 120, Celestial Current 27 to 124, Amber Loop 31 to 122, 1-Pole 68 to 124, EQ Band 53 to 123. CPU per stereo sample: Celestial Current 3200 to 230 ns, Acid Current 6500 to 290 ns. SVF (20 to 130 ns) and Analog Filter (50 to 130 ns) cost more than before.
- **Still not clean:** Orbit Fold, Cellular Bloom and Rank Tide add inharmonic content by design.
- **Script draft of the SVF** now has the right modes; it is the linear filter, the Analog circuit is only in the module.

# V29.36: Shaper category rewritten, new Circuit Distortion
Originals: `Backup_Shapers_2026-12-12`. New shared core: `Source/Core/SGAnalogShapers.h` (used by the app and the VST3).
- **Research used.**
  - Gabrielli and Squartini, DAFx25 paper 30 (https://dafx25.dii.univpm.it/wp-content/uploads/2025/09/DAFx25_paper_30.pdf): antiderivative antialiasing (ADAA) from tables.
  - PolyADAA, DAFx26 paper 47 (https://dafx26.mit.edu/assets/papers/DAFx26_paper_47.pdf), and Giampiccolo, DAFx26 paper 24 (https://dafx26.mit.edu/assets/papers/DAFx26_paper_24.pdf).
  - Chowdhury, DAFx 2019 (https://www.dafx.de/paper-archive/2019/DAFx2019_paper_3.pdf): tape magnetisation. No newer tape paper was found.
- **Method.** Second-order ADAA now runs inside the 2x / 4x / 8x oversampling. The last filter makes up for its treble loss, so the response stays flat. The dry signal takes the same path. ADAA (1x) keeps its older three-point form: the new form kept more treble but aliased more.
- **Circuit Distortion** (`circuit_dist`, new): Diode Clipper, Overdrive, MOSFET / Germanium, Tube Stage, Tape, Transformer. It is also an engine of the Universal Distortion, whose engine menu is now grouped.
- **New parameters**, added at the end: Wavefolder Model (Sine, Buchla 259, Lockhart x4, Triangle), Bit Crusher Steps (Band-limited, Classic), Harmonics Quality (HQ 4x, Normal), Rhythmic Gain Smooth.
- **Patches.** Module IDs, existing parameter names and cables are unchanged. What can sound different:
  - Bias now works with every Distortion model. It did nothing in several of them, so an old patch with a forgotten Bias changes.
  - Bit Crusher loads with Steps = Band-limited, 16 samples late. Set it to Classic for the old sound.
  - Harmonics loads with HQ 4x, about 5 samples late.
  - Levels moved by 0.2 dB or less.
  - The delay of the oversampled shapers is now reported to the host.
- **Measured, old to new** (48 kHz, 7.5 kHz tone, Drive +18 dB, aliasing relative to the tone): Hard Clip 8x -49 to -109 dB, Tanh 2x -26 to -54, Waveshaper -55 to -108, Harmonics -5 to -95, Shape Filter Hard Clip -50 to -109.
- **CPU** (stereo, % of one core): Distortion 2x 0.95 to 0.8, 8x 2.0 to 2.4; Harmonics 0.15 to 0.8; Shape Filter 8x 2.5-3.5 to 3.5-5 (Bit Crush 5.6, Chaos 8); Circuit Distortion 2 to 4.5 at HQ 4x.
- **Still not clean:** the Circuit Distortion at very high Drive, ADAA (1x) with folding, and the Crush and Chaos shapes, which are rough by design.


# BPM detector: public tempo-rank weights (2026-12-13)
The last step of the BPM detector (Source/Core/SGTempoRank.h: which multiple of the detected pulse is the tempo) is a
linear scorer over candidate tempi. Its weights now come in two sets:
- **Public, in the repository** (`SGTempoRankWeights.inc`): trained on generated material only, no recorded or
  third-party audio. 1413 sample-pack-style loops in 220 generated packs (20 genres, 1-16 bars; drums, tops,
  percussion, bass, chords, arps, leads, pads, full mixes) built from synthesised one-shots; 120 generated songs
  (30-80 s with intro, build-up, drop, break, outro, lead-in silence and fade-outs); 518 Tools/beatnet/gen_data clips;
  480 straight / swung / triplet drum loops; two random off-grid crops of every clip longer than 6 s. One-shots carry
  no tempo, so they are the sound sources of the loops and songs, not ranker targets.
- **Private, local only** (`SGTempoRankWeights.private.inc`, git-ignored): the earlier weights trained partly on a
  commercial sample library. SGTempoRank.h uses this file when it exists; `SG_TEMPO_RANK_PUBLIC` forces the public set.
  The analysis cache version includes which set is built in, so an analysis made with the other set is not reused.

Measured, exact tempo (within 2 %), neural + DSP, 378 labelled real loops from a commercial library used only for
evaluation (none of it in the public training data):
| weights | exact | incl. octave |
|---|---|---|
| no ranker (V29.8 trackers) | 69.0 % | 75.1 % |
| private, held-out packs (5-fold) | 80.7 % | 87.0 % |
| private, as shipped locally (in-sample) | 81.0 % | 87.0 % |
| **public, generated data only** | **81.0 %** | **86.8 %** |
Drum loops 75.9 % (private 77.6 %), other loops 88.7 % (private 86.0 %). Synthetic 5-fold CV (held-out generated
packs): drum loops 94.6 %, gen_data music 90.1 %, pack loops 77.9 %, songs 76.7 %.
Generated music (gen_data seed 4242, 101 steady clips): tempo exact 89.1 % (private 91.1 %), beat F 0.947 (0.954).
sg_test_groove ALL OK; sg_test_stretch and sg_test_sampler_warp fail exactly the same checks with either set.