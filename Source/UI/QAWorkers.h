#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
namespace sgui::qaworkers {
inline unsigned budget(unsigned threads, std::uint64_t availableMiB, size_t jobs)
{
    if (!jobs) return 0;
    // Leave 2 GiB to Windows and the host. This estimate is not a reservation.
    const auto memory = availableMiB > 2048 ? (availableMiB - 2048) / 768 : 0;
    const auto cpu = std::max(1u, threads / 2);
    return static_cast<unsigned>(std::min<std::uint64_t>({12, jobs, cpu, std::max<std::uint64_t>(1, memory)}));
}
struct Phase {
    bool analysis, timing, structure;
    size_t end;
};
inline Phase phase(size_t cursor, size_t n, bool full, bool structureOnly)
{
    if (!full || structureOnly) return {false,false,structureOnly,n};
    if (cursor < n) return {true,false,false,n};
    if (cursor < 2*n) return {false,true,false,2*n};
    return {false,false,true,3*n};
}
}

#include <numeric>
#include <vector>
namespace sgui::qaworkers {
// Worker indices stay immutable. Only the UI permutes the unfinished suffix
// of the checkpoint list, so its prefix always describes committed results.
class PendingOrder {
    std::vector<size_t> slots;
public:
    void reset(size_t count) {
        slots.resize(count);
        std::iota(slots.begin(), slots.end(), size_t{0});
    }
    template<class Ids, class Results>
    size_t take(size_t base, size_t cursor, Ids& ids, const Results& results) {
        const auto none = results.size();
        if (ids.empty() || cursor < base || slots.size()!=none || cursor-base >= none
            || none > ids.size()-base%ids.size()) return none;
        const size_t first = cursor-base;
        for (size_t i=first; i<none; ++i) {
            if (!results[slots[i]].ready) continue;
            if (i!=first) {
                std::swap(slots[first], slots[i]);
                std::swap(ids[cursor%ids.size()], ids[base%ids.size()+i]);
            }
            return slots[first];
        }
        return none;
    }
};
}
