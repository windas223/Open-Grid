# Open Grid v42 (cumulative drop-in: includes v38-v41)

Engines updated after researching Icarus 3 (Tone2, resynthesis), VPS Avenger 2 (Vengeance, granular) and Rapid (Parawave, wavetable).

## Granular (VPS Avenger 2 style)
- **Bug fixed:** grain Size changed the pitch. Every 2048-sample grain was stretched to the grain length; an 80 ms grain played about 11 semitones flat.
- **New "Mode" control:**
  - *Classic:* time-domain grains of any size (2 ms to 2 s), Hermite interpolation, pitch by playback rate.
  - *Spectral:* FFT frames re-pitched bin by bin, played at their natural rate (grains up to 2048 samples).
- **Stereo Pitch:** left and right are detuned in opposite directions, up to an octave (Avenger "Spread pitch").
- **Pan Mode:** Random or Alternate (Avenger "Spread pan").
- **Windows:** Trapezoid, Ramp Up, Ramp Down, Ramp Up Round and Ramp Down Round were added (Avenger grain envelopes). Reverse is the probability that a grain plays backwards (Avenger "RND").
- **Editor:** the full-screen editor shows the new controls.

## Wavetable (Rapid style)
- **10 new oscillator inserts in Warp Mode:**
  - Sync Bend
  - Formant (tapered sync, for vocal-formant movement)
  - Phase Double
  - Feedback PM
  - PM Sine and Ring Sine (both use the new Ratio control)
  - Chaos Phase
  - Organic Drift
  - Tube
  - Noise
- **Band-limiting:** the mip-mapped band-limiting accounts for each new insert's speed-up.
- **Start Phase:** the phase at note-on (Rapid "Phase").
- **Fade:** from hard frame steps (0) to smooth morphing (1), like Icarus' Wavetable Fade.
- **Scan:** One Shot, Loop or Ping-Pong over Scan Time, like Avenger's wavetable envelope.
- **Editor:** the Wavetable editor's Warp view shows Ratio, Start Phase, Fade, Scan and Scan Time.

## Resynthesis (Icarus 3 style)
- Dropping a sample on a Wavetable now builds up to 256 pitch-synchronous single-cycle frames (was 64), which follow the sound's timbre.
- Scan is set automatically (One Shot, Scan Time = the sound's length), so the sound plays back resynthesised at any pitch. Change Scan Time to stretch it.

## Tests
- New: `sg_test_engines_v42`. It checks that grain pitch stays at 440 Hz for every size in both modes, Stereo Pitch ±12, the new windows, all 23 warp / insert modes, PM brightening, the Scan morph and the 256-frame resynthesis.
- All 33 suites pass, and the stress test passes.

**Caveat:** the UI files (ModuleEditors.cpp, WavetableEditor.h/.cpp, HelpPanel.h) can't be compiled here because JUCE isn't available.
