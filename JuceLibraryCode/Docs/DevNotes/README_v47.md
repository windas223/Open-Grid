# Open Grid v47 - Mod Matrix + live code optimizer + code icon after the name

Drop-in: copy `Source/`, `Tools/` and `Docs/` over your project (cumulative, includes v38..v46).
New header: `Source/Core/SGModMatrix.h` (header-only; no Projucer re-save needed).

## 1. Mod Matrix (Math) - VPS Avenger 2 style, modernised
* 16 slots: Source -> Curve -> Amount x Via -> Destination, Lag per slot.
* Sources: In 1-8, velocity, key track, gate, mod wheel, pitch bend, aftertouch, timbre (MPE), random per note,
  macros 1-8, constant.
* Destinations: **any knob of the patch** (click the destination -> "Any knob of the patch..." -> module -> knob; the
  cable is made and the knob's mod input is shown), a Dest output, or the Amount of another slot.
  Several sources on one knob share one output, like Avenger.
* **Knob-range amounts**: 100 % = the whole knob range, with the knob's own skew (new engine feature
  `NodeSpec::normModOut`, converted per sample in `Engine::fillInputs`). Same feel on Hz, %, dB, ms knobs.
* Grouped by source, groups fold, click a group's source to swap it for all its slots (Avenger feature).
* Live everywhere: white tick = live value in each amount bar, source meters, curve preview.
* Works on the grid face, in the editor window and in the **PANEL tab** (Module editor component bound to it).

## 2. PANEL: modern module faces
Module editor components now show and play the module's own modern display (Mod Matrix, XYZH, Neural Net,
Signal Analyzer, the v16 faces); big layout when the component is at least 360 x 200.

## 3. Live DSP code optimizer (Script modules, on by default)
While you type, each compiled script is optimised:
loop-invariant code motion (knob / note / sample-rate math -> once per block), CSE, division by constant -> multiply,
pow(x, 2) -> x*x, copy propagation, dead code removal.
**Safe**: the optimised program is checked against the original (random knobs, notes, input signals; outputs AND state
must match to 1e-9) - otherwise the original runs (chaotic / order-sensitive code). Status line shows e.g.
`optimized 39 -> 29 ops, 10 per block (1.5x)`. `@optimize off` disables it for one script.
Works with the native-code path too (hoisted values live in registers, computed once per block).
Built-in modules are compiled C++ already; C++ Code modules keep the compiler's O2.

## 4. Code icon
`</>` now sits right after the module name on the grid and after the title of module cards / module displays in PANEL.

Tests: `sg_test_modmatrix` (9), `sg_test_optimizer` (8; every editor example sounds identical optimised).
All 40 suites + stress pass. UI not compiled here (no JUCE in this environment).
