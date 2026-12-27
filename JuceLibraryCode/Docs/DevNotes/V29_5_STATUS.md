# Open Grid V29.5 — polyphonic note detection (Audio to MIDI)

**Use:** Options > Analysis > **Audio to MIDI (polyphonic notes)...**
1. Choose an audio file (wav, aif, flac, ogg, mp3; up to 20 min).
2. Choose sensitivity, note range and the tempo to write into the file.
3. The analysis runs in the background, then you save a standard MIDI file (type 1, 480 ppq).

**Engine:** `Source/Core/SGPolyTranscribe.h`. Pure DSP: no model files and no network, so it stays local first.
1. **Spectrogram:** multi-resolution and log-frequency, with 3 bins per semitone from 27.5 Hz to 4.4 kHz. A 186 ms window covers the bass and a 46 ms window the treble, blended between 250 and 700 Hz, at a 10 ms hop. This gives constant-Q-like resolution, the front end Basic Pitch-style systems use.
2. **Tuning:** global concert-pitch deviation from the circular mean of interpolated spectral peaks.
3. **Whitening:** the spectrum is divided by its smoothed envelope, so timbre does not bias the pitch search.
4. **Pitch salience:** harmonic sum with Klapuri's harmonic weights (harmonic stacking). The fundamental must be present and must be a spectral peak at its semitone.
5. **Iterative estimation and cancellation:** take the strongest pitch, remove its harmonics using a spectral-smoothness estimate, repeat. Up to 8 voices per frame.
6. **Note tracking:**
   - fill gaps, enforce a minimum length, split repeated notes at onsets
   - take exact start and end times from the short window
   - set velocity from the attack level
7. **Clean-up:** remove
   - smear precursors
   - semitone and harmonic leakage from stronger notes
   - release leakage
   - pitches without an attack of their own
   - notes below the noise floor

**Measured** (`Tools/poly_transcribe_eval.cpp`): random 1–4-note chords of three synthetic timbres (piano-like with inharmonicity, hollow / odd-harmonic, soft), 20 s each, 3 seeds. Note F1 = 0.82 / 0.82 / 0.82 (onset within 50 ms, exact pitch). A 13.7 s real loop is analysed in 0.56 s (about 25x real time).

**Not verified:**
- Real recordings with ground truth (MAPS / MAESTRO are not available offline): the F1 above is from synthetic material only.
- The UI dialog is not compiled (no JUCE here).

**Limits:**
- Not as accurate as trained neural models (Basic Pitch, MT3) on dense or noisy mixes; no drum transcription.
- No pitch bends in the MIDI.
