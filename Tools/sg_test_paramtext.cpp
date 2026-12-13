// v39: typed / pasted parameter values and the short exact numbers in preset files
#include "SGParamText.h"
#include <cstdio>
#include <cstdlib>
#include <random>
using namespace sg;
static int fails = 0;
#define CHECK(c, ...) do { std::printf ("%s ", (c) ? "ok  " : "FAIL"); std::printf (__VA_ARGS__); std::printf ("\n"); if (!(c)) ++fails; } while (0)
static ParamSpec P (float lo, float hi, float d, const char* unit) { ParamSpec p; p.name = "X"; p.minV = lo; p.maxV = hi; p.defV = d; p.unit = unit; return p; }
static bool near (std::optional<float> v, float want, float tol = 1e-3f) { return v && std::abs (*v - want) <= tol * std::max (1.0f, std::abs (want)); }
int main()
{
    // shortest exact text
    {
        bool allExact = true; size_t longest = 0;
        std::mt19937 r (7); std::uniform_real_distribution<float> u (-20000.0f, 20000.0f);
        for (int i = 0; i < 20000; ++i)
        {
            const float v = i % 3 ? u (r) : u (r) * 1e-4f;
            const auto s = shortFloat (v);
            longest = std::max (longest, s.size());
            allExact &= std::strtof (s.c_str(), nullptr) == v;
        }
        CHECK (allExact, "shortFloat reads back to exactly the same float (20000 values)");
        CHECK (longest <= 15, "and is short (longest %d chars)", (int) longest);
        CHECK (shortFloat (0.5f) == "0.5" && shortFloat (440.0f) == "440" && shortFloat (0.0f) == "0" && shortFloat (-0.0f) == "0", "0.5 / 440 / 0 are written as such");
    }
    // typed values
    {
        auto hz = P (20, 20000, 1000, "Hz");
        CHECK (near (parseParamText (hz, "440"), 440) && near (parseParamText (hz, "440 Hz"), 440), "440 / 440 Hz");
        CHECK (near (parseParamText (hz, "2.5k"), 2500) && near (parseParamText (hz, "2.5 kHz"), 2500) && near (parseParamText (hz, "2,5 kHz"), 2500), "2.5k / 2.5 kHz / decimal comma");
        CHECK (near (parseParamText (hz, "99999"), 20000) && near (parseParamText (hz, "1"), 20), "clamped to the range");
        auto ms = P (0, 10000, 10, "ms");
        CHECK (near (parseParamText (ms, "120 ms"), 120) && near (parseParamText (ms, "1.5 s"), 1500), "ms knob: 120 ms / 1.5 s");
        auto s = P (0, 30, 1, "s");
        CHECK (near (parseParamText (s, "250 ms"), 0.25f), "s knob: 250 ms");
        auto db = P (-60, 12, 0, "dB");
        CHECK (near (parseParamText (db, "-6 dB"), -6) && near (parseParamText (db, "-6dB"), -6) && near (parseParamText (db, "+3"), 3), "dB: -6 dB / -6dB / +3");
        auto pc = P (0, 1, 0.5f, "%");
        CHECK (near (parseParamText (pc, "50"), 0.5f) && near (parseParamText (pc, "0.25"), 0.25f), "0..1 percent knob: 50 -> 0.5, 0.25 stays");
        auto pitch = P (0, 127, 60, "pitchHz");
        CHECK (near (parseParamText (pitch, "440 Hz"), 69.0f, 1e-3f) && near (parseParamText (pitch, "60"), 60), "pitch knob: 440 Hz -> note 69, 60 -> 60");
        ParamSpec ch = P (0, 2, 0, ""); ch.choices = { "Sine", "Saw", "Square" };
        CHECK (near (parseParamText (ch, "saw"), 1) && near (parseParamText (ch, "Squ"), 2) && near (parseParamText (ch, "0"), 0), "choices by name, prefix or number");
        ParamSpec in = P (1, 16, 1, ""); in.isInt = true;
        CHECK (near (parseParamText (in, "3.7"), 4), "whole-number knob rounds");
        CHECK (! parseParamText (hz, "abc") && ! parseParamText (hz, "") && ! parseParamText (hz, "-"), "garbage is rejected");
        CHECK (near (parseParamText (hz, "1e3"), 1000), "1e3");
    }
    {
        auto raw = P (-100, 100, 0, ""); raw.unrestricted = true;
        CHECK (near (parseParamText (raw, "-2500"), -2500), "raw negative outside knob range");
        CHECK (near (parseParamText (raw, "+1e+5"), 100000), "raw scientific notation");
        CHECK (near (parseParamText (raw, "1,375"), 1.375f), "raw decimal comma");
        CHECK (!parseParamText (raw, "nan") && !parseParamText (raw, "inf") && !parseParamText (raw, "1e99"), "reject nonfinite / overflow");
        CHECK (!parseParamText (raw, "12 Hz") && !parseParamText (raw, "1.2.3") && !parseParamText (raw, "+"), "reject nonnumeric text");
    }
    std::printf (fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
