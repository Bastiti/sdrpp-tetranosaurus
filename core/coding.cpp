// TETRA lower MAC channel coding. Ported from FlowStation (Apache-2.0);
// the Viterbi decoder is soft-decision and the RM(30,14) decoder is maximum-likelihood.
#include <algorithm>
#include "coding.h"
#include <cstring>
#include <climits>
#include <vector>

namespace tetra {

    // Portable bit helpers (no compiler builtins, so MSVC builds the same code)
    static inline int popcount32(uint32_t v) {
        v = v - ((v >> 1) & 0x55555555u);
        v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
        return (int)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
    }
    static inline int parity32(uint32_t v) { return popcount32(v) & 1; }

    // ---- Scrambling (8.2.5) ----

    uint32_t scrambInit(uint16_t mcc, uint16_t mnc, uint8_t cc) {
        if (cc == 0) { return 0; }
        return ((((uint32_t)cc) | ((uint32_t)mnc << 6) | ((uint32_t)mcc << 20)) << 2) | SCRAMB_INIT;
    }

    static inline uint8_t lfsrNext(uint32_t& x) {
        uint32_t bit = (x ^ (x >> 6) ^ (x >> 9) ^ (x >> 10) ^ (x >> 16) ^ (x >> 20) ^ (x >> 21) ^ (x >> 22) ^
                        (x >> 24) ^ (x >> 25) ^ (x >> 27) ^ (x >> 28) ^ (x >> 30) ^ (x >> 31)) & 1;
        x = (x >> 1) | (bit << 31);
        return (uint8_t)bit;
    }

    void scrambleSoft(uint32_t init, soft_t* bits, int n) {
        for (int i = 0; i < n; i++) {
            if (lfsrNext(init)) { bits[i] = (soft_t)-bits[i]; }
        }
    }

    void scrambleHard(uint32_t init, uint8_t* bits, int n) {
        for (int i = 0; i < n; i++) { bits[i] ^= lfsrNext(init); }
    }

    // ---- Interleaving (8.2.4) ----

    void blockInterleave(int k, int a, const uint8_t* in, uint8_t* out) {
        for (int i = 1; i <= k; i++) { out[(a * i) % k] = in[i - 1]; }
    }

    void blockDeinterleave(int k, int a, const soft_t* in, soft_t* out) {
        for (int i = 1; i <= k; i++) { out[i - 1] = in[(a * i) % k]; }
    }

    void matrixDeinterleave(int lines, int cols, const soft_t* in, soft_t* out) {
        for (int i = 0; i < cols; i++) {
            for (int j = 0; j < lines; j++) { out[j * cols + i] = in[i * lines + j]; }
        }
    }

    // ---- Puncturing (8.2.3.1.3) ----

    struct Puncturer {
        const int* p;
        int t;
        int period;
    };
    static const int P_2_3[] = { 0, 1, 2, 5 };
    static const int P_8_12[] = { 0, 1, 2, 4 };
    static const int P_8_18[] = { 0, 1, 2, 3, 4, 5, 7, 8, 10, 11 };

    static Puncturer getPuncturer(Punct p) {
        switch (p) {
        case Punct::Rate112_168: return { P_8_12, 3, 6 };
        case Punct::Rate72_162: return { P_8_18, 9, 12 };
        default: return { P_2_3, 3, 8 };
        }
    }

    static inline int motherIndex(const Puncturer& pu, int j) {
        int blk = (j - 1) / pu.t;
        int idx = j - pu.t * blk;
        return pu.period * blk + pu.p[idx] - 1;
    }

    void depuncture(Punct p, const soft_t* in, int len, soft_t* mother) {
        Puncturer pu = getPuncturer(p);
        for (int j = 1; j <= len; j++) { mother[motherIndex(pu, j)] = in[j - 1]; }
    }

    void puncture(Punct p, const uint8_t* mother, int len, uint8_t* out) {
        Puncturer pu = getPuncturer(p);
        for (int j = 1; j <= len; j++) { out[j - 1] = mother[motherIndex(pu, j)]; }
    }

    // ---- Convolutional code (8.2.3.1) ----
    // Register r = (d3 d2 d1 d0 b): bit0 is the new input, bit1 the previous one, and so on.

    static const uint8_t MASKS4[4] = { 0x13, 0x1D, 0x17, 0x1B }; // G1..G4 of the rate 1/4 mother code
    static const uint8_t MASKS3[3] = { 0x1F, 0x1B, 0x15 };       // speech rate 1/3 code

    static void convEncode(const uint8_t* masks, int nPoly, const uint8_t* in, int n, uint8_t* out) {
        unsigned s = 0;
        for (int i = 0; i < n; i++) {
            unsigned r = (s << 1) | (in[i] & 1);
            for (int k = 0; k < nPoly; k++) { out[i * nPoly + k] = (uint8_t)parity32(masks[k] & r); }
            s = r & 0xF;
        }
    }

    void convEncode4(const uint8_t* in, int n, uint8_t* out) { convEncode(MASKS4, 4, in, n, out); }
    void convEncode3(const uint8_t* in, int n, uint8_t* out) { convEncode(MASKS3, 3, in, n, out); }

    static int viterbi(const uint8_t* masks, int nPoly, const soft_t* in, int nOut, uint8_t* out) {
        constexpr int NEG = INT_MIN / 4;
        int metrics[16], next[16], bm[32];
        for (int s = 0; s < 16; s++) { metrics[s] = NEG; }
        metrics[0] = 0;
        std::vector<uint16_t> decisions(nOut);

        for (int t = 0; t < nOut; t++) {
            const soft_t* sym = in + t * nPoly;
            for (int r = 0; r < 32; r++) {
                int m = 0;
                for (int k = 0; k < nPoly; k++) {
                    m += parity32(masks[k] & r) ? sym[k] : -sym[k];
                }
                bm[r] = m;
            }
            uint16_t dec = 0;
            for (int ns = 0; ns < 16; ns++) {
                int m0 = metrics[ns >> 1] + bm[ns];
                int m1 = metrics[(ns >> 1) | 8] + bm[ns | 16];
                if (m1 > m0) {
                    next[ns] = m1;
                    dec |= (uint16_t)(1u << ns);
                }
                else {
                    next[ns] = m0;
                }
            }
            decisions[t] = dec;
            memcpy(metrics, next, sizeof(metrics));
        }

        int best = NEG;
        for (int s = 1; s < 16; s++) { best = std::max(best, metrics[s]); }
        unsigned s = 0;
        for (int t = nOut - 1; t >= 0; t--) {
            out[t] = s & 1;
            unsigned x = (decisions[t] >> s) & 1;
            s = (s >> 1) | (x << 3);
        }
        return metrics[0] - best;
    }

    int viterbi4(const soft_t* in, int nOut, uint8_t* out) { return viterbi(MASKS4, 4, in, nOut, out); }
    int viterbi3(const soft_t* in, int nOut, uint8_t* out) { return viterbi(MASKS3, 3, in, nOut, out); }

    // ---- CRC-16 (8.2.3.2) ----

    uint16_t crc16(const uint8_t* bits, int n) {
        uint16_t crc = 0xFFFF;
        for (int i = 0; i < n; i++) {
            crc ^= (uint16_t)((bits[i] & 1) << 15);
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
        return crc;
    }

    // ---- Reed-Muller (30,14) (8.2.3.3) ----

    static const uint32_t RM_ROWS[14] = {
        0x20009b60, 0x10002de0, 0x0800fc20, 0x0400e03c, 0x0200983a, 0x01005436, 0x00802c2e,
        0x0040ffdf, 0x00208339, 0x001042b5, 0x000821ad, 0x00041273, 0x0002096b, 0x000104e7,
    };

    uint32_t rm3014Encode(uint16_t msg) {
        uint32_t v = 0;
        for (int i = 0; i < 14; i++) {
            if ((msg >> (13 - i)) & 1) { v ^= RM_ROWS[i]; }
        }
        return v;
    }

    static const std::vector<uint32_t>& rmCodebook() {
        static std::vector<uint32_t> book = [] {
            std::vector<uint32_t> b(1 << 14);
            for (int m = 0; m < (1 << 14); m++) { b[m] = rm3014Encode((uint16_t)m); }
            return b;
        }();
        return book;
    }

    uint16_t rm3014Decode(const soft_t* bits30, int* dist) {
        uint32_t rx = 0;
        for (int i = 0; i < 30; i++) { rx = (rx << 1) | (bits30[i] > 0 ? 1u : 0u); }
        const auto& book = rmCodebook();
        int best = 31;
        uint16_t bestMsg = 0;
        for (int m = 0; m < (1 << 14); m++) {
            int d = popcount32(book[m] ^ rx);
            if (d < best) {
                best = d;
                bestMsg = (uint16_t)m;
                if (d == 0) { break; }
            }
        }
        if (dist) { *dist = best; }
        return bestMsg;
    }

    // ---- Block decoders ----

    bool decodeControl(const BlockParams& p, const soft_t* type5, uint32_t scramb, uint8_t* type1) {
        soft_t t4[432], t3[432];
        soft_t mother[288 * 4];
        uint8_t t2[288];
        memcpy(t4, type5, p.type345);
        scrambleSoft(scramb, t4, p.type345);
        blockDeinterleave(p.type345, p.interleaveA, t4, t3);
        memset(mother, 0, sizeof(mother));
        depuncture(Punct::Rate2_3, t3, p.type345, mother);
        viterbi4(mother, p.type2, t2);
        memcpy(type1, t2, p.type1);
        return crc16(t2, p.type1 + 16) == CRC_OK;
    }

    void encodeControl(const BlockParams& p, const uint8_t* type1, uint32_t scramb, uint8_t* type5) {
        uint8_t t2[288] = { 0 };
        uint8_t mother[288 * 4], t3[432];
        memcpy(t2, type1, p.type1);
        uint16_t crc = (uint16_t)~crc16(type1, p.type1);
        for (int i = 0; i < 16; i++) { t2[p.type1 + i] = (crc >> (15 - i)) & 1; }
        convEncode4(t2, p.type2, mother);
        puncture(Punct::Rate2_3, mother, p.type345, t3);
        blockInterleave(p.type345, p.interleaveA, t3, type5);
        scrambleHard(scramb, type5, p.type345);
    }

    uint16_t decodeAach(const soft_t* type5, uint32_t scramb, int* dist) {
        soft_t t[30];
        memcpy(t, type5, 30);
        scrambleSoft(scramb, t, 30);
        return rm3014Decode(t, dist);
    }

    // ---- TCH/S (8.3.1, speech channel coding) ----

    static void speechCrc(const uint8_t* class2, uint8_t* out8) {
        uint8_t w[67] = { 0 };
        for (int k = 0; k < 60; k++) { w[k + 7] = class2[k] & 1; }
        for (int d = 66; d >= 7; d--) {
            if (w[d]) {
                w[d] ^= 1;
                w[d - 4] ^= 1;
                w[d - 7] ^= 1;
            }
        }
        uint8_t parity = 0;
        for (int i = 0; i < 60; i++) { parity ^= class2[i] & 1; }
        for (int i = 0; i < 7; i++) {
            out8[i] = w[i];
            parity ^= w[i];
        }
        out8[7] = parity;
    }

    static const uint8_t CLASS0_POS[51] = {
        35, 36, 37, 38, 39, 40, 41, 42, 43, 47, 48, 56, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 74, 75, 83, 88,
        89, 90, 91, 92, 93, 94, 95, 96, 97, 101, 102, 110, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 128, 129, 137,
    };
    static const uint8_t CLASS1_POS[56] = {
        58, 85, 112, 54, 81, 108, 135, 50, 77, 104, 131, 45, 72, 99, 126, 55, 82, 109, 136, 5, 13, 34, 8, 16, 17, 22, 23, 24,
        25, 26, 6, 14, 7, 15, 60, 87, 114, 46, 73, 100, 127, 44, 71, 98, 125, 33, 49, 76, 103, 130, 59, 86, 113, 57, 84, 111,
    };
    static const uint8_t CLASS2_POS[30] = {
        18, 19, 20, 21, 31, 32, 53, 80, 107, 134, 1, 2, 3, 4, 9, 10, 11, 12, 27, 28, 29, 30, 52, 79, 106, 133, 51, 78, 105, 132,
    };

    static void channelToCodec(const uint8_t* ch, uint8_t* codec) {
        int idx = 0;
        auto place = [&](const uint8_t* pos, int n) {
            for (int b = 0; b < n; b++) {
                codec[pos[b] - 1] = ch[idx];
                codec[137 + pos[b] - 1] = ch[idx + 1];
                idx += 2;
            }
        };
        place(CLASS0_POS, 51);
        place(CLASS1_POS, 56);
        place(CLASS2_POS, 30);
    }

    bool decodeSpeech(const soft_t* type5, uint32_t scramb, uint8_t* codec274) {
        constexpr int C0 = 102, C1 = 112, C2 = 60, C2T2 = 72, C1T3 = 168, C2T3 = 162;
        soft_t t4[432], t3[432];
        memcpy(t4, type5, 432);
        scrambleSoft(scramb, t4, 432);
        matrixDeinterleave(24, 18, t4, t3);

        uint8_t ch[274];
        for (int i = 0; i < C0; i++) { ch[i] = t3[i] > 0; }

        soft_t mother[(C1 + C2T2) * 3];
        memset(mother, 0, sizeof(mother));
        depuncture(Punct::Rate112_168, t3 + C0, C1T3, mother);
        depuncture(Punct::Rate72_162, t3 + C0 + C1T3, C2T3, mother + C1 * 3);
        uint8_t dec[C1 + C2T2];
        viterbi3(mother, C1 + C2T2, dec);

        memcpy(ch + C0, dec, C1);
        memcpy(ch + C0 + C1, dec + C1, C2);
        uint8_t crc[8];
        speechCrc(dec + C1, crc);
        bool ok = memcmp(crc, dec + C1 + C2, 8) == 0;
        channelToCodec(ch, codec274);
        return ok;
    }

}
