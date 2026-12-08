// D-STAR voice decoder: 48 kHz IQ WAV -> core/gmsk demod -> find the voice data sync (55 2D 16,
// sent LSB first = bits AAB468, in the slow-data field of every 21st frame) -> walk the 96-bit
// voice frames (72 AMBE bits + 24 slow-data bits) -> D-STAR AMBE deinterleave -> mbelib
// (AMBE 3600x2400) -> 8 kHz PCM WAV. Stops a transmission on its end pattern or after two
// missed syncs.
//
// The dW/dX deinterleave tables and the frame walk follow szechyjs/dsd (dstar.c, dstar_const.h,
// ISC-licensed); the vocoder is mbelib. DSTAR_AMB=<file> dumps each frame's decoded parameter bits.
#include "dv_common.h"
#include "../core/gmsk.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include "mbelib.h"
}

static const int dW[72] = { 0,0,3,2,1,1,0,0,1,1,0,0, 3,2,1,1,3,2,1,1,0,0,3,2, 0,0,3,2,1,1,0,0,1,1,0,0,
                            3,2,1,1,3,2,1,1,0,0,3,2, 0,0,3,2,1,1,0,0,1,1,0,0, 3,2,1,1,3,3,2,1,0,0,3,3 };
static const int dX[72] = { 10,22,11,9,10,22,11,23,8,20,9,21, 10,8,9,21,8,6,7,19,8,20,9,7,
                            6,18,7,5,6,18,7,19,4,16,5,17, 6,4,5,17,4,2,3,15,4,16,5,3,
                            2,14,3,1,2,14,3,15,0,12,1,13, 2,0,1,13,0,12,10,11,0,12,1,13 };

static const uint32_t DATA_SYNC = 0xAAB468, END_SLOW = 0xAAAAAA;
static const int FRAME_BITS = 96, VOICE_BITS = 72, SUPER = 21;

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <iq_48k.wav> <out.wav>\n", argv[0]); return 2; }
    int rate = 0; std::vector<cf> iq = readIqWav(argv[1], rate);
    if (iq.empty()) { fprintf(stderr, "no samples\n"); return 1; }
    fprintf(stderr, "carrier offset %+.0f Hz, centred\n", centerCarrier(iq, (float)rate));
    dv::GmskConfig cfg; cfg.sampleRate = (float)rate;
    dv::GmskDemod dem(cfg); std::vector<uint8_t> b; dem.process(iq.data(), (int)iq.size(), b);
    const int N = (int)b.size();

    auto word24 = [&](int p, int inv) { uint32_t w = 0; for (int k = 0; k < 24; k++) w = w << 1 | (b[p + k] ^ inv); return w; };
    auto errs = [](uint32_t a, uint32_t c) { return __builtin_popcount(a ^ c); };
    // polarity: the data sync and its complement are both rare in voice, so count hits each way
    int hits[2] = { 0, 0 };
    for (int inv = 0; inv < 2; inv++) for (int p = 0; p + 24 <= N; p++) if (errs(word24(p, inv), DATA_SYNC) <= 1) hits[inv]++;
    int inv = hits[1] > hits[0] ? 1 : 0;
    fprintf(stderr, "polarity %s (%d vs %d sync hits)\n", inv ? "inverted" : "normal", hits[inv], hits[!inv]);

    FILE* ambOut = getenv("DSTAR_AMB") ? fopen(getenv("DSTAR_AMB"), "w") : nullptr;
    mbe_parms cur, prev, prevEnh; mbe_initMbeParms(&cur, &prev, &prevEnh);
    std::vector<short> pcm; int tx = 0, frames = 0, syncs = 0, erHist[5] = {0}, er2Hist[5] = {0};
    for (int P = VOICE_BITS; P + 24 <= N; P++) {
        if (errs(word24(P, inv), DATA_SYNC) > 1) continue;
        // P = slow-data field of superframe frame 0; its voice bits are the 72 before it
        tx++; mbe_initMbeParms(&cur, &prev, &prevEnh);
        int missed = 0, S = P, last = P;
        for (;;) {
            syncs++;
            for (int k = 0; k < SUPER; k++) {
                int v = S - VOICE_BITS + k * FRAME_BITS, sd = v + VOICE_BITS;
                if (sd + 24 > N) break;
                char fr[4][24] = {{0}}, ad[49]; short aout[160]; int er, er2; char es[64];
                for (int i = 0; i < VOICE_BITS; i++) fr[dW[i]][dX[i]] = b[v + i] ^ inv;
                mbe_processAmbe3600x2400Frame(aout, &er, &er2, es, fr, ad, &cur, &prev, &prevEnh, 3);
                pcm.insert(pcm.end(), aout, aout + 160); frames++;
                erHist[er < 4 ? er : 4]++; er2Hist[er2 < 4 ? er2 : 4]++;
                if (ambOut) { for (int i = 0; i < 49; i++) fputc('0' + ad[i], ambOut); fprintf(ambOut, " %d %d\n", er, er2); }
                last = sd;
                // end of transmission: the terminator's 1010... preamble starts in this frame's
                // slow-data field, after its (still valid) voice bits
                if (k > 0 && errs(word24(sd, inv), END_SLOW) <= 2) { missed = 99; break; }
            }
            if (missed >= 99) break;
            int nx = S + SUPER * FRAME_BITS;
            if (nx + 24 > N) break;
            // re-centre on the next sync within +-2 bits (absorbs timing slips), else flywheel
            int found = -1; for (int d = -2; d <= 2 && found < 0; d++) if (nx + d >= 0 && errs(word24(nx + d, inv), DATA_SYNC) <= 2) found = nx + d;
            if (found >= 0) { S = found; missed = 0; } else if (++missed > 2) break; else S = nx;
        }
        P = last + 24;
    }
    if (ambOut) fclose(ambOut);
    writeWav(argv[2], pcm);
    fprintf(stderr, "%d transmission(s), %d superframe syncs, %d voice frames, %.1f s audio\n", tx, syncs, frames, pcm.size() / 8000.0);
    fprintf(stderr, "C0 Golay errors/frame: 0=%d 1=%d 2=%d 3=%d >3=%d\n", erHist[0], erHist[1], erHist[2], erHist[3], erHist[4]);
    fprintf(stderr, "C1 errors/frame: 0=%d 1=%d 2=%d 3=%d >3=%d\n", er2Hist[0], er2Hist[1], er2Hist[2], er2Hist[3], er2Hist[4]);
    return 0;
}
