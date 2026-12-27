// =============================================================================
//  Spectra Grid - drawing interface of Code modules (v16.9)
//  A C++ module's draw() and a script's @draw section do not touch JUCE: they
//  fill a plain command list that the UI paints (node face, panel widget),
//  30-60 times a second, so modules can have their own animated GUI.
//  Plain C layout: the same struct is compiled into the user's C++ DLL.
// =============================================================================
#pragma once
#include <cstdint>

#define SG_DRAW_FIELDS \
    float width; float height; float time; float dt; \
    float mouseX; float mouseY; int mouseDown; int mouseClicked; \
    float* state; int numState; \
    const float* wave; int waveSize; const float* spectrum; int spectrumSize; \
    const float* params; int numParams; \
    sg_draw_cmd* cmds; int numCmds; int maxCmds; \
    char* text; int textUsed; int textMax; \
    int setIndex[8]; float setValue[8]; int numSet;

#define SG_DRAW_CMD_FIELDS int op; float a[6]; uint32_t rgba; int textOff;

extern "C"
{
    struct sg_draw_cmd { SG_DRAW_CMD_FIELDS };
    struct sg_cpp_draw { SG_DRAW_FIELDS };
}

namespace sg::draw
{
// drawing commands (op of sg_draw_cmd)
enum Op : int
{
    Clear = 0, Line, Rect, FillRect, Ellipse, FillEllipse, Thickness, MoveTo, LineTo, ClosePath,
    StrokePath, FillPath, Text, FillRoundRect, Number
};
using Cmd = sg_draw_cmd;
using Target = sg_cpp_draw;

inline uint32_t rgba (float r, float g, float b, float a) noexcept
{
    auto c = [] (float x) { x = x < 0 ? 0 : (x > 1 ? 1 : x); return (uint32_t) (x * 255.0f + 0.5f); };
    return (c (a) << 24) | (c (r) << 16) | (c (g) << 8) | c (b);
}
inline uint32_t hsv (float h, float s, float v, float a) noexcept
{
    h = h - (float) (int) h; if (h < 0) h += 1.0f;
    s = s < 0 ? 0 : (s > 1 ? 1 : s); v = v < 0 ? 0 : (v > 1 ? 1 : v);
    const float hh = h * 6.0f; const int i = (int) hh; const float f = hh - (float) i;
    const float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r = v, g = t, b = p;
    switch (i % 6) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
                     case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; break; }
    return rgba (r, g, b, a);
}
inline void push (Target& t, int op, uint32_t col, float a0 = 0, float a1 = 0, float a2 = 0, float a3 = 0, float a4 = 0, float a5 = 0, int textOff = -1) noexcept
{
    if (t.cmds == nullptr || t.numCmds >= t.maxCmds) return;
    auto& c = t.cmds[t.numCmds++];
    c.op = op; c.a[0] = a0; c.a[1] = a1; c.a[2] = a2; c.a[3] = a3; c.a[4] = a4; c.a[5] = a5; c.rgba = col; c.textOff = textOff;
}
inline int addText (Target& t, const char* s) noexcept
{
    if (t.text == nullptr || s == nullptr) return -1;
    int n = 0; while (s[n] != 0 && n < 255) ++n;
    if (t.textUsed + n + 1 > t.textMax) return -1;
    const int off = t.textUsed;
    for (int i = 0; i < n; ++i) t.text[off + i] = s[i];
    t.text[off + n] = 0;
    t.textUsed += n + 1;
    return off;
}
inline void requestParam (Target& t, int index, float value) noexcept
{
    for (int i = 0; i < t.numSet; ++i) if (t.setIndex[i] == index) { t.setValue[i] = value; return; }
    if (t.numSet < 8) { t.setIndex[t.numSet] = index; t.setValue[t.numSet] = value; ++t.numSet; }
}
inline float sampleArray (const float* a, int n, float pos01) noexcept
{
    if (a == nullptr || n <= 0) return 0.0f;
    float x = pos01 < 0 ? 0 : (pos01 > 1 ? 1 : pos01);
    x *= (float) (n - 1);
    const int i = (int) x; const float f = x - (float) i;
    return i + 1 < n ? a[i] + (a[i + 1] - a[i]) * f : a[n - 1];
}
} // namespace sg::draw
