// Standalone AMBE/AMBE+2/IMBE vocoder decoder, backed by mbelib. Turns a stream of vocoder
// parameter frames (one frame of ASCII '0'/'1' bits per line) into 8 kHz mono PCM.
//
//   AMBE+2 (DMR, YSF)  : 49 bits/frame   (default, --dmr)
//   AMBE   (D-STAR)    : 49 bits/frame   (--dstar)
//   IMBE   (P25 phase1): 88 bits/frame   (--p25)
//
// This is the vocoder stage only. The per-mode demodulator and framer (which recover these frame
// bits off the air, incl. the AMBE FEC) are separate; this tool lets that stage be developed and
// checked against mbelib. mbelib is third-party and reverse-engineered; see scripts/fetch_mbelib.sh.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "mbelib.h"
}

static void writeWav(const char* path, const std::vector<short>& pcm) {
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    uint32_t n = (uint32_t)pcm.size(), rate = 8000, bytes = n * 2;
    auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); w32(36 + bytes); fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    fwrite("data", 1, 4, f); w32(bytes);
    fwrite(pcm.data(), 2, n, f);
    fclose(f);
}

int main(int argc, char** argv) {
    enum { DMR, DSTAR, P25 } mode = DMR;
    std::vector<const char*> pos;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--dmr" || a == "--ysf") { mode = DMR; }
        else if (a == "--dstar") { mode = DSTAR; }
        else if (a == "--p25") { mode = P25; }
        else { pos.push_back(argv[i]); }
    }
    if (pos.size() != 2) {
        fprintf(stderr, "usage: %s [--dmr|--ysf|--dstar|--p25] <frames.txt> <out.wav>\n", argv[0]);
        return 2;
    }
    int nbits = (mode == P25) ? 88 : 49;

    FILE* in = fopen(pos[0], "r");
    if (!in) { perror(pos[0]); return 1; }

    mbe_parms cur, prev, prevEnh;
    mbe_initMbeParms(&cur, &prev, &prevEnh);

    std::vector<short> pcm;
    char line[512];
    int frames = 0, totErrs = 0;
    while (fgets(line, sizeof(line), in)) {
        char bits[88] = { 0 };
        int k = 0;
        for (char* p = line; *p && k < nbits; p++) {
            if (*p == '0' || *p == '1') { bits[k++] = *p - '0'; }
        }
        if (k < nbits) { continue; }  // skip short/blank lines

        short aout[160];
        int errs = 0, errs2 = 0;
        char errStr[64] = { 0 };
        if (mode == P25) {
            mbe_processImbe4400Data(aout, &errs, &errs2, errStr, bits, &cur, &prev, &prevEnh, 3);
        } else if (mode == DSTAR) {
            mbe_processAmbe2400Data(aout, &errs, &errs2, errStr, bits, &cur, &prev, &prevEnh, 3);
        } else {
            mbe_processAmbe2450Data(aout, &errs, &errs2, errStr, bits, &cur, &prev, &prevEnh, 3);
        }
        pcm.insert(pcm.end(), aout, aout + 160);
        totErrs += errs;
        frames++;
    }
    fclose(in);

    writeWav(pos[1], pcm);
    fprintf(stderr, "%d frames, %.2f s, mean C0 errs/frame %.2f\n",
            frames, pcm.size() / 8000.0, frames ? (double)totErrs / frames : 0.0);
    return 0;
}
