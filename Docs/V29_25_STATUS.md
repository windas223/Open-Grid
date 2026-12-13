# Open Grid V29.25

1. **The editor click goes out of sync in Loop / Infinite modes, against the markers.**
   - **Cause:** the click ran on its own clock at the preview tempo. It was only re-aligned at loop starts, so warp markers, the beat grid's first-beat offset and loop lengths that aren't whole beats all put it off.
   - **Fix:** the previewed sampler now reports every beat of the sample's own beat grid that its playhead actually crosses, with the exact output sample. This covers warp mode, repitch mode, loop wraps and warp markers.
   - The processor clicks exactly there, with a higher click on the bar's first beat. Its own clock is only a fallback when no beat grid exists.
   - Code: SamplerNode::trackBeats / markPreviewBeat and PluginProcessor.
   - **Test** (sg_test_samplerloop, 2 s loop with a click every 0.5 s, 7 s of playback, Repitch and Warp): 14 reported beats, 14 on an audible click, worst offset 0.04 ms.
2. **Random on generators draws a new oscillator shape.** On every sound source that can play a drawn cycle (basic oscillators, supersaw, FM operator, wavefolder, pluck, modal, FM3, cross-mod, the V24 oscillators, ADAA warp, additive, …), Random now also generates a new single-cycle shape.
   - Each shape mixes harmonics with random spectral tilt, odd/even balance, phases and formant-like bumps, and is optionally driven, folded or blended with smooth steps.
   - It is set as the module's drawn wave (Wave Source = Drawn), with no DC and normalised.
   - Code: UI/ModuleEditors.cpp. Not compiled here.
