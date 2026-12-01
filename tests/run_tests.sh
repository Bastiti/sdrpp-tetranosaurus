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
build/test_crypto

if [ ! -x "$WORK/libtetra-build/tetra_gen" ] || [ ! -x "$WORK/libtetra-build/tetra_tmo_gen" ]; then
    [ -d "$WORK/libtetra" ] || git clone -q "$LIBTETRA_REPO" "$WORK/libtetra"
    git -C "$WORK/libtetra" checkout -q "$LIBTETRA_REF"
    cmake -S "$WORK/libtetra" -B "$WORK/libtetra-build" -DCMAKE_BUILD_TYPE=Release -DTETRA_BUILD_TESTS=OFF > /dev/null
    cmake --build "$WORK/libtetra-build" -j"$(nproc)" --target tetra_gen tetra_tmo_gen > /dev/null
fi

# ETSI reference speech codec (EN 300 395-2), test oracle for the in-house ACELP decoder.
# Patches from cropinghigh/sdrpp-tetra-demodulator make it build on 64-bit compilers.
ETSI_ZIP_URL=https://www.etsi.org/deliver/etsi_en/300300_300399/30039502/01.03.01_60/en_30039502v010301p0.zip
ETSI_ZIP_MD5=a8115fe68ef8f8cc466f4192572a1e3e
ETSI_OPT=()
if [ ! -x "$WORK/etsi/sdecoder" ]; then
    mkdir -p "$WORK/etsi"
    if curl -fsSL -A "Mozilla/5.0" -o "$WORK/etsi/codec.zip" "$ETSI_ZIP_URL" &&
       echo "$ETSI_ZIP_MD5  $WORK/etsi/codec.zip" | md5sum -c --quiet; then
        rm -rf "$WORK/etsi/src" && mkdir -p "$WORK/etsi/src"
        unzip -q -L "$WORK/etsi/codec.zip" -d "$WORK/etsi/src"
        ( cd "$WORK/etsi/src/c-code" && for f in *; do n=$(echo "$f" | tr I i); [ "$f" = "$n" ] || mv -- "$f" "$n"; done )
        [ -d "$WORK/patches" ] || git clone -q --depth 1 https://github.com/cropinghigh/sdrpp-tetra-demodulator "$WORK/patches"
        P="$WORK/patches/src/decoder/etsi_codec-patches"
        for p in $(cat "$P/series"); do patch -s -p1 -d "$WORK/etsi/src" < "$P/$p"; done
        C="$WORK/etsi/src/c-code"
        COMMON="$C/sub_sc_d.c $C/sub_dsp.c $C/fbas_tet.c $C/fexp_tet.c $C/fmat_tet.c $C/tetra_op.c"
        gcc -O2 -w -I"$C" -o "$WORK/etsi/sdecoder" "$C/sdecoder.c" "$C/sdec_tet.c" $COMMON
        gcc -O2 -w -I"$C" -o "$WORK/etsi/scoder" "$C/scoder.c" "$C/scod_tet.c" $COMMON
    else
        echo "WARNING: could not fetch the ETSI reference codec, ACELP tests will be SKIPPED"
    fi
fi
[ -x "$WORK/etsi/sdecoder" ] && ETSI_OPT=(--etsi "$WORK/etsi")

python3 tests/e2e.py --gen "$WORK/libtetra-build" --cli build/tetra_cli --acelp build/acelp_decode --work "$WORK" "${ETSI_OPT[@]}"
