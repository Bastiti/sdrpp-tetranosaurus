// Yaesu System Fusion (YSF / C4FM) voice decoder: 48 kHz IQ WAV -> core/fsk4 demod -> sync by
// level-independent correlation -> per-frame slicer levels fitted on the sync -> FICH (deinterleave,
// K=5 Viterbi, Golay(24,12), CRC-16) -> voice channels by data type -> mbelib -> 8 kHz PCM WAV.
//   V/D mode 1 (dt 0): 5 x (36-dibit DCH + 36-dibit VCH), VCH = 72-bit AMBE+2 frame (DMR layout)
//   V/D mode 2 (dt 2, "DN"): 5 x (20-dibit DCH + 52-dibit VeCH), VeCH = 104 bits: 26x4 interleave,
//              PN9 whitening, first 27 bits sent three times (majority vote) + 22 bits + 1 zero bit
//   Voice FR  (dt 3, "VW"): 5 x 144-bit IMBE 7200x4400 frames (2 in the CSD3 sub-header frame)
// Frame: 20-symbol sync | 100-dibit FICH | 360 dibits payload = 480 symbols (100 ms).
//
// Layouts follow dsd-fme's ysf.c (lwvmobile, ISC) and gr-ysf (fr_interleave); the vocoder is mbelib.
// YSF_AMB=<file> dumps each voice frame's decoded parameter bits for diffing against dsd-fme;
// YSF_DIBITS=<file> writes the sliced dibits as a dsd-fme .bin capture so it can replay them.
#include "dv_common.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

extern "C" {
#include "mbelib.h"
}

static const int FRAME = 480, SYNC_LEN = 20, FICH_LEN = 100;
// D471C9634D as dibits, and their C4FM levels (dibit 00 -> +1, 01 -> +3, 10 -> -1, 11 -> -3)
static const uint8_t SYNC_DIBITS[SYNC_LEN] = { 3,1,1,0,1,3,0,1,3,0,2,1,1,2,0,3,1,0,3,1 };
static const int DIBIT_LEVEL[4] = { +1, +3, -1, -3 };

// gr-ysf fr_vch_decoder (via dsd-fme): position of each IMBE bit within the 144-bit VCH
static const uint8_t FR_INTERLEAVE[144] = {
      0,   7,  12,  19,  24,  31,  36,  43,  48,  55,  60,  67,  72,  79,  84,  91,  96, 103, 108, 115, 120, 127, 132,
    139,   1,   6,  13,  18,  25,  30,  37,  42,  49,  54,  61,  66,  73,  78,  85,  90,  97, 102, 109, 114, 121, 126,
    133, 138,   2,   9,  14,  21,  26,  33,  38,  45,  50,  57,  62,  69,  74,  81,  86,  93,  98, 105, 110, 117, 122,
    129, 134, 141,   3,   8,  15,  20,  27,  32,  39,  44,  51,  56,  63,  68,  75,  80,  87,  92,  99, 104, 111, 116,
    123, 128, 135, 140,   4,  11,  16,  23,  28,  35,  40,  47,  52,  59,  64,
     71,  76,  83,  88,  95, 100, 107, 112, 119, 124, 131, 136, 143,   5,  10,
     17,  22,  29,  34,  41,  46,  53,  58,  65,  70,  77,  82,  89,  94, 101,
    106, 113, 118, 125, 130, 137, 142 };

// ---- FICH: K=5 rate-1/2 convolutional code (g1 = 1+D^3+D^4, g2 = 1+D+D^2+D^4), hard Viterbi ----
static int viterbiK5(const uint8_t* in, int nOut, uint8_t* out) {
    const int INF = 1 << 28; int pm[16], npm[16]; std::vector<uint8_t> bp((size_t)nOut * 16);
    for (int s = 0; s < 16; s++) pm[s] = s ? INF : 0;
    for (int t = 0; t < nOut; t++) {
        for (int s = 0; s < 16; s++) npm[s] = INF;
        for (int s = 0; s < 16; s++) {
            if (pm[s] >= INF) continue;
            int d1 = s >> 3 & 1, d2 = s >> 2 & 1, d3 = s >> 1 & 1, d4 = s & 1;
            for (int d = 0; d < 2; d++) {
                int g1 = d ^ d3 ^ d4, g2 = d ^ d1 ^ d2 ^ d4, ns = d << 3 | s >> 1;
                int m = pm[s] + (g1 != in[2 * t]) + (g2 != in[2 * t + 1]);
                if (m < npm[ns]) { npm[ns] = m; bp[(size_t)t * 16 + ns] = (uint8_t)(s << 1 | d); }
            }
        }
        memcpy(pm, npm, sizeof pm);
    }
    int s = (int)(std::min_element(pm, pm + 16) - pm), best = pm[s];
    for (int t = nOut - 1; t >= 0; t--) { uint8_t b = bp[(size_t)t * 16 + s]; out[t] = b & 1; s = b >> 1; }
    return best;
}

// Golay(24,12): 12 data bits | 11 parity bits (g = 0xC75) | overall even parity (verified on air)
static uint32_t golayEncode(uint32_t d) {
    uint32_t r = d << 11;
    for (int i = 22; i >= 11; i--) if (r >> i & 1) r ^= 0xC75u << (i - 11);
    uint32_t c = d << 11 | r; return c << 1 | (__builtin_popcount(c) & 1);
}
static int golayDecode(uint32_t w, uint32_t& data) {   // returns corrected errors, -1 if > 3
    static std::vector<uint32_t> cw; if (cw.empty()) for (uint32_t d = 0; d < 4096; d++) cw.push_back(golayEncode(d));
    int best = 99; for (uint32_t d = 0; d < 4096; d++) { int e = __builtin_popcount(cw[d] ^ w); if (e < best) { best = e; data = d; } }
    return best <= 3 ? best : -1;
}
static int crc16ysf(const uint8_t* b, int n) {
    uint32_t crc = 0;
    for (int i = 0; i < n; i++) { crc = ((crc << 1) | (b[i] & 1)) & 0x1ffff; if (crc & 0x10000) crc = (crc & 0xffff) ^ 0x1021; }
    return (int)((crc ^ 0xffff) & 0xffff);
}

struct Fich { bool ok = false; int fi = 0, cm = 0, fn = 0, ft = 0, dt = 0, vit = 0; };
static Fich decodeFich(const uint8_t* dib) {   // dib: the 100 FICH dibits
    uint8_t buf[100], bits[200], dec[100], fb[48];
    for (int i = 0; i < 20; i++) for (int j = 0; j < 5; j++) buf[j + i * 5] = dib[i + j * 20];
    for (int i = 0; i < 100; i++) { bits[2 * i] = buf[i] >> 1; bits[2 * i + 1] = buf[i] & 1; }
    Fich f; f.vit = viterbiK5(bits, 100, dec);
    for (int k = 0; k < 4; k++) {
        uint32_t w = 0, data = 0; for (int j = 0; j < 24; j++) w = w << 1 | dec[24 * k + j];
        if (golayDecode(w, data) < 0) return f;
        for (int j = 0; j < 12; j++) fb[12 * k + j] = data >> (11 - j) & 1;
    }
    if (crc16ysf(fb, 48) != 0) return f;
    auto val = [&](int a, int n) { int v = 0; for (int i = 0; i < n; i++) v = v << 1 | fb[a + i]; return v; };
    f.ok = true; f.fi = val(0, 2); f.cm = val(4, 2); f.fn = val(10, 3); f.ft = val(13, 3); f.dt = val(22, 2);
    return f;
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <iq_48k.wav> <out.wav>\n", argv[0]); return 2; }
    int rate = 0; std::vector<cf> iq = readIqWav(argv[1], rate);
    if (iq.empty()) { fprintf(stderr, "no samples\n"); return 1; }
    fprintf(stderr, "carrier offset %+.0f Hz, centred\n", centerCarrier(iq, (float)rate));
    dv::Fsk4Config cfg; cfg.sampleRate = (float)rate;
    dv::Fsk4Demod dem(cfg); std::vector<uint8_t> raw; dem.process(iq.data(), (int)iq.size(), raw);
    const std::vector<float>& v = dem.symVals; const int N = (int)v.size();

    // Sync search by normalised correlation against the sync's level pattern: independent of the
    // signal level, so long dead-air stretches (which wreck a global slicer level) do not matter.
    float L[SYNC_LEN], LL = 0; for (int k = 0; k < SYNC_LEN; k++) { L[k] = (float)DIBIT_LEVEL[SYNC_DIBITS[k]]; LL += L[k] * L[k]; }
    auto corr = [&](int S) { double vl = 0, vv = 0; for (int k = 0; k < SYNC_LEN; k++) { vl += v[S + k] * L[k]; vv += v[S + k] * v[S + k]; }
        return vv > 0 ? vl / std::sqrt(vv * LL) : 0.0; };
    // Slice one frame with a level fitted on its own sync: v ~ a*level + b (least squares)
    auto sliceFrame = [&](int S, uint8_t* dib) {
        double sl = 0, sv = 0, sll = 0, slv = 0;
        for (int k = 0; k < SYNC_LEN; k++) { sl += L[k]; sv += v[S + k]; sll += L[k] * L[k]; slv += L[k] * v[S + k]; }
        double a = (SYNC_LEN * slv - sl * sv) / (SYNC_LEN * sll - sl * sl), b = (sv - a * sl) / SYNC_LEN;
        if (a <= 0) a = 1;
        for (int k = 0; k < FRAME; k++) { double x = (v[S + k] - b) / a;
            dib[k] = x >= 0 ? (x > 2 ? 1 : 0) : (x < -2 ? 3 : 2); }
    };

    // Accept every frame whose FICH passes CRC: correlation peaks first, then +-480 neighbours of
    // accepted frames (catches frames whose sync took a hit but whose FICH still decodes).
    std::map<int, Fich> frames; std::vector<int> todo;
    for (int S = 0; S + FRAME <= N; S++) {
        double c = corr(S); if (c < 0.6) continue;
        bool peak = true; for (int d = -3; d <= 3 && peak; d++) if (d && S + d >= 0 && S + d + SYNC_LEN <= N && corr(S + d) > c) peak = false;
        if (peak) todo.push_back(S);
    }
    std::vector<uint8_t> dib(FRAME);
    while (!todo.empty()) {
        int S = todo.back(); todo.pop_back();
        if (S < 0 || S + FRAME > N || frames.count(S)) continue;
        bool near = false; for (auto& kv : frames) if (std::abs(kv.first - S) < FRAME - 8) { near = true; break; }
        if (near) continue;
        sliceFrame(S, dib.data()); Fich f = decodeFich(dib.data() + SYNC_LEN);
        if (!f.ok) continue;
        frames[S] = f; todo.push_back(S + FRAME); todo.push_back(S - FRAME);
    }

    if (getenv("YSF_DIBITS")) {   // sliced dibit stream (dsd-fme .bin format: one byte 0..3 per dibit) for oracle replay
        std::vector<uint8_t> all(N, 0);
        for (auto& kv : frames) sliceFrame(kv.first, all.data() + kv.first);
        if (FILE* fd = fopen(getenv("YSF_DIBITS"), "wb")) { fwrite(all.data(), 1, all.size(), fd); fclose(fd); }
    }
    FILE* ambOut = getenv("YSF_AMB") ? fopen(getenv("YSF_AMB"), "w") : nullptr;
    mbe_parms cur, prev, prevEnh; mbe_initMbeParms(&cur, &prev, &prevEnh);
    std::vector<short> pcm; int last = -1, cnt[4] = {0}, voiceFrames = 0, vd2Dis = 0, vd2Tail = 0, ehrErr = 0, imbeErr = 0;
    static const char* DT[4] = { "V/D1", "DATA", "V/D2", "VW-FR" };
    for (auto& kv : frames) {
        int S = kv.first; const Fich& f = kv.second;
        if (last < 0 || S - last > FRAME * 3) mbe_initMbeParms(&cur, &prev, &prevEnh);   // new transmission
        last = S; cnt[f.dt]++;
        if (f.fi != 1) continue;   // header / terminator: no voice
        sliceFrame(S, dib.data());
        const uint8_t* p = dib.data() + SYNC_LEN + FICH_LEN;
        short aout[160]; int er = 0, er2 = 0; char es[64];
        auto emit = [&](const char* bits, int n) {
            pcm.insert(pcm.end(), aout, aout + 160); voiceFrames++;
            if (ambOut) { for (int i = 0; i < n; i++) fputc('0' + bits[i], ambOut); fprintf(ambOut, " %d %d\n", er, er2); }
        };
        if (f.dt == 2) {                          // V/D mode 2
            for (int k = 0; k < 5; k++) {
                const uint8_t* ve = p + k * 72 + 20; uint8_t vb[104];
                static uint8_t pn[104]; static int il[104]; static bool init = false;
                if (!init) {
                    int l = 0x1c9; for (int i = 0; i < 104; i++) { pn[i] = l & 1; int b = ((l >> 4) ^ l) & 1; l = (l >> 1) | (b << 8); }
                    for (int r = 0; r < 26; r++) for (int c = 0; c < 4; c++) il[r * 4 + c] = c * 26 + r;
                    init = true;
                }
                for (int j = 0; j < 52; j++) { int m = il[2 * j], s = il[2 * j + 1];
                    vb[m] = (ve[j] >> 1 & 1) ^ pn[m]; vb[s] = (ve[j] & 1) ^ pn[s]; }
                char ad[49];
                for (int j = 0; j < 27; j++) { int s3 = vb[3 * j] + vb[3 * j + 1] + vb[3 * j + 2]; ad[j] = s3 >= 2; vd2Dis += (s3 == 1 || s3 == 2); }
                for (int j = 0; j < 22; j++) ad[27 + j] = vb[81 + j];
                vd2Tail += vb[103];
                mbe_processAmbe2450Data(aout, &er, &er2, es, ad, &cur, &prev, &prevEnh, 3);
                emit(ad, 49);
            }
        } else if (f.dt == 0) {                   // V/D mode 1
            for (int k = 0; k < 5; k++) {
                const uint8_t* vc = p + k * 72 + 36; char fr[4][24] = {{0}}, ad[49];
                for (int i = 0; i < 36; i++) { fr[rW[i]][rX[i]] = vc[i] >> 1 & 1; fr[rY[i]][rZ[i]] = vc[i] & 1; }
                mbe_processAmbe3600x2450Frame(aout, &er, &er2, es, fr, ad, &cur, &prev, &prevEnh, 3);
                ehrErr += er + er2; emit(ad, 49);
            }
        } else if (f.dt == 3) {                   // Voice FR: IMBE 7200x4400
            bool csd3 = f.ft == 1 && f.fn == 0;   // sub-header frame: 5 DCH + 1 reserved, then 2 VCH
            int first = csd3 ? 6 * 36 : 0, nv = csd3 ? 2 : 5;
            for (int k = 0; k < nv; k++) {
                const uint8_t* vc = p + first + k * 72; uint8_t rawb[144], vch[144];
                for (int j = 0; j < 72; j++) { rawb[2 * j] = vc[j] >> 1 & 1; rawb[2 * j + 1] = vc[j] & 1; }
                for (int j = 0; j < 144; j++) vch[j] = rawb[FR_INTERLEAVE[j]];
                char fr[8][23] = {{0}}, idd[88]; int q = 0;
                for (int n = 0; n < 4; n++) for (int m = 22; m >= 0; m--) fr[n][m] = vch[q++];
                for (int n = 4; n < 7; n++) for (int m = 14; m >= 0; m--) fr[n][m] = vch[q++];
                for (int m = 6; m >= 0; m--) fr[7][m] = vch[q++];
                mbe_processImbe7200x4400Frame(aout, &er, &er2, es, fr, idd, &cur, &prev, &prevEnh, 3);
                imbeErr += er; emit(idd, 88);
            }
        }
    }
    if (ambOut) fclose(ambOut);
    writeWav(argv[2], pcm);
    fprintf(stderr, "%zu frames with valid FICH (", frames.size());
    for (int i = 0; i < 4; i++) fprintf(stderr, "%s %s=%d", i ? "," : "", DT[i], cnt[i]);
    fprintf(stderr, "), %d voice frames, %.1f s audio\n", voiceFrames, pcm.size() / 8000.0);
    if (cnt[2]) fprintf(stderr, "V/D2: %d repetition disagreements, %d nonzero tail bits\n", vd2Dis, vd2Tail);
    if (cnt[0]) fprintf(stderr, "V/D1: %d AMBE FEC errors total\n", ehrErr);
    if (cnt[3]) fprintf(stderr, "VW-FR: %d IMBE FEC errors total\n", imbeErr);
    return 0;
}
