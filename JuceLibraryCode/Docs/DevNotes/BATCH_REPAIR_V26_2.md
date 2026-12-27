# V26.2 — Sampler and transport development candidate

- Loop defaults now span the entire file for new nodes; existing saved loop selections are preserved. Exclusive end boundary includes the last sample.
- Manual markers insert on the existing map and can be dragged by target. Automatic marker creation is neutral unless explicitly quantized. Existing spectral player uses marker slopes without the previous local clamp. This is not a full destination-clock rewrite; exact marker timing and extreme ratios need testing.
- Playback Direction preserves old 0/1 values and adds Random (random forward/reverse per note, not random seeking).
- Render / Drag creates a 24-bit WAV on a worker, then offers native external drag. Snapshot is taken on first click; re-render after edits. Export uses spectral stretch for Warp and linear repitch otherwise; granular randomness, patch modulation, envelopes, bell and vintage processing are not reproduced. Temporary files remain available for the DAW.
- Metronome uses host PPQ when available, otherwise a local beat counter; mixed outside the graph before master gain. Panic silences it. Added persistent host parameters and toolbar controls.
- GCC C++20 syntax checks passed for SGModulesExt.cpp and SGStretch.cpp. Full test build was interrupted; no JUCE/Windows build or DAW verification performed. UI and export are unverified. Original ZIP unchanged.
