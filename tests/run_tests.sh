#!/bin/sh
# Builds and runs the CPU tests on Linux or macOS. Usage: tests/run_tests.sh <path to openfx> <path to stb>
set -e
OFX=${1:-third_party/openfx}; STB=${2:-third_party/stb}
cd "$(dirname "$0")/.."
g++ -std=c++17 -O2 -Isrc -I"$OFX/include" -I"$STB" tests/test_render.cpp src/MatteStore.cpp src/BrowserLauncher.cpp -o build_test -ldl
./build_test "$(pwd)/mattes" render_test.png
