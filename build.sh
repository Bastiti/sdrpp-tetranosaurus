#!/bin/bash
# Builds the core library objects, codec, CLI and tests (the SDR++ module uses CMake).
#
# The ACELP speech-codec tables are ETSI copyright and are not in this repository. By default
# they are fetched from the ETSI portal into build/generated/acelp_tables.h (standard-library
# Python only). Set ENABLE_ETSI_ACELP=OFF for an audio-free build, or ETSI_ACELP_ZIP=<path> to
# use a local copy of the EN 300 395-2 archive instead of downloading.
set -e
cd "$(dirname "$0")"

GEN=build/generated
mkdir -p "$GEN"
ACELP_FLAGS=("-I$GEN")
if [ "${ENABLE_ETSI_ACELP:-ON}" = "OFF" ]; then
    echo "ENABLE_ETSI_ACELP=OFF: audio-free build (speech -> silence)"
    ACELP_FLAGS=("-DTETRA_NO_ACELP")
elif [ ! -f "$GEN/acelp_tables.h" ]; then
    python3 scripts/fetch_etsi_tables.py "$GEN/acelp_tables.h" ${ETSI_ACELP_ZIP:+--zip "$ETSI_ACELP_ZIP"}
fi

rm -rf build/obj && mkdir -p build/obj
for f in core/*.cpp; do g++ -O2 -g -std=c++17 -Wall -Wextra -Wno-unused-parameter "${ACELP_FLAGS[@]}" -Icore -c $f -o build/obj/$(basename $f .cpp).o; done

g++ -O2 -std=c++17 -Icore cli/tetra_cli.cpp build/obj/*.o -o build/tetra_cli
g++ -O2 -std=c++17 tests/test_coding.cpp core/coding.cpp -o build/test_coding
g++ -O2 -std=c++17 tests/test_crypto.cpp core/crypto.cpp -o build/test_crypto
g++ -O2 -std=c++17 "${ACELP_FLAGS[@]}" -Icore tests/acelp_decode.cpp core/acelp.cpp -o build/acelp_decode

# Optional digital-voice vocoder (DMR/D-STAR/YSF/P25) via mbelib. Off by default: it fetches a
# third-party, reverse-engineered library (see scripts/fetch_mbelib.sh and its patent notice).
if [ "${ENABLE_AMBE:-OFF}" = "ON" ]; then
    scripts/fetch_mbelib.sh
    g++ -O2 -std=c++17 -Ibuild/mbelib-src cli/ambe_decode.cpp build/mbelib-src/libmbe.a -o build/ambe_decode
    echo "built build/ambe_decode (AMBE/AMBE+2/IMBE via mbelib)"
    g++ -O2 -std=c++17 -Ibuild/mbelib-src cli/dmr_decode.cpp core/fsk4.cpp build/mbelib-src/libmbe.a -o build/dmr_decode
    echo "built build/dmr_decode (DMR voice: 48 kHz IQ wav -> 8 kHz speech wav)"
    g++ -O2 -std=c++17 -Ibuild/mbelib-src cli/ysf_decode.cpp core/fsk4.cpp build/mbelib-src/libmbe.a -o build/ysf_decode
    echo "built build/ysf_decode (YSF V/D1, V/D2, VW full-rate voice)"
    g++ -O2 -std=c++17 -Ibuild/mbelib-src cli/dstar_decode.cpp core/gmsk.cpp build/mbelib-src/libmbe.a -o build/dstar_decode
    echo "built build/dstar_decode (D-STAR DV voice, GMSK)"
    g++ -O2 -std=c++17 -DDV_AMBE -Ibuild/mbelib-src cli/dv_cli.cpp core/dv.cpp core/dvcodec.cpp core/fsk4.cpp core/gmsk.cpp build/mbelib-src/libmbe.a -o build/dv_cli
    echo "built build/dv_cli (the plugin's live DMR/YSF/D-STAR decoder, driven from a file)"
fi
