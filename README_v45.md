# Open Grid v45 - Neural Net + XYZH

Drop-in: copy `Source/`, `Tools/` and `Docs/` over your project (cumulative - includes v38..v44).
No Projucer re-save is needed: the new module code (`SGModulesV44.cpp`) is compiled inside `SGEngine.cpp`.
Only new file to have in the tree: `Source/Core/SGModulesV44.h` (header-only, included by the engine and the UI).

## Neural Net (Math category)
4 inputs -> neural network -> 4 outputs, made for modulation.

* **Size**: Small (1 x 8 neurons), Medium (2 x 16), Large (3 x 32). Click S / M / L on the module.
* **Learn**: patch Targets, click TEACH (or gate Teach), move your inputs, click TEACH again. Trains while you play
  (Adam, mini-batches, fixed CPU budget: Medium ~1.7 % of one core incl. training). Weights + examples are saved in the patch.
* **Chaos**: random network Seed A morphing to Seed B (drag the display or patch Morph) - repeatable organic modulation.
* **Model**: drop an `.ognn` file (same format as Neural Voice).
* Rate Control (every 8 samples, smoothed) or Audio (use as a waveshaper). Drive, Range 0..1 / -1..1, Loss output.
* Face: the live network - neurons glow with activation, wires warm/cool by weight sign, fit meter, pulsing TEACH chip.

Neural Net is its own module (ports: In 1-4, Target 1-4, Teach, Clear, Morph -> Out 1-4, Loss), so it can sit
between any modulator and any module.

## XYZH (Mix category)
3D blend space: up to 8 sources on the corners of a cube, the puck at X/Y/Z mixes them, **H = Halo**
(how far each source reaches: small = nearest corner only, large = smooth blend).

* Sources accept audio or modulation; X/Y/Z/H accept modulation from any module.
* Motion: Still / Orbit / Figure-8 / Wander with Speed and Depth.
* Outputs: Mix (stereo), X, Y, Z and W1..W8 (each source's weight) to drive other modules.
* Face: turning 3D cube, coloured orbs that grow with weight and flicker with signal, puck tinted by the blend, halo
  sphere, motion trail. Drag the puck (Alt = height). Full editor: drag empty space to rotate the cube.
* Weights are interpolated inside each block - no zipper noise when the puck jumps.

## Also
* `.ognn` dropped on a Neural Net loads into its Model mode.
* Help -> What's new: "Neural Net module", "XYZH module".
* New test `Tools/sg_test_v44_modules.cpp` (21 checks: learns XOR, Large fits a sine, chaos repeatable + smooth,
  save/load, Clear, model mode, XYZH weights / mix / smoothing / motion). All 36 suites + stress pass.

Note: the UI faces could not be compiled here (no JUCE in this environment); Core and tests are built and run.
