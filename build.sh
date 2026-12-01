#!/bin/bash
# Builds the core library objects, codec, CLI and tests (the SDR++ module uses CMake).
set -e
cd "$(dirname "$0")"

rm -rf build/obj && mkdir -p build/obj
for f in core/*.cpp; do g++ -O2 -g -std=c++17 -Wall -Wextra -Wno-unused-parameter -Icore -c $f -o build/obj/$(basename $f .cpp).o; done

g++ -O2 -std=c++17 -Icore cli/tetra_cli.cpp build/obj/*.o -o build/tetra_cli
g++ -O2 -std=c++17 tests/test_coding.cpp core/coding.cpp -o build/test_coding
g++ -O2 -std=c++17 tests/test_crypto.cpp core/crypto.cpp -o build/test_crypto
g++ -O2 -std=c++17 tests/acelp_decode.cpp core/acelp.cpp -o build/acelp_decode
