# Open Grid 0.14 R12

Run QA refreshes the smoke baseline. Incremental QA reuses only passes from
a completed parallel smoke run in the current editor. Cache keys include
the module id, helper path, length and FNV-1a digest of the complete executable.
A rebuild invalidates all entries if the binary changes. Graph tests always run.
Cached passes count toward Passed and appear as CACHED PASS in the report.
The cache does not track external assets, OS settings or dynamically loaded
dependencies. Use Run QA after changing them. Serial fallback retests.

Parallel Deep DSP QA runs deep analysis and twenty rate/block combinations
in isolated workers. Run Full QA retains serial timing tests plus layout tests.
Use matching R12 standalone and plugin binaries. SIMD detects NaN/Inf on
measured outputs on x64, with a portable scalar fallback.

Portable tests from the project root (Linux):

    g++ -std=c++17 -O2 Tests/QASimd.cpp -o /tmp/qasimd && /tmp/qasimd
    g++ -std=c++20 -O1 -ffunction-sections -Wl,--gc-sections Tests/QADeep.cpp Source/Core/SGUnison.cpp -o /tmp/qaDeep && /tmp/qaDeep
    python3 Tests/QASpeedRegression.py

Windows acceptance checks still required: build Release standalone and VST3,
run QA then Incremental twice, check cached passes and fresh graph tests,
cancel/resume Deep, check worker termination and compare exported reports.
