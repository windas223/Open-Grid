#!/usr/bin/env bash
# Portable core-only GCC test. The omitted registrations and Script discovery
# are unrelated to these graph families and are never invoked by these tests.
# This is not an application build or a replacement for Windows/MSVC/JUCE QA.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
core="$root/Source/Core"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cat >"$tmp/unused.cpp" <<'STUB'
#include "SGNode.h"
#include "SGNodesV5.h"
namespace sg {
#define EMPTY(x) void x(Registry&) {}
EMPTY(registerSpectralModules) EMPTY(registerGranularModules) EMPTY(registerFilterModules)
EMPTY(registerExtModules) EMPTY(registerV4Modules) EMPTY(registerV5Modules)
EMPTY(registerV8Modules) EMPTY(registerCppModules) EMPTY(registerResonatorModules)
EMPTY(registerV16Modules) EMPTY(registerCore6Modules) EMPTY(registerFFTModules)
EMPTY(registerResynthXModules) EMPTY(registerV17Modules) EMPTY(registerV18Modules)
EMPTY(registerV19Modules) EMPTY(registerV22Modules) EMPTY(registerV23Modules) EMPTY(registerV24Modules)
std::shared_ptr<const script::Program> ScriptNode::replaceInPatch(Patch&,int,const std::string&,float){return {};}
}
STUB
export core tmp
export CXX="${CXX:-g++}"
printf '%s\n' SGEngine SGModulesBasic SGModulesOsc SGModulesSeq SGModulesFX SGModulesMod SGScript SGUnison SGTuning SGSysMem |
    xargs -P "${JOBS:-4}" -I {} bash -c '"$CXX" -std=c++20 -O1 -ffunction-sections -fdata-sections -pthread -I"$core" -c "$core/{}.cpp" -o "$tmp/{}.o"'
"$CXX" -std=c++20 -O1 -ffunction-sections -fdata-sections -pthread -I"$core" -c "$tmp/unused.cpp" -o "$tmp/unused.o"
"$CXX" -std=c++20 -O1 -ffunction-sections -fdata-sections -pthread -I"$core" -c "$root/Tests/InstrumentAlgorithmTests.cpp" -o "$tmp/test.o"
"$CXX" -pthread -Wl,--gc-sections "$tmp"/*.o -o "$tmp/test"
"$tmp/test"
