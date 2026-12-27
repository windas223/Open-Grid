// =============================================================================
//  Spectra Grid - microtuning (see SGTuning.h)
// =============================================================================
#include "SGTuning.h"
#include <cmath>
#include <sstream>
#include <cstdlib>
#include <algorithm>

#if defined(SG_WITH_MTS_ESP) && SG_WITH_MTS_ESP && __has_include("libMTSClient.h")
 #include "libMTSClient.h"
 #define SG_MTS 1
#else
 #define SG_MTS 0
#endif

namespace sg
{
namespace
{
std::string trim (const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char) s[a] <= ' ') ++a;
    while (b > a && (unsigned char) s[b - 1] <= ' ') --b;
    return s.substr (a, b - a);
}

// non-comment lines ('!' starts a comment line in both formats)
std::vector<std::string> dataLines (const std::string& text)
{
    std::vector<std::string> r;
    std::istringstream is (text);
    std::string ln;
    while (std::getline (is, ln))
    {
        if (! ln.empty() && ln.back() == '\r') ln.pop_back();
        if (! ln.empty() && ln[0] == '!') continue;
        r.push_back (ln);
    }
    return r;
}
} // namespace

//------------------------------------------------------------------------------
bool ScalaScale::parse (const std::string& text, std::string& err)
{
    cents.clear();
    const auto lines = dataLines (text);
    if (lines.size() < 2) { err = "scl: missing description / note count"; return false; }
    description = trim (lines[0]);
    char* end = nullptr;
    const std::string cnt = trim (lines[1]);
    const long n = std::strtol (cnt.c_str(), &end, 10);
    if (end == cnt.c_str() || n < 0 || n > 4096) { err = "scl: bad note count '" + cnt + "'"; return false; }
    for (size_t i = 2; i < lines.size() && (long) cents.size() < n; ++i)
    {
        const std::string t = trim (lines[i]);
        if (t.empty()) continue;
        // the value is the first token; anything after it is a comment
        const std::string tok = t.substr (0, t.find_first_of (" \t"));
        double c = 0;
        if (tok.find ('.') != std::string::npos) c = std::strtod (tok.c_str(), nullptr);       // cents
        else
        {
            const auto slash = tok.find ('/');
            const double num = std::strtod (tok.substr (0, slash).c_str(), nullptr);
            const double den = slash == std::string::npos ? 1.0 : std::strtod (tok.substr (slash + 1).c_str(), nullptr);
            if (num <= 0 || den <= 0) { err = "scl: bad ratio '" + tok + "' (line " + std::to_string (i + 1) + ")"; return false; }
            c = 1200.0 * std::log2 (num / den);
        }
        cents.push_back (c);
    }
    if ((long) cents.size() != n) { err = "scl: expected " + std::to_string (n) + " notes, found " + std::to_string (cents.size()); return false; }
    if (n == 0) { err = "scl: a scale needs at least one note"; return false; }
    return true;
}

bool KeyboardMap::parse (const std::string& text, std::string& err)
{
    std::vector<std::string> v;
    for (auto& l : dataLines (text)) { auto t = trim (l); if (! t.empty()) v.push_back (t.substr (0, t.find_first_of (" \t"))); }
    if (v.size() < 7) { err = "kbm: needs 7 header values (size, first, last, middle, reference note, frequency, octave degree)"; return false; }
    mapSize = std::atoi (v[0].c_str());
    firstNote = std::clamp (std::atoi (v[1].c_str()), 0, 127);
    lastNote = std::clamp (std::atoi (v[2].c_str()), 0, 127);
    middleNote = std::atoi (v[3].c_str());
    refNote = std::clamp (std::atoi (v[4].c_str()), 0, 127);
    refFreq = std::strtod (v[5].c_str(), nullptr);
    octaveDegree = std::atoi (v[6].c_str());
    if (mapSize < 0 || mapSize > 4096 || refFreq <= 0) { err = "kbm: bad header values"; return false; }
    map.assign ((size_t) mapSize, -1);
    for (int i = 0; i < mapSize; ++i)
    {
        const size_t k = 7 + (size_t) i;
        if (k >= v.size()) break;                                    // missing entries are unmapped
        map[(size_t) i] = (v[k] == "x" || v[k] == "X") ? -1 : std::atoi (v[k].c_str());
    }
    return true;
}

//------------------------------------------------------------------------------
void Tuning::reset()
{
    for (int i = 0; i < 128; ++i) table[i] = (float) i;
    isStd = true; desc = "12-TET";
}

static int floorDiv (int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

bool Tuning::set (const std::string& sclText, const std::string& kbmText, std::string& err)
{
    ScalaScale scl;
    if (trim (sclText).empty()) { scl.description = "12-TET"; for (int i = 1; i <= 12; ++i) scl.cents.push_back (100.0 * i); }
    else if (! scl.parse (sclText, err)) return false;
    KeyboardMap kbm;
    if (! trim (kbmText).empty() && ! kbm.parse (kbmText, err)) return false;

    const int n = scl.size();
    const double period = scl.cents.back();
    auto degreeCents = [&] (int deg)                                  // cents of a scale degree (any integer)
    {
        const int oct = floorDiv (deg, n), d = deg - oct * n;
        return oct * period + (d == 0 ? 0.0 : scl.cents[(size_t) d - 1]);
    };
    const int octDeg = kbm.octaveDegree > 0 ? kbm.octaveDegree : n;
    // scale degree of a key, or INT32_MIN when the key is not mapped
    auto degreeOf = [&] (int key, bool& mapped)
    {
        mapped = true;
        const int rel = key - kbm.middleNote;
        if (kbm.mapSize == 0) return rel;                                   // linear: every key is the next degree
        const int oct = floorDiv (rel, kbm.mapSize), idx = rel - oct * kbm.mapSize;
        const int m = kbm.map[(size_t) idx];
        if (m < 0) { mapped = false; return 0; }
        return oct * octDeg + m;
    };
    bool refMapped = true;
    const double refCents = degreeCents (degreeOf (kbm.refNote, refMapped));
    if (! refMapped) { err = "kbm: the reference note is not mapped"; return false; }
    for (int k = 0; k < 128; ++k)
    {
        bool mapped = true;
        const int deg = degreeOf (k, mapped);
        if (! mapped || k < kbm.firstNote || k > kbm.lastNote) { table[k] = kUnmapped; continue; }
        const double hz = kbm.refFreq * std::exp2 ((degreeCents (deg) - refCents) / 1200.0);
        table[k] = (float) (69.0 + 12.0 * std::log2 (hz / 440.0));
    }
    isStd = true;
    for (int k = 0; k < 128; ++k) isStd &= std::abs (table[k] - (float) k) < 1.0e-4f;
    desc = scl.description.empty() ? std::string ("custom scale") : scl.description;
    return true;
}

//------------------------------------------------------------------------------
namespace mts
{
#if SG_MTS
bool available() noexcept { return true; }
void* registerClient() noexcept { return MTS_RegisterClient(); }
void deregisterClient (void* c) noexcept { if (c) MTS_DeregisterClient ((MTSClient*) c); }
bool hasMaster (void* c) noexcept { return c && MTS_HasMaster ((MTSClient*) c); }
float notePitch (void* c, int note, int ch) noexcept
{
    const double f = MTS_NoteToFrequency ((MTSClient*) c, (char) (note & 127), (char) ch);
    return f > 0 ? (float) (69.0 + 12.0 * std::log2 (f / 440.0)) : (float) note;
}
bool shouldFilter (void* c, int note, int ch) noexcept { return c && MTS_ShouldFilterNote ((MTSClient*) c, (char) (note & 127), (char) ch); }
const char* scaleName (void* c) noexcept { return c ? MTS_GetScaleName ((MTSClient*) c) : ""; }
#else
bool available() noexcept { return false; }
void* registerClient() noexcept { return nullptr; }
void deregisterClient (void*) noexcept {}
bool hasMaster (void*) noexcept { return false; }
float notePitch (void*, int note, int) noexcept { return (float) note; }
bool shouldFilter (void*, int, int) noexcept { return false; }
const char* scaleName (void*) noexcept { return ""; }
#endif
}
} // namespace sg
