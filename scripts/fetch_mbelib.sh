#!/bin/bash
# Fetch and build mbelib (AMBE/AMBE+2/IMBE vocoder) as a static lib for the optional digital-voice
# decoders (DMR, D-STAR, YSF, P25). mbelib is third-party, ISC-licensed, and REVERSE-ENGINEERED:
# it is not redistributed in this repo and is not part of the TETRA plugin. See its own COPYRIGHT
# and the PATENT NOTICE in its README before enabling in your jurisdiction.
set -e
cd "$(dirname "$0")/.."

MBELIB_REPO=${MBELIB_REPO:-https://github.com/szechyjs/mbelib}
MBELIB_REF=${MBELIB_REF:-9a04ed5}        # pinned for reproducibility
SRC=build/mbelib-src

if [ ! -d "$SRC" ]; then
    git clone -q "$MBELIB_REPO" "$SRC"
fi
git -C "$SRC" checkout -q "$MBELIB_REF"

if [ ! -f "$SRC/libmbe.a" ]; then
    ( cd "$SRC"
      gcc -O2 -fPIC -w -I. -c ambe3600x2400.c ambe3600x2450.c imbe7200x4400.c imbe7100x4400.c ecc.c mbelib.c
      ar rcs libmbe.a ambe3600x2400.o ambe3600x2450.o imbe7200x4400.o imbe7100x4400.o ecc.o mbelib.o )
fi
echo "mbelib ready: $SRC/libmbe.a ($(git -C "$SRC" rev-parse --short HEAD))"
