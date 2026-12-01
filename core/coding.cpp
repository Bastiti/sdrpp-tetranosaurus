// TETRA channel coding, written from EN 300 392-2 clause 8 and EN 300 395-2 (speech channel coding).
#include "coding.h"
#include "speech_tables.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <vector>

namespace tetra {

    namespace {

        inline int parity(uint32_t v) {
            v ^= v >> 16;
            v ^= v >> 8;
            v ^= v >> 4;
            v ^= v >> 2;
            v ^= v >> 1;
            return (int)(v & 1);
        }

        inline int popcount(uint32_t v) {
            v = v - ((v >> 1) & 0x55555555u);
            v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
            return (int)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
        }

        // ---- Scrambling sequence ----
        // p(k) = sum c(i) p(k-i), c from 1 + x + x^2 + x^4 + x^5 + x^7 + x^8 + x^10 + x^11 + x^12 + x^16 + x^22
        // + x^23 + x^26 + x^32. Start: p(k) = e(1-k) for k = -29..0 (e(1) is the colour code MSB), p(-30) = p(-31) = 1.
        // The register holds p(k-1)..p(k-32) in bits 0..31.
        constexpr int SCRAMBLER_TAPS[] = { 1, 2, 4, 5, 7, 8, 10, 11, 12, 16, 22, 23, 26, 32 };

        constexpr uint32_t tapMask() {
            uint32_t m = 0;
            for (int t : SCRAMBLER_TAPS) { m |= 1u << (t - 1); }
            return m;
        }

        class Scrambler {
        public:
            explicit Scrambler(uint32_t colour) {
                reg = 3u << 30;
                for (int j = 1; j <= 30; j++) {
                    if ((colour >> (30 - j)) & 1) { reg |= 1u << (j - 1); }
                }
            }
            int next() {
                int p = parity(reg & tapMask());
                reg = (reg << 1) | (uint32_t)p;
                return p;
            }

        private:
            uint32_t reg;
        };

        // ---- Convolutional codes ----
        // Polynomials as bit masks, bit k = coefficient of D^k (bit 0 is the current input).
        // Control channels, rate 1/4 mother code: G1 = 1+D+D^4, G2 = 1+D^2+D^3+D^4, G3 = 1+D+D^2+D^4, G4 = 1+D+D^3+D^4.
        constexpr uint8_t CONTROL_POLY[4] = { 0x13, 0x1D, 0x17, 0x1B };
        // Speech, rate 1/3: G1 = 1+D+D^2+D^3+D^4, G2 = 1+D+D^3+D^4, G3 = 1+D^2+D^4
        constexpr uint8_t SPEECH_POLY[3] = { 0x1F, 0x1B, 0x15 };

        // Encodes n bits starting from the zero state; out gets nPoly bits per input bit.
        void convolve(const uint8_t* poly, int nPoly, const uint8_t* in, int n, uint8_t* out) {
            uint32_t hist = 0; // bit k = input D^k ago
            for (int i = 0; i < n; i++) {
                hist = ((hist << 1) | (in[i] & 1u)) & 0x1F;
                for (int g = 0; g < nPoly; g++) { out[i * nPoly + g] = (uint8_t)parity(hist & poly[g]); }
            }
        }

        // Soft-decision Viterbi over a terminated trellis (starts and ends in the zero state).
        // State = the last 4 inputs (bit 0 most recent).
        void viterbi(const uint8_t* poly, int nPoly, const soft_t* in, int nOut, uint8_t* out) {
            constexpr int S = 16;
            constexpr int UNREACHED = INT_MIN / 4;
            int metric[S], next[S];
            std::fill(metric, metric + S, UNREACHED);
            metric[0] = 0;
            std::vector<uint16_t> fromHigh(nOut); // bit s set: state s was reached from the predecessor with bit 3 set

            for (int t = 0; t < nOut; t++) {
                const soft_t* rx = in + t * nPoly;
                // Correlation of the received bits with each 5-bit register value
                int corr[32];
                for (int r = 0; r < 32; r++) {
                    int c = 0;
                    for (int g = 0; g < nPoly; g++) { c += parity(r & poly[g]) ? rx[g] : -rx[g]; }
                    corr[r] = c;
                }
                uint16_t choice = 0;
                for (int s = 0; s < S; s++) {
                    // State s after shifting in bit (s & 1): predecessors are (s >> 1) and (s >> 1) | 8
                    int lo = s >> 1, hi = lo | 8;
                    int mLo = metric[lo] + corr[(lo << 1 | (s & 1)) & 0x1F];
                    int mHi = metric[hi] + corr[(hi << 1 | (s & 1)) & 0x1F];
                    if (mHi > mLo) {
                        next[s] = mHi;
                        choice |= (uint16_t)(1u << s);
                    }
                    else {
                        next[s] = mLo;
                    }
                }
                fromHigh[t] = choice;
                std::copy(next, next + S, metric);
            }

            int s = 0;
            for (int t = nOut - 1; t >= 0; t--) {
                out[t] = (uint8_t)(s & 1);
                s = (s >> 1) | (((fromHigh[t] >> s) & 1) << 3);
            }
        }

        // ---- Puncturing ----
        // Control channels, rate 2/3 (8.2.3.1.3): over 2 input bits (8 mother bits) keep mother bits 1, 2 and 5.
        constexpr bool KEEP_2_3[8] = { true, true, false, false, true, false, false, false };

        void depunctureControl(const soft_t* in, int nIn, soft_t* mother) {
            for (int i = 0, r = 0; i < nIn; i++) {
                for (int g = 0; g < 4; g++) { mother[i * 4 + g] = KEEP_2_3[(i % 2) * 4 + g] ? in[r++] : 0; }
            }
        }

        void punctureControl(const uint8_t* mother, int nIn, uint8_t* out) {
            for (int i = 0, w = 0; i < nIn; i++) {
                for (int g = 0; g < 4; g++) {
                    if (KEEP_2_3[(i % 2) * 4 + g]) { out[w++] = mother[i * 4 + g]; }
                }
            }
        }

        // Speech: per-class keep flags [G1 x 8 | G2 x 8 | G3 x 8] over 8 input bits
        int depunctureSpeech(const uint8_t* keep, const soft_t* in, int nIn, soft_t* mother) {
            int r = 0;
            for (int i = 0; i < nIn; i++) {
                for (int g = 0; g < 3; g++) { mother[i * 3 + g] = keep[g * 8 + i % 8] ? in[r++] : 0; }
            }
            return r;
        }

        int punctureSpeech(const uint8_t* keep, const uint8_t* mother, int nIn, uint8_t* out) {
            int w = 0;
            for (int i = 0; i < nIn; i++) {
                for (int g = 0; g < 3; g++) {
                    if (keep[g * 8 + i % 8]) { out[w++] = mother[i * 3 + g]; }
                }
            }
            return w;
        }

        // ---- Interleaving ----
        // Block interleaver (8.2.4.1): bit i (1-based) of the block goes to position 1 + (a * i mod K).
        template <typename T>
        void deinterleaveBlock(int k, int a, const T* in, T* out) {
            for (int i = 1; i <= k; i++) { out[i - 1] = in[(a * i) % k]; }
        }
        template <typename T>
        void interleaveBlock(int k, int a, const T* in, T* out) {
            for (int i = 1; i <= k; i++) { out[(a * i) % k] = in[i - 1]; }
        }

        // Speech interleaver: written row by row into a 24 x 18 matrix, read column by column
        constexpr int SPEECH_ROWS = 24, SPEECH_COLS = 18;
        template <typename T>
        void deinterleaveSpeech(const T* in, T* out) {
            for (int c = 0; c < SPEECH_COLS; c++) {
                for (int r = 0; r < SPEECH_ROWS; r++) { out[r * SPEECH_COLS + c] = in[c * SPEECH_ROWS + r]; }
            }
        }
        template <typename T>
        void interleaveSpeech(const T* in, T* out) {
            for (int c = 0; c < SPEECH_COLS; c++) {
                for (int r = 0; r < SPEECH_ROWS; r++) { out[c * SPEECH_ROWS + r] = in[r * SPEECH_COLS + c]; }
            }
        }

        // ---- Reed-Muller (30,14) for the AACH (8.2.3.2) ----
        // Systematic code: 14 information bits followed by 16 parity bits; row i of the parity matrix.
        constexpr uint16_t RM_PARITY[14] = {
            0x9b60, 0x2de0, 0xfc20, 0xe03c, 0x983a, 0x5436, 0x2c2e, 0xffdf, 0x8339, 0x42b5, 0x21ad, 0x1273, 0x096b, 0x04e7,
        };

        // ---- Speech bit classes (EN 300 395-2) ----
        constexpr int C0 = 102, C1 = 112, C2 = 60, CRC_BITS = 8, TAIL = 4;
        constexpr int C2_CODED = C2 + CRC_BITS + TAIL; // 72 encoder inputs after class 1

        // Channel order: class 0, class 1, class 2, each alternating frame 1 / frame 2 bit by bit
        template <typename F>
        void forEachChannelBit(F f) {
            int ch = 0;
            auto cls = [&](const uint8_t* pos, int n) {
                for (int i = 0; i < n; i++) {
                    f(ch++, pos[i] - 1);
                    f(ch++, 137 + pos[i] - 1);
                }
            };
            cls(speech::CLASS0_POS, 51);
            cls(speech::CLASS1_POS, 56);
            cls(speech::CLASS2_POS, 30);
        }

        void speechCrc(const uint8_t* class2, uint8_t* crc) {
            for (int n = 0; n < 8; n++) {
                int p = 0;
                for (int j = 0; j < speech::CRC_SET_LEN[n]; j++) { p ^= class2[speech::CRC_SETS[n][j] - 1] & 1; }
                crc[n] = (uint8_t)p;
            }
        }

    }

    // ---- Colour codes and scrambling ----

    uint32_t tmoColourCode(uint16_t mcc, uint16_t mnc, uint8_t cc) {
        return ((uint32_t)(mcc & 0x3FF) << 20) | ((uint32_t)(mnc & 0x3FFF) << 6) | (cc & 0x3Fu);
    }

    uint32_t dmoColourCode(uint32_t mni, uint32_t ssi) {
        return ((mni & 0x3Fu) << 24) | (ssi & 0xFFFFFFu);
    }

    void scramble(uint32_t colour, soft_t* bits, int n) {
        Scrambler s(colour);
        for (int i = 0; i < n; i++) {
            if (s.next()) { bits[i] = (soft_t)-bits[i]; }
        }
    }

    void scramble(uint32_t colour, uint8_t* bits, int n) {
        Scrambler s(colour);
        for (int i = 0; i < n; i++) { bits[i] ^= (uint8_t)s.next(); }
    }

    // ---- CRC-16 (8.2.3.3): generator X^16 + X^12 + X^5 + 1, register preset to ones, result complemented ----

    uint16_t crc16(const uint8_t* bits, int n) {
        uint16_t reg = 0xFFFF;
        for (int i = 0; i < n; i++) {
            bool fb = ((reg >> 15) & 1) != (bits[i] & 1);
            reg = (uint16_t)(reg << 1);
            if (fb) { reg ^= 0x1021; }
        }
        return (uint16_t)~reg;
    }

    // ---- Control channels ----

    bool decodeControl(const BlockParams& p, const soft_t* type5, uint32_t colour, uint8_t* type1) {
        soft_t t4[432], t3[432], mother[288 * 4];
        uint8_t t2[288];
        memcpy(t4, type5, p.type5);
        scramble(colour, t4, p.type5);
        deinterleaveBlock(p.type5, p.interleaveA, t4, t3);
        depunctureControl(t3, p.type2, mother);
        viterbi(CONTROL_POLY, 4, mother, p.type2, t2);
        memcpy(type1, t2, p.type1);

        uint16_t rx = 0;
        for (int i = 0; i < 16; i++) { rx = (uint16_t)((rx << 1) | t2[p.type1 + i]); }
        return rx == crc16(t2, p.type1);
    }

    void encodeControl(const BlockParams& p, const uint8_t* type1, uint32_t colour, uint8_t* type5) {
        uint8_t t2[288] = { 0 }, mother[288 * 4], t3[432];
        memcpy(t2, type1, p.type1);
        uint16_t crc = crc16(type1, p.type1);
        for (int i = 0; i < 16; i++) { t2[p.type1 + i] = (crc >> (15 - i)) & 1; }
        convolve(CONTROL_POLY, 4, t2, p.type2, mother);
        punctureControl(mother, p.type2, t3);
        interleaveBlock(p.type5, p.interleaveA, t3, type5);
        scramble(colour, type5, p.type5);
    }

    // ---- AACH ----

    uint32_t rm3014Encode(uint16_t pdu) {
        uint32_t par = 0;
        for (int i = 0; i < 14; i++) {
            if ((pdu >> (13 - i)) & 1) { par ^= RM_PARITY[i]; }
        }
        return ((uint32_t)(pdu & 0x3FFF) << 16) | par;
    }

    uint16_t decodeAach(const soft_t* type5, uint32_t colour, int* dist) {
        static const std::vector<uint32_t> book = [] {
            std::vector<uint32_t> b(1 << 14);
            for (int m = 0; m < (1 << 14); m++) { b[m] = rm3014Encode((uint16_t)m); }
            return b;
        }();
        soft_t t[30];
        memcpy(t, type5, 30);
        scramble(colour, t, 30);
        uint32_t rx = 0;
        for (int i = 0; i < 30; i++) { rx = (rx << 1) | (t[i] > 0 ? 1u : 0u); }
        // An error-free word (the usual case) needs no search
        if (book[rx >> 16] == rx) {
            if (dist) { *dist = 0; }
            return (uint16_t)(rx >> 16);
        }
        int best = 31;
        uint16_t pdu = 0;
        for (int m = 0; m < (1 << 14) && best > 1; m++) {
            int d = popcount(book[m] ^ rx);
            if (d < best) {
                best = d;
                pdu = (uint16_t)m;
            }
        }
        if (dist) { *dist = best; }
        return pdu;
    }

    void encodeAach(uint16_t pdu, uint32_t colour, uint8_t* type5) {
        uint32_t cw = rm3014Encode(pdu);
        for (int i = 0; i < 30; i++) { type5[i] = (cw >> (29 - i)) & 1; }
        scramble(colour, type5, 30);
    }

    // ---- TCH/S ----

    bool decodeSpeech(const soft_t* type5, uint32_t colour, uint8_t* codec274) {
        soft_t t4[432], t3[432];
        memcpy(t4, type5, 432);
        scramble(colour, t4, 432);
        deinterleaveSpeech(t4, t3);

        // Class 1 and class 2 (+ CRC + tail) are one continuous rate 1/3 code
        soft_t mother[(C1 + C2_CODED) * 3];
        int used = depunctureSpeech(speech::PUNCT_CLASS1, t3 + C0, C1, mother);
        depunctureSpeech(speech::PUNCT_CLASS2, t3 + C0 + used, C2_CODED, mother + C1 * 3);
        uint8_t dec[C1 + C2_CODED];
        viterbi(SPEECH_POLY, 3, mother, C1 + C2_CODED, dec);

        uint8_t ch[C0 + C1 + C2];
        for (int i = 0; i < C0; i++) { ch[i] = t3[i] > 0; }
        memcpy(ch + C0, dec, C1 + C2);
        forEachChannelBit([&](int chIdx, int codecIdx) { codec274[codecIdx] = ch[chIdx]; });

        uint8_t crc[CRC_BITS];
        speechCrc(dec + C1, crc);
        return memcmp(crc, dec + C1 + C2, CRC_BITS) == 0;
    }

    void encodeSpeech(const uint8_t* codec274, uint32_t colour, uint8_t* type5) {
        uint8_t ch[C0 + C1 + C2_CODED] = { 0 };
        forEachChannelBit([&](int chIdx, int codecIdx) { ch[chIdx] = codec274[codecIdx] & 1; });
        speechCrc(ch + C0 + C1, ch + C0 + C1 + C2);

        uint8_t t3[432];
        memcpy(t3, ch, C0);
        uint8_t mother[(C1 + C2_CODED) * 3];
        convolve(SPEECH_POLY, 3, ch + C0, C1 + C2_CODED, mother);
        int w = punctureSpeech(speech::PUNCT_CLASS1, mother, C1, t3 + C0);
        punctureSpeech(speech::PUNCT_CLASS2, mother + C1 * 3, C2_CODED, t3 + C0 + w);
        interleaveSpeech(t3, type5);
        scramble(colour, type5, 432);
    }

}
