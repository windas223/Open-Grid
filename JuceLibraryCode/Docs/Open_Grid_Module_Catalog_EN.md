# Open Grid Built-in Module Catalog

**Purpose:** handoff reference for an AI assistant working on Open Grid modules. Names, IDs, categories and descriptions below are extracted from the current source tree in the repository root on 2026-11-27. Descriptions preserve the source help text where practical; several descriptions are lightly condensed for readability.

**Catalog records included:** 228 built-in registrations, including entries flagged in source as hidden/compatibility. The in-app browser may show fewer results because it filters hidden modules. Installed VST3 plug-ins, user scripts/C++ modules, and saved macros are user-specific and are not part of this fixed built-in catalog.

The `ID` is the stable module type identifier used by patches and registration code. `Source` points to the implementation/registration file; inspect that file for actual DSP, ports, parameters, lifecycle, serialization and UI details. The description alone is not an implementation contract.


## I/O

| Module | ID | Description | Source |
|---|---|---|---|
| **Audio In** | `audio_in` | Host audio input (stereo). Use for effect patches. | [SGModulesBasic.cpp:617](Source/Core/SGModulesBasic.cpp) |
| **Audio Out** | `audio_out` | Final stereo output. Per-voice signals are summed. | [SGModulesBasic.cpp:624](Source/Core/SGModulesBasic.cpp) |
| **Macro Control** | `macro` | Reads one of the 1024 host-automatable macros (tip: right-click any knob > Map to macro is quicker). | [SGModulesBasic.cpp:637](Source/Core/SGModulesBasic.cpp) |
| **Macro In** | `group_in` | An input port of the Macro it is inside. Name it with Rename; order follows the vertical position. | [SGModulesV8.cpp:277](Source/Core/SGModulesV8.cpp) |
| **Macro Out** | `group_out` | An output port of the Macro it is inside. Name it with Rename; order follows the vertical position. | [SGModulesV8.cpp:281](Source/Core/SGModulesV8.cpp) |
| **Sidechain In** | `sidechain_in` | Host sidechain bus input. | [SGModulesBasic.cpp:614](Source/Core/SGModulesBasic.cpp) |
| **Transport** | `transport` | Host tempo and song position. | [SGModulesBasic.cpp:644](Source/Core/SGModulesBasic.cpp) |

## Note

| Module | ID | Description | Source |
|---|---|---|---|
| **Glide** | `glide` | Classic portamento with one knob: put it between the note pitch and the oscillators. Each voice slides from its previous note; 0 ms = off. | [SGModulesCore6.cpp:926](Source/Core/SGModulesCore6.cpp) |
| **MIDI CC In** | `midi_cc_in` | Any MIDI controller (0-127) as a signal: Value (smoothed, 0..1 or -1..1), Gate (on at 64 and above - sustain-style switches) and a Trigger every time a new value arrives. Channel Any or 1-16. Tip: right-click any knob > MIDI Learn maps a CC straight to it. | [SGModulesV17.cpp:287](Source/Core/SGModulesV17.cpp) |
| **MIDI Ctrl Out** | `midi_ctrl_out` | Sends a signal to the host as MIDI: Control Change (Value 0..1 -> 0-127), Pitch Bend (-1..1, 14 bit), Channel Pressure (0..1) or Program Change (Value = program number). Only changes are sent, at most once per Interval. Runs post-voice (one stream). | [SGModulesV17.cpp:302](Source/Core/SGModulesV17.cpp) |
| **MIDI Out** | `midi_out` | Sends notes to the host: each voice's Gate starts / ends a note at its Pitch with its Velocity. Use the grid as a MIDI effect (Patch > Mode > Note FX): transpose, chords with Voice Stack, generative melodies, arps... | [SGModulesV8.cpp:294](Source/Core/SGModulesV8.cpp) |
| **MPE** | `mpe` | MPE / per-note expression: pitch (with per-note bend), bend, pressure (Z), slide (Y, CC74), strike (velocity), lift (release velocity) and gate per voice. Enable MPE in Patch > MPE (or it switches on automatically when the controller sends its MPE setup). | [SGModulesV5.cpp:670](Source/Core/SGModulesV5.cpp) |
| **Note In** | `note_in` | Per-voice note data: pitch, gate, velocity, expression. | [SGModulesBasic.cpp:630](Source/Core/SGModulesBasic.cpp) |
| **Program In** | `midi_program_in` | MIDI Program Change: Program (0-127), Norm (0..1) and a Trigger when a program change arrives. Drive a Switch / Router / XFade with it to change sounds from the host or a controller. | [SGModulesV17.cpp:295](Source/Core/SGModulesV17.cpp) |
| **Scale Quantize** | `scale_quant` | Snaps pitch to a scale. | [SGModulesBasic.cpp:738](Source/Core/SGModulesBasic.cpp) |
| **Sequencer** | `sequencer` | Modern step sequencer / arpeggiator with a piano-roll pattern (double-click). Per-note velocity, probability, ratchets and slide; swing, 5 play directions, scale lock, chords and strum, humanize, octave jumps. Play modes: host transport, free run, hold-keys (transpose by key) and arpeggiate held keys. Drives the grid's voices and/or sends MIDI to hosted plugins. Drag MIDI in and out. | [SGModulesSeq.cpp:401](Source/Core/SGModulesSeq.cpp) |
| **Transpose** | `transpose` | Shifts pitch by octave / semitone / cents. | [SGModulesBasic.cpp:734](Source/Core/SGModulesBasic.cpp) |
| **Voice Select** | `voice_select` | Passes its input only in one voice: Voice # (engine voice index), the Newest note, or Stack index (Voice Stack). Sum it into a post-voice module to read a single voice; Active is 1 in the selected voice. | [SGModulesV18.cpp:1049](Source/Core/SGModulesV18.cpp) |
| **Voice Stack** | `voice_stack` | Unison as part of the engine: every note plays 'Voices' voices. Outputs which stacked voice this is (Index 0..N-1), its Spread (-1..1, use it for detune, pan, filter, phase...), a detuned Pitch and a Pan value. | [SGModulesV8.cpp:286](Source/Core/SGModulesV8.cpp) |

## Phase

| Module | ID | Description | Source |
|---|---|---|---|
| **Phasor** | `phasor` | Ramp 0..1 at the given pitch: the phase source for phase-driven modules. | [SGModulesMod.cpp:608](Source/Core/SGModulesMod.cpp) |
| **Tempo Phasor** | `tempo_phasor` | Phase locked to host song position. | [SGModulesMod.cpp:612](Source/Core/SGModulesMod.cpp) |

## Oscillator

| Module | ID | Description | Source |
|---|---|---|---|
| **Chaos Osc** | `chaos_osc` | Chaotic oscillator: a dynamical system solved every sample and time-scaled to the note. Van der Pol: sine -> relaxation buzz (pitched). Rossler: clean at low Chaos, period doubling, then chaos. Lorenz: the butterfly - rough, unstable (Out Z = the pitched rotation). Chua: double scroll circuit. Duffing: a driven double well that locks to the note, then breaks into chaos. Character = the system's second parameter, Out = which variable you hear. | [SGModulesV24.cpp:754](Source/Core/SGModulesV24.cpp) |
| **Complex Osc** | `complex_osc` | West-coast complex oscillator: a principal oscillator (sine > triangle > square) through a 5-cell west-coast wavefolder (Timbre / Symmetry / Order), modulated by a second oscillator (ratio, free or LFO range) via exponential or linear through-zero FM, AM, timbre modulation and hard sync. Built-in 292-style vactrol low-pass gate (VCA / LPF / combo) driven by the Gate input. 4x oversampled. | [SGModulesV4.cpp:273](Source/Core/SGModulesV4.cpp) |
| **Cross Mod** | `crossmod` | Two oscillators modulating each other (2x oversampled): FM A>B, FM B>A, cross FM, cross PM, ring, AM, hard sync, sync + FM. Outputs the result plus both raw oscillators. | [SGModulesSeq.cpp:419](Source/Core/SGModulesSeq.cpp) |
| **Feedback FM** | `feedback_fm` | Self-feedback FM oscillator: the sine modulates its own phase. Feedback 0 = sine, 1 = bright saw (1 radian), above = growl, then noise. Shape Square feeds back the rectified output for a hollow square. A second operator (Ratio, Index) with its own feedback modulates it for metallic, bell and bass tones. 4x oversampled by default. | [SGModulesV24.cpp:729](Source/Core/SGModulesV24.cpp) |
| **FM Operator** | `fm_op` | Sine operator with ratio, PM index and self-feedback. Chain several for FM synthesis. | [SGModulesOsc.cpp:856](Source/Core/SGModulesOsc.cpp) |
| **FM3** | `fm3` | Alias-free 3-operator FM: 7 algorithms, phase / linear through-zero / exponential FM, 6 waveforms per operator, per-op feedback and up to 4x oversampling with half-band decimation. | [SGModulesExt.cpp:1806](Source/Core/SGModulesExt.cpp) |
| **Loop Osc** | `loop_osc` | Feedback waveguide oscillator: a delay loop tuned to the note (exact pitch: the loop filters are compensated). Pluck = noise burst through a pick-position comb (strings, harps), Bow = friction against the bow while the gate is held (cello-like sustain), Breath = gated noise exciting the loop (whistles, flutes, wind), Self = the loop feeds back above unity and saturates (screaming, singing feedback; Drive = harder). Decay = ring time, Damping = darker loop, Stiffness = dispersion (piano / bell-like stretched partials). Exciter input = any audio. | [SGModulesV24.cpp:739](Source/Core/SGModulesV24.cpp) |
| **Macro Osc** | `macro_osc` | 16-engine macro oscillator: Virtual Analog, Waveshaper, 2-Op FM, Formant, Harmonic, Wavetable, Chords, Vowel, Swarm, Filtered Noise, Particles, String, Modal, Bass Drum, Snare and Hi-Hat. Three macro controls (Harmonics, Timbre, Morph) shape every engine; the Gate strikes the percussive engines and the low-pass gate. Out + Aux outputs. | [SGModulesV16.cpp:1003](Source/Core/SGModulesV16.cpp) |
| **ML Osc** | `ml_osc` | Neural oscillator: drop audio or an image to train a timbre model, then play it from MIDI Pitch / Gate. Position, Speed, Morph, Latent X/Y, Formant Shift, Neural amount, Drift, Stretch and Brightness have modulation ports. Double-click to open the model, partial and latent editor. | [SGResynthX.cpp:1388](Source/Core/SGResynthX.cpp) |
| **Modal** | `modal` | Modal synthesis: a bank of up to 64 tuned resonators modelling 8 materials (string, beam, plate, membrane, bell, tube, marimba, glass). Excite it with impulse, mallet, noise burst, bow or any audio on the Exciter input. | [SGModulesExt.cpp:1791](Source/Core/SGModulesExt.cpp) |
| **Noise** | `noise` | White / pink / brown / crackle noise. | [SGModulesOsc.cpp:828](Source/Core/SGModulesOsc.cpp) |
| **Phase Distortion** | `phase_dist` | Phase distortion oscillator: 8 waves + a drawn Custom wave, alternating wave pairs, DCW, 2x oversampling, and two Mutators in series (FM Linear, Osc Sync, PW-Orig, PW-Squeeze, PW-Warp, Harmonic, Phase Dist, WaveStack). | [SGModulesOsc.cpp:832](Source/Core/SGModulesOsc.cpp) |
| **Phase Shaper** | `phase_shaper` | Vector phase shaping: a sine whose phase is bent at a movable point. D = where in the cycle the bend sits, V = how many cycles are squeezed in before it. V = 0.5, D = 0.5: pure sine; V above 1 grows a formant-like resonance (vocal, nasal, sync-like sweeps without sync); D near the edges = buzzy pulses. Both are smooth to modulate. Quality = internal oversampling. | [SGModulesV24.cpp:719](Source/Core/SGModulesV24.cpp) |
| **Pluck** | `karplus` | Karplus-Strong string: internal noise burst or external exciter. | [SGModulesOsc.cpp:864](Source/Core/SGModulesOsc.cpp) |
| **Pulsar** | `pulsar` | Pulsar synthesis: every period fires a short pulsaret - Cycles periods of the formant frequency under a window - followed by silence. The pitch sets the pulse rate, the formant sets the resonance (fixed Hz = vocal / talking, Ratio = follows the note). Formant 2 adds a second resonance. Mask skips pulses at random: rhythms at low rates, rough and breathy at audio rates. | [SGModulesV24.cpp:791](Source/Core/SGModulesV24.cpp) |
| **Pulse** | `pulse` | Band-limited pulse with PWM and an editable drawn-wave source. | [SGModulesOsc.cpp:801](Source/Core/SGModulesOsc.cpp) |
| **Resonator** | `resonator` | Modal synthesis with up to 512 modes per body. A mallet, filtered noise and the audio input excite resonating bodies including string, beam, bell, membrane, plate, drumhead, vibraphone and marimba. Run body A or B alone, in parallel, in series or coupled. Double-click for the body editor. | [SGResonator.cpp:561](Source/Core/SGResonator.cpp) |
| **Sampler** | `sampler` | Multi-mode sample player: key tracking with root note, start/end, forward or ping-pong loop with equal-power crossfade, reverse, linear/cubic/8-tap sinc interpolation, declick envelope and through-zero FM. Drop an audio file on it or double-click. WARP = Stretch: gapless, frameless time stretching (partials as oscillators + a psychoacoustic filterbank for noise and attacks): pitch and time independent, Speed or Sync to the host tempo from the sample-accurate BPM detector, formants kept on request, attacks stay sharp. At 1:1 it plays the file itself, bit for bit. ENGINES: Sample, Fragments (granular) and Cycles (single cycles as a wavetable). SLICE to keys by onsets, beat grid or equal parts. CHARACTER: clean or vintage repitch (SP 12-bit, 8-bit, tape). Root key detection, loop release, bell filter. | [SGModulesExt.cpp:1828](Source/Core/SGModulesExt.cpp) |
| **Saw** | `saw` | Band-limited sawtooth with an editable drawn-wave source. | [SGModulesOsc.cpp:800](Source/Core/SGModulesOsc.cpp) |
| **Scanned** | `scanned` | Scanned synthesis: a ring of 64 masses and springs is struck on each note (Shape, Width) and left to vibrate slowly; its shape is the waveform, so the timbre moves physically. Stiffness = how fast waves travel round the ring, Damping = how fast it settles, Centering = pull back to rest, Speed = physics rate (evolution speed), Excite = keeps pushing toward the shape while the gate is held, Force input = push it with any signal. Played additively up to Nyquist: no aliasing at any pitch. | [SGModulesV24.cpp:777](Source/Core/SGModulesV24.cpp) |
| **Sine** | `sine` | Pure sine oscillator with phase modulation input and an editable drawn-wave source. | [SGModulesOsc.cpp:799](Source/Core/SGModulesOsc.cpp) |
| **Super Saw** | `supersaw` | 7 detuned saws with stereo spread. | [SGModulesOsc.cpp:820](Source/Core/SGModulesOsc.cpp) |
| **Triangle** | `triangle` | Band-limited triangle with an editable drawn-wave source. | [SGModulesOsc.cpp:802](Source/Core/SGModulesOsc.cpp) |
| **Vector Synth** | `vector_synth` | Vector synthesis: four wavetable sources at the corners of a diamond (A left, B top, C right, D bottom) are mixed by the joystick position. A vector envelope moves the position along a path of 5 points (P0 -> P4, looping P1..P4). Drag the dot on the module, or the path points in the editor (double-click). | [SGModulesV16.cpp:974](Source/Core/SGModulesV16.cpp) |
| **Wave Terrain** | `wave_terrain` | Wave terrain synthesis: an elliptical orbit is traced over a 2D surface once per period and the height is the waveform. Terrains: Ripple, Egg Crate, Saddle, Spiral, Peaks, Chebyshev. Radius = brightness, Centre X / Y = where on the surface, Ellipse and Rotation = orbit shape, Warp = surface detail. Every knob morphs smoothly - modulate them for evolving tones. | [SGModulesV24.cpp:765](Source/Core/SGModulesV24.cpp) |
| **Wavefolder Osc** | `wavefolder_osc` | Sine wavefolder with selectable 2x / 4x oversampling, pitch, phase and hard-sync inputs. Fold, symmetry, bias and wet mix have dedicated modulation ports. | [SGModulesOsc.cpp:804](Source/Core/SGModulesOsc.cpp) |

## Spectral

| Module | ID | Description | Source |
|---|---|---|---|
| **Additive** | `additive` | Additive oscillator: draw 2048 partial amplitudes and phases in two sets (A/B) and morph between them. All spectral shapers of the Spectral Osc apply. Double-click to open the partial editor. | [SGModulesSpectral.cpp:685](Source/Core/SGModulesSpectral.cpp) |
| **Resynth** *(hidden/compatibility)* | `resynth` | Resynthesis engine: pitch-tracked analysis into 128 harmonics + spectral envelope + noise residual AND 48 tracked inharmonic partials. Harmonic mode: formant preserve/shift, A/B spectral morph (load a second sample), odd/even, harmonic shift, 8-voice unison. Partials mode: inharmonic resynthesis (bells, metals) with stretch. Time-scan / loop / freeze, blur, brightness, pitch tracking. Double-click to load audio. | [SGModulesExt.cpp:1865](Source/Core/SGModulesExt.cpp) |
| **Spectra X** | `resynth_x` | Next-generation resynthesis: drop audio or an IMAGE on it. Up to 1200 tracked partials, or dynamically generated harmonics, plus noise (32 bands) and the original transients, played back at any speed and pitch. A light neural net learns the whole sound in the background. Latent X/Y/Drift explore what it learned; Morph A/B blends a second sound through it. Supports formant controls, harmonic lock, stretch, blur and unison. Double-click for the editor. | [SGResynthX.cpp:1357](Source/Core/SGResynthX.cpp) |
| **Spectral Osc** | `spectral_osc` | Resynthesizes up to 2048 harmonic partials per voice. Shape morphs Saw > Square > Triangle > Buzz > Sine; tilt, resonant spectral cutoff, comb, formant, odd/even, partial limit and harmonic shift are applied in the spectral domain and re-rendered band-limited via inverse FFT. | [SGModulesSpectral.cpp:677](Source/Core/SGModulesSpectral.cpp) |
| **Wavetable** | `wavetable` | Mip-mapped wavetable engine with frame morphing, 12 warp modes (incl. PWM, Asym, Flip, drawn Remap, Fold), 8-voice unison and stereo spread. Load your own .wav wavetable (2048-sample frames) from the inspector. | [SGModulesSpectral.cpp:691](Source/Core/SGModulesSpectral.cpp) |

## Granular

| Module | ID | Description | Source |
|---|---|---|---|
| **Granular** | `granular` | Spectral granular engine with up to 64 grains per voice. Each grain is FFT analyzed, pitch shifted by spectral-bin remapping, then inverse synthesized for independent duration control. Live mode grains a rolling 2.5 s input buffer; Sample mode grains a loaded audio file with scanning. The full editor supports drag-and-drop loading, a zoomable colored waveform, play/loop preview, Ctrl-drag playhead scrubbing, and saved warp anchors. | [SGModulesGranular.cpp:322](Source/Core/SGModulesGranular.cpp) |

## LFO

| Module | ID | Description | Source |
|---|---|---|---|
| **Chaos** | `chaos` | Lorenz attractor (3 correlated chaotic outputs). | [SGModulesMod.cpp:682](Source/Core/SGModulesMod.cpp) |
| **Drift** | `smooth_random` | Smooth cubic random motion (analog drift). | [SGModulesMod.cpp:678](Source/Core/SGModulesMod.cpp) |
| **LFO** | `lfo` | LFO: classic shapes or a freely drawn shape (double-click to edit; editing switches Shape to Custom), skew, smoothing, tempo sync, retrigger, song-locked mode and stereo offset. | [SGModulesMod.cpp:631](Source/Core/SGModulesMod.cpp) |
| **Random** | `random` | New random value per trigger / note. | [SGModulesMod.cpp:675](Source/Core/SGModulesMod.cpp) |
| **Random Sampler** | `random_sampler` | Random gates and voltages. T: complementary coin-toss gates (Bias) on an internal clock with jitter or the Clock input. X: three random values shaped by Spread (narrow bell -> uniform -> extremes) and Bias, glided or quantised to a scale by Steps, plus a Pitch output. Deja Vu replays a loop of 1..16 steps (mutating below 100 %). | [SGModulesV16.cpp:1031](Source/Core/SGModulesV16.cpp) |
| **Step Sequencer** | `step_seq` | 16-step value + gate sequencer (tempo or clock). | [SGModulesMod.cpp:687](Source/Core/SGModulesMod.cpp) |
| **Tidal Modulator** | `tidal_mod` | Function generator: AD envelope, free cycling LFO / oscillator or AR envelope with Shape (exp - lin - log), Slope (attack / decay balance) and Smoothness (low-pass below the middle, wavefolding above). Four related outputs: shifted in phase, amplitude, frequency ratio or slope. End-of-cycle gate. | [SGModulesV16.cpp:1016](Source/Core/SGModulesV16.cpp) |

## Envelope

| Module | ID | Description | Source |
|---|---|---|---|
| **AD / AR** | `ad` | Simple one-shot AD or gated AR envelope with a built-in VCA (In -> Out), e.g. for plucks and drums. | [SGModulesMod.cpp:662](Source/Core/SGModulesMod.cpp) |
| **ADSR** | `adsr` | Analog-style ADSR envelope with a built-in VCA: plug a sound into In and take Out (oscillator -> ADSR -> output just works); Env shapes anything else. | [SGModulesMod.cpp:655](Source/Core/SGModulesMod.cpp) |
| **Env Follower** | `env_follow` | Amplitude follower (peak / RMS). | [SGModulesMod.cpp:667](Source/Core/SGModulesMod.cpp) |
| **Loudness** | `loudness` | ITU-R BS.1770 loudness: Momentary (400 ms) and Short-term (3 s) LUFS, and the gain in dB that would bring it to Target - for auto-gain or meters. | [SGModulesV18.cpp:1035](Source/Core/SGModulesV18.cpp) |
| **MSEG** | `mseg` | Function generator: up to 72 breakpoints with curved segments; Envelope (sustain point), Loop, One-Shot and Envelope Loop modes; Free / Poly / Mono / Legato retrigger; rate in ms, tempo (straight / triplet / dotted) or Hz; scale, polarity, smoothing. Double-click for the editor: draw modes (Free, Steps, Ramp Up / Down), grid and snap, shift, x2, basic shapes and presets. | [SGModulesMod.cpp:639](Source/Core/SGModulesMod.cpp) |
| **Onset** | `onset` | Detects attacks (drums, plucks, syllables): a trigger whenever the level jumps by Sensitivity dB above its recent average, plus the attack Strength. Hold blocks double triggers. | [SGModulesV18.cpp:1029](Source/Core/SGModulesV18.cpp) |
| **Peak Hold** | `peak_hold` | Peak level of the input, held for Hold ms, then falling with Decay (meters, ducking, dynamics). | [SGModulesCore6.cpp:847](Source/Core/SGModulesCore6.cpp) |
| **Pitch Track** | `pitch_track` | Monophonic pitch detection (YIN): Pitch (MIDI note, drives oscillators directly), Hz, Confidence and a Voiced gate. Sing or play into an audio-effect patch and let it play a synth. Latency about one analysis window. | [SGModulesV18.cpp:1020](Source/Core/SGModulesV18.cpp) |
| **Segment Generator** | `segment_gen` | Six segments, each a Ramp (with its own curve) or a Step, end with an End segment. Pick a sustain segment for ADSR-like envelopes, loop for LFOs and rhythmic shapes, or step through levels as a mini sequencer. Drag the points in the editor. Out, end-of-cycle gate and the segment index. | [SGModulesV16.cpp:1071](Source/Core/SGModulesV16.cpp) |
| **Slew / Lag** | `slew` | Smooths jumps (portamento for pitch). | [SGModulesMod.cpp:670](Source/Core/SGModulesMod.cpp) |
| **Zero Cross** | `zero_cross` | A trigger at every upward zero crossing and the crossing rate in Hz (a cheap pitch / noisiness estimate). | [SGModulesV18.cpp:1043](Source/Core/SGModulesV18.cpp) |

## Filter

| Module | ID | Description | Source |
|---|---|---|---|
| **1-Pole** | `onepole` | Gentle 6 dB/oct low/high pass with compensated input Drive. | [SGModulesFilter.cpp:430](Source/Core/SGModulesFilter.cpp) |
| **Allpass** | `allpass` | Cascade of up to 8 second-order allpass stages (phase shifter core) in double precision, with compensated, oversampled input Drive. | [SGModulesFilter.cpp:426](Source/Core/SGModulesFilter.cpp) |
| **Analog Filter** | `analog_filter` | Seven classic filter circuits, each solved per sample with its own nonlinearities: a smooth state variable (12 dB), a screaming Sallen-Key, a squelchy diode ladder, an asymmetric diode-clipped state variable (gritty), a 24 dB transistor ladder, a 24 dB OTA cascade and a dirty CMOS state variable. LP / BP / HP / Notch, 2x to 8x oversampling. | [SGModulesV18.cpp:924](Source/Core/SGModulesV18.cpp) |
| **Band Split** | `band_split` | Multiband crossover splitter: 2 to 5 bands at up to 4 crossovers, one output per band - patch any effects into each band and join them with Band Merge (or any mixer). Minimum phase: Linkwitz-Riley 12 / 24 / 48 dB crossovers with allpass compensation, zero latency, the bands sum back to a flat response. Linear phase: FFT bands with no phase shift that sum back to the exact input (latency = FFT size). | [SGModulesV23.cpp:594](Source/Core/SGModulesV23.cpp) |
| **Biquad** | `biquad` | Double precision biquad matched to the analog curves up to the top octave: low / high / band pass, notch, peak, low / high shelf, all pass. Freq, Q and Gain modulatable. | [SGModulesCore6.cpp:852](Source/Core/SGModulesCore6.cpp) |
| **Comb Filter** | `comb` | Pitch-tuned comb with damping (Karplus-style resonator for any input) and compensated input Drive. The loop runs 2x oversampled and stays in tune at every Damping. | [SGModulesFilter.cpp:418](Source/Core/SGModulesFilter.cpp) |
| **DC Blocker** | `dc_block` | Removes DC offset (10 Hz high-pass), with compensated input Drive. | [SGModulesFilter.cpp:434](Source/Core/SGModulesFilter.cpp) |
| **Dynamic EQ** | `dyn_eq` | A peak EQ band that only acts when its band (or the Sidechain) gets loud: Range < 0 cuts (de-essing, taming resonances), Range > 0 boosts. Gain dB shows what it does. | [SGModulesV18.cpp:938](Source/Core/SGModulesV18.cpp) |
| **EQ Band** | `eq_band` | Peak, shelves, LP/HP/BP/notch matched to the analog curves, with compensated, oversampled input Drive. | [SGModulesFilter.cpp:437](Source/Core/SGModulesFilter.cpp) |
| **Formant Filter** | `formant` | Vowel filter: A-E-I-O-U morph with five formants (own bandwidth and level each), formant shift and compensated input Drive. | [SGModulesFilter.cpp:422](Source/Core/SGModulesFilter.cpp) |
| **Ladder Filter** | `ladder` | 4-pole transistor ladder circuit model: every transistor pair saturates on its own and the loop is solved per sample. 6 response types; resonance stops just below self-oscillation. | [SGModulesFilter.cpp:411](Source/Core/SGModulesFilter.cpp) |
| **Linear Phase EQ** | `lp_eq` | Mastering-style EQ with no phase shift: low / high cut (12 / 24 / 48 dB), low and high shelf and two peak bands, applied as a zero-phase curve in the frequency domain. Every frequency is delayed equally (latency = FFT size, reported to the host). Bigger FFT = finer low-frequency resolution. | [SGModulesV19.cpp:283](Source/Core/SGModulesV19.cpp) |
| **Spectral Filter** | `spectral_filter` | Spectral filter + rez in one module (STFT). 8 filter shapes incl. a drawable custom curve, plus a resonance stage (peak, harmonic comb that tracks the note, or drawable). Spectral smear, freeze, tilt. Latency = FFT size. | [SGModulesExt.cpp:1895](Source/Core/SGModulesExt.cpp) |
| **SVF Filter** | `svf` | State variable filter: LP/BP/HP/Notch/Peak/AP and 24 dB cascades. Character Analog is an OTA circuit with diode-limited resonance, Clean is linear; Quality sets the oversampling. | [SGModulesFilter.cpp:404](Source/Core/SGModulesFilter.cpp) |
| **Tilt EQ** | `tilt_eq` | One knob tone control: tilts the spectrum around Center (+ = brighter, - = darker), with compensated output Drive. | [SGModulesV18.cpp:934](Source/Core/SGModulesV18.cpp) |

## Shaper

| Module | ID | Description | Source |
|---|---|---|---|
| **Bit Crusher** | `bitcrush` | Bit depth and sample rate reduction. Steps: Band-limited (no aliasing from the rate reduction, 16 samples latency) or Classic. | [SGModulesFX.cpp:835](Source/Core/SGModulesFX.cpp) |
| **Circuit Distortion** | `circuit_dist` | Six circuits solved per sample: Diode Clipper, Overdrive, MOSFET / Germanium, Tube Stage, Tape and Transformer, with Drive, Tone, Bias and matched loudness. Quality HQ 2x, HQ 4x or Ultra 8x. | [SGModulesFX.cpp:1608](Source/Core/SGModulesFX.cpp) |
| **Distortion** | `distortion` | 7 saturation curves or a custom drawn curve (double-click to edit) with bias, antialiased 2x / 8x oversampling or ADAA (1x), and DC removal. | [SGModulesFX.cpp:826](Source/Core/SGModulesFX.cpp) |
| **Harmonics** | `chebyshev` | Chebyshev waveshaper: adds harmonics 2-6 individually, 4x oversampled. | [SGModulesFX.cpp:842](Source/Core/SGModulesFX.cpp) |
| **Rectifier** | `rectifier` | Half / full wave rectification (octave-up effects). | [SGModulesFX.cpp:839](Source/Core/SGModulesFX.cpp) |
| **Rhythmic Gain** | `volume_shaper` | Editable rhythmic gain envelope: draw the gain curve, use tempo divisions, retrigger, phase offset and depth. | [SGModulesFX.cpp:850](Source/Core/SGModulesFX.cpp) |
| **Shape Filter** | `shape_filter` | Waveshaper with a 16-shape table (Shape morphs smoothly between neighbours: ) and a filter table (LP / HP 12 and 24 dB, band, notch, +12 dB peak, vowel formant, allpass) before, after or around the shaper. Character changes each shape (asymmetry, knee, fold width, bit depth...); Bias adds even harmonics. Oversampling: Auto picks 1x-8x from the shape and drive (and drops a step at 96 / 192 kHz); Auto keeps a constant latency of 89 samples so it can switch while playing. Off / 2x / 4x / 8x fix it (latency 0 / 79 / 86 / 89, reported to the host). Mix stays phase-aligned. Key Track moves the cutoff with the note. | [SGModulesV22.cpp:895](Source/Core/SGModulesV22.cpp) |
| **Wavefolder** | `wavefolder` | Wavefolder with four models: Sine, Buchla 259, Lockhart x4 and Triangle (oversampled: HQ 2x or Ultra 8x). | [SGModulesFX.cpp:831](Source/Core/SGModulesFX.cpp) |
| **Waveshaper** | `waveshaper` | Waveshaper with a drawable transfer curve: double-click to open the shape editor (drag points, bend segments, pencil, presets). Drive, bias, odd-symmetry mode, clamp / wrap / fold overload, 2x oversampling and DC blocking. The editor shows the input level live. | [SGModulesV4.cpp:293](Source/Core/SGModulesV4.cpp) |

## FX

| Module | ID | Description | Source |
|---|---|---|---|
| **Allpass Delay** | `allpass_delay` | Schroeder allpass delay (up to 1 s, modulatable, interpolated): flat magnitude, smeared phase - diffusers, reverb building blocks, dispersion and 'boing' resonances with short times and high gain. | [SGModulesV19.cpp:304](Source/Core/SGModulesV19.cpp) |
| **AM / RM** | `am_rm` | Amplitude and ring modulation with a morph (0 = AM: the input stays, sidebands added; 1 = RM: carrier and input vanish, only sum and difference tones remain), plus single-sideband Shift Up / Shift Down (frequency shifter: every partial moves by Freq Hz - inharmonic, barber-pole). Carrier: sine, triangle, saw, square (band-limited) or the Carrier input. Track = Key Ratio follows the note (carrier = note x Ratio). Stereo offsets the right carrier phase. Oversample Auto runs 2x for bright carriers (constant 79-sample latency). | [SGModulesV22.cpp:926](Source/Core/SGModulesV22.cpp) |
| **Channel EQ** | `eq3` | Low shelf / mid peak / high shelf mastering-style EQ. | [SGModulesFX.cpp:924](Source/Core/SGModulesFX.cpp) |
| **Chorus** | `chorus` | 3-voice stereo chorus. | [SGModulesFX.cpp:865](Source/Core/SGModulesFX.cpp) |
| **Compressor** | `compressor` | Diode, transistor, VCA, optical and tube-style compressor with feedback/feedforward topology, peak/RMS/LUFS detection, sidechain, soft knee, auto gain and gain-reduction output. | [SGModulesFX.cpp:887](Source/Core/SGModulesFX.cpp) |
| **Delay** | `delay` | Stereo / ping-pong delay with tempo sync, loop filters, saturation and tape modulation. | [SGModulesFX.cpp:858](Source/Core/SGModulesFX.cpp) |
| **Delay Line** | `delay_line` | Modulatable delay line (Hermite interpolation, up to 2 s) with feedback and mix - the Core delay: comb filters, flangers, Karplus-Strong, chorus by modulating Time. | [SGModulesCore6.cpp:810](Source/Core/SGModulesCore6.cpp) |
| **Diffuser** | `diffuser` | 1-8 modulated allpass stages (decorrelated left / right): smears transients into a wash - the core of a reverb, or a 'cloud' after a delay. | [SGModulesV18.cpp:959](Source/Core/SGModulesV18.cpp) |
| **Flanger** | `flanger` | Through-zero style flanger with feedback. | [SGModulesFX.cpp:869](Source/Core/SGModulesFX.cpp) |
| **Formant Shifter** | `formant_shifter` | Moves the formants (the spectral envelope: vowel, voice size, body) up or down while the pitch stays. + = smaller / brighter / younger, - = bigger / darker. Detail sets how fine the envelope is (higher = follows more detail). Exact pass-through at 0. Latency = Window (reported to the host). | [SGModulesV23.cpp:583](Source/Core/SGModulesV23.cpp) |
| **Freq Shifter** | `freq_shift` | Bode frequency shifter: precision Hilbert pair (about -85 dB unwanted sideband), Up / Down outputs, anti-alias filter and barber-pole feedback. | [SGModulesFX.cpp:908](Source/Core/SGModulesFX.cpp) |
| **Limiter** | `limiter` | 1.5 ms look-ahead brickwall limiter. | [SGModulesFX.cpp:893](Source/Core/SGModulesFX.cpp) |
| **Long Delay** | `long_delay` | Delay up to 30 s (free or tempo-synced in beats) with feedback filters, saturation, ping-pong and a Freeze gate (loops what is in the buffer). Time changes glide like tape. | [SGModulesV18.cpp:950](Source/Core/SGModulesV18.cpp) |
| **Mangler** | `mangler` | Crazy signal mangler: on every Step the dice decide (Chaos) whether to mangle it and pick one effect, weighted by its knob: Stutter (2-16 repeats), Reverse (the previous step backwards), Crush (bits + sample rate), Tape Stop, Pitch (octave / fifth jumps), Dropout (chopped gate pattern), Filter (resonant sweep) or Ring mod. Intensity sets how extreme each one gets. Seed > 0 = the same pattern at the same song position; Enable gates it. | [SGModulesV22.cpp:957](Source/Core/SGModulesV22.cpp) |
| **Multiband Compressor** | `ott` | Three-band upward and downward compression for a loud, upfront sound. Amount blends the effect; Time scales attack and release; Low/Mid/High adjust band intensity. | [SGModulesFX.cpp:845](Source/Core/SGModulesFX.cpp) |
| **Phaser** | `phaser` | 4-24 pole stereo phaser with feedback. | [SGModulesFX.cpp:873](Source/Core/SGModulesFX.cpp) |
| **Pitch Delay** | `pitch_delay` | Delay with a pitch shifter in its feedback: every repeat moves by Pitch (12 = octave up shimmer, -12 octave down, 7 a fifth...). | [SGModulesV18.cpp:965](Source/Core/SGModulesV18.cpp) |
| **Pitch Shifter** | `pitch_shifter` | High-quality pitch shifter. Spectral mode: a phase-locked vocoder that moves every harmonic peak with its surrounding bins and keeps their phases coherent (no phasiness), analyses left and right together (stable stereo image) and resets phases on transients (Transients = sensitivity). Keep Formants holds the vocal tract / body resonances in place (natural voices, no chipmunk); Formant moves them on top. Window: 1024 = tighter timing, 4096 = smoother tone on low or dense material (latency = window, reported to the host). Granular mode: zero latency for live use (no formant control). Track adds the note above C4 to Pitch (harmonizer). | [SGModulesV23.cpp:567](Source/Core/SGModulesV23.cpp) |
| **Reverb** | `reverb` | Studio reverb: 16-line modulated feedback delay network, 6 room types, early reflections, input diffusion, multiband decay (bass multiplier, high damping), high cut and freeze. | [SGModulesFX.cpp:878](Source/Core/SGModulesFX.cpp) |
| **Reverser** | `reverser` | Plays audio backwards. Chunk: a reverse delay - each chunk (Time, or a note value when Sync is set and the host plays) is played back reversed, with Fade crossfades, Speed = playback rate (pitch) and Feedback for reversed echoes of echoes. Gate Rewind: while Gate is high the audio runs backwards from that moment (Speed). Backspin: a turntable spin-back on Gate - Time sets how long the platter takes to reverse. | [SGModulesV22.cpp:912](Source/Core/SGModulesV22.cpp) |
| **Stereo Width** | `width` | Mid/side width with mono bass below a frequency. | [SGModulesFX.cpp:900](Source/Core/SGModulesFX.cpp) |
| **Stutter** | `stutter` | Tempo-synced beat repeat. The slice that starts at the trigger plays live once, then repeats. Gate: repeats while Gate is high. Random: on every Length step the dice decide (Chance). Always: every step. Each repeat can be pitched (Pitch, semitones per repeat), shortened (Shrink = accelerating rolls), reversed (Reverse = chance), quieter (Decay) and chopped (Gate = how much of each repeat sounds). Seed > 0 = the same pattern at the same song position. | [SGModulesV22.cpp:941](Source/Core/SGModulesV22.cpp) |
| **Trance Gate** | `trance_gate` | 32-step volume gate synced to the host: draw the pattern on the module, set rate, step length, attack / release, swing, stereo offset (ping-pong patterns), depth and mix. Free-running when the host is stopped, or retriggered by notes. | [SGModulesV5.cpp:655](Source/Core/SGModulesV5.cpp) |
| **Transient Shaper** | `transient` | Boost / cut attack and sustain independently. | [SGModulesFX.cpp:897](Source/Core/SGModulesFX.cpp) |
| **Tremolo / Pan** | `tremolo` | Amplitude tremolo or auto-pan, tempo-syncable. | [SGModulesFX.cpp:903](Source/Core/SGModulesFX.cpp) |
| **Vocoder** | `vocoder` | Vocoder with 8-40 bands (4th-order filters, RMS followers): carrier on Carrier, voice on Modulator. Sibilance passes the voice's 's' and 't' sounds, Formant shifts the carrier bands. | [SGModulesFX.cpp:917](Source/Core/SGModulesFX.cpp) |

## Mix

| Module | ID | Description | Source |
|---|---|---|---|
| **AM** | `am` | Amplitude modulation: classic (unipolar), bipolar or ring blend. Modulator from the Mod input or an internal sine (Hz or note ratio). | [SGModulesSeq.cpp:432](Source/Core/SGModulesSeq.cpp) |
| **Band Merge** | `band_merge` | Joins up to 5 bands (from Band Split) with a gain, mute and solo per band - solo several to hear them together. | [SGModulesV23.cpp:609](Source/Core/SGModulesV23.cpp) |
| **Blend** | `blend` | Crossfade between A and B. | [SGModulesBasic.cpp:773](Source/Core/SGModulesBasic.cpp) |
| **Gain** | `gain` | Gain in dB (or linear). | [SGModulesBasic.cpp:781](Source/Core/SGModulesBasic.cpp) |
| **M/S Decode** | `ms_decode` | Mid/Side to stereo. | [SGModulesBasic.cpp:795](Source/Core/SGModulesBasic.cpp) |
| **M/S Encode** | `ms_encode` | Stereo to Mid/Side. | [SGModulesBasic.cpp:793](Source/Core/SGModulesBasic.cpp) |
| **Meta Modulator** | `meta_mod` | Combines a carrier and a modulator with 8 algorithms you can morph between: Crossfade, Cross-fold, Diode ring, Ring / AM, XOR bits, Comparator, 8-band Vocoder and Envelope AM. Timbre changes each algorithm. Optional internal carrier oscillator that follows the note. | [SGModulesV16.cpp:1059](Source/Core/SGModulesV16.cpp) |
| **Mixer** | `mixer4` | 4-channel mixer. | [SGModulesBasic.cpp:768](Source/Core/SGModulesBasic.cpp) |
| **Pan** | `pan` | Equal-power stereo panner. | [SGModulesBasic.cpp:777](Source/Core/SGModulesBasic.cpp) |
| **Ring Mod** | `ringmod` | Ring modulator: clean, diode-bridge or analog (carrier leak). Modulator from input or internal sine (Hz or note ratio). | [SGModulesSeq.cpp:440](Source/Core/SGModulesSeq.cpp) |
| **Router** | `router` | Sends the input to one of 8 outputs (Select 1-8), with a short crossfade when it changes. | [SGModulesCore6.cpp:857](Source/Core/SGModulesCore6.cpp) |
| **Stereo Merge** | `stereo_merge` | Builds a stereo signal from L and R. | [SGModulesBasic.cpp:791](Source/Core/SGModulesBasic.cpp) |
| **Stereo Split** | `stereo_split` | Splits a stereo signal into L and R. | [SGModulesBasic.cpp:789](Source/Core/SGModulesBasic.cpp) |
| **Switch** | `switch` | Picks one of its inputs - connect as many as you like (a new input appears for every cable). Select (1, 2, 3 ... over the connected inputs) or Next steps through them; every change crossfades. | [SGModulesCore6.cpp:862](Source/Core/SGModulesCore6.cpp) |
| **VCA** | `vca` | Multiplies audio by a 0..1 envelope. | [SGModulesBasic.cpp:785](Source/Core/SGModulesBasic.cpp) |
| **XFade** | `xfade` | Crossfades across all connected inputs (as many as you like): Position 0 = the first, 1 = the last, equal power or linear between neighbours. | [SGModulesCore6.cpp:868](Source/Core/SGModulesCore6.cpp) |

## Math

| Module | ID | Description | Source |
|---|---|---|---|
| **3-Input Math** | `tri_math` | Three inputs: lerp, FMA (A x B + C), clamp, select (C > 0 ? A : B), smooth lerp, inverse lerp, deadband, soft threshold, asymmetric clamp, complex abs, hypot3, normalize, denormalize. | [SGModulesCore6.cpp:879](Source/Core/SGModulesCore6.cpp) |
| **Abs** | `abs` | \|x\| | [SGModulesBasic.cpp:700](Source/Core/SGModulesBasic.cpp) |
| **Add** | `add` | A + B | [SGModulesBasic.cpp:679](Source/Core/SGModulesBasic.cpp) |
| **Arithmetic** | `arith` | Two signals: A + B, A - B, A x B, A / B, A mod B, min, max, A ^ B, atan2, hypot, average, \|A - B\|, fmod, remainder, ldexp, nextafter, copysign (safe at the edges). | [SGModulesCore6.cpp:874](Source/Core/SGModulesCore6.cpp) |
| **Bi>Uni** | `to_unipolar` | -1..1 -> 0..1 | [SGModulesBasic.cpp:705](Source/Core/SGModulesBasic.cpp) |
| **BLEP Correct** | `blep` | Anti-aliasing for oscillators you build from maths: patch the naive wave into In and its phase (0..1) into Phase. Every phase wrap (and hard-sync reset), plus the Edge position when on (pulse width), gets a PolyBLEP: the jump is measured from the wave itself. One sample of latency. | [SGModulesCore6.cpp:909](Source/Core/SGModulesCore6.cpp) |
| **Clamp** | `clamp` | Limits a signal to [Min, Max]. | [SGModulesBasic.cpp:722](Source/Core/SGModulesBasic.cpp) |
| **Complex** | `complex_math` | Complex numbers: A = (Re, Im), B = (Re, Im) -> A, A + B, A - B, A x B, A / B, conj A, exp A, log A, sqrt A, from polar (A Re = magnitude, A Im = angle). Outputs Re, Im, Abs (complex abs) and Arg. | [SGModulesCore6.cpp:903](Source/Core/SGModulesCore6.cpp) |
| **Constant** | `constant` | Constant value (smoothed). | [SGModulesBasic.cpp:712](Source/Core/SGModulesBasic.cpp) |
| **Curve** | `curve` | Exponential / logarithmic bend. | [SGModulesBasic.cpp:730](Source/Core/SGModulesBasic.cpp) |
| **Differentiator** | `differentiator` | Rate of change of the input (per second x Gain): slope detection, transient extraction. | [SGModulesCore6.cpp:818](Source/Core/SGModulesCore6.cpp) |
| **Divide** | `div` | A / B | [SGModulesBasic.cpp:682](Source/Core/SGModulesBasic.cpp) |
| **Exp2** | `exp2` | 2^x | [SGModulesBasic.cpp:708](Source/Core/SGModulesBasic.cpp) |
| **Fraction** | `frac` | x - floor(x) (wraps phase) | [SGModulesBasic.cpp:709](Source/Core/SGModulesBasic.cpp) |
| **Hz>Pitch** | `hz_to_pitch` | Frequency to MIDI pitch | [SGModulesBasic.cpp:707](Source/Core/SGModulesBasic.cpp) |
| **Integrator** | `integrator` | Accumulates the input over time (x Gain per second), optional leak, Reset input. Ramps from a constant, phase from a frequency, smoothing. | [SGModulesCore6.cpp:814](Source/Core/SGModulesCore6.cpp) |
| **Invert** | `invert` | 1 - x | [SGModulesBasic.cpp:702](Source/Core/SGModulesBasic.cpp) |
| **Math Fn** | `math_fn` | sqrt, x^2, x^3, 1/x, log2, ln, exp, log10, round, floor, ceil, sign, tanh, atan, sin, cos, tan, asin, acos, sinh, cosh, soft / cubic clip, sin / cos of a phase (cycles), fraction, exp2, sinc, expm1, log1p, asinh, acosh, atanh, softsign, erf, smoothstep, smootherstep, cbrt (+ fast), rsqrt, trunc, round even, fract, signbit, is finite / NaN / inf, nextafter, ping-pong, mirror, bipolar / unipolar, dB / linear, MIDI / Hz, cents / ratio, modf, frexp (safe at the edges). | [SGModulesCore6.cpp:833](Source/Core/SGModulesCore6.cpp) |
| **Max** | `max` | max(A, B) | [SGModulesBasic.cpp:684](Source/Core/SGModulesBasic.cpp) |
| **Min** | `min` | min(A, B) | [SGModulesBasic.cpp:683](Source/Core/SGModulesBasic.cpp) |
| **Modulo** | `mod` | A mod B | [SGModulesBasic.cpp:686](Source/Core/SGModulesBasic.cpp) |
| **Multiply** | `mul` | A x B (ring modulation for audio) | [SGModulesBasic.cpp:681](Source/Core/SGModulesBasic.cpp) |
| **Negate** | `negate` | -x | [SGModulesBasic.cpp:701](Source/Core/SGModulesBasic.cpp) |
| **Pitch>Hz** | `pitch_to_hz` | MIDI pitch to frequency | [SGModulesBasic.cpp:706](Source/Core/SGModulesBasic.cpp) |
| **Polynomial** | `polynomial` | c0 + c1 x + ... + c7 x^7 (power series, x limited to +-Range) or c0 T0 + ... + c7 T7 (Chebyshev series, x in -1..1: c_k sets the level of harmonic k for a sine input). Polynomial approximations, waveshapers. | [SGModulesCore6.cpp:898](Source/Core/SGModulesCore6.cpp) |
| **Power** | `pow` | sign(A)\|A\|^B | [SGModulesBasic.cpp:685](Source/Core/SGModulesBasic.cpp) |
| **Quantize** | `quantize` | Rounds to multiples of Step. | [SGModulesBasic.cpp:726](Source/Core/SGModulesBasic.cpp) |
| **Range** | `range` | Maps 0..1 (or -1..1) into [Min, Max]. | [SGModulesBasic.cpp:718](Source/Core/SGModulesBasic.cpp) |
| **Remap** | `remap` | Maps In Lo..In Hi to Out Lo..Out Hi (all modulatable), optional clamp and a curve. Normalize = Out 0..1, Denormalize = In 0..1. | [SGModulesCore6.cpp:887](Source/Core/SGModulesCore6.cpp) |
| **Scale/Offset** | `map` | in x scale + offset, optional clamp. | [SGModulesBasic.cpp:714](Source/Core/SGModulesBasic.cpp) |
| **Sine Fn** | `sine_fn` | sin(2 pi x): phase to sine | [SGModulesBasic.cpp:703](Source/Core/SGModulesBasic.cpp) |
| **Subtract** | `sub` | A - B | [SGModulesBasic.cpp:680](Source/Core/SGModulesBasic.cpp) |
| **Uni>Bi** | `to_bipolar` | 0..1 -> -1..1 | [SGModulesBasic.cpp:704](Source/Core/SGModulesBasic.cpp) |
| **Window Function** | `window_fn` | Window functions over a phase 0..1 (0 outside): Hann, Hamming, Blackman, Blackman-Harris, Triangle, Tukey, Gaussian, Welch, Sine, Kaiser, Rectangular. Shape = Tukey taper / Gaussian width / Kaiser beta. Grain envelopes, FFT frames. | [SGModulesCore6.cpp:893](Source/Core/SGModulesCore6.cpp) |
| **Wrap / Fold** | `wrap_fold` | Keeps a signal inside Low..High by wrapping around, folding back (mirror) or clipping. | [SGModulesCore6.cpp:844](Source/Core/SGModulesCore6.cpp) |

## Logic

| Module | ID | Description | Source |
|---|---|---|---|
| **AND** | `and` | Logical AND of gates | [SGModulesBasic.cpp:689](Source/Core/SGModulesBasic.cpp) |
| **Burst** | `burst` | Each trigger fires Count pulses at Rate; Done triggers after the last one. | [SGModulesV18.cpp:1014](Source/Core/SGModulesV18.cpp) |
| **Change Detect** | `change_detect` | A trigger whenever the input changes by more than Tolerance - any change, only up or only down. | [SGModulesCore6.cpp:824](Source/Core/SGModulesCore6.cpp) |
| **Clock** | `clock` | Tempo-synced gate and step phase. | [SGModulesBasic.cpp:757](Source/Core/SGModulesBasic.cpp) |
| **Clock Divide** | `clock_div` | Passes every Nth trigger. | [SGModulesBasic.cpp:760](Source/Core/SGModulesBasic.cpp) |
| **Clock Multiply** | `clock_mult` | Measures the incoming clock and plays N evenly spaced pulses per period. | [SGModulesV18.cpp:995](Source/Core/SGModulesV18.cpp) |
| **Clock Quantize** | `clock_quant` | Holds each trigger until the next grid line (host position, or a free beat clock when stopped) - lands played or random events on the beat. | [SGModulesV18.cpp:990](Source/Core/SGModulesV18.cpp) |
| **Compare** | `compare` | A > B, >=, <, <=, = (within Tolerance) or not equal, as a gate. | [SGModulesCore6.cpp:830](Source/Core/SGModulesCore6.cpp) |
| **Counter** | `counter` | Counts triggers modulo Steps. | [SGModulesBasic.cpp:753](Source/Core/SGModulesBasic.cpp) |
| **Edge Detect** | `edge_detect` | A trigger when the input crosses the threshold (rising, falling or both). | [SGModulesCore6.cpp:821](Source/Core/SGModulesCore6.cpp) |
| **Euclid** | `euclid` | Euclidean rhythm: Pulses spread as evenly as possible over Steps, rotated. Runs on the host tempo or advances on a Clock input. Outputs the gate, an accent on step 1 and the step number. | [SGModulesV18.cpp:999](Source/Core/SGModulesV18.cpp) |
| **Gate Length** | `gate_length` | Turns every trigger into a gate of a fixed length (ms or a tempo division). | [SGModulesV18.cpp:986](Source/Core/SGModulesV18.cpp) |
| **Gate Repeat** | `gate_repeat` | Ratchets: while the gate is held it repeats at a tempo division or a rate in Hz (Max Repeats 0 = endless). | [SGModulesV18.cpp:980](Source/Core/SGModulesV18.cpp) |
| **Greater** | `cmp_gt` | Gate high while A > B | [SGModulesBasic.cpp:687](Source/Core/SGModulesBasic.cpp) |
| **Less** | `cmp_lt` | Gate high while A < B | [SGModulesBasic.cpp:688](Source/Core/SGModulesBasic.cpp) |
| **NOT** | `not` | Inverts a gate | [SGModulesBasic.cpp:710](Source/Core/SGModulesBasic.cpp) |
| **OR** | `or` | Logical OR of gates | [SGModulesBasic.cpp:690](Source/Core/SGModulesBasic.cpp) |
| **Probability** | `probability` | Each incoming gate goes to A with Probability, otherwise to B (Bernoulli gate): humanised hats, random accents, branching sequences. | [SGModulesV18.cpp:974](Source/Core/SGModulesV18.cpp) |
| **Sample&Hold** | `latch` | Samples the input on each trigger. | [SGModulesBasic.cpp:748](Source/Core/SGModulesBasic.cpp) |
| **Schmitt Trigger** | `schmitt` | Comparator with hysteresis: on above High, off below Low (no chatter on noisy signals). | [SGModulesCore6.cpp:827](Source/Core/SGModulesCore6.cpp) |
| **Select** | `select` | Outputs A, or B while Sel gate is high. | [SGModulesBasic.cpp:763](Source/Core/SGModulesBasic.cpp) |
| **Shift Register** | `shift_register` | A looping random pattern (Turing-machine style): on each clock the register shifts; Change is the chance the recycled bit flips (0 = locked loop, 1 = always new). Value = the low 8 bits as 0..Range, Gate = bit 1. | [SGModulesV18.cpp:1007](Source/Core/SGModulesV18.cpp) |
| **Swing** | `swing` | Shuffles gates: a gate that starts on an off-beat 1/8, 1/16 or 1/32 is delayed by Amount of a step (0 = straight, 0.33 = triplet feel, 0.75 = hard shuffle). Follows the host song position (a free beat clock when stopped). | [SGModulesV19.cpp:298](Source/Core/SGModulesV19.cpp) |
| **Timer** | `timer` | Time since the last trigger (seconds), a 0..1 Ramp over Length (one-shot or looping) and a Gate while it runs. | [SGModulesCore6.cpp:922](Source/Core/SGModulesCore6.cpp) |
| **Toggle** | `toggle` | Flip-flop: each trigger toggles the output. | [SGModulesBasic.cpp:751](Source/Core/SGModulesBasic.cpp) |
| **Topographic Drums** | `topo_drums` | Drum pattern generator: 9 rhythms (four-on-the-floor, house, techno, breakbeat, hip-hop, drum & bass, shuffle, sparse, electro) on a 3 x 3 map; the Map X / Y position blends them, Density per instrument picks how much of each part plays, Chaos varies it per bar. Host tempo, internal tempo or a clock input. BD / SD / HH / Accent triggers. | [SGModulesV16.cpp:1046](Source/Core/SGModulesV16.cpp) |
| **Trigger** | `trigger` | Rising edge -> short pulse. | [SGModulesBasic.cpp:745](Source/Core/SGModulesBasic.cpp) |
| **XOR** | `xor` | Logical XOR of gates | [SGModulesBasic.cpp:691](Source/Core/SGModulesBasic.cpp) |

## Utility

| Module | ID | Description | Source |
|---|---|---|---|
| **C++ Code** | `cpp_code` | Write real C++ DSP: declare ports and knobs with SG_ lines, keep per-voice state in a struct and write the sample loop in process(). Compiled in the background with your C++ compiler and swapped in while you play; compiler errors show on your lines. Double-click to open the editor. | [SGCppNode.cpp:918](Source/Core/SGCppNode.cpp) |
| **Code** | `script` | Write your own DSP in Spectra Script and hear it immediately: declare ports, knobs and UI widgets (meter, scope, LED, XY), code @init / @block / @sample sections. Double-click to open the code editor (autocomplete, live errors, test bench). | [SGModulesV5.cpp:642](Source/Core/SGModulesV5.cpp) |
| **Feedback** | `feedback` | Explicit feedback point: breaks cycles with one internal block of delay (+ optional extra delay). | [SGModulesBasic.cpp:659](Source/Core/SGModulesBasic.cpp) |
| **Macro** | `group` | A container for modules. Select modules and press Ctrl+G to build one; double-click it to go inside. Its ports are the Macro In / Macro Out modules inside it. Costs nothing: the compiler wires straight through. | [SGModulesV8.cpp:254](Source/Core/SGModulesV8.cpp) |
| **Memory** | `memory` | Array memory: Write stores In at Write Pos (while the gate is on, or once per trigger), Read Pos reads it back (index or 0..1 phase, with interpolation). Shared by all voices, saved with the patch: step memories, recorded gestures, custom wave tables. | [SGModulesCore6.cpp:915](Source/Core/SGModulesCore6.cpp) |
| **Oversample** | `oversample` | Runs everything inside it at 1x to 32x the sample rate (an oversampled Macro): drops in as a Macro set to 4x with an audio In and Out already wired. Double-click to go inside and put distortion, feedback FM or filters there. Change the factor with its Oversample setting; up / down sampling uses steep half-band filters. | [SGModulesV8.cpp:270](Source/Core/SGModulesV8.cpp) |
| **Receive** | `receive` | Wireless: the sum of every Send on the same Channel. | [SGModulesV18.cpp:1063](Source/Core/SGModulesV18.cpp) |
| **Sample Rate** | `sr_info` | The current sample rate, Nyquist frequency and sample period (for your own DSP maths). | [SGModulesCore6.cpp:850](Source/Core/SGModulesCore6.cpp) |
| **Scope** | `scope` | Oscilloscope display (voices summed). | [SGModulesBasic.cpp:649](Source/Core/SGModulesBasic.cpp) |
| **Scope 4** | `scope4` | Four-trace oscilloscope (left channels), triggered on trace 1, with a time base and range. | [SGModulesV19.cpp:321](Source/Core/SGModulesV19.cpp) |
| **Send** | `send` | Wireless: everything sent on a Channel arrives at every Receive on that channel - no cable needed (works across Macros and from voices into post-voice modules; loops become feedback automatically). | [SGModulesV18.cpp:1056](Source/Core/SGModulesV18.cpp) |
| **Spectrum** | `spectrum_view` | Spectrum analyzer on the module (log frequency, peak hold). Mono sum of its input. | [SGModulesV19.cpp:312](Source/Core/SGModulesV19.cpp) |
| **Table Read** | `table_read` | Reads shared table 1-32 (filled by Table Rec). Modes: Phase (Pos 0..1 over the recorded length - patch a Phasor for wavetable-style scanning), Seconds, Samples, or Play (plays at Speed, restarts at Pos on each Restart gate - per voice it is a sampler). Edge: Clamp or Wrap. Outputs the stereo signal and the recorded length in seconds. | [SGModulesV17.cpp:321](Source/Core/SGModulesV17.cpp) |
| **Table Rec** | `table_rec` | Records audio into shared table 1-32 that any Table Read (and any number of them) can play: samplers, loopers, buffer FX, freezes, wavetables from live input. Once = one take while Rec is high; Loop = keeps overwriting; Overdub = looper (plays the loop, adds the input with Feedback while Rec is held; the first take sets the loop length). Length reserves memory (up to 60 s). | [SGModulesV17.cpp:311](Source/Core/SGModulesV17.cpp) |
| **Unit Delay** | `z_delay` | z^-1: delays by exactly one sample (stereo). Build your own filters and feedback structures. | [SGModulesCore6.cpp:808](Source/Core/SGModulesCore6.cpp) |
| **Value** | `readout` | Shows the current value of a signal. | [SGModulesBasic.cpp:654](Source/Core/SGModulesBasic.cpp) |
| **XY / Goniometer** | `xy_view` | Goniometer (stereo image: vertical = mono, horizontal = side, plus a correlation readout) or XY / Lissajous (In = X, Y = Y). | [SGModulesV19.cpp:316](Source/Core/SGModulesV19.cpp) |

## FFT

| Module | ID | Description | Source |
|---|---|---|---|
| **FFT Bins In** | `fft_bins_in` | Inside a Spectral Macro: the spectrum of its input Port, one bin per sample (0 = DC ... N/2 = Nyquist). Re / Im are the complex value as two stereo signals; Mag / Phase the same in polar form; Bin is the index and Hz its frequency. Outside a Spectral Macro it is silent. | [SGModulesV18.cpp:901](Source/Core/SGModulesV18.cpp) |
| **FFT Bins Out** | `fft_bins_out` | Inside a Spectral Macro: the bins to resynthesise on output Port (Re / Im, or Mag / Phase). Several Bins Out on one port add up. | [SGModulesV18.cpp:909](Source/Core/SGModulesV18.cpp) |
| **Frame Delay** | `fft_frame_delay` | Inside a Spectral Macro: each bin's value from 1-16 frames ago, optionally from a shifted bin (Bin Shift > 0 moves content up), with Feedback. Spectral delays and freezes, smearing, and the previous-frame phase for phase-vocoder maths. | [SGModulesV18.cpp:915](Source/Core/SGModulesV18.cpp) |
| **Spectral Delay** | `spec_delay` | Every frequency bin has its own delay: Tilt makes highs (or lows) come later, Spread scatters the bins in time. Feedback with Damp (highs fade faster), Freeze holds the delay line. Up to 4 s. | [SGModulesFFT.cpp:927](Source/Core/SGModulesFFT.cpp) |
| **Spectral Denoise** | `spec_denoise` | FFT noise reduction. Learn: hold the Learn gate (or switch Learn on) over noise only, release to use that profile. Adaptive follows the noise floor by itself (minimum statistics). Wiener-style gains with time / frequency smoothing against 'musical noise'. Out = cleaned, Noise = what was removed. | [SGModulesFFT.cpp:908](Source/Core/SGModulesFFT.cpp) |
| **Spectral Dynamics** | `spec_dynamics` | Dynamics per FFT bin. Suppress: tames resonances that stick out of the smoothed spectrum (harsh peaks, ringing) - Sharpness sets how narrow. Compress / Expand: per-bin compressor or expander against Threshold. Sidechain input optional. Delta = listen to what is removed. | [SGModulesFFT.cpp:946](Source/Core/SGModulesFFT.cpp) |
| **Spectral Features** | `spec_features` | Analyses its input with an FFT and outputs modulation: Centroid (brightness, as a pitch), Flatness (0 tonal .. 1 noisy), Loudness (0..1), Flux (onsets / change) and Peak (pitch of the loudest bin). Audio passes through unchanged. | [SGModulesFFT.cpp:975](Source/Core/SGModulesFFT.cpp) |
| **Spectral Macro** | `spectral_macro` | Build your own FFT effect: a Macro whose inside runs on the spectrum. Each frame, FFT Bins In outputs the bins one per sample (Re and Im as two signals, plus Mag, Phase, Bin number and Hz); any modules process them - Multiply, Complex, Compare, filters across frequency, Frame Delay for previous frames - and FFT Bins Out resynthesises. FFT size 256-8192, overlap 2/4/8x; latency = FFT size (reported to the host). Double-click to go inside. | [SGModulesV8.cpp:261](Source/Core/SGModulesV8.cpp) |
| **Spectral Morph** | `spec_morph` | Two signals in the frequency domain: Morph (log magnitudes), Cross (A with B's spectral envelope), Vocode (B carried by A's envelope), Max (louder bin wins), Duck (A dips only where B is loud - frequency-selective sidechain) and Phase Swap (A's magnitudes, B's phases). | [SGModulesFFT.cpp:937](Source/Core/SGModulesFFT.cpp) |
| **Spectral Pitch** | `spec_pitch` | Phase-vocoder pitch shifter (FFT): Pitch / Fine in semitones plus a linear Frequency Shift in Hz (inharmonic, metallic). Formants: shift with the pitch, or keep them where they are (no chipmunk voices) and move them separately with Formant Shift. | [SGModulesFFT.cpp:918](Source/Core/SGModulesFFT.cpp) |
| **Spectral Smear** | `spec_smear` | Creative FFT texture: Blur (magnitudes smeared over time), Freeze (hold the spectrum, phases keep moving), Phase scatter, bin Scatter, Sparse (keep only the loudest bins - spectral crush) and Shimmer (octave-up copy of the spectrum). | [SGModulesFFT.cpp:966](Source/Core/SGModulesFFT.cpp) |
| **Spectral Split** | `spec_split` | Separates a sound into Tonal (sustained partials), Transient (clicks, attacks, drums) and Noise (what is neither) using median filtering of the spectrogram. The three outputs sum back to the input. Separation sets how strict the split is. | [SGModulesFFT.cpp:957](Source/Core/SGModulesFFT.cpp) |

## Notes for AI-assisted module work

- Before editing a module, verify the current `NodeSpec` and implementation in the linked source file; ports, parameter indices and processing behavior can change independently of this catalog.
- Preserve stable IDs for existing patches. If a new ID/version registration is introduced, update the central registration declarations and every build/project source list that explicitly includes the new file.
- UI screenshots and descriptions are not authoritative for DSP semantics; treat C++ implementation and `NodeSpec` as the source of truth.
- Module categories are registry metadata; custom scripts, compiled C++ modules and hosted plug-ins may use separate discovery paths.

## Beyond Physics
Native modal matter oscillator; see [module guide](Beyond_Physics_V13.md).

See [Generative V20](Generative_V20.md) for the Generative category.
