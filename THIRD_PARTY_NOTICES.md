# Third-party notices

Tetranosaurus is licensed under the GNU General Public License, version 3 or (at your option) any later version
(see `LICENSE`). It is an SDR++ module and links against SDR++'s core library, which is GPL-3.0.

This file lists the material in this repository, or added to it at build time, that comes from elsewhere, with the
notices its licences require.

## In this repository

### DSD: AMBE frame deinterleave tables and DMR burst layout

`core/dv_tables.h` (the `rW`, `rX`, `rY`, `rZ`, `dW` and `dX` tables) and the DMR voice burst walk in
`cli/dmr_decode.cpp` are taken or ported from DSD (https://github.com/szechyjs/dsd), `dmr_const.h`, `dstar_const.h`
and `dmr_voice.c`. The YSF and D-STAR frame layouts followed by `core/dv.cpp` and `cli/ysf_decode.cpp` were read from
dsd-fme (https://github.com/lwvmobile/dsd-fme), which carries the same notice for that code:

```
Copyright (C) 2010 DSD Author
GPG Key ID: 0x3F1D7FD0 (74EF 430D F7F2 0A48 FCE6  F630 FAA2 635D 3F1D 7FD0)

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THIS SOFTWARE.
```

### gr-ysf: YSF full-rate voice bit order

`FR_INTERLEAVE` in `core/dv_tables.h` is the position of each IMBE bit in a YSF full-rate voice channel. It comes from
gr-ysf (`fr_vch_decoder_bb_impl.cc`, Copyright 2015 Mathias Weyland, GPL-3.0), via dsd-fme's `ysf.c`, which credits
Sylvain Munaut for working out the order. It is used here under the GPL-3.0.

### ETSI EN 300 395-2: speech channel coding data

`core/speech_tables.h` holds the bit-class positions, puncturing patterns and CRC sets of the TETRA speech channel
coding, extracted from the reference package of ETSI EN 300 395-2 (`arrays.tab`). The content is © ETSI. ETSI's
copyright notice for normative deliverables authorises reproducing and incorporating into products the extracts that
are strictly necessary for the technical implementation of the deliverable; these tables are such an extract (a
receiver cannot decode the speech channel without them).

### TEA1 and TEA3 keystream generator constants

`core/crypto_tables.h` holds the S-boxes and lookup tables of the TETRA TEA1 and TEA3 keystream generators, as published
by Midnight Blue B.V. with their 2023 research ("All cops are broadcasting: TETRA under scrutiny", USENIX Security
2023). ETSI has since released the primitives of the TETRA air-interface algorithms into the public domain (decision
announced 14 November 2023, published 2024). The generators themselves (`core/crypto.cpp`) are written here.

## Added at build time, never stored in this repository

### ETSI EN 300 395-2: ACELP codec tables (TETRA speech)

With `ENABLE_ETSI_ACELP=ON` (the default for local builds) `scripts/fetch_etsi_tables.py` downloads the official
ETSI EN 300 395-2 deliverable and extracts the ACELP codebook tables into `build/generated/acelp_tables.h`. That data
is © ETSI. A build made this way contains it: keep such builds for your own use and do not redistribute them. The
builds published by this project's CI are made with `ENABLE_ETSI_ACELP=OFF` and contain none of it.

### mbelib (DMR, YSF and D-STAR speech)

With `ENABLE_AMBE=ON` (`-EnableAmbe` on Windows) mbelib (https://github.com/szechyjs/mbelib, commit 9a04ed5) is
downloaded and compiled into the module. A build made this way contains mbelib and must carry its notice:

```
Copyright (C) 2010 mbelib Author
GPG Key ID: 0xEA5EFE2C (9E7A 5527 9CDC EBF7 BF1B  D772 4F98 E863 EA5E FE2C)

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THIS SOFTWARE.
```

mbelib's own patent notice also applies to such builds:

```
This source code is provided for educational purposes only.  It is
a written description of how certain voice encoding/decoding
algorythims could be implemented.  Executable objects compiled or
derived from this package may be covered by one or more patents.
Readers are strongly advised to check for any patent restrictions or
licencing requirements before compiling or using this source code.
```

The AMBE+2 half-rate vocoder used by DMR and YSF is reported to remain covered in the United States by US 8,359,197
until about May 2028. Keep builds with mbelib for your own use. The builds published by this project's CI are made
without it.

## Used by the tests only

`tests/run_tests.sh` downloads libtetra (https://github.com/sp5wwp/libtetra, GPL) to generate test signals and the
ETSI EN 300 395-2 reference codec to check the speech decoder against. Neither is part of the module or of any build
of it.
