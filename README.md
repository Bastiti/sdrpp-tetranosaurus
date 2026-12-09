# sdrpp-tetranosaurus

*A TETRA, DMR, YSF and D-STAR decoder for SDR++ with a big appetite for bits.*

Tetranosaurus is an [SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) module that decodes digital radio:

- **TETRA**: the trunked network downlink (TMO, a base station talking to radios) and Direct Mode (DMO, radios
  talking to each other without a network). It shows what the network is doing, slot by slot, and plays the speech.
- **DMR**, **YSF** (Yaesu System Fusion) and **D-STAR**, the amateur digital-voice modes: who is talking, to whom,
  through which repeater, and the speech.

Everything from the radio samples to the audio is implemented here, from the standards. The module links nothing but
SDR++ itself. The one exception is optional: speech in DMR, YSF and D-STAR needs mbelib, which you can choose to build
in (see [Speech codecs](#speech-codecs)).

## What you get

### TETRA (TMO and DMO)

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

### DMR, YSF and D-STAR

- **DMR** (Tier II repeater downlink): both timeslots, the colour code, and each voice call with its source radio ID
  and talkgroup or destination ID, group or private, and the encryption flag. Audio from the slot you choose (Auto,
  Slot 1, Slot 2, Off).
- **YSF**: V/D mode 1, V/D mode 2 (DN) and full-rate voice (VW), with the source and destination callsigns and, in
  radio ID mode, the radio IDs.
- **D-STAR**: DV voice with the callsigns (MY, UR), the repeater route (RPT1 to RPT2) and the 20-character message.
- **Activity ribbon**: one row per DMR slot, or one row of YSF/D-STAR frames, coloured by what each burst carried
  (voice, header or sync, data, idle, error).
- **Symbol scope**: the recent symbol values with, optionally, the ideal levels and the decision thresholds drawn in,
  so you can see the deviation and the signal quality at a glance. It also shows the carrier offset.
- **Heard**: every transmission with start time, who to whom, type, length and voice frames (and how many needed
  error correction). **Log** and **Signal** tabs as for TETRA.

## Using it

1. In SDR++ open **Module Manager**, pick `tetranosaurus`, give it a name and press **+**.
2. In its menu choose the system: **TETRA**, **DMR**, **YSF** or **D-STAR**. For TETRA, then choose **TMO** or
   **DMO**; the module remembers which.
3. Put the VFO on the carrier. It is 25 kHz wide for TETRA and 12.5 kHz for the others. The digital-voice modes
   tolerate about 2 kHz of mistuning; the menu shows the measured offset and says when to retune. With an RTL-SDR,
   tune the centre a little off the carrier so the DC spike stays outside the channel.
4. Tick **Monitor window** for the full view. **Audio from** (TETRA) or **Audio** (DMR) selects what you hear.

Clicks on the monitor window stay in the window; the waterfall behind it is not tuned.

### Decrypting your own TETRA network

If you hold the static cipher key for the network (for example your own base station), set **Decrypt** to TEA1 or
TEA3 and enter the 80-bit SCK as 20 hex digits. Encrypted control messages and voice on that network then decode.
The effective key is derived from the SCK with the cell's carrier number, location area and colour code (TB5), and the
keystream from the TDMA time and hyperframe, all of which the module already recovers from the broadcast. TEA2 and
authentication-derived keys (CCK/DCK/GCK) are not handled; fragmented encrypted messages are shown as encrypted.

## Building

### Windows 10/11

Open PowerShell in this folder and run:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\windows\build.ps1 -EnableAmbe
```

The first line only lifts the script restriction for that PowerShell window. The script checks for Git, CMake,
Python and the Visual Studio C++ build tools (and prints the `winget` command for anything missing), installs what
SDR++'s own Windows build uses (PothosSDR for VOLK, vcpkg for fftw3, glfw3 and zstd), finds the exact SDR++ commit
the current nightly was built from, builds the module in that source tree and writes a ready-to-run SDR++ with the
module in `dist\sdrpp_windows_x64`.

| Option | Effect |
|---|---|
| `-EnableAmbe` | Speech for DMR, YSF and D-STAR (compiles mbelib in, see below). Off unless given. |
| `-EnableEtsiAcelp $false` | No TETRA speech, and no ETSI tables in the DLL. On by default. |
| `-SdrppDir <folder>` | Copy the DLL into that SDR++ folder instead of downloading the nightly. It must be the current nightly. |
| `-WorkDir <folder>`, `-OutDir <folder>` | Where the build files and the result go. |

Pass true/false options as above, from inside PowerShell. With `powershell -File windows\build.ps1 …` every argument
arrives as text, so `-EnableEtsiAcelp $false` is rejected there (`-EnableAmbe` works either way).

**The DLL only works in the exact SDR++ build it was compiled against.** SDR++ has no plugin compatibility check: a
DLL built for another version crashes SDR++ as soon as the module is added. Use the `sdrpp.exe` from the output
folder (`tetranosaurus_build.txt` names the SDR++ commit and the speech codecs that are in), not an older install.

Without a local toolchain: every push builds everything on GitHub Actions; download
`sdrpp-with-tetranosaurus-windows-x64` from the run's artifacts. Those builds have **no speech** in any mode: they carry
neither the ETSI codec tables nor mbelib, and come with `LICENSE` and `THIRD_PARTY_NOTICES.md`.

### Linux / macOS

Build SDR++ from source, then build the module against it:

```sh
cmake -B build-mod -DCMAKE_BUILD_TYPE=Release -DENABLE_AMBE=ON \
      -DSDRPP_MODULE_CMAKE=<sdrpp build>/sdrpp_module.cmake -DSDRPP_CORE_ROOT=<sdrpp source>/core \
      -DSDRPP_LIB_DIR=<sdrpp build>
cmake --build build-mod
```

`SDRPP_LIB_DIR` points at the SDR++ build output (the folder containing `libsdrpp_core`); it is
only needed for a standalone build — an in-tree build gets the core target from SDR++ itself.

Copy the resulting `tetranosaurus.so` (Linux) or `tetranosaurus.dylib` (macOS) into SDR++'s plugin folder:

```sh
cp build-mod/tetranosaurus.so <sdrpp prefix>/lib/sdrpp/plugins/
```

or

```sh
cp build-mod/tetranosaurus.dylib /Applications/SDR++.app/Contents/Plugins/
```

Leave out `-DENABLE_AMBE=ON` for a build without DMR/YSF/D-STAR speech; add `-DENABLE_ETSI_ACELP=OFF` for one
without TETRA speech.

### Speech codecs

**TETRA (ETSI tables).** The ACELP codec tables are not in this repository. On the first configure/build
(`ENABLE_ETSI_ACELP=ON`, the default) `scripts/fetch_etsi_tables.py` downloads the official **ETSI EN 300 395-2**
reference package, parses the exact table values out of its C sources, and writes `build/generated/acelp_tables.h`
(regenerated from `01.03.01`/`01.03.03`, byte-for-byte what the project was verified against). It needs Python 3
(standard library only) and internet access.

- **Offline:** download the deliverable zip yourself and point the build at it with
  `-DETSI_ACELP_ZIP=<path>` (CMake) or `ETSI_ACELP_ZIP=<path> ./build.sh`.
- **No TETRA audio:** configure with `-DENABLE_ETSI_ACELP=OFF` (CMake) or `ENABLE_ETSI_ACELP=OFF ./build.sh`. Speech
  then decodes to silence; demodulation, signalling, DMO/TMO and crypto are unaffected.

**DMR, YSF and D-STAR (mbelib).** These modes use DVSI vocoders (AMBE, AMBE+2, IMBE) that have no open
specification. Their speech is decoded by [mbelib](https://github.com/szechyjs/mbelib), a reverse-engineered
third-party library (ISC licence; read the patent notice in its README before enabling it where you live). It is off
by default. With `-DENABLE_AMBE=ON` (CMake), `-EnableAmbe` (Windows script) or `ENABLE_AMBE=ON ./build.sh` (command-line
tools) it is fetched at a pinned commit and compiled in. Without it these modes decode everything except the speech,
and the menu says so.

## How it works

### TETRA

```
VFO 72 kS/s ─► demodulator ─► slot sync ─► channel decoding ─► MAC ─► LLC ─► MLE ─► MM / CMCE / SDS ─► model ─► UI
                (soft bits)                       │                                                       ▲
                                                  └─► TCH/S speech ─► ACELP decoder ─► audio (8 kHz)      │
                                                                         timeslot selection ──────────────┘
```

#### 1. Demodulator (`core/demod.cpp`)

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

#### 2. Slot synchronisation (`core/decoder.cpp`)

A TETRA frame has four timeslots of 510 bits. Each burst carries a known **training sequence** in the middle:
the 38-bit sync sequence in synchronisation bursts, or one of two 22-bit sequences in normal bursts (one channel
per slot, or two half-slot channels).

The decoder searches the bit stream for the sync sequence, decodes the synchronisation block behind it, and when
its CRC is correct it knows the slot boundaries and the time (timeslot, frame, multiframe). From then on it checks
the training sequence of every slot, allowing a ±2 symbol slip, and drops back to searching if they disappear.

#### 3. Channel decoding (`core/coding.cpp`)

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

#### 4. Protocol layers (`core/protocol.cpp`, `core/dmo_protocol.cpp`)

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

#### 5. Speech (`core/acelp.cpp`)

TETRA speech uses ACELP at 4.567 kbit/s: every 30 ms, 137 bits describe the voice as a filter (the vocal tract,
10 line spectral pairs from three codebooks), a pitch period (from the recent past of the excitation) and an
algebraic pulse pattern, with their gains. The decoder rebuilds the excitation, runs it through the filter and
outputs 8 kHz audio. Bad frames are concealed by reusing and fading the last good parameters.

This is an in-house implementation of the decoder defined in ETSI EN 300 395-2, using the standard's
fixed-point arithmetic so it is bit-exact with the reference. The numeric codec tables (LSP codebooks, gain
quantiser, log/pow and the pitch interpolation filter) are ETSI copyright and are **not** stored in this
repository: they are downloaded from the official ETSI deliverable at build time (see [Speech codecs](#speech-codecs)).

In **Auto** mode the speech comes from the timeslot that most recently carried good speech and stays there while
it keeps talking; TS1 to TS4 force a timeslot.

### DMR, YSF and D-STAR (`core/dv.cpp`)

```
VFO 48 kS/s ─► channel filter ─► FM discriminator ─► 4FSK (DMR, YSF) or GMSK (D-STAR) ─► sync ─► frames ─► vocoder ─► audio
                                                                                                 │
                                                                     headers, callsigns, IDs ────┴─► model ─► UI
```

#### Demodulators (`core/fsk4.cpp`, `core/gmsk.cpp`)

DMR and YSF use **4FSK** at 4800 symbols per second: each symbol shifts the carrier by +1944, +648, −648 or −1944 Hz
and carries two bits. D-STAR uses **GMSK** at 4800 bit/s, a smooth binary frequency shift. Both demodulators first
band-limit the channel to ±5 kHz, so noise from outside it does not turn into FM clicks, then take the frequency with
an FM discriminator, filter it (root-raised-cosine for 4FSK, one-bit integration for GMSK) and recover the symbol
timing with a Gardner detector. The carrier offset is tracked as the slow mean of the symbol values.

4FSK needs two decision thresholds (between the outer and inner levels) whose scale depends on the transmitter's
deviation. The decoders fit the levels on each frame's own sync word, so they work from the first frame and through
dead air between transmissions.

#### DMR

A repeater sends a burst every 30 ms, alternating between the two timeslots. Each burst has 108 bits of payload, a
48-bit sync or embedded-signalling field, and 108 more bits; a short CACH field in front of it says which slot it
belongs to.

- **Sync**: a voice sync marks the first burst of a voice superframe (bursts A to F, 360 ms per slot); a data sync
  marks a data or idle burst. The two are exact inverses of each other, so polarity is decided from the structure:
  a slot never carries voice sync in two consecutive bursts.
- **Voice**: every voice burst holds three AMBE+2 frames of 72 bits (20 ms each); the second is split around the
  middle field.
- **Slot type**: data bursts carry a Golay (20,8) protected field with the colour code and the data type.
- **Link control**: the voice header and the terminator carry who calls whom: 196 bits interleaved and protected
  with a BPTC(196,96) block code, then checked with a Reed-Solomon (12,9) code whose parity is masked differently
  for each burst type. The decoder only shows IDs that pass that check.

#### YSF

A frame lasts 100 ms: a 40-bit sync, the FICH (frame information: header, voice or terminator, the voice mode,
the frame number), and the payload.

- **FICH**: deinterleaved, convolutionally decoded (K=5 Viterbi), corrected with four Golay (24,12) words and checked
  with a CRC-16. Only frames whose FICH passes the CRC are taken.
- **V/D mode 2**: five AMBE+2 frames per YSF frame; the 27 most important bits of each are sent three times
  (majority vote), and the voice channel is whitened with a 9-bit pseudo-random sequence.
- **V/D mode 1** uses the DMR frame format; **full-rate voice** carries five IMBE frames.
- **Callsigns**: header and terminator frames carry them in a convolutionally coded, CRC-checked data channel; in
  V/D mode 2 each frame's data channel carries ten more characters.

#### D-STAR

Voice frames last 20 ms: 72 bits of AMBE voice and 24 bits of slow data. Every 21st frame the slow data is a sync
pattern instead, and a transmission ends with a fixed end pattern. The slow data of the other 20 frames, descrambled,
carries the radio header (flags, RPT2, RPT1, UR and MY callsigns, CRC) and a 20-character message, repeated through
the transmission.

#### Speech

The AMBE, AMBE+2 and IMBE frames go to mbelib when it is built in (`core/dvcodec.cpp`); otherwise speech is silent
and everything else works.

## Tests and tools

```sh
tests/run_tests.sh
```

- Unit tests of the TETRA channel coding: round trips with bit errors and erasures, CRC detection, AACH correction.
- TMO and DMO signals synthesised by [libtetra](https://github.com/sp5wwp/libtetra)'s generators, with frequency
  offsets and noise: cell, calls, SDS, fragmented messages, timeslot selection; decoded speech frames and DMO traffic
  are compared bit for bit with what the generator sent.
- The ACELP decoder against the ETSI reference codec: encoded speech, random and bad frames, and the whole chain from
  radio signal to audio, all bit-exact.

libtetra and the ETSI codec are fetched and built by the script as test tools only; nothing from them is in the module.

`build/tetra_cli` runs the TETRA decoder on IQ recordings:

```sh
build/tetra_cli [--dmo] [--audio N] [--speech-out f.ser] [--traffic-out f.txt] [--tea1|--tea3 <sck>] [--force-crypt] \
                <file> <cu8|cs16|cf32> <sample_rate> <offset_hz> [out.wav]
```

`ENABLE_AMBE=ON ./build.sh` also builds the digital-voice tools. They take a 48 kHz IQ WAV of one channel and
write 8 kHz speech. To cut one channel out of a wide SDR++ baseband recording (here 2.56 MS/s, carrier 142.8 kHz
below the centre) and bring it to 48 kHz:

```sh
build/iq_down baseband.wav ch.cs16 2560000 -142800 51200
ffmpeg -f s16le -ar 51200 -ac 2 -i ch.cs16 -af aresample=resampler=soxr -ar 48000 ch48k.wav
```

Then:

```sh
build/dv_cli <dmr|ysf|dstar> ch48k.wav speech.wav [--centre]   # the plugin's decoder, fed in 50 ms chunks
build/dmr_decode ch48k.wav speech.wav                           # whole-file decoders
build/ysf_decode ch48k.wav speech.wav
build/dstar_decode ch48k.wav speech.wav
```

`--centre` (and the whole-file decoders) find the carrier in the file and move it to 0 Hz first.

The DMR, YSF and D-STAR decoders were checked bit for bit against [DSD](https://github.com/szechyjs/dsd) and
[dsd-fme](https://github.com/lwvmobile/dsd-fme) on real repeater and simplex captures: the decoded voice parameters matched
frame for frame, and the IDs and callsigns matched too. `DV_PARAMS=<file>` (and `DMR_AMB`,
`YSF_AMB`, `DSTAR_AMB` for the whole-file tools) dumps those parameters for such comparisons.

## Not decoded

- TETRA: encrypted traffic with TEA2, or with derived keys (CCK/DCK/GCK); only a static SCK with TEA1/TEA3 is
  supported. The uplink (radios to base station), TEDS (high-speed data), the advanced link (AL) of the LLC, and DMO
  through a gateway (DM-GATE).
- DMR: only the repeater downlink; direct mode (radio to radio) and the radios' uplink use other sync patterns.
  Data and CSBK bursts are recognised but not decoded, and the embedded link control in voice bursts is not read, so a
  call joined after its header shows its IDs only at the terminator. Encrypted voice is not decrypted.
- YSF: the contents of data-mode frames (pictures, GPS, Wires-X).
- D-STAR: the radio header at the start of a transmission is not decoded; the same information comes from the slow
  data, a fraction of a second later. D-PRS position data is not decoded.

## Licence and legal use

Tetranosaurus is free software under the **GNU General Public License, version 3 or later** (`LICENSE`). It is an
SDR++ module and links against SDR++'s core, which is GPL-3.0.

**Third-party material** is listed in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md), with the notices its licences
require:

- The AMBE frame deinterleave tables in `core/dv_tables.h` are from [DSD](https://github.com/szechyjs/dsd) (ISC); the
  YSF full-rate voice bit order is from gr-ysf (GPL-3.0), via [dsd-fme](https://github.com/lwvmobile/dsd-fme).
- The speech channel coding tables in `core/speech_tables.h` are an extract of the ETSI EN 300 395-2 reference package
  (© ETSI), as needed to implement that standard.
- The TEA1/TEA3 tables in `core/crypto_tables.h` are the keystream generator constants published by Midnight Blue
  B.V. (2023); ETSI has since released the TETRA algorithm primitives into the public domain.
- The ACELP codec tables (TETRA speech) and mbelib (DMR, YSF and D-STAR speech) are not in this repository. They are
  fetched when you build with them.

**Sharing builds.** The downloads built by GitHub Actions contain no ETSI codec tables and no mbelib, and can be shared
under the GPL. A build you make yourself with TETRA speech (the default) or with `-EnableAmbe` / `-DENABLE_AMBE=ON`
contains ETSI data and/or mbelib: keep it for your own use and do not redistribute it. mbelib's code is ISC-licensed,
but its vocoders may still be covered by patents in some countries (see the notices file).

**Use.** Tetranosaurus is made for radio amateurs: amateur traffic, networks you run or are authorised to monitor, and
research and teaching. Receiving, recording or decrypting communications that are not intended for you is an offence in
many countries. Decryption only works with a key you enter yourself; the module does not recover keys.
