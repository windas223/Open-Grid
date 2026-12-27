# R20 bench validity

Input preparation runs blockStart before filling parameter-linked ports.
Ramps follow SGEngine's smoothStart/smoothEnd interpolation. The jump test
uses 25% and 75% of knob travel including the parameter skew. Direct reads
of raw parameters in DSP remain direct.

A generator without NotePitch or a Pitch port reports pitch applicability
as Info. Its general health, finite output, DC, timing and other independent
checks remain available. This heuristic can miss internally pitched voices
without a pitch port. The bench cannot infer intended distortion or modulation
from an FFT alone. Residual and IMD thresholds remain unchanged.

Latency compares the first detectable impulse response with reported delay
when the estimated response peak is late or unreliable. Peak position is
retained for diagnosis and declared linear-phase latency. Time-varying and
random effects may require a dedicated fixture.

Build Tests/QAValidity.cpp as a separate test with SGUnison.cpp, excluding
SGModulesBasic.cpp from the link because the test includes it directly.
Linux example:

    g++ -std=c++20 -O1 -ffunction-sections -Wl,--gc-sections Tests/QAValidity.cpp Source/Core/SGUnison.cpp -o /tmp/valid && /tmp/valid

R19 to R20 controlled comparisons:
- Native Gain with linked gain input: warning to pass.
- Deliberately unsmoothed gain: still warns.
- Deterministic noise source: keyboard failure to not applicable.
- Immediate dry signal and louder echo at sample 8: warning to pass.
- Unreported eight-sample pure delay: still warns.
