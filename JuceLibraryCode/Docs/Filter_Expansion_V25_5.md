# V25.5 — Filter expansion

- **Amber Loop**: Nonlinear Sallen-Key inspired equal-RC network; uncalibrated. Controls: Feedback, Drive.
- **Null Bridge**: Twin-T notch transfer approximation. Controls: Q, Depth.
- **Thermal Glass**: Generic triode current law and cathode bias memory; uncalibrated. Controls: Drive, Bias.
- **Prismatic Orbit**: Four morphing complex resonators; not a hardware Z-plane emulation. Controls: Radius, Spread.
- **Scattering Silk**: Normalized scattering lattice with weighted taps. Controls: Decay, Geometry.
- **Finite Halo**: Windowed sinusoidal finite impulse response. Controls: Decay, Phase.

These are generic circuit models and digital designs, not calibrated hardware emulations. Existing IDs and browser behavior retained. No full JUCE build or aliasing measurements.
