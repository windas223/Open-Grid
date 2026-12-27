#!/usr/bin/env bash
# Core only. JUCE-specific registrations (Resonator, hosted/file and JUCE DSP modules)
# are deliberately excluded; no production implementation is replaced.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
export CXX="${CXX:-g++}" tmp
cat >"$tmp/excluded.cpp" <<'STUB'
#include "SGNode.h"
namespace sg { void registerResonatorModules(Registry&) {} }
STUB
for f in Source/Core/*.cpp; do
 case "$f" in *SGModulesV27.cpp|*SGModulesV33.cpp|*SGModulesV44.cpp|*SGModulesMatrix10.cpp|*SGModulesGraph.cpp|*SGResonator.cpp|*SGMorphEngine.cpp) continue;; esac
 echo "$f"
done | xargs -P "${JOBS:-4}" -I {} bash -c '"$CXX" -std=c++20 -O0 -g0 -ffunction-sections -fdata-sections -pthread -I Source/Core -c "$1" -o "$tmp/$(basename "$1" .cpp).o"' _ {}
"$CXX" -std=c++20 -O1 -ffunction-sections -fdata-sections -I Source/Core -c Tests/ModuleRegistrySmoke.cpp -o "$tmp/test.o"
"$CXX" -std=c++20 -I Source/Core -c "$tmp/excluded.cpp" -o "$tmp/excluded.o"
"$CXX" -pthread -Wl,--gc-sections "$tmp"/*.o -o "$tmp/smoke"
"$CXX" -std=c++20 -O1 -ffunction-sections -fdata-sections -I Source/Core -c Tests/MusicalScaleAndSequencerTest.cpp -o "$tmp/music-test.o"
objects=()
for f in "$tmp"/*.o; do
    case "$f" in */test.o) continue;; esac
    objects+=("$f")
done
"$CXX" -pthread -Wl,--gc-sections "${objects[@]}" -o "$tmp/music-test"
"$tmp/music-test"
"$tmp/smoke" >"$tmp/ids"
mkdir "$tmp/result"
# Each native type has its own process and timeout. A failure cannot prevent other modules testing.
xargs -P "${JOBS:-4}" -I {} bash -c 'id="$1"; timeout 20 "$tmp/smoke" "$id" >"$tmp/result/$id.txt" 2>&1; code=$?; echo "EXIT $code $id" >>"$tmp/result/$id.txt"' _ {} <"$tmp/ids"
cat "$tmp"/result/*.txt
if grep -E '^EXIT [1-9][0-9]* ' "$tmp"/result/*.txt; then exit 1; fi
