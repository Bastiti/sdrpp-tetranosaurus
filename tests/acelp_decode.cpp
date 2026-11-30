// Decodes an ETSI serial speech file (per frame: BFI + 137 bits as int16) with the in-house ACELP
// decoder and writes 16-bit PCM, for bit-exact comparison against the reference decoder.
#include "../core/acelp.h"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s serial_in pcm_out\n", argv[0]);
        return 2;
    }
    FILE* in = fopen(argv[1], "rb");
    FILE* out = fopen(argv[2], "wb");
    if (!in || !out) { return 1; }
    tetra::AcelpDecoder dec;
    int16_t w[138];
    int frames = 0;
    while (fread(w, 2, 138, in) == 138) {
        uint8_t bits[137];
        for (int i = 0; i < 137; i++) { bits[i] = w[1 + i] & 1; }
        int16_t pcm[240];
        dec.decode(bits, w[0] != 0, pcm);
        fwrite(pcm, 2, 240, out);
        frames++;
    }
    fprintf(stderr, "%d frames\n", frames);
    return 0;
}
