# Product export parity (0.14)
- Build Product / Create SLN / Export Project use the current unscaled Product UI XML and one graph + APVTS snapshot.
- Product playback uses the same PanelDesigner extent and renderer in Builder and runtime, including all pages, negative coordinates and widgets beyond the old canvas (including ADSHR). Widget positions relative to one another and dimensions are preserved.
- Runtime editor fits the complete design to the available display and scales as a unit in the DAW. Master Volume has a 76 logical-pixel rotary control in instruments and effects; its range is -60...0 dB. The same range is used in the authoring app so the preview cannot boost differently. Audio gain is independently bounded to unity; this is not a new output limiter.
- Standalone state is stamped with the embedded snapshot identity and renderer revision. State from a previous build is not automatically reapplied to a newly built product. State from the exact same build and explicit DAW session state still restore.
- A remembered Sources directory with an old renderer is rejected. Choose the root of this updated source package in Build > Project & Output Paths. Build cache format bumped to force a fresh generated build, and the embedded resource is verified against the snapshot.
- Product snapshot log records DSP module and widget counts plus the XML hash.
- Core DSP module source files are unchanged.

Validation:
- Portable ProductLayoutTest: extent, order independence, ADSHR right edge, multi-page layout, display/host resize, master range and state identity policy.
- Projucer project XML validated.
- Windows JUCE/MSVC build and actual UI/host testing are still required. Test new standalone from a newly built project; close any old process first. In FL Studio/Reaper insert a fresh instance instead of restoring an old DAW session, compare the panel and parameter values to Builder. Test loading an existing DAW session separately.

- Core instrument algorithm suite passed: 78 family configurations at two sample rates.
