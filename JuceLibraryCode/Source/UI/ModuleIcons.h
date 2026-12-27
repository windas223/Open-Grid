// =============================================================================
//  Open Grid - module icons (v33): one vector glyph per module, drawn at any size in the module's colour.
//  ~45 glyphs chosen from the module id (oscillator shapes, filter curves, envelopes, FX, math operators, logic,
//  note tools, I/O...), falling back to a glyph per category. Used on node headers and in the module browser.
// =============================================================================
#pragma once
#include "Theme.h"
#include <unordered_map>

namespace sgui::icons
{
enum class Glyph
{
    Sine, Saw, Square, Noise, FM, Wavetable, Harmonics, Grains, Sample, Resynth, String, Chaos, PhaseRamp,
    LowPass, Bell, Comb, Formant,
    ADSR, Curve, LFO, Random, Steps, Arp, Chord, Strum, Dice, Tuner,
    Delay, Reverb, Chorus, Drive, Compressor, Pan, Mix, Amp, PitchShift, Impulse,
    Plus, Times, Minus, Divide, Abs, Exp, Stairs, Slew, Compare, Logic, Counter, Clock, Euclid, Pulse,
    JackIn, Speaker, Keys, Macro, Play, Screen, Code, Plug, Bars, Gear
};

inline Glyph glyphFor (const std::string& id, sg::Category cat)
{
    static std::unordered_map<std::string, Glyph> cache;
    if (auto it = cache.find (id); it != cache.end()) return it->second;
    auto has = [&id] (std::initializer_list<const char*> keys) { for (auto* k : keys) if (id.find (k) != std::string::npos) return true; return false; };
    Glyph g;
    // note tools / pitch first (their ids contain words used elsewhere)
    if (has ({ "arpegg" })) g = Glyph::Arp;
    else if (has ({ "chord", "voice_stack" })) g = Glyph::Chord;
    else if (has ({ "strum" })) g = Glyph::Strum;
    else if (has ({ "humanize", "probab", "random_sampler" })) g = Glyph::Dice;
    else if (has ({ "tuner", "pitch_follow" })) g = Glyph::Tuner;
    else if (has ({ "cpp_code", "script", "code" })) g = Glyph::Code;
    else if (has ({ "vst", "plugin" })) g = Glyph::Plug;
    else if (has ({ "audio_out" })) g = Glyph::Speaker;
    else if (has ({ "audio_in", "sidechain" })) g = Glyph::JackIn;
    else if (has ({ "midi", "note_in", "mpe", "keyb" })) g = Glyph::Keys;
    else if (has ({ "macro", "group" })) g = Glyph::Macro;
    else if (has ({ "transport" })) g = Glyph::Play;
    else if (has ({ "scope", "meter", "display", "readout", "spectrum_an" })) g = Glyph::Screen;
    // sources
    else if (has ({ "resynth", "ml_osc" })) g = Glyph::Resynth;
    else if (has ({ "granular", "grain", "cloud" })) g = Glyph::Grains;
    else if (has ({ "sampler", "sample", "table_", "tape" })) g = Glyph::Sample;
    else if (has ({ "wavetable", "vector_synth", "terrain" })) g = Glyph::Wavetable;
    else if (has ({ "additive", "partial", "spectral_osc", "scanned" })) g = Glyph::Harmonics;
    else if (has ({ "karplus", "string", "modal", "resonator", "loop_osc", "physical" })) g = Glyph::String;
    else if (has ({ "chaos", "lorenz" })) g = Glyph::Chaos;
    else if (has ({ "fm", "crossmod", "feedback_fm" })) g = Glyph::FM;
    else if (has ({ "noise" })) g = Glyph::Noise;
    else if (has ({ "supersaw", "saw" })) g = Glyph::Saw;
    else if (has ({ "square", "pulse_osc", "pwm" })) g = Glyph::Square;
    else if (has ({ "phase_dist", "phase_shaper", "phasor", "phase_scale", "pulsar" })) g = Glyph::PhaseRamp;
    // filters
    else if (has ({ "vocoder", "formant", "suppressor" })) g = Glyph::Formant;
    else if (has ({ "comb" })) g = Glyph::Comb;
    else if (has ({ "eq", "bell", "tilt" })) g = Glyph::Bell;
    else if (has ({ "filter", "lpf", "hpf", "svf", "ladder", "moog", "diode", "allpass" })) g = Glyph::LowPass;
    // modulation
    else if (has ({ "adsr", "env", "_ad", "ahdsr" }) && ! has ({ "env_follow" })) g = Glyph::ADSR;
    else if (has ({ "mseg", "curve", "shape", "segments" })) g = Glyph::Curve;
    else if (has ({ "lfo" })) g = Glyph::LFO;
    else if (has ({ "random", "s_h", "sample_hold", "drunk", "turing" })) g = Glyph::Random;
    else if (has ({ "sequencer", "seq", "step", "shift_register" })) g = Glyph::Steps;
    // fx
    else if (has ({ "delay", "echo" })) g = Glyph::Delay;
    else if (has ({ "reverb", "room", "hall", "plate" })) g = Glyph::Reverb;
    else if (has ({ "chorus", "flanger", "phaser", "ensemble" })) g = Glyph::Chorus;
    else if (has ({ "dist", "drive", "fold", "shaper", "crush", "clip", "satur", "tube", "mangler" })) g = Glyph::Drive;
    else if (has ({ "comp", "limit", "gate", "dynam", "env_follow", "duck", "transient" })) g = Glyph::Compressor;
    else if (has ({ "pan", "stereo", "width", "mid_side" })) g = Glyph::Pan;
    else if (has ({ "convol", "impulse" })) g = Glyph::Impulse;
    else if (has ({ "freq_shift", "pitch", "transpose", "harmon" })) g = Glyph::PitchShift;
    else if (has ({ "vca", "gain", "level", "amp", "volume" })) g = Glyph::Amp;
    else if (has ({ "mix", "sum", "merge", "xfade", "crossfade", "split", "select" })) g = Glyph::Mix;
    // math / logic
    else if (has ({ "add", "plus", "offset" })) g = Glyph::Plus;
    else if (has ({ "mul", "times", "scale", "ring" })) g = Glyph::Times;
    else if (has ({ "sub", "minus", "invert", "negate" })) g = Glyph::Minus;
    else if (has ({ "div", "ratio", "frac", "mod" })) g = Glyph::Divide;
    else if (has ({ "abs", "rect" })) g = Glyph::Abs;
    else if (has ({ "exp", "log", "pow", "sqrt", "poly", "sin", "tanh", "curve" })) g = Glyph::Exp;
    else if (has ({ "quant", "round", "floor", "snap" })) g = Glyph::Stairs;
    else if (has ({ "smooth", "slew", "glide", "lag" })) g = Glyph::Slew;
    else if (has ({ "cmp", "compare", "min", "max", "clamp", "schmitt" })) g = Glyph::Compare;
    else if (has ({ "and", "or", "xor", "not", "latch", "toggle", "flip" })) g = Glyph::Logic;
    else if (has ({ "counter", "count" })) g = Glyph::Counter;
    else if (has ({ "clock", "swing", "timer" })) g = Glyph::Clock;
    else if (has ({ "euclid" })) g = Glyph::Euclid;
    else if (has ({ "trig", "edge", "burst", "gate_", "change", "repeat" })) g = Glyph::Pulse;
    else if (has ({ "fft", "spectral", "bin" })) g = Glyph::Bars;
    else
    {
        using C = sg::Category;
        switch (cat)
        {
            case C::Osc:      g = Glyph::Sine; break;
            case C::Filter:   g = Glyph::LowPass; break;
            case C::Envelope: g = Glyph::ADSR; break;
            case C::LFO:      g = Glyph::LFO; break;
            case C::FX:       g = Glyph::Reverb; break;
            case C::Shaper:   g = Glyph::Drive; break;
            case C::Mix:      g = Glyph::Mix; break;
            case C::Math:     g = Glyph::Exp; break;
            case C::Logic:    g = Glyph::Logic; break;
            case C::Note:     g = Glyph::Keys; break;
            case C::Phase:    g = Glyph::PhaseRamp; break;
            case C::Spectral: case C::FFT: g = Glyph::Bars; break;
            case C::Granular: g = Glyph::Grains; break;
            case C::IO:       g = Glyph::JackIn; break;
            case C::Plugin:   g = Glyph::Plug; break;
            default:          g = Glyph::Gear; break;
        }
    }
    cache[id] = g;
    return g;
}

// draws the glyph inside r (square-ish), stroked in c
inline void drawGlyph (juce::Graphics& g, juce::Rectangle<float> r, Glyph gl, juce::Colour c)
{
    const float s = juce::jmin (r.getWidth(), r.getHeight());
    r = r.withSizeKeepingCentre (s, s).reduced (s * 0.08f);
    const float x0 = r.getX(), y0 = r.getY(), w = r.getWidth(), h = r.getHeight(), cx = r.getCentreX(), cy = r.getCentreY();
    auto X = [&] (float u) { return x0 + u * w; };
    auto Y = [&] (float v) { return y0 + v * h; };
    const float lw = juce::jlimit (1.0f, 2.2f, s * 0.11f);
    const juce::PathStrokeType st (lw, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    juce::Path p;
    auto wave = [&] (float amp, float cycles, float yc, float u0 = 0.0f, float u1 = 1.0f)
    {
        juce::Path q;
        for (int i = 0; i <= 24; ++i)
        {
            const float u = u0 + (u1 - u0) * (float) i / 24.0f;
            const float y = yc - amp * std::sin (u * cycles * juce::MathConstants<float>::twoPi);
            if (i == 0) q.startNewSubPath (X (u), Y (y)); else q.lineTo (X (u), Y (y));
        }
        return q;
    };
    auto dot = [&] (float u, float v, float rad) { g.fillEllipse (X (u) - rad, Y (v) - rad, rad * 2.0f, rad * 2.0f); };
    auto text = [&] (const juce::String& t, float scale = 0.85f)
    {
        g.setFont (uiFont (h * scale, true));
        g.drawText (t, r.expanded (s * 0.1f), juce::Justification::centred, false);
    };
    g.setColour (c);
    switch (gl)
    {
        case Glyph::Sine:      p = wave (0.32f, 1.0f, 0.5f); break;
        case Glyph::Saw:       p.startNewSubPath (X (0), Y (0.8f)); p.lineTo (X (0.45f), Y (0.2f)); p.lineTo (X (0.45f), Y (0.8f)); p.lineTo (X (0.95f), Y (0.2f)); p.lineTo (X (0.95f), Y (0.8f)); break;
        case Glyph::Square:    p.startNewSubPath (X (0), Y (0.75f)); p.lineTo (X (0), Y (0.25f)); p.lineTo (X (0.5f), Y (0.25f)); p.lineTo (X (0.5f), Y (0.75f)); p.lineTo (X (1), Y (0.75f)); p.lineTo (X (1), Y (0.25f)); break;
        case Glyph::Noise:     { const float v[] = { .5f, .2f, .7f, .35f, .85f, .15f, .6f, .3f, .75f, .45f, .55f };
                                 for (int i = 0; i < 11; ++i) { const float u = (float) i / 10.0f; if (i == 0) p.startNewSubPath (X (u), Y (v[i])); else p.lineTo (X (u), Y (v[i])); } break; }
        case Glyph::FM:        p.addEllipse (X (0.05f), Y (0.3f), w * 0.4f, h * 0.4f); p.addEllipse (X (0.55f), Y (0.3f), w * 0.4f, h * 0.4f); p.startNewSubPath (X (0.45f), cy); p.lineTo (X (0.55f), cy); break;
        case Glyph::Wavetable: p = wave (0.16f, 1.0f, 0.3f, 0.0f, 0.75f); p.addPath (wave (0.16f, 1.0f, 0.5f, 0.12f, 0.87f)); p.addPath (wave (0.16f, 1.0f, 0.7f, 0.25f, 1.0f)); break;
        case Glyph::Harmonics: { const float hh[] = { 0.8f, 0.55f, 0.4f, 0.3f, 0.22f }; for (int i = 0; i < 5; ++i) { const float u = 0.1f + 0.2f * i; p.startNewSubPath (X (u), Y (0.9f)); p.lineTo (X (u), Y (0.9f - hh[i])); } break; }
        case Glyph::Grains:    { const float pt[][3] = { { .2f, .3f, .08f }, { .5f, .22f, .06f }, { .78f, .35f, .09f }, { .3f, .65f, .07f }, { .62f, .6f, .1f }, { .85f, .75f, .05f }, { .12f, .82f, .05f } };
                                 for (auto& q : pt) dot (q[0], q[1], s * q[2]); return; }
        case Glyph::Sample:    p.addRoundedRectangle (r, s * 0.12f); { const float a[] = { .1f, .3f, .22f, .4f, .15f, .33f, .08f }; for (int i = 0; i < 7; ++i) { const float u = 0.2f + 0.1f * i; p.startNewSubPath (X (u), cy - a[i] * h); p.lineTo (X (u), cy + a[i] * h); } } break;
        case Glyph::Resynth:   { const float hh[] = { 0.7f, 0.45f, 0.6f, 0.3f }; for (int i = 0; i < 4; ++i) { const float u = 0.12f + 0.2f * i; p.startNewSubPath (X (u), Y (0.92f)); p.lineTo (X (u), Y (0.92f - hh[i])); }
                                 p.startNewSubPath (X (0.84f), Y (0.08f)); p.lineTo (X (0.84f), Y (0.36f)); p.startNewSubPath (X (0.7f), Y (0.22f)); p.lineTo (X (0.98f), Y (0.22f)); break; }
        case Glyph::String:    p.startNewSubPath (X (0), cy); p.quadraticTo (X (0.5f), Y (0.1f), X (1), cy); p.startNewSubPath (X (0), cy); p.quadraticTo (X (0.5f), Y (0.9f), X (1), cy); break;
        case Glyph::Chaos:     p.addEllipse (X (0.05f), Y (0.25f), w * 0.48f, h * 0.5f); p.addEllipse (X (0.47f), Y (0.25f), w * 0.48f, h * 0.5f); break;
        case Glyph::PhaseRamp: p.startNewSubPath (X (0), Y (0.85f)); p.lineTo (X (0.5f), Y (0.15f)); p.lineTo (X (0.5f), Y (0.85f)); p.quadraticTo (X (0.6f), Y (0.15f), X (1), Y (0.15f)); break;
        case Glyph::LowPass:   p.startNewSubPath (X (0), Y (0.35f)); p.lineTo (X (0.45f), Y (0.35f)); p.quadraticTo (X (0.6f), Y (0.15f), X (0.68f), Y (0.4f)); p.lineTo (X (0.9f), Y (0.9f)); break;
        case Glyph::Bell:      p.startNewSubPath (X (0), Y (0.7f)); p.cubicTo (X (0.35f), Y (0.7f), X (0.4f), Y (0.15f), X (0.5f), Y (0.15f)); p.cubicTo (X (0.6f), Y (0.15f), X (0.65f), Y (0.7f), X (1), Y (0.7f)); break;
        case Glyph::Comb:      for (int i = 0; i < 5; ++i) { const float u = 0.1f + 0.2f * i; p.startNewSubPath (X (u), Y (0.85f)); p.lineTo (X (u), Y (0.2f)); } p.startNewSubPath (X (0), Y (0.85f)); p.lineTo (X (1), Y (0.85f)); break;
        case Glyph::Formant:   p.startNewSubPath (X (0), Y (0.8f)); p.quadraticTo (X (0.15f), Y (0.1f), X (0.3f), Y (0.7f)); p.quadraticTo (X (0.5f), Y (0.25f), X (0.65f), Y (0.75f)); p.quadraticTo (X (0.82f), Y (0.4f), X (1), Y (0.85f)); break;
        case Glyph::ADSR:      p.startNewSubPath (X (0), Y (0.9f)); p.lineTo (X (0.18f), Y (0.1f)); p.lineTo (X (0.38f), Y (0.45f)); p.lineTo (X (0.7f), Y (0.45f)); p.lineTo (X (1), Y (0.9f)); break;
        case Glyph::Curve:     p.startNewSubPath (X (0), Y (0.85f)); p.cubicTo (X (0.1f), Y (0.1f), X (0.35f), Y (0.1f), X (0.45f), Y (0.5f)); p.cubicTo (X (0.6f), Y (0.95f), X (0.8f), Y (0.3f), X (1), Y (0.2f));
                               dot (0.45f, 0.5f, s * 0.07f); break;
        case Glyph::LFO:       p = wave (0.25f, 1.0f, 0.55f); p.startNewSubPath (X (0.1f), Y (0.12f)); p.lineTo (X (0.9f), Y (0.12f)); p.startNewSubPath (X (0.78f), Y (0.02f)); p.lineTo (X (0.9f), Y (0.12f)); p.lineTo (X (0.78f), Y (0.22f)); break;
        case Glyph::Random:    { const float v[] = { .6f, .3f, .75f, .45f, .2f }; p.startNewSubPath (X (0), Y (v[0]));
                                 for (int i = 0; i < 5; ++i) { p.lineTo (X (0.2f * (float) (i + 1)), Y (v[i])); if (i < 4) p.lineTo (X (0.2f * (float) (i + 1)), Y (v[i + 1])); } break; }
        case Glyph::Steps:     for (int i = 0; i < 4; ++i) { const float hh[] = { .5f, .8f, .3f, .65f }; p.addRoundedRectangle (X (0.04f + 0.25f * i), Y (1.0f - hh[i]), w * 0.17f, h * hh[i], s * 0.04f); } break;
        case Glyph::Arp:       for (int i = 0; i < 4; ++i) { const float u = 0.08f + 0.24f * i, v = 0.8f - 0.2f * i; p.startNewSubPath (X (u), Y (v)); p.lineTo (X (u + 0.16f), Y (v)); dot (u, v, s * 0.06f); } break;
        case Glyph::Chord:     for (int i = 0; i < 3; ++i) dot (0.5f, 0.22f + 0.28f * i, s * 0.12f); p.startNewSubPath (X (0.66f), Y (0.78f)); p.lineTo (X (0.66f), Y (0.05f)); break;
        case Glyph::Strum:     for (int i = 0; i < 4; ++i) { const float u = 0.1f + 0.22f * i; p.startNewSubPath (X (u), Y (0.1f)); p.lineTo (X (u), Y (0.9f)); }
                               p.startNewSubPath (X (0.0f), Y (0.85f)); p.lineTo (X (1.0f), Y (0.15f)); break;
        case Glyph::Dice:      p.addRoundedRectangle (r.reduced (s * 0.06f), s * 0.18f); g.strokePath (p, st);
                               dot (0.3f, 0.3f, s * 0.07f); dot (0.7f, 0.7f, s * 0.07f); dot (0.5f, 0.5f, s * 0.07f); dot (0.7f, 0.3f, s * 0.07f); dot (0.3f, 0.7f, s * 0.07f); return;
        case Glyph::Tuner:     p.addCentredArc (cx, Y (0.85f), w * 0.48f, h * 0.6f, 0.0f, -1.1f, 1.1f, true); p.startNewSubPath (cx, Y (0.85f)); p.lineTo (X (0.62f), Y (0.3f)); break;
        case Glyph::Delay:     for (int i = 0; i < 4; ++i) { const float u = 0.1f + 0.25f * i, hh = 0.75f * std::pow (0.65f, (float) i); p.startNewSubPath (X (u), Y (0.9f)); p.lineTo (X (u), Y (0.9f - hh)); } break;
        case Glyph::Reverb:    for (int i = 0; i < 3; ++i) { const float rr = 0.2f + 0.16f * i; p.addCentredArc (X (0.15f), cy, w * rr, h * rr, 0.0f, 0.6f, 2.55f, true); } dot (0.15f, 0.5f, s * 0.06f); break;
        case Glyph::Chorus:    p = wave (0.22f, 1.0f, 0.45f); p.addPath (wave (0.22f, 1.0f, 0.58f, 0.08f, 1.08f)); break;
        case Glyph::Drive:     p.startNewSubPath (X (0), cy); p.lineTo (X (0.15f), Y (0.2f)); p.lineTo (X (0.4f), Y (0.2f)); p.lineTo (X (0.6f), Y (0.8f)); p.lineTo (X (0.85f), Y (0.8f)); p.lineTo (X (1), cy); break;
        case Glyph::Compressor:p.startNewSubPath (X (0.05f), Y (0.95f)); p.lineTo (X (0.55f), Y (0.45f)); p.lineTo (X (0.95f), Y (0.3f)); p.startNewSubPath (X (0.05f), Y (0.05f)); p.lineTo (X (0.05f), Y (0.95f)); p.lineTo (X (0.95f), Y (0.95f)); break;
        case Glyph::Pan:       p.startNewSubPath (X (0.05f), cy); p.lineTo (X (0.95f), cy); p.startNewSubPath (X (0.25f), Y (0.3f)); p.lineTo (X (0.05f), cy); p.lineTo (X (0.25f), Y (0.7f));
                               p.startNewSubPath (X (0.75f), Y (0.3f)); p.lineTo (X (0.95f), cy); p.lineTo (X (0.75f), Y (0.7f)); break;
        case Glyph::Mix:       p.addEllipse (r.reduced (s * 0.08f)); p.startNewSubPath (cx, Y (0.28f)); p.lineTo (cx, Y (0.72f)); p.startNewSubPath (X (0.28f), cy); p.lineTo (X (0.72f), cy); break;
        case Glyph::Amp:       p.startNewSubPath (X (0.15f), Y (0.15f)); p.lineTo (X (0.9f), cy); p.lineTo (X (0.15f), Y (0.85f)); p.closeSubPath(); break;
        case Glyph::PitchShift:p.startNewSubPath (X (0.3f), Y (0.85f)); p.lineTo (X (0.3f), Y (0.15f)); p.startNewSubPath (X (0.12f), Y (0.33f)); p.lineTo (X (0.3f), Y (0.15f)); p.lineTo (X (0.48f), Y (0.33f));
                               p.startNewSubPath (X (0.7f), Y (0.15f)); p.lineTo (X (0.7f), Y (0.85f)); p.startNewSubPath (X (0.52f), Y (0.67f)); p.lineTo (X (0.7f), Y (0.85f)); p.lineTo (X (0.88f), Y (0.67f)); break;
        case Glyph::Impulse:   p.startNewSubPath (X (0), Y (0.85f)); p.lineTo (X (1), Y (0.85f)); for (int i = 0; i < 6; ++i) { const float u = 0.1f + 0.15f * i; p.startNewSubPath (X (u), Y (0.85f)); p.lineTo (X (u), Y (0.85f - 0.7f * std::exp (-0.5f * i))); } break;
        case Glyph::Plus:      text ("+", 1.1f); return;
        case Glyph::Times:     text (juce::String (juce::CharPointer_UTF8 ("\xc3\x97")), 1.0f); return;
        case Glyph::Minus:     text (juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")), 1.1f); return;
        case Glyph::Divide:    text (juce::String (juce::CharPointer_UTF8 ("\xc3\xb7")), 1.0f); return;
        case Glyph::Abs:       text ("|x|", 0.7f); return;
        case Glyph::Exp:       p.startNewSubPath (X (0.05f), Y (0.9f)); p.cubicTo (X (0.5f), Y (0.9f), X (0.75f), Y (0.7f), X (0.95f), Y (0.08f)); break;
        case Glyph::Stairs:    p.startNewSubPath (X (0), Y (0.9f)); for (int i = 0; i < 4; ++i) { p.lineTo (X (0.25f * (float) i + 0.25f), Y (0.9f - 0.2f * (float) i)); if (i < 3) p.lineTo (X (0.25f * (float) i + 0.25f), Y (0.7f - 0.2f * (float) i)); } break;
        case Glyph::Slew:      p.startNewSubPath (X (0), Y (0.85f)); p.lineTo (X (0.2f), Y (0.85f)); p.cubicTo (X (0.45f), Y (0.85f), X (0.45f), Y (0.15f), X (0.75f), Y (0.15f)); p.lineTo (X (1), Y (0.15f)); break;
        case Glyph::Compare:   p.startNewSubPath (X (0.3f), Y (0.2f)); p.lineTo (X (0.75f), cy); p.lineTo (X (0.3f), Y (0.8f)); break;
        case Glyph::Logic:     p.startNewSubPath (X (0.15f), Y (0.15f)); p.lineTo (X (0.5f), Y (0.15f)); p.addCentredArc (X (0.5f), cy, w * 0.35f, h * 0.35f, 0.0f, 0.0f, juce::MathConstants<float>::pi, false);
                               p.lineTo (X (0.15f), Y (0.85f)); p.closeSubPath(); break;
        case Glyph::Counter:   text ("123", 0.55f); return;
        case Glyph::Clock:     p.addEllipse (r.reduced (s * 0.06f)); p.startNewSubPath (cx, cy); p.lineTo (cx, Y (0.25f)); p.startNewSubPath (cx, cy); p.lineTo (X (0.68f), Y (0.62f)); break;
        case Glyph::Euclid:    p.addEllipse (r.reduced (s * 0.12f)); g.strokePath (p, st);
                               for (int i = 0; i < 8; ++i) if (i % 3 == 0 || i == 7) { const float a = (float) i / 8.0f * juce::MathConstants<float>::twoPi; dot (0.5f + 0.38f * std::sin (a), 0.5f - 0.38f * std::cos (a), s * 0.08f); } return;
        case Glyph::Pulse:     p.startNewSubPath (X (0), Y (0.8f)); p.lineTo (X (0.35f), Y (0.8f)); p.lineTo (X (0.35f), Y (0.2f)); p.lineTo (X (0.6f), Y (0.2f)); p.lineTo (X (0.6f), Y (0.8f)); p.lineTo (X (1), Y (0.8f)); break;
        case Glyph::JackIn:    p.addEllipse (X (0.45f), Y (0.25f), w * 0.5f, h * 0.5f); p.startNewSubPath (X (0), cy); p.lineTo (X (0.55f), cy); p.startNewSubPath (X (0.38f), Y (0.35f)); p.lineTo (X (0.55f), cy); p.lineTo (X (0.38f), Y (0.65f)); break;
        case Glyph::Speaker:   p.startNewSubPath (X (0.05f), Y (0.38f)); p.lineTo (X (0.25f), Y (0.38f)); p.lineTo (X (0.5f), Y (0.15f)); p.lineTo (X (0.5f), Y (0.85f)); p.lineTo (X (0.25f), Y (0.62f)); p.lineTo (X (0.05f), Y (0.62f)); p.closeSubPath();
                               p.addCentredArc (X (0.55f), cy, w * 0.22f, h * 0.22f, 0.0f, 0.5f, 2.64f, true); p.addCentredArc (X (0.55f), cy, w * 0.4f, h * 0.4f, 0.0f, 0.6f, 2.54f, true); break;
        case Glyph::Keys:      p.addRoundedRectangle (r.reduced (0.0f, s * 0.12f), s * 0.08f); for (int i = 1; i < 4; ++i) { p.startNewSubPath (X (0.25f * i), Y (0.12f)); p.lineTo (X (0.25f * i), Y (0.88f)); }
                               g.strokePath (p, st); for (int i : { 0, 1, 2 }) g.fillRect (X (0.25f * (float) i + 0.17f), Y (0.12f), w * 0.14f, h * 0.42f); return;
        case Glyph::Macro:     p.addRoundedRectangle (X (0.0f), Y (0.3f), w * 0.7f, h * 0.7f, s * 0.08f); p.startNewSubPath (X (0.15f), Y (0.15f)); p.lineTo (X (0.85f), Y (0.15f)); p.lineTo (X (0.85f), Y (0.85f));
                               p.startNewSubPath (X (0.3f), Y (0.0f)); p.lineTo (X (1.0f), Y (0.0f)); p.lineTo (X (1.0f), Y (0.7f)); break;
        case Glyph::Play:      p.startNewSubPath (X (0.2f), Y (0.12f)); p.lineTo (X (0.88f), cy); p.lineTo (X (0.2f), Y (0.88f)); p.closeSubPath(); g.fillPath (p); return;
        case Glyph::Screen:    p.addRoundedRectangle (r.reduced (0.0f, s * 0.1f), s * 0.1f); p.addPath (wave (0.15f, 1.5f, 0.5f, 0.15f, 0.85f)); break;
        case Glyph::Code:      text ("</>", 0.6f); return;
        case Glyph::Plug:      p.addRoundedRectangle (X (0.2f), Y (0.35f), w * 0.6f, h * 0.4f, s * 0.08f); p.startNewSubPath (X (0.38f), Y (0.35f)); p.lineTo (X (0.38f), Y (0.1f));
                               p.startNewSubPath (X (0.62f), Y (0.35f)); p.lineTo (X (0.62f), Y (0.1f)); p.startNewSubPath (cx, Y (0.75f)); p.lineTo (cx, Y (0.95f)); break;
        case Glyph::Bars:      { const float hh[] = { .35f, .7f, .5f, .85f, .4f, .6f }; for (int i = 0; i < 6; ++i) p.addRoundedRectangle (X (0.03f + 0.165f * i), Y (1.0f - hh[i]), w * 0.11f, h * hh[i], s * 0.03f); g.fillPath (p); return; }
        case Glyph::Gear:      default: p.addEllipse (r.reduced (s * 0.25f)); for (int i = 0; i < 6; ++i) { const float a = (float) i / 6.0f * juce::MathConstants<float>::twoPi;
                               p.startNewSubPath (cx + std::sin (a) * w * 0.25f, cy - std::cos (a) * h * 0.25f); p.lineTo (cx + std::sin (a) * w * 0.45f, cy - std::cos (a) * h * 0.45f); } break;
    }
    g.strokePath (p, st);
}

inline void drawModuleIcon (juce::Graphics& g, juce::Rectangle<float> r, const sg::NodeSpec& spec, juce::Colour c)
{
    drawGlyph (g, r, glyphFor (spec.id, spec.cat), c);
}
} // namespace sgui::icons
