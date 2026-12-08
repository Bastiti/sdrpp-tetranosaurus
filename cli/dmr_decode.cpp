// DMR voice decoder: 48 kHz IQ WAV -> core/fsk4 demod -> find BS voice sync (burst A) -> walk the
// voice superframe (bursts A..F, one every 288 symbols on the same slot) -> extract the three
// AMBE+2 frames per burst (DMR deinterleave) -> mbelib -> 8 kHz PCM WAV. End-to-end DMR audio.
// Validated against szechyjs/dsd: identical 49-bit AMBE parameter frames on a real repeater capture
// (DMR_AMB=<file> dumps them in the same bit order as DSD's AMBE_PACKET_OUT).
//
// The rW/rX/rY/rZ deinterleave tables and the burst walk are ported from szechyjs/dsd
// (dmr_voice.c / dmr_const.h, ISC-licensed); the vocoder is mbelib (ISC). Build with ENABLE_AMBE.
#include "dv_common.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include "mbelib.h"
}

// DMR BS voice sync as symbol-index values after the C4FM map (01->+3 etc.); DSD-dibit = {1,0,2,3}[idx]
static const uint8_t SYNC_VAL[24] = { 1,3,1,1,1,1,3,3,3,1,1,3,3,1,3,3,1,3,1,1,3,3,1,3 };

// Fill one AMBE frame (ambe_fr[4][24]) from `cnt` DSD-dibits starting at d[pos], using the
// deinterleave tables offset by iOff (frame 2 arrives in two halves: iOff 0 then iOff 18).
static void fill(char ambe_fr[4][24], const std::vector<uint8_t>& d, int pos, int cnt, int iOff) {
    for (int k = 0; k < cnt; k++) {
        int dibit = d[pos + k], i = iOff + k;
        ambe_fr[rW[i]][rX[i]] = (dibit >> 1) & 1;
        ambe_fr[rY[i]][rZ[i]] = dibit & 1;
    }
}

int main(int argc, char** argv) {
    int off = argc > 3 ? atoi(argv[3]) : 0;   // debug: shift all frame positions by this many symbols
    if (argc < 3) { fprintf(stderr, "usage: %s <iq_48k.wav> <out.wav> [frame_offset]\n", argv[0]); return 2; }
    int rate = 0; std::vector<cf> iq = readIqWav(argv[1], rate);
    if (iq.empty()) { fprintf(stderr, "no samples\n"); return 1; }

    fprintf(stderr, "carrier offset %+.0f Hz, centred\n", centerCarrier(iq, (float)rate));
    dv::Fsk4Config cfg; cfg.sampleRate = (float)rate;
    dv::Fsk4Demod dem(cfg); std::vector<uint8_t> raw; dem.process(iq.data(), (int)iq.size(), raw);

    // global-p90 re-slice (the level fix) -> symbol indices
    std::vector<float> am; for (float v : dem.symVals) am.push_back(std::fabs(v)); std::sort(am.begin(), am.end());
    float outer = am.empty() ? 1.f : am[(size_t)(am.size() * 0.90)], thr = 2 * outer / 3;
    std::vector<uint8_t> idx; idx.reserve(dem.symVals.size());
    for (float v : dem.symVals) { float m = std::fabs(v); idx.push_back(v >= 0 ? (m > thr ? 0 : 1) : (m > thr ? 3 : 2)); }

    // index -> DSD dibit value (DMR info bits). BS data sync is the exact polarity-inverse of BS
    // voice sync, so a majority vote picks the wrong polarity whenever idle/data bursts dominate.
    // Decide structurally instead: a slot can carry voice sync at most once per superframe (every
    // 6th burst of the slot = 1728 symbols), so voice syncs 288 apart mean we are inverted.
    static const int IDX2DSD[4] = { 1, 0, 2, 3 };
    int N = (int)idx.size();
    auto syncErr = [&](int S, int xorv, bool data) {
        int e = 0; for (int k = 0; k < 24; k++) if ((uint8_t)(IDX2DSD[idx[S + k]] ^ xorv ^ (data ? 2 : 0)) != SYNC_VAL[k]) e++; return e; };
    auto badVoice = [&](int xorv) {
        int bad = 0; for (int S = 0; S + 288 + 24 <= N; S++) if (syncErr(S, xorv, false) <= 2 && syncErr(S + 288, xorv, false) <= 2) bad++; return bad; };
    int inv = getenv("DMR_INVERT") ? 2 : (badVoice(0) > badVoice(2) ? 2 : 0);
    std::vector<uint8_t> d(N);
    for (int i = 0; i < N; i++) d[i] = IDX2DSD[idx[i]] ^ inv;
    fprintf(stderr, "polarity %s\n", inv ? "inverted" : "normal");

    // Voice superframe: burst A carries the voice sync, bursts B..F (each 288 symbols = 60 ms later
    // on the same slot) carry EMB + embedded signalling in the sync position. Every burst holds
    // three AMBE+2 frames: 36 dibits | 18 + [24 sync/EMB] + 18 | 36 around the burst centre.
    const char* fsel = argc > 4 ? argv[4] : "123";  // which frames to emit/decode, e.g. "1" or "123"
    FILE* ambOut = getenv("DMR_AMB") ? fopen(getenv("DMR_AMB"), "w") : nullptr;  // decoded 49-bit ambe_d per frame, for diffing against DSD
    mbe_parms cur, prev, prevEnh; mbe_initMbeParms(&cur, &prev, &prevEnh);
    std::vector<short> pcm; int bursts = 0, supers = 0, erHist[5] = {0}, er2Hist[5] = {0};
    auto decodeBurst = [&](int B) {
        char f1[4][24] = {{0}}, f2[4][24] = {{0}}, f3[4][24] = {{0}};
        fill(f1, d, B - 54, 36, 0);
        fill(f2, d, B - 18, 18, 0); fill(f2, d, B + 24, 18, 18);
        fill(f3, d, B + 42, 36, 0);
        char ad[49]; short aout[160]; int er, er2; char es[64];
        char (*frames[3])[24] = { f1, f2, f3 };
        for (int fi = 0; fi < 3; fi++) {
            if (!strchr(fsel, '1' + fi)) continue;
            mbe_processAmbe3600x2450Frame(aout, &er, &er2, es, frames[fi], ad, &cur, &prev, &prevEnh, 3);
            if (ambOut) { for (int i = 0; i < 49; i++) fputc('0' + ad[i], ambOut); fprintf(ambOut, " %d %d\n", er, er2); }
            pcm.insert(pcm.end(), aout, aout + 160);
            erHist[er < 4 ? er : 4]++; er2Hist[er2 < 4 ? er2 : 4]++;
        }
        bursts++;
    };
    for (int S = 54 + (off < 0 ? -off : 0); S + 1440 + 78 <= N; S++) {
        if (syncErr(S, inv, false) > 2) continue;
        // flywheel: decode this superframe, then keep going while the next one's burst A is voice
        // (sync may be corrupted) and not a data sync (the voice terminator).
        int A = S;
        while (A + 1440 + 78 <= N) {
            for (int k = 0; k < 6; k++) decodeBurst(A + off + 288 * k);
            supers++;
            int nx = A + 1728;
            if (nx + 78 > N || syncErr(nx, inv, true) <= 3) break;      // terminator / data burst
            if (syncErr(nx, inv, false) > 6) break;                      // lost the superframe
            A = nx;
        }
        S = A + 1440;  // skip past the decoded superframe
        mbe_initMbeParms(&cur, &prev, &prevEnh);
    }
    if (ambOut) fclose(ambOut);
    writeWav(argv[2], pcm);
    fprintf(stderr, "%d superframes, %d voice bursts, %.1f s audio\n", supers, bursts, pcm.size() / 8000.0);
    fprintf(stderr, "C0 Golay errors/frame: 0=%d 1=%d 2=%d 3=%d >3=%d  (low = correct bit alignment)\n",
            erHist[0], erHist[1], erHist[2], erHist[3], erHist[4]);
    fprintf(stderr, "C1 (voice) errors/frame: 0=%d 1=%d 2=%d 3=%d >3=%d\n", er2Hist[0],er2Hist[1],er2Hist[2],er2Hist[3],er2Hist[4]);
    return 0;
}
