# R7 QA performance
Baseline: R6 Link Fix. No DSP changes.
- Persistent heartbeat reader per worker, no per-result heartbeat join. Independent watchdog still cancels the result pipe on failure.
- Checkpoints at start/resume/end and at most once per five seconds during completed tests. A crash may replay work since the last checkpoint. Manual cancellation retries the active test on resume.
- Complete logs retained separately from the visible 80-line preview, refreshed at most five times per second during ordinary testing. Full TXT/JSON and clipboard exports retained. Worker skips UI setup.
- Avoid duplicate native editor resize calls when dimensions change; same-size scale changes still force layout. All R6 test configurations retained.
- Per-test worker and end-to-end timings in logs; structure worker timings also in structured diagnostics. Progress count displayed.
- Single isolated worker retained; no concurrent JUCE editor tests or DSP timing contention introduced. Windows/MSVC and live performance not verified here. Portable source checks: python Tests/QASpeedRegression.py.
