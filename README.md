# TETRA Monitor for SDR++

An SDR++ module that decodes TETRA: the trunked downlink (TMO) and Direct Mode (DMO).

- π/4-DQPSK demodulator with soft decisions, automatic frequency correction and inverted-spectrum detection
- TMO: cell information (SYNC, SYSINFO, D-MLE-SYSINFO, neighbour cells, network time), calls, SDS (status, text, LIP), MM and CMCE signalling, speech channel decoding per timeslot
- DMO: DMAC-SYNC/DATA, fragmented messages, DM-SETUP/OCCUPIED/RELEASE/TX CEASED, SDS, traffic
- Monitor window: live timeslot ribbon, constellation, cell, calls, SDS, log with filters, signal statistics
- Audio from any timeslot: Auto, TS1 to TS4, or off

Speech is decoded by an in-house implementation of the TETRA ACELP codec (EN 300 395-2), bit-exact with the ETSI
reference decoder, including bad-frame concealment.

No third-party libraries: the module only uses what SDR++ itself links.

## Using it

1. Open SDR++, go to **Module Manager**, pick `tetra_monitor`, give it a name and press **+**.
2. Choose **TMO** or **DMO** in its menu and put the VFO on the carrier. Tune a little off centre so the RTL-SDR DC spike is outside the 25 kHz channel.
3. Tick **Monitor window** for the full view. In TMO, **Audio from** selects the timeslot to listen to.

## Building

### Windows 10/11

From a PowerShell prompt in this folder:

```powershell
powershell -ExecutionPolicy Bypass -File windows\build.ps1
```

The script checks for Git, CMake and the Visual Studio C++ build tools (and prints the `winget` command for anything missing), installs the same libraries SDR++'s own Windows build uses (PothosSDR for VOLK, vcpkg for fftw3, glfw3 and zstd), builds the module against the SDR++ nightly source, and writes a ready-to-run SDR++ nightly with the module in `dist\sdrpp_windows_x64`. Use `-SdrppDir <folder>` to copy the DLL into an existing SDR++ nightly instead.

**The DLL only works in the exact SDR++ build it was compiled against.** SDR++ has no plugin compatibility check, so a
DLL built for one version crashes another one as soon as the module is added. The script builds against the exact
commit the current SDR++ nightly was made from (`tetra_monitor_build.txt` in the output folder names it); use the
`sdrpp.exe` from that folder, not an older SDR++ install such as v1.1.0.

Without a local toolchain: every push builds the Windows DLL on GitHub Actions (`windows-module` job); download it from the run's artifacts.

### Linux

Build SDR++ from source, then point CMake at it:

```sh
cmake -B build-mod -DCMAKE_BUILD_TYPE=Release \
      -DSDRPP_MODULE_CMAKE=<sdrpp build>/sdrpp_module.cmake -DSDRPP_CORE_ROOT=<sdrpp source>/core
cmake --build build-mod
cp build-mod/tetra_monitor.so <sdrpp prefix>/lib/sdrpp/plugins/
```

## Tests

```sh
tests/run_tests.sh
```

Runs the channel coding unit tests, then end-to-end tests on TMO and DMO signals synthesised by
[libtetra](https://github.com/sp5wwp/libtetra)'s generators (fetched and built by the script; test only,
nothing from it is linked into the module), and checks the ACELP decoder bit for bit against the ETSI reference codec,
which the script downloads and builds as a test oracle only. Decoded speech frames, audio and DMO traffic are all checked
bit for bit.

`build/tetra_cli` decodes IQ recordings offline:

```sh
build/tetra_cli [--dmo] [--audio N] <file> <cu8|cs16|cf32> <sample_rate> <offset_hz> [out.wav]
```

## Credits

The ACELP codebook tables in `core/acelp_tables.h` are data from the ETSI EN 300 395-2 reference implementation.

Channel coding (scrambling, interleaving, puncturing, CRC, Reed-Muller and speech bit-ordering tables) is a C++ port of
[FlowStation](https://github.com/razvanzeces/flowstation) (Apache-2.0).
