# Open Grid 0.14 R26 — QA Suite 2.0

Build Standalone and VST3 from the same source revision. Start a new Full QA 2.0 run. Old checkpoints cannot be mixed with schema 6. JSON exports use schema 2.

Processed counts tasks including skips. Every task has one verdict. A PASS applies only to the performed check. Full runs add MODULE lines and moduleSummary records. Native engine totals collapse aliases via Registry.nativeEngine while the UI still tests each variant. DSP failure totals exclude UI faults. An incomplete or skipped phase prevents a module PASS.

- FAIL indicates a failed assertion, instability or other hard threshold. Check reproducibility before editing.
- REVIEW preserves a failed non-harmonic residual or DC threshold. Inspect detuning, noise, modulation and transients. For suspected aliasing compare at a higher sample rate. For DC repeat after settling with representative stimuli. These confirmations are manual.
- INCOMPLETE marks missing required coverage, including generic finite-only control checks. SKIP denotes excluded cases and unsupported fixtures.
- TEST_ERROR denotes exceptions, interrupted tests or invalid worker replies. Rebuild the matching standalone helper before retrying.
- WARN flags remaining warnings including callback peaks. Repeat timing in isolation.

Full analysis uses dedicated fixtures for Step Seq, Sequencer, FFT Bins In and FFT Bins Out. FFT timing needs a dedicated spectral context. Other modules retain generic checks. Custom editor operation, every parameter, exported products and host interactions still require additional tests. Repair instructions only include failed native UI findings. No automatic patch mutation occurs.

## Portable regression tests
Link Tests/QA2Test.cpp against the native core, with assertions enabled. Tests/QA2Replay.cpp can be compiled independently using C++20. Feed a legacy TXT log on standard input. It reports bench phases and matching skipped-layout warnings only. It cannot run new fixtures or prove that a defect has been resolved.

Legacy 21 December log replay (490 analysis and 490 timing records)
ANALYSIS INCOMPLETE 139
ANALYSIS PASS 107
ANALYSIS REVIEW 130
ANALYSIS WARN 114
TIMING PASS 450
TIMING WARN 40
UI INCOMPLETE 27
