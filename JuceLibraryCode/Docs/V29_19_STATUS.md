# Open Grid V29.19: Pluck "Match sample" rebuilt after DAFx26

Based on Tablas de Paula, Marttila, Díaz, Román, Benetos, Reiss: "Sound Matching with a Differentiable Karplus-Strong Algorithm", DAFx26.

## Pluck engine: the paper's extended Karplus-Strong
New parameters are appended at the end. At their defaults the output is bit-identical to before (tested).
- **Pick Position (0 = off):** a comb on the excitation, H_P = 1 - z^-(pL). It notches every 1/p-th harmonic.
- **Strike (1 = off):** the dynamics filter H_D = (1-R)/(1-R z^-1), with R set from f0, for a softer and darker pluck.
- **Exact Tuning:** removes the loop filter's phase delay from the delay line (D = L - P_L(f0)).
  - Example: A2 with Damping 0.9 was -18.2 cents flat; with Exact Tuning it is +2.8 cents.

## The matcher (Source/Core/SGPluckMatch.h)
1. **Pitch and onset:** YIN finds the pitch and spectral flux with backtracking finds the onset. This follows the paper's Audio-Only variant, which uses external detectors.
2. **Decay and Damping from RT60** (the paper's RT60 parameterisation, Eq. 16, with an L1 loss on log(1+RT60)):
   - Each of the first 10 harmonics' RT60 is measured from its STFT decay slope.
   - The loop's RT60 is known analytically, so a 241 × 101 grid fit needs no rendering.
   - Three render-measure rounds then correct the model's bias, which comes from interpolation and saturation in the real loop.
3. **Pick position** is estimated from the early harmonic levels against |sin(pi k p)|, after removing the spectral trend and applying a -40 dB floor. The paper found the spectral loss weak for pick position, so it gets its own estimator.
4. **Excitation:** Burst, Brightness and Strike, plus small adjustments to all parameters, are searched by analysis-by-synthesis.
   - Loss: the paper's revisited multi-scale spectral loss (log magnitude, L2, prime flat-top windows 67 / 127 / 257 / 509 / 1021 / 2053).
5. **Not used:** spectral optimal transport. The paper found it weak and blind to f0.

## Tests (Tools/sg_test_pluckmatch.cpp): ALL OK

**Known Pluck** (E3 +20 ct, damping 0.25, decay 6 s, burst 2 ms, brightness 0.5, pick 0.18, strike 0.5). Found:

| Parameter | Value |
|---|---|
| Pitch | +20.2 ct |
| Damping | 0.25 |
| Decay | 6.44 s |
| Burst | 2.0 ms |
| Pick | 0.18 |
| Strike | 0.51 |
| Brightness | 0.72 |

- **Brightness** trades off against Strike, so this is the same sound.
- **Multi-scale spectral loss:** 142 -> 16.6.
- **RT60 per harmonic:** target vs fit within 3-5 %.
- **Speed:** 71 renders, 4 s.
- **v29.15 on the same kind of sound:** decay 6.73, brightness 0.94; it had no pick or strike.

**Stiff string** (not Karplus-Strong: inharmonic, faster high-harmonic decay, plucked at 0.2):
- Pick 0.19 recovered.
- Multi-scale spectral loss 534 -> 240.
- Pitch is +16 cents sharp: the stiffness biases the YIN estimate.
- RT60 fit error is larger (0.22): a single-loop Karplus-Strong can't decay the 2nd harmonic that much faster than the 1st.
- This matches the paper's own conclusion: Karplus-Strong has a structural ceiling. For full fidelity use Spectra X / Morph Engine resynthesis, which is the harmonics-plus-noise approach the paper found more accurate.
