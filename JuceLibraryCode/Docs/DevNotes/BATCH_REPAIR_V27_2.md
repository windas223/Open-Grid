# V27.2 incremental candidate
- Fixed hidden ParamPanel fallback that exposed hundreds of unrelated band parameters. Selected-band controls only; dynamic and T/S controls conditional. Compact centered overlay with opaque background. Existing right-click menu enables dynamic mode. Global controls not exposed in this overlay; need dedicated compact menu.
- Group Q edits use common bounded ratio; deselection retains remaining selection. Frequency Grab supports Pre-only analyzer and estimates Q from peak width.
- FP64 cascade intermediates, reset inactive band states and meters after fade-out.
- Standalone C++20 slot and impulse precision tests passed. No JUCE UI build or listening tests performed.
- Still pending: Natural Phase, spectral-harmonic separation, EQ Sketch, full normal/fullscreen parity, universal modules and other outstanding DSP batches. No production certification.
