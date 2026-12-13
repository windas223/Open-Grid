# DSP Lab V11 — native validation update

The existing discovery worker and its OSC, Filter and FX modes remain the only search engine. V11 separates host-dependent C++ compositions from generated module source in the automatic publication path. The classification is a textual heuristic, not a security check. The experiment selector explains that generated source is not certified.

The existing native compiler probe now exercises 44.1, 48 and 96 kHz, default/minimum/maximum parameter settings, impulse and sine stimuli, and silence tails. It rejects nonfinite or excessive output, uses the existing memory limit and a ten-second child-process deadline. The cache key is changed so older binaries do not bypass the revised probe. This is a smoke test, not a security sandbox or an equivalence test. It runs on native compilation, not automatically for every discovery. Host-dependent modules may not exercise their real processing in the probe because host services are absent.

Remaining: free-form generative C++ authoring, autonomous repair, binary/reference equivalence, secure runtime isolation, complete UX redesign and full JUCE build/runtime testing. V11 is an incremental update, not a completed implementation of those features.
