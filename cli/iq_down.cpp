// Mix a baseband IQ WAV down by an offset and decimate (reusing the IqSource front-end), writing
// raw interleaved cs16. For pulling one channel out of a wide SDR capture before the DV demod.
#include "iqsource.h"
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <vector>
int main(int argc, char** argv) {
    if (argc != 6) { fprintf(stderr, "usage: %s in.wav out.cs16 inRate offsetHz outRate\n", argv[0]); return 2; }
    IqSource src;
    if (!src.open(argv[1], "cs16", atof(argv[3]), atof(argv[4]), atof(argv[5]))) { fprintf(stderr, "open/rate fail\n"); return 1; }
    FILE* out = fopen(argv[2], "wb");
    if (!out) { perror(argv[2]); return 1; }
    std::vector<std::complex<float>> iq; long n = 0;
    while (src.read(iq, 65536) > 0) {
        for (auto& c : iq) {
            int16_t v[2] = { (int16_t)lrintf(std::max(-1.f, std::min(1.f, c.real())) * 32767),
                             (int16_t)lrintf(std::max(-1.f, std::min(1.f, c.imag())) * 32767) };
            fwrite(v, 2, 2, out);
        }
        n += (long)iq.size();
    }
    fclose(out); fprintf(stderr, "wrote %ld samples @ %s Hz\n", n, argv[5]); return 0;
}
