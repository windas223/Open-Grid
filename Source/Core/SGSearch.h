// =============================================================================
//  Open Grid - module search scoring (v36): fuzzy, typo-tolerant, by function / keyword / musical use.
//  UI-free (unit-tested). score() > 0 means "matches"; higher = better (name hits beat help-text hits).
// =============================================================================
#pragma once
#include <string>
#include <vector>
#include <algorithm>
#include <cctype>
#include <map>

namespace sg::search
{
inline std::string low (std::string s) { for (auto& c : s) c = (char) std::tolower ((unsigned char) c); return s; }
inline std::vector<std::string> words (const std::string& s)
{
    std::vector<std::string> w; std::string cur;
    for (char ch : low (s)) { if (std::isalnum ((unsigned char) ch)) cur += ch; else { if (! cur.empty()) w.push_back (cur); cur.clear(); } }
    if (! cur.empty()) w.push_back (cur);
    return w;
}
// Damerau-Levenshtein (optimal string alignment), early exit above 'maxD'
inline int editDistance (const std::string& a, const std::string& b, int maxD = 3)
{
    const int n = (int) a.size(), m = (int) b.size();
    if (std::abs (n - m) > maxD) return maxD + 1;
    std::vector<std::vector<int>> d ((size_t) n + 1, std::vector<int> ((size_t) m + 1));
    for (int i = 0; i <= n; ++i) d[(size_t) i][0] = i;
    for (int j = 0; j <= m; ++j) d[0][(size_t) j] = j;
    for (int i = 1; i <= n; ++i)
    {
        int rowMin = 1 << 20;
        for (int j = 1; j <= m; ++j)
        {
            const int c = a[(size_t) i - 1] == b[(size_t) j - 1] ? 0 : 1;
            int v = std::min ({ d[(size_t) i - 1][(size_t) j] + 1, d[(size_t) i][(size_t) j - 1] + 1, d[(size_t) i - 1][(size_t) j - 1] + c });
            if (i > 1 && j > 1 && a[(size_t) i - 1] == b[(size_t) j - 2] && a[(size_t) i - 2] == b[(size_t) j - 1]) v = std::min (v, d[(size_t) i - 2][(size_t) j - 2] + 1);
            d[(size_t) i][(size_t) j] = v; rowMin = std::min (rowMin, v);
        }
        if (rowMin > maxD) return maxD + 1;
    }
    return d[(size_t) n][(size_t) m];
}
// how well one query token matches one word (0 = not at all)
inline float tokenVsWord (const std::string& t, const std::string& w)
{
    if (t == w) return 1.0f;
    if (w.rfind (t, 0) == 0) return t.size() >= 2 ? 0.92f : 0.6f;          // prefix
    if (t.size() >= 3 && w.find (t) != std::string::npos) return 0.75f;    // inside
    if (t.size() >= 4)
    {
        const int maxD = t.size() >= 7 ? 2 : 1;
        // typo against the whole word, or against the word's prefix of the query's length (typing in progress)
        const int d1 = editDistance (t, w, maxD), d2 = w.size() > t.size() ? editDistance (t, w.substr (0, t.size()), maxD) : maxD + 1;
        const int d = std::min (d1, d2);
        if (d <= maxD) return d == 1 ? 0.7f : 0.55f;
    }
    return 0.0f;
}
// musical uses / functions -> words that appear in matching modules (ids, names, categories)
inline const std::map<std::string, std::vector<std::string>>& synonyms()
{
    static const std::map<std::string, std::vector<std::string>> m {
        { "bass", { "saw", "square", "filter", "ladder", "sub", "drive" } }, { "pad", { "supersaw", "chorus", "reverb", "wavetable", "unison" } },
        { "lead", { "saw", "supersaw", "glide", "distortion" } }, { "pluck", { "karplus", "string", "adsr", "envelope" } },
        { "drum", { "noise", "envelope", "euclid", "trigger", "drums" } }, { "kick", { "sine", "envelope", "pitch" } },
        { "space", { "reverb", "delay" } }, { "echo", { "delay" } }, { "wide", { "stereo", "chorus", "pan", "width" } },
        { "dirt", { "distortion", "drive", "bitcrush", "fold" } }, { "warm", { "saturation", "ladder", "tube" } },
        { "vibrato", { "lfo" } }, { "tremolo", { "lfo", "vca", "tremolo" } }, { "wobble", { "lfo", "filter" } },
        { "melody", { "sequencer", "arpeggiator", "scale" } }, { "rhythm", { "euclid", "clock", "sequencer", "gate" } },
        { "harmony", { "chord", "scale", "transpose" } }, { "autotune", { "pitch", "follower", "quantize" } },
        { "vocal", { "vocoder", "formant", "pitch" } }, { "voice", { "vocoder", "formant" } }, { "guitar", { "pitch", "follower", "karplus", "string" } },
        { "sidechain", { "compressor", "follow", "duck" } }, { "loud", { "compressor", "limiter" } }, { "eq", { "filter", "bell", "eq" } },
        { "random", { "random", "noise", "probability", "dice", "humanize" } }, { "math", { "add", "multiply", "scale" } },
        { "sample", { "sampler", "granular", "resynth" } }, { "texture", { "granular", "noise", "resynth" } }, { "fm", { "fm", "operator", "crossmod" } },
        { "envelope", { "adsr", "mseg" } }, { "modulation", { "lfo", "envelope", "mseg", "random" } }, { "tune", { "tuner", "pitch" } } };
    return m;
}

struct Fields { std::string name, id, category, help; };

inline float score (const std::string& query, const Fields& f)
{
    const auto q = words (query);
    if (q.empty()) return 1.0f;
    const auto nameW = words (f.name), idW = words (f.id), catW = words (f.category), helpW = words (f.help);
    float total = 0.0f;
    for (const auto& t : q)
    {
        float best = 0.0f;
        for (const auto& w : nameW) best = std::max (best, tokenVsWord (t, w) * 1.0f);
        for (const auto& w : idW)   best = std::max (best, tokenVsWord (t, w) * 0.95f);
        for (const auto& w : catW)  best = std::max (best, tokenVsWord (t, w) * 0.8f);
        if (best < 0.9f)
        {
            if (auto it = synonyms().find (t); it != synonyms().end())
            {
                // the more of the use's words a module has, the better it fits ("autotune": pitch + follower > pitch)
                int hits = 0;
                for (const auto& syn : it->second)
                {
                    bool hit = false;
                    for (const auto& w : nameW) hit |= w == syn || w.rfind (syn, 0) == 0;
                    for (const auto& w : idW)   hit |= w == syn || w.rfind (syn, 0) == 0;
                    hits += hit ? 1 : 0;
                }
                if (hits > 0) best = std::max (best, 0.55f + 0.1f * (float) std::min (hits, 3));
            }
            if (t.size() >= 3) for (const auto& w : helpW) best = std::max (best, tokenVsWord (t, w) * 0.5f);
        }
        if (best < 0.25f) return 0.0f;                     // every query word has to match something
        total += best;
    }
    return total / (float) q.size();
}
} // namespace sg::search
