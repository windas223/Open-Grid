# Open Grid: writing DSP with its own GUI (Spectra Script and C++ Code)

You can write a module's sound and its controls in one code block. Declare the ports, knobs and widgets at the top, then write the DSP below. The controls appear on the module and on the PANEL, and the PANEL is what gets exported as your product UI.

| | Spectra Script | C++ Code |
|---|---|---|
| Add it | Browser: **Code > Spectra Script** | Browser: **Code > C++ Code** |
| Compiles | instantly, as you type | with your C++ compiler (BUILD settings) |
| Best for | quick ideas, small effects, teaching | heavy DSP, big state, real C++ |
| Apply | **F5** | **F5** / Build-Apply (the old version keeps playing until the new one compiles) |

Double-click the module to open the code editor. It docks on the right, and the grid and module displays keep running while you edit. **Ctrl+Space** opens autocomplete, and hovering a name shows its help.

---

## 1. The shape of a module

**Spectra Script**
```
@name "My Module"          // name shown on the grid
in  audio In               // ports
out audio Out
param Drive 0 10 2         // knobs
ui knob Drive              // GUI
var lp;                    // state, kept between samples

@sample                    // DSP: runs for every sample
lp += (tanh(In * Drive) - lp) * 0.3;
Out = lp;
```

**C++ Code**
```cpp
SG_NAME   ("My Module")
SG_INPUT  (audio, In)
SG_OUTPUT (audio, Out)
SG_PARAM  (Drive, 0, 10, 2)
SG_UI     (knob, Drive)

struct Voice { float lp = 0; };                      // state

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    for (int i = 0; i < n; ++i)                      // DSP: a block of n samples
    {
        v.lp += (std::tanh (in.In[i] * p.Drive) - v.lp) * 0.3f;
        out.Out[i] = v.lp;
    }
}
```

**Polyphony and channels:**
- Both languages run once per voice and once per channel (L/R), and the state is separate for each.
- Add `@mono` (Script) or `SG_MONO` (C++) to process one channel only.
- Add `@global` or `SG_GLOBAL` to run once for the whole patch, after the voices are mixed (delays, reverbs, master effects).

---

## 2. Declaring ports and parameters

| What | Spectra Script | C++ Code |
|---|---|---|
| Input | `in audio In` (types: `audio`, `mod`, `pitch`, `gate`; optional default value: `in mod Amt 0.5`) | `SG_INPUT (audio, In [, default])` |
| Output | `out audio Out` | `SG_OUTPUT (audio, Out)` |
| Knob | `param Cutoff 20 20000 1000 "Hz"` (name min max default ["unit"]) | `SG_PARAM (Cutoff, 20, 20000, 1000, "Hz", 0.25)` (the last value is skew: below 1 = more resolution at the low end) |
| Menu | `choice Mode "Soft" "Hard" "Fold"` | `SG_CHOICE (Mode, "Soft", "Hard", "Fold")` (read as `int`, 0 = first) |
| Switch | `toggle Hold` or `toggle Hold 1` | `SG_TOGGLE (Hold [, 0 or 1])` |
| State | `var phase, env = 1;` / `buf line[48000]` | members of `struct Voice` |
| Browser folder | `@category "Filter"` | `SG_CATEGORY ("Filter")` |

**Notes:**
- An unconnected `pitch` input reads the note's pitch, and an unconnected `gate` input reads the note gate. Other unconnected inputs read their default value (0 if none).
- Script reads ports and knobs by name (`Out = In * Drive;`). C++ uses `in.In[i]`, `out.Out[i]` and `p.Drive`.
- Up to 16 inputs, 16 outputs and 64 parameters.

---

## 3. Declaring the GUI

Each widget line binds a control to something by name.

**Spectra Script:** `ui <widget> <name> ["label"]`
**C++ Code:** `SG_UI (<widget>, <name> [, name2] [, "label"] [, "tooltip"] [, style 0..4])`

| Widget | Shows / controls | Script | C++ |
|---|---|---|---|
| `knob`, `slider`, `vslider` | a parameter | yes | yes |
| `toggle`, `button`, `pad` | a toggle / parameter | yes | yes |
| `dropdown`, `number`, `wheel` | a parameter | yes | yes |
| `xy` | two parameters (`ui xy X Y`) | yes | yes |
| `meter`, `led`, `value`, `lcd` | a level or value: input, output, parameter (Script: also any `var`) | yes | yes |
| `scope`, `spectrum` | the module's output | yes | yes |
| `display` | the module's own drawing (section 5) | yes | yes |
| `keyboard` | a playable keyboard | yes | yes |
| `label` | text: `ui label "Filter"` | yes | yes |
| `wavedraw` | a drawn table the code reads (section 6) | yes | no |
| `group`, `image`, `rect`, `line` | layout and decoration | no | yes |
| `tabs`, `snapshot` | page tabs and A/B snapshots | no | yes |
| `triggerpad` | a pad that plays a MIDI note: `SG_UI (triggerpad, Kick, 36)` | no | yes |

**C++ only:**
- `SG_PAGE ("Mod")` puts the widgets that follow on a page called "Mod".
- A `tabs` widget switches between the pages.
- The numeric `style` picks a look: 0 is the default, and 1 to 4 are the alternative styles of that widget.

### Controls for things outside the module

| Name | Means | Example |
|---|---|---|
| `Drive` | this module's own parameter, port or variable | `ui knob Drive` |
| `macro1` .. `macro1024` | a host macro (automatable in the DAW) | `ui knob macro3` / `SG_UI (knob, macro3)` |
| `Module.Param` | another module's parameter, or its output for `meter` / `value` / `led` / `lcd` | `ui slider Filter1.Cutoff "Cut"` / `SG_UI (slider, Filter1.Cutoff)` |

**How the module is found:** by its label first, then by its type name. Case, spaces and punctuation are ignored, so `Filter1` finds a module labelled "Filter 1".

### Getting the GUI onto the panel and the product
1. Open **PANEL**, enter edit mode and add your module (from the panel library or quick-add). Every declared widget is placed for you, grouped in a frame with the module's colour.
2. Move or resize the widgets there, or in **BUILD > Product UI > Edit layout**. The layout is saved with the patch and used by the export.
3. **BUILD** exports the patch with that UI as a VST3 or standalone product.

---

## 4. Built-in values

| Value | Spectra Script | C++ (`ctx.`) |
|---|---|---|
| Sample rate | `srate` | `sampleRate` |
| Note pitch / frequency | `pitch`, `freq` | `note`, `freq` |
| Gate / velocity / release velocity | `gate`, `vel`, `lift` | `gate`, `velocity` |
| MPE pressure / slide / bend | `pressure`, `slide`, `bend` | `pressure`, `timbre`, `bend` |
| Tempo / position / playing | `bpm`, `beat`, `playing` | `bpm`, `ppq`, `playing` |
| Voice / channel | `voice`, `ch` | `voice`, `channel` |
| Mod wheel / pitch wheel | `modwheel`, `pbend` | from `cc(1)` |
| **Host macros (0..1)** | `macro1` .. `macro16` | `macro[0]` .. `macro[15]` |
| **MIDI CC (0..1, any channel)** | `cc(74)` (a whole number 0..127) | `cc(74)` |
| Constants | `pi`, `twopi`, `e`, `nyquist` | `pi`, `twoPi` |

**Spectra Script functions:**
- Maths: `sin cos tan tanh exp log sqrt abs floor fract min max clamp mix pow`
- Phase, levels and shaping: `wrap mtof ftom db2lin lin2db softclip hardclip fold`
- Waves: `saw tri sqr pulse noise`
- Buffers: `read(buf, pos)`, `len(buf)`

**C++ helpers:** `mtof`, `dbToGain`, `gainToDb`. The standard headers `<cmath>`, `<algorithm>`, `<array>`, `<vector>`, `<complex>` and `<random>` are already included.

**Script sections:**
- `@init` runs once.
- `@block` runs once per audio block.
- `@sample` runs for every sample.
- `@draw` draws the display.
- An undeclared name you assign (`y = ...;`) is a temporary for the current sample.

---

## 5. An animated display drawn by your code

**Spectra Script:** add `@draw [height]`, plus `ui display` to put the display on the panel. The code below `@draw` runs 30 to 60 times a second. It can read the sound variables, and a `var` declared inside `@draw` is kept between frames.
```
@draw 120
clear(0.04, 0.05, 0.07);
color(0.3, 0.9, 1, 1); thick(1.5);
moveto(0, H * 0.5);
for (i = 0; i < 128; i += 1) { lineto(W * i / 127, H * (0.5 - 0.4 * wave(i / 127))); }
stroke();
if (clicked) { setparam(0, mousex / W * 10); }    // click to set the first knob
```
Draw commands:
- **Colour and fill:** `clear color hsv`
- **Shapes:** `line rect fillrect roundrect circle fillcircle thick`
- **Paths:** `moveto lineto closepath stroke fill`
- **Text:** `number textsize`
- **Signal:** `wave(pos)`, `spectrum(pos)`
- **Size and mouse:** `W H mousex mousey mousedown clicked dt`
- **Interaction:** `setparam(index, value)`

**C++ Code:** add `SG_DISPLAY (height)` and a `draw` function.
```cpp
SG_DISPLAY (120)
void draw (const Voice& v, Draw& g)
{
    g.clear (0.04f, 0.05f, 0.07f);
    g.color (0.3f, 0.9f, 1.0f); g.thickness (1.5f);
    const int n = g.waveSize();
    for (int i = 0; i < 128; ++i)
    {
        const float x = g.W * i / 127.0f, y = g.H * (0.5f - 0.4f * g.wave (n - 128 + i));
        if (i == 0) g.moveTo (x, y); else g.lineTo (x, y);
    }
    g.strokePath();
    if (g.clicked) g.setParam (0, g.mouseX / g.W * 10.0f);
}
```
The `Draw` object also offers `line`, `fillRect`, `circle`, `fillCircle`, `text`, `number`, `spectrum`, `param(i)`, `state(i)` (floats kept between frames), `time` and `dt`. Use **Code > Examples > Animated GUI** in the C++ editor for a complete example.

---

## 6. Drawn tables (Spectra Script)

`ui wavedraw shape "Wave"` declares a 256-point table called `shape` and a widget to draw it with the mouse. The code plays the drawing:
```
out audio Out
ui wavedraw shape "Wave"
var ph;
@sample
ph = wrap(ph + freq / srate);
Out = read(shape, ph * 256) * 0.5;
```
The drawing is saved with the patch and kept when you edit the code.

---

## 7. Complete examples

### Spectra Script: a filtered oscillator with a full panel
```
@name "Panel Synth"
in  pitch Pitch
in  gate  Gate
out audio Out
param Cutoff 40 12000 2000 "Hz"
param Reso   0 0.95 0.3
param Attack 1 2000 5 "ms"
param Release 5 5000 300 "ms"
choice Wave "Saw" "Square" "Triangle"
toggle Wheel 1
ui label "OSCILLATOR"
ui dropdown Wave
ui label "FILTER"
ui knob Cutoff "Cut"
ui knob Reso
ui xy Cutoff Reso "Filter XY"
ui label "ENVELOPE"
ui slider Attack
ui slider Release
ui toggle Wheel "Mod wheel opens filter"
ui knob macro1 "Macro 1"            // a host macro, automatable in the DAW
ui meter env
ui scope Out
var ph, env, s1, s2;

@sample
ph = wrap(ph + mtof(Pitch) / srate);
osc = Wave == 0 ? saw(ph) : Wave == 1 ? sqr(ph) : tri(ph);
rate = Gate > 0 ? 1 / (Attack * 0.001 * srate) : 1 / (Release * 0.001 * srate);
env += ((Gate > 0) - env) * min(1, rate * 5);
fc = clamp(Cutoff * (1 + (Wheel ? modwheel : 0) * 3 + macro1 * 2), 20, srate * 0.45);
g = tan(pi * fc / srate);
k = 2 - 2 * Reso;
hp = (osc - (k + g) * s1 - s2) / (1 + g * (k + g));
bp = g * hp + s1; s1 = g * hp + bp;
lp = g * bp + s2; s2 = g * bp + lp;
Out = lp * env * 0.5;
```

### C++ Code: a stereo delay with pages, a meter and a control for another module
```cpp
SG_NAME    ("Panel Delay")
SG_GLOBAL                                       // one delay for the whole patch
SG_INPUT   (audio, In)
SG_OUTPUT  (audio, Out)
SG_PARAM   (Time, 10, 2000, 350, "ms", 0.5)
SG_PARAM   (Feedback, 0, 0.95, 0.4)
SG_PARAM   (Mix, 0, 1, 0.3)
SG_CHOICE  (Sync, "Free", "1/8", "1/4", "1/2")
SG_TOGGLE  (Freeze)

SG_UI      (tabs, Pages)
SG_PAGE    ("Main")
SG_UI      (knob, Time, "Time", "Delay time (ignored when synced)")
SG_UI      (knob, Feedback)
SG_UI      (knob, Mix, 1)                       // style 1
SG_UI      (dropdown, Sync)
SG_UI      (meter, Out)
SG_PAGE    ("Extra")
SG_UI      (toggle, Freeze)
SG_UI      (slider, Filter1.Cutoff, "Filter cutoff")   // another module's knob
SG_UI      (knob, macro2, "Space")              // host macro 2

struct Voice
{
    std::vector<float> buf = std::vector<float> (1 << 18, 0.0f);   // made when the voice is created, not in process()
    int w = 0;
};

void process (Voice& v, const Context& ctx, const Inputs& in, Outputs& out, const Params& p, int n)
{
    static const float div[] = { 0.0f, 0.5f, 1.0f, 2.0f };          // beats
    const float ms = p.Sync == 0 ? p.Time : (float) (60000.0 / std::max (20.0, ctx.bpm)) * div[p.Sync];
    const int mask = (int) v.buf.size() - 1;
    const int d = std::clamp ((int) (ms * 0.001 * ctx.sampleRate), 1, mask);
    const float fb = std::min (0.98f, p.Feedback + ctx.macro[1] * 0.3f);
    for (int i = 0; i < n; ++i)
    {
        const float y = v.buf[(size_t) ((v.w - d) & mask)];
        v.buf[(size_t) v.w] = p.Freeze ? y : in.In[i] + y * fb;
        v.w = (v.w + 1) & mask;
        out.Out[i] = in.In[i] + (y - in.In[i]) * p.Mix;
    }
}
```

---

## 8. Rules for glitch-free audio

- **Inside `process()` and `@sample`:** no memory allocation, no files, no locks, no UI calls. Size your buffers in `struct Voice` (C++) or with `buf` (Script).
- **Errors don't stop the sound.** If the code fails to compile, the last working version keeps playing and the error is shown in the editor. A crash or runaway loop silences only that module.
- **Smooth values that jump** (gates, choices) to avoid clicks, e.g. `env += (target - env) * 0.002`.
- **Feedback paths:** keep their gain below 1, and limit filter cutoffs to below `srate * 0.45`.
- **Script maths is repaired, not crashed.** Script repairs divisions by zero and `log` / `sqrt` of negative numbers in real time. Use the editor's test bench to find where that happens.

## 9. Quick reference

```
Spectra Script                              C++ Code
@name "X"   @category "Y"                   SG_NAME ("X")   SG_CATEGORY ("Y")
@mono  @global                              SG_MONO   SG_GLOBAL
in|out audio|mod|pitch|gate Name [def]      SG_INPUT|SG_OUTPUT (audio|mod|pitch|gate, Name [, def])
param Name min max def ["unit"]             SG_PARAM (Name, min, max, def [, "unit" [, skew]])
choice Name "A" "B" ...                     SG_CHOICE (Name, "A", "B", ...)
toggle Name [0|1]                           SG_TOGGLE (Name [, 0|1])
var a, b = 1;   buf line[48000]             struct Voice { ... };
ui <widget> <name> ["label"]                SG_UI (<widget>, <name> [, name2] [, "label"] [, "tip"] [, style])
ui <widget> macroN | Module.Param           SG_UI (<widget>, macroN | Module.Param)
                                            SG_PAGE ("Page")   SG_UI (tabs, Pages)
@draw [height] ... draw code                SG_DISPLAY (height) + void draw (const Voice&, Draw& g)
@init  @block  @sample                      void process (Voice&, const Context&, const Inputs&, Outputs&, const Params&, int n)
macro1..macro16   cc(74)                    ctx.macro[0..15]   ctx.cc(74)
```
