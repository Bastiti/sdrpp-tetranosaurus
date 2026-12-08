# sdrpp-tetranosaurus

*A TETRA decoder for SDR++ with a big appetite for bits.*

Tetranosaurus is an [SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) module that decodes TETRA radio:
the trunked network downlink (TMO, a base station talking to radios) and Direct Mode (DMO, radios talking to
each other without a network). It shows what the network is doing, slot by slot, and plays the speech. It also
decodes the amateur digital-voice modes **DMR**, **YSF** (System Fusion) and **D-STAR**.

Everything from the radio samples to the audio is implemented here, from the ETSI standards. The module links nothing
but SDR++ itself. The one exception is optional: speech in DMR, YSF and D-STAR needs mbelib, which you can choose to
build in (see [Building](#dmr-ysf-and-d-star-speech-mbelib)).

## What you get

- **Cell information**: network (MCC/MNC), colour code, location area, carrier and frequencies, services,
  security class, neighbour cells, network time. Non-standard settings are flagged (for example a duplex spacing
  that radios cannot derive from the broadcast).
- **Timeslot ribbon**: the last 72 frames of all four timeslots, coloured by what each slot carried
  (control, sync, speech, stolen signalling, encrypted, unallocated, CRC error). Hover a cell for details.
- **Constellation**: the π/4-DQPSK star (8 points), or the 4-point differential view the bit decisions use.
- **Calls**: who called whom, group or individual, timeslot, current talker, duration, how the call ended.
- **SDS**: status messages, text messages (GSM 7-bit, Latin-1, UCS-2), location (LIP) and raw data.
- **Log**: every decoded MAC, LLC, MLE, MM, CMCE, SDS and SNDCP message, with layer filters and search.
- **Audio**: speech from the timeslot you choose (Auto, TS1 to TS4, Off).
- **Decryption**: TEA1/TEA3 with a static cipher key (SCK) you enter, for a network whose key you hold (e.g. your own).
- **Signal**: modulation error ratio, frequency offset, per-channel CRC statistics.
- **DMR, YSF, D-STAR**: who is talking (DMR radio ID and talkgroup from the voice header; YSF callsigns and radio
  IDs; D-STAR callsigns, repeaters and the 20-character message), an activity ribbon per slot or frame, a symbol scope
  with the ideal levels and decision thresholds, and the speech (DMR: Auto, Slot 1, Slot 2 or Off).

## Using it

1. In SDR++ open **Module Manager**, pick `tetranosaurus`, give it a name and press **+**.
2. In its menu choose the system (**TETRA**, **DMR**, **YSF** or **D-STAR**; for TETRA, then **TMO** or **DMO**) and
   put the VFO on the carrier.
   The VFO is 25 kHz wide for TETRA and 12.5 kHz for the others; the digital-voice modes tolerate about 2 kHz of
   mistuning, and the menu shows the measured offset. With an RTL-SDR, tune the centre a little off the carrier so
   the DC spike stays outside the channel.
3. Tick **Monitor window** for the full view. In TMO, **Audio from** selects the timeslot you hear.

Clicks on the monitor window stay in the window; the waterfall behind it is not tuned.

### Decrypting your own network

If you hold the static cipher key for the network (for example your own base station), set **Decrypt** to TEA1 or
TEA3 and enter the 80-bit SCK as 20 hex digits. Encrypted control messages and voice on that network then decode.
The effective key is derived from the SCK with the cell's carrier number, location area and colour code (TB5), and the
keystream from the TDMA time and hyperframe, all of which the module already recovers from the broadcast. TEA2 and
authentication-derived keys (CCK/DCK/GCK) are not handled; fragmented encrypted messages are shown as encrypted.

## How it works

```
VFO 72 kS/s ─► demodulator ─► slot sync ─► channel decoding ─► MAC ─► LLC ─► MLE ─► MM / CMCE / SDS ─► model ─► UI
                (soft bits)                       │                                                       ▲
                                                  └─► TCH/S speech ─► ACELP decoder ─► audio (8 kHz)      │
                                                                         timeslot selection ──────────────┘
```

### 1. Demodulator (`core/demod.cpp`)

TETRA sends 18 000 symbols per second with π/4-DQPSK: every symbol turns the carrier phase by ±45° or ±135°,
which carries two bits. The module asks SDR++ for 72 kS/s (4 samples per symbol) and then:

- **Matched filter**: a root-raised-cosine filter (roll-off 0.35), the counterpart of the transmitter's filter, so
  the symbols don't smear into each other.
- **Timing recovery**: a Gardner detector finds the best sampling instant between samples; an interpolator takes
  the sample there.
- **Differential detection**: each symbol is compared with the previous one. Only the phase *change* matters, so
  the receiver needs no carrier phase lock.
- **Frequency correction**: raising the phase change to the 4th power removes the modulation and leaves the
  frequency error, which steers a local oscillator. While nothing is locked, a coarse estimator pulls in large
  offsets first (for example a cheap dongle that is several kHz off).
- **Soft bits**: instead of hard 0/1 decisions, each bit comes out with a confidence. The error correction uses it
  and gains a few dB over hard decisions.
- **Inverted spectrum** is detected from the training sequences and corrected automatically.
- In DMO the signal comes in bursts: the AGC reacts quickly and the loops freeze between bursts so they keep
  their timing.

### 2. Slot synchronisation (`core/decoder.cpp`)

A TETRA frame has four timeslots of 510 bits. Each burst carries a known **training sequence** in the middle:
the 38-bit sync sequence in synchronisation bursts, or one of two 22-bit sequences in normal bursts (one channel
per slot, or two half-slot channels).

The decoder searches the bit stream for the sync sequence, decodes the synchronisation block behind it, and when
its CRC is correct it knows the slot boundaries and the time (timeslot, frame, multiframe). From then on it checks
the training sequence of every slot, allowing a ±2 symbol slip, and drops back to searching if they disappear.

### 3. Channel decoding (`core/coding.cpp`)

The bits on air are protected and shuffled. For each block the decoder undoes, in order:

| Step | What it undoes |
|---|---|
| Descrambling | a 32-bit LFSR keyed by the cell (MCC, MNC, colour code) or, in DMO, by the transmitting radio |
| Deinterleaving | the bits were spread over the block so a short fade only hits a few of them |
| Depuncturing | a rate 1/4 convolutional code with bits removed to reach rate 2/3 |
| Viterbi decoding | soft-decision maximum likelihood, 16 states |
| CRC-16 | tells whether the block is right |

The access assignment field (AACH, which says what each slot is used for) uses a Reed-Muller (30,14) code,
decoded here by maximum likelihood over all 16 384 codewords. Speech (TCH/S) has its own protection: three
classes of bits with different code rates and an 8-bit CRC on the most sensitive class.

### 4. Protocol layers (`core/protocol.cpp`, `core/dmo_protocol.cpp`)

- **MAC**: MAC-RESOURCE (addressed messages), fragmentation and reassembly, broadcasts (SYNC, SYSINFO,
  ACCESS-DEFINE), channel allocations, encryption flags.
- **LLC**: basic link messages, with or without checksum.
- **MLE**: network broadcast (neighbour cells, network time).
- **MM**: registrations, group attachments.
- **CMCE**: call setup, connect, transmission grants, releases, SDS, status.
- **DMO**: DMAC-SYNC (split over two blocks), DMAC-DATA, fragmentation, DM-SETUP/OCCUPIED/RELEASE/TX CEASED,
  reservations and SDS. DMO bursts are scrambled with a code made from the transmitting radio's address, learnt from
  its synchronisation bursts.

Calls are followed across messages: a setup creates the call, transmission grants set the current talker, and the
channel allocation tells which timeslot carries the speech.

### 5. Speech (`core/acelp.cpp`)

TETRA speech uses ACELP at 4.567 kbit/s: every 30 ms, 137 bits describe the voice as a filter (the vocal tract,
10 line spectral pairs from three codebooks), a pitch period (from the recent past of the excitation) and an
algebraic pulse pattern, with their gains. The decoder rebuilds the excitation, runs it through the filter and
outputs 8 kHz audio. Bad frames are concealed by reusing and fading the last good parameters.

This is an in-house implementation of the decoder defined in ETSI EN 300 395-2, using the standard's
fixed-point arithmetic so it is bit-exact with the reference. The numeric codec tables (LSP codebooks, gain
quantiser, log/pow and the pitch interpolation filter) are ETSI copyright and are **not** stored in this
repository: they are downloaded from the official ETSI deliverable at build time (see [Building](#building)).

In **Auto** mode the speech comes from the timeslot that most recently carried good speech and stays there while
it keeps talking; TS1 to TS4 force a timeslot.

## Building

### Speech codec tables (ETSI)

The ACELP codec tables are not in this repository. On the first configure/build (`ENABLE_ETSI_ACELP=ON`, the
default) `scripts/fetch_etsi_tables.py` downloads the official **ETSI EN 300 395-2** reference package, parses the
exact table values out of its C sources, and writes `build/generated/acelp_tables.h` (regenerated from
`01.03.01`/`01.03.03`, byte-for-byte what the project was verified against). It needs Python 3 (standard library
only) and internet access.

- **Offline:** download the deliverable zip yourself and point the build at it with
  `-DETSI_ACELP_ZIP=<path>` (CMake) or `ETSI_ACELP_ZIP=<path> ./build.sh`.
- **No audio:** configure with `-DENABLE_ETSI_ACELP=OFF` (CMake) or `ENABLE_ETSI_ACELP=OFF ./build.sh`. Speech then
  decodes to silence; demodulation, signalling, DMO/TMO and crypto are unaffected. The precompiled plugins from
  GitHub Actions are built this way, so they contain no ETSI data — build locally for speech.

### DMR, YSF and D-STAR speech (mbelib)

These modes use DVSI vocoders (AMBE, AMBE+2, IMBE) that have no open specification. Their speech is decoded by
[mbelib](https://github.com/szechyjs/mbelib), a reverse-engineered third-party library (ISC licence; read the patent
notice in its README before enabling it where you live). It is off by default. Configure the module with
`-DENABLE_AMBE=ON` (on Windows: `powershell -ExecutionPolicy Bypass -File windows\build.ps1 -EnableAmbe`; for the command-line decoders:
`ENABLE_AMBE=ON ./build.sh`) and it is fetched at a pinned commit and compiled in. Without it the modes decode everything except the speech, and the menu says so.

### Windows 10/11

From a PowerShell prompt in this folder:

```powershell
powershell -ExecutionPolicy Bypass -File windows\build.ps1
```

The script checks for Git, CMake and the Visual Studio C++ build tools (and prints the `winget` command for anything
missing), installs what SDR++'s own Windows build uses (PothosSDR for VOLK, vcpkg for fftw3, glfw3 and zstd), finds
the exact SDR++ commit the current nightly was built from, builds the module in that source tree and writes a
ready-to-run SDR++ nightly with the module in `dist\sdrpp_windows_x64`.

**The DLL only works in the exact SDR++ build it was compiled against.** SDR++ has no plugin compatibility check: a
DLL built for another version crashes SDR++ as soon as the module is added. Use the `sdrpp.exe` from the output
folder (`tetranosaurus_build.txt` names the SDR++ commit), not an older install.

Without a local toolchain: every push builds everything on GitHub Actions; download
`sdrpp-with-tetranosaurus-windows-x64` from the run's artifacts.

### Linux

Build SDR++ from source, then build the module against it:

```sh
cmake -B build-mod -DCMAKE_BUILD_TYPE=Release \
      -DSDRPP_MODULE_CMAKE=<sdrpp build>/sdrpp_module.cmake -DSDRPP_CORE_ROOT=<sdrpp source>/core
cmake --build build-mod
cp build-mod/tetranosaurus.so <sdrpp prefix>/lib/sdrpp/plugins/
```

## Tests

```sh
tests/run_tests.sh
```

- Unit tests of the channel coding: round trips with bit errors and erasures, CRC detection, AACH correction.
- TMO and DMO signals synthesised by [libtetra](https://github.com/sp5wwp/libtetra)'s generators, with frequency
  offsets and noise: cell, calls, SDS, fragmented messages, timeslot selection; decoded speech frames and DMO traffic
  are compared bit for bit with what the generator sent.
- The ACELP decoder against the ETSI reference codec: encoded speech, random and bad frames, and the whole chain from
  radio signal to audio, all bit-exact.

libtetra and the ETSI codec are fetched and built by the script as test tools only; nothing from them is in the module.

`build/tetra_cli` runs the same decoder on IQ recordings:

```sh
build/tetra_cli [--dmo] [--audio N] [--speech-out f.ser] [--traffic-out f.txt] <file> <cu8|cs16|cf32> <sample_rate> <offset_hz> [out.wav]
```

## Not decoded

- Encrypted traffic with TEA2, or with derived keys (CCK/DCK/GCK): only a static SCK with TEA1/TEA3 is supported.
- The uplink (radios to base station).
- TEDS (TETRA high-speed data) and the advanced link (AL) of the LLC.
- DMO through a gateway (DM-GATE).

## Credits

- The speech channel coding tables in `core/speech_tables.h` (bit classes, puncturing, CRC sets) are data from the
  ETSI EN 300 395-2 reference implementation.
- The ACELP codebook tables in `core/acelp_tables.h` are data from the ETSI EN 300 395-2 reference implementation.
- The TEA1/TEA3 tables in `core/crypto_tables.h` are data from the published cipher descriptions (Midnight Blue B.V., 2023).
- The AMBE frame deinterleave tables in `core/dv_tables.h` are from [DSD](https://github.com/szechyjs/dsd) (ISC); the
  YSF full-rate voice bit order is from gr-ysf, via [dsd-fme](https://github.com/lwvmobile/dsd-fme). The DMR, YSF and
  D-STAR decoders were checked bit for bit against DSD and dsd-fme on real captures.
