// copy of the code editor examples (CodeEditorPanel.cpp) for sg_test_optimizer
static const char* kExamples[][2] = {
    { "Oscillator + folder (default)", nullptr },
    { "Resonant filter (TPT SVF)",
R"(@name "Code SVF"
in  audio In
in  mod   CutMod
out audio Out
param Cutoff 20 20000 1200 "Hz"
param Res 0 1 0.4
choice Mode "Low-pass" "Band-pass" "High-pass"
ui xy Cutoff Res
var ic1, ic2;

@sample
fc = clamp(Cutoff * exp2(CutMod * 4), 20, srate * 0.45);
g = tan(pi * fc / srate);
k = 2 - 1.98 * Res;
a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
v3 = In - ic2; v1 = a1 * ic1 + a2 * v3; v2 = ic2 + a2 * ic1 + a3 * v3;
ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
Out = Mode == 0 ? v2 : Mode == 1 ? v1 : In - k * v1 - v2;
)" },
    { "Ping-pong feedback delay",
R"(@name "Code Delay"
@global
in  audio In
out audio Out
param Time 10 1000 350 "ms"
param Feedback 0 0.95 0.5
param Mix 0 1 0.35
param Tone 0 1 0.6
buf line[96000]
var w, lp;

@sample
d = clamp(Time * srate / 1000 * (ch == 1 ? 1.5 : 1), 1, len(line) - 2);
y = read(line, w - d);
lp += (y - lp) * (0.05 + Tone * 0.9);
line[w] = In + lp * Feedback;
w = (w + 1) % len(line);
Out = mix(In, y, Mix);
)" },
    { "Bit crusher / downsampler",
R"(@name "Code Crush"
in  audio In
out audio Out
param Bits 1 16 6
param Rate 100 48000 6000 "Hz"
toggle Dither 0
var held, acc;

@sample
acc += Rate / srate;
if (acc >= 1) {
    acc -= floor(acc);
    q = pow(2, Bits - 1);
    held = round((In + Dither * noise() / q) * q) / q;
}
Out = held;
)" },
    { "Karplus-Strong pluck",
R"(@name "Code Pluck"
in  pitch Pitch
in  gate  Gate
out audio Out
param Damp 0 1 0.5
param Bright 0 1 0.7
buf string[4096]
var w, lastGate, lp, burst;

@sample
period = clamp(srate / mtof(Pitch), 2, len(string) - 2);
if (Gate > 0 && lastGate <= 0) burst = period;      // excite on note-on
lastGate = Gate;
x = burst > 0 ? noise() * Bright : 0;
burst -= 1;
y = read(string, w - period);
lp += (y - lp) * (1 - Damp * 0.9);
string[w] = x + lp * 0.996;
w = (w + 1) % len(string);
Out = y;
)" },
    { "Ring mod with LED + meter",
R"(@name "Code Ring"
in  audio In
out audio Out
param Freq 1 2000 220 "Hz"
param Mix 0 1 1
ui knob Freq
ui led on
ui meter lvl
var ph, lvl, on;

@sample
ph = wrap(ph + Freq / srate);
y = In * sin(twopi * ph);
Out = mix(In, y, Mix);
lvl = max(abs(Out), lvl * 0.9995);
on = ph < 0.5;
)" },
    { "Trance gate in code",
R"(@name "Code Gate"
@global
in  audio In
out audio Out
param Depth 0 1 1
param Smooth 0.5 30 3 "ms"
var env;

@sample
step = floor(beat * 4) % 16;            // 1/16 steps from the host position
pattern = step == 1 || step == 4 || step == 7 || step == 9 || step == 12 || step == 14 ? 0 : 1;
env += (pattern - env) * (1 - exp(-1 / (Smooth * srate / 1000)));
Out = In * (1 - Depth + Depth * env);
)" },
    { "MPE expressive voice",
R"(@name "Code MPE"
in  pitch Pitch
in  gate  Gate
out audio Out
param Bright 0 1 0.5
ui meter env
var ph, env, lp;

@sample
ph = wrap(ph + mtof(Pitch) / srate);         // Pitch includes per-note bend
x = saw(ph);
env += ((Gate > 0) * (0.3 + pressure) - env) * 0.003;
lp += (x - lp) * clamp(0.02 + slide * 0.6 + Bright * 0.3, 0, 1);
Out = lp * env * 0.4;
)" },
    { "Animated GUI: scope, spectrum, meter, clickable pad (@draw)",
R"(@name "GUI Drive"
// @draw paints the module's own display 30-60 times a second (on the grid and
// in the Module editor widget of the panel). Variables of the sound (env, Drive)
// can be read there; variables first used in @draw keep their value between frames.
in  audio In
out audio Out
param Drive 1 20 4
param Tone 0 1 0.5
var env

@sample
y = tanh(In * Drive);
lp += (y - lp) * (0.05 + Tone * 0.9);
Out = lp;
env = max(abs(Out), env * 0.9995);

@draw 130
clear(0.04, 0.05, 0.07)
// waveform of the output
color(0.3, 0.85, 1, 1); thick(1.5)
moveto(0, H * 0.35)
for (i = 0; i <= 128; i += 1) lineto(i / 128 * W * 0.62, H * 0.35 - wave(i / 128) * H * 0.3)
stroke()
// spectrum bars, colour cycling with time
for (b = 0; b < 32; b += 1) {
  v = spectrum(b / 31);
  hsv(fract(b / 40 + time * 0.05), 0.7, 0.9, 0.9);
  fillrect(b * W * 0.62 / 32, H - v * H * 0.45, W * 0.62 / 32 - 1, v * H * 0.45);
}
// level meter with a peak hold
hold = max(env, hold - dt * 0.5)
color(0.15, 0.17, 0.2, 1); fillrect(W * 0.66, 6, 10, H - 12)
color(0.3, 1, 0.5, 1); fillrect(W * 0.66, 6 + (H - 12) * (1 - min(env, 1)), 10, (H - 12) * min(env, 1))
color(1, 0.9, 0.3, 1); fillrect(W * 0.66, 6 + (H - 12) * (1 - min(hold, 1)), 10, 2)
// pad: click / drag sets Drive (x) and Tone (y); a pulsing ring shows where it is
px = W * 0.74; pw = W * 0.24;
color(0.12, 0.13, 0.17, 1); roundrect(px, 6, pw, H - 12)
if (mousedown && mousex > px) { setparam(0, 1 + 19 * clamp((mousex - px) / pw, 0, 1)); setparam(1, clamp(1 - (mousey - 6) / (H - 12), 0, 1)); }
cx = px + (Drive - 1) / 19 * pw; cy = 6 + (1 - Tone) * (H - 12);
color(1, 0.6, 0.2, 0.35 + 0.3 * sin(time * 6)); fillcircle(cx, cy, 7 + env * 10)
color(1, 0.7, 0.3, 1); fillcircle(cx, cy, 4)
color(0.8, 0.8, 0.9, 1); textsize(10); number(px + 4, H - 10, Drive)
)" },
};
