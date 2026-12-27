# R16 QA performance

Run Full QA defaults to parallel analysis, parallel timing under load, parallel
structure checks and serial graphs. Enable Isolate CPU timing before starting
to run the timing phase serially for comparisons. Parallel timing may produce
extra deadline, CPU or denormal warnings due to system load. Checkpoints remember
the choice. Older checkpoints retain isolated timing.

The worker budget uses half the logical CPUs, up to 12 workers, available jobs
and an estimate of 768 MiB per process after 2 GiB headroom. On Windows the
smaller of available physical and commit memory determines the budget. This is
a launch estimate, not a hard limit on allocations. Watch memory pressure when
running alongside a DAW. Use matching standalone and plugin builds.

Parallel Deep DSP QA checks all 20 rate/block pairs without timing each callback.
Each pair retains 8 warmup and 256 measured or scanned callbacks.

Portable regression: compile Tests/QAWorkers.cpp with C++17 and run it.
Use Tests/QADeep.cpp and Tests/QAHostInputs.cpp with SGUnison.cpp as in QA_R12.md.
Windows acceptance: compare fresh Full runs with isolation off and on, check the
worker count, ANALYSIS/TIMING/STRUCTURE coverage, cancellation and resume.
