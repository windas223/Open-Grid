# R19 DSP and diagnostics

True Black Box now interrupts its 500 ms evolution wait on shutdown and runs
only the current stereo networks after a crossfade. The previous network is
copied from the active one at the next transition. The portable QABox test
uses Freeze and a deterministic DNA change. Compile it standalone with
SGUnison.cpp, not a second copy of SGModulesOsc.cpp. Redirect stdout to a
binary file to compare the second stereo segment between releases.

The Convolver uses JUCE non-uniform partitions with a 512-sample head and
64-sample processing slices. The built-in response is generated once per
binary. Check wet-only impulse playback, stereo IR reload, predelay, and
deadline misses with isolated timing on Windows. The native Band Split
retains its existing identifier. The JUCE fallback registers only if absent.

The non-harmonic residual still uses the original thresholds. The reported
fraction near predicted folds at the worst sweep point is diagnostic only.
Noise and modulation can overlap those frequencies. DC is now checked on
each raw channel, before any downstream DC blocker.
