#!/bin/sh
# Builds and runs every Open Grid engine test (Linux / macOS). Needs CMake and a C++20 compiler.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
build="$here/../build-tests"
cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --parallel
ctest --test-dir "$build" --output-on-failure --parallel 4 "$@"
