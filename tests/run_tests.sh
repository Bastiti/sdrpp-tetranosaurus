#!/bin/bash
# Unit tests plus end-to-end tests. The end-to-end signals come from libtetra's generators
# (a test-only dependency, fetched and built here; nothing from it goes into the plugin).
set -euo pipefail
cd "$(dirname "$0")/.."
LIBTETRA_REPO=${LIBTETRA_REPO:-https://github.com/sp5wwp/libtetra}
LIBTETRA_REF=${LIBTETRA_REF:-6fc088c}
WORK=${TEST_WORKDIR:-build/test-work}
mkdir -p "$WORK"

./build.sh
build/test_coding

if [ ! -x "$WORK/libtetra-build/tetra_gen" ] || [ ! -x "$WORK/libtetra-build/tetra_tmo_gen" ]; then
    [ -d "$WORK/libtetra" ] || git clone -q "$LIBTETRA_REPO" "$WORK/libtetra"
    git -C "$WORK/libtetra" checkout -q "$LIBTETRA_REF"
    cmake -S "$WORK/libtetra" -B "$WORK/libtetra-build" -DCMAKE_BUILD_TYPE=Release -DTETRA_BUILD_TESTS=OFF > /dev/null
    cmake --build "$WORK/libtetra-build" -j"$(nproc)" --target tetra_gen tetra_tmo_gen > /dev/null
fi

python3 tests/e2e.py --gen "$WORK/libtetra-build" --cli build/tetra_cli --work "$WORK"
