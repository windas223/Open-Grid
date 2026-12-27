// =============================================================================
//  Spectra Grid - microtuning (v17)
//  Scala scale (.scl) + keyboard mapping (.kbm) -> a pitch for every MIDI key, in the engine's
//  pitch unit (fractional MIDI note: 69 = 440 Hz, 1.0 = one 12-TET semitone), so every oscillator,
//  filter key-track and pitch module follows the tuning with no change.
//  Optional MTS-ESP (ODDSound): build with SG_WITH_MTS_ESP=1 and the MTS-ESP client source
//  (libMTSClient.h / .cpp) on the include path; when a master plug-in is loaded it wins.
// =============================================================================
#pragma once
#include <string>
#include <vector>
#include <atomic>

namespace sg
{
struct ScalaScale
{
    std::string description;
    std::vector<double> cents;            // degrees 1..n (the last one is the period, usually 1200)
    bool parse (const std::string& text, std::string& err);
    int size() const noexcept { return (int) cents.size(); }
};

struct KeyboardMap
{
    int mapSize = 0, firstNote = 0, lastNote = 127, middleNote = 60, refNote = 69, octaveDegree = 0;
    double refFreq = 440.0;
    std::vector<int> map;                 // -1 = key not mapped (silent)
    bool parse (const std::string& text, std::string& err);
};

class Tuning
{
public:
    static constexpr float kUnmapped = -1000.0f;

    Tuning() { reset(); }
    void reset();                                         // 12-TET, A4 = 440 Hz
    // empty text = default (12-TET scale / linear map with middle C 60, A 69 = 440 Hz)
    bool set (const std::string& sclText, const std::string& kbmText, std::string& err);
    float pitch (int note) const noexcept { return table[note & 127]; }
    bool isDefault() const noexcept { return isStd; }
    const std::string& name() const noexcept { return desc; }
    const float* data() const noexcept { return table; }

private:
    float table[128] {};
    bool isStd = true;
    std::string desc = "12-TET";
};

// MTS-ESP client (no-op unless built with SG_WITH_MTS_ESP)
namespace mts
{
    bool available() noexcept;                            // compiled in
    void* registerClient() noexcept;
    void deregisterClient (void*) noexcept;
    bool hasMaster (void*) noexcept;
    float notePitch (void*, int note, int channel) noexcept;     // engine pitch units
    bool shouldFilter (void*, int note, int channel) noexcept;
    const char* scaleName (void*) noexcept;
}
} // namespace sg
