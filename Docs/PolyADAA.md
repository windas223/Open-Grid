# PolyADAA

PolyADAA is an experimental stereo Math module. It follows Leonardo Gabrielli and Stefano Squartini's [DAFx 2026 paper](https://dafx.de/paper-archive/2026/papers/DAFx26_paper_47.pdf), sections 3.2–3.4. It uses the same higher-order reconstruction and Chebyshev moment method, with the DCT and the moment dot product combined into fixed integration weights.

## Formulation

For each interval, construct the degree-2 or degree-3 Lagrange interpolant P(t) from neighboring driven samples, with t in [0,1]. Evaluate g(t) = f(P(t), shape(t)), where shape is linearly interpolated between the endpoints. Sample g at the roots u_j = cos(pi(j+1/2)/N), mapped to the integration interval. This root grid uses the matching DCT-II normalization. The paper also gives a DCT-I expression for an endpoint grid.

For the normalized full interval, the rectangular Chebyshev moments are J_0 = 1, J_k = 0 for odd k, and J_k = 1/(1-k²) for nonzero even k. For the rising or falling half of a triangle, the moments are M_k = J_k/2 ± (J_(k-1) + J_(k+1))/4 for k ≥ 1 and M_0 = 1/2. Multiplying the Chebyshev projection by these moments gives each node weight directly:

    w_j = (b-a)/N * [M_0 + 2 sum(k=1..N-1) M_k cos(pi*k*(j+1/2)/N)]

The output is the sum of w_j g(t_j) over each segment. This uses the integrated polynomial approximation without dividing by any sample difference. For a box centered on the delayed sample, evaluate half of each adjoining interval. For a triangle, evaluate both full intervals with rising and falling weights. Both kernels are normalized and centered two samples back. Dry and Mix use that same time index. The wet kernel still attenuates high frequencies. The module reports its two samples of processing-rate latency through the existing latency interface.

## Controls and Custom C++

Drive Mod is additive in dB. Shape Mod and Mix Mod are additive in normalized units. Drive, Shape, and Mix accept audio-rate modulation. Mode and Quality are discrete controls. Soft Clip is a bounded cubic, Saturation is smooth rational shaping, Wavefold is triangular folding, and Polynomial blends T1 and T3 inside the normalized range with a bounded extension. Piecewise modes are approximated by the Chebyshev projection across any breakpoints in an interval.

The transfer graph displays the knob-defined static curve. It does not display instantaneous modulation or the frequency-dependent wet kernel. The native module uses isolated FP64 histories for each voice and stereo channel, and SSE2 across quadrature nodes for Soft Clip, Saturation, and Polynomial on supported x86 builds. Folding and other architectures use the scalar path. No runtime allocation or synchronization is required in the sample loop.

Custom C++ has access to sg::polyadaa::Kernel, State, Mode, Quality, transfer and latency in both live and exported source. Construct Kernel once outside process, put one State in Voice, and call State::process for each sample. Pass Drive as linear gain. Open PolyADAA as a Script draft and use **DSP Bench** to test a private copy of the native module with its current knob settings.

```cpp
struct Voice { sg::polyadaa::State shaper; };
const sg::polyadaa::Kernel polyKernel;

void process (Voice& v, const Context&, const Inputs& in,
              Outputs& out, const Params&, int n)
{
    for (int i = 0; i < n; ++i)
        out.Out[i] = static_cast<float> (v.shaper.process (
            polyKernel, in.In[i], 1.0, 0.25, 1.0,
            sg::polyadaa::Mode::softClip, sg::polyadaa::Quality::cubic));
}
```

Declare audio In and Out using SG_INPUT and SG_OUTPUT. The generic Custom C++ ABI currently has no hook to report this helper's latency to the host.

## Measurements

The standalone test in Tools/sg_test_polyadaa.cpp uses coherent sine tones at 44.1, 48, 96, and 192 kHz. The 2x and 4x cases run the same kernel at the corresponding raised rate and measure only the baseband bins, equivalent to ideal periodic low-pass decimation. These runs do not measure the cost or stopband of Open Grid's Macro oversampler. Alias energy is summed over inharmonic baseband bins relative to energy in the expected in-band harmonic bins. This metric does not distinguish folded energy that lands on an expected harmonic.

At 48 kHz with Cubic Triangle, approximately 8.1 kHz input, 2x linear drive, and Shape 0.25:

| Mode | Alias at 1x | Alias at 2x | Alias at 4x | Integration RMS error at 1x |
|---|---:|---:|---:|---:|
| Soft Clip | -17.93 dBc | -55.51 dBc | -93.73 dBc | -94.69 dBFS |
| Saturation | -19.60 dBc | -54.77 dBc | -103.01 dBc | -166.63 dBFS |
| Wavefold | -7.74 dBc | -25.64 dBc | -60.91 dBc | -56.74 dBFS |
| Polynomial | -24.70 dBc | -44.41 dBc | -73.52 dBc | -65.59 dBFS |

Integration error is relative to 4096 midpoint samples per interval of the same reconstructed signal. It is distinct from alias energy. At 1x, Cubic Triangle's small-signal response was -0.003 dB at 516 Hz and -8.437 dB at 21.61 kHz. Its direct kernel took roughly 52 to 89 ns per sample for Soft Clip, Saturation, and Wavefold in this run. The shipped node and bench include additional processing overhead. DC was near numerical round-off for the symmetric tones. The stress test with extreme and nonfinite input values produced finite output, and the dry impulse appeared exactly two samples late at every quality.

A mild polynomial case at approximately 1.45 kHz measured below -130 dBc because its polynomial harmonics were in band. The driven high-frequency cases above did not meet -130 dBc at 48 kHz. At 192 kHz with 4x ideal decimation, Cubic Triangle Soft Clip reached -128.63 dBc. Values near the numerical floor characterize this fixture, and do not predict residuals on arbitrary audio.

### Open Grid Macro measurements

The separate Macro fixture uses Open Grid's actual oversampler, a stereo graph, the Saturation mode, Cubic Triangle, default Drive, and a full-scale tone near 8.1 kHz. It includes the module, Macro, and graph processing in the CPU measurement.

| Host rate | Macro factor | Inharmonic residual | Stereo CPU (ns/host frame) | Impulse peak / host report (samples) |
|---|---:|---:|---:|---:|
| 48 kHz | 2x | -25.23 dBc | 471 | 23 / 25 |
| 48 kHz | 4x | -23.95 dBc | 844 | 27 / 29 |
| 48 kHz | 8x | -23.64 dBc | 1609 | 29 / 31 |
| 48 kHz | 16x | -23.56 dBc | 3104 | 30 / 32 |
| 96 kHz | 2x | -92.12 dBc | 439 | 23 / 25 |
| 96 kHz | 4x | -90.29 dBc | 824 | 27 / 29 |
| 96 kHz | 8x | -89.88 dBc | 1567 | 29 / 31 |
| 96 kHz | 16x | -89.77 dBc | 3067 | 30 / 32 |

At native rate the DSP Test Bench measured and reported two samples. Inside a Macro the module still aligns dry and wet at its local processing rate. The existing graph latency calculation sums the raw module delay without converting it from the Macro rate, so the host report in this fixture exceeded the impulse peak by two host samples. The Macro and graph latency systems were kept intact.

The native 48 kHz Bench measured 117 ns/sample in this run and gave 8 passes, one aliasing warning and zero failures.
