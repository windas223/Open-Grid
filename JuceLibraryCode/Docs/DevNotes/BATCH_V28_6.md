# V28.6 stability candidate
Base: V28.5 Whitespace Cleanup. Changes are source-level candidates, not a validated Windows build.
- releaseResources resets keyboard, preview metronome and scratch storage; sample player destructors clear their own stale preview-solo pointer. Existing analysis thread joins remain. FL Studio may cache the VST3 DLL independently; unload not verified.
- Existing metronome controls moved to fullscreen Sampler; preview Play/Pause gates click; tempo follows nominal sampler playback tempo. Global saved metronome parameters retained for compatibility. Exact beat-grid/warp/loop phase alignment and per-sampler settings not implemented.
- Closing fullscreen via Close no longer stops sampler preview; hidden overlay timer monitors completion; reopening same active sampler preserves state. Closing the entire plugin editor or opening another module still stops preview.
- juce_compressor hidden, native compressor and multiband compressor retained. Legacy registration preserved.
- Warp speed smoothing now uses exact exponential coefficient, independent of chunk partition for constant target. This is a candidate for BPM-change artifacts, not proof of correction of steady slow-tempo spectral artifacts.
- Standalone SGStretch synthetic chord/pluck test compiled and passed seven ratios (0.997, 0.8, 0.6, 0.5, 0.35, 0.25, 1.3). This test exercises the stretch player, not the changed SamplerNode smoothing or JUCE UI. Wobble 2.76–3.09 cents. No real-audio listening or full JUCE/FL Studio test.
