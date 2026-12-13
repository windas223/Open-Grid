# Open Grid v46 - Signal Analyzer + Code Bench + native DC blocking

Drop-in: copy `Source/`, `Tools/` and `Docs/` over your project (cumulative, includes v38..v45).
New files: `Source/Core/SGAnalyzer.h`, `Source/Core/SGBench.h`, `Source/Core/SGDcBlock.h` (header-only, no Projucer re-save needed).

## 1. Signal Analyzer module (Util)
WaveCandy views + iZotope Insight 2 metering + Plugin Doctor measuring, in one module. In -> Thru is untouched.
Module face: spectrum, scope, momentary / integrated LUFS, true peak, correlation. Double-click: tabs

* **Insight**: loudness panel, vectorscope + correlation, spectrum, spectrogram, scope at once.
* **Spectrum**: mid + side, peak line, slope 0 / 3 / 4.5 dB/oct, speed, resolution 2k-16k, peak hold, freeze.
* **Scope**: Free / Edge / **Pitch lock** (FFT autocorrelation, stable picture of the played note).
* **Spectrogram**, **Stereo** (vectorscope, correlation, side spectrum).
* **Loudness**: EBU R128 / BS.1770-4 momentary, short-term, gated integrated, LRA, 4x true peak, 60 s history,
  targets -23 / -16 / -14 / -9. Verified with the EBU 1 kHz -23 dBFS test (-22.95 LUFS) and the relative gate.
* **Doctor**: patch `Test -> any module -> Return`:
  Noise = frequency + phase response, latency, coherence, impulse response;
  Sine = THD, THD+N, gain, 12 harmonics (drag: frequency / level);
  Sweep = gain and THD across 20 Hz-20 kHz; Level Ramp = dynamics curve; Impulse = impulse response.
* Mod outputs: Loudness (0..1) and Correlation.

## 2. Code editor BENCH (Script and C++ Code modules)
Button next to "Run test". One click = full DSP check with verdicts (PASS / WARN / FAIL) and how to fix:
* Effects: response + phase, bandwidth, linearity, latency (+ "not reported" warning), THD/THD+N at -12 and 0 dBFS,
  harmonic bars, aliasing at 7 kHz 0 dBFS, self noise.
* Generators: pitch accuracy (cents), aliasing at C7, harmonic spectrum, click at note start, release tail.
* Both: stability, DC offset, level / clipping, stereo phase, denormal slowdown, zipper noise per knob, CPU per voice.
* Re-runs by itself after every apply while the report is open. Wheel scroll, right-click = copy report.
* C++ modules are benched on a private copy of the compiled code (the running module is never touched).

## 3. Native DC blocking
Audio outputs of Script and C++ Code modules pass a 3.5 Hz DC blocker. Mod / pitch / gate outputs are untouched.
Turn it off per module: Script `@dc off`, C++ `SG_DC_OFF`.
**Note:** an old patch that used an *audio* output of a code module to send a constant / slow control value
needs `@dc off` (or change that output to `out mod`).

Tests: `sg_test_analyzer` (14 checks), `sg_test_bench` (19 checks). All 38 suites + stress pass.
UI (faces, editor, BENCH view) not compiled here - no JUCE in this environment.
