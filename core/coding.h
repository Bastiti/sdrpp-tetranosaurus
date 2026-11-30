// TETRA lower MAC channel coding (EN 300 392-2 clause 8).
// Algorithms and tables ported from FlowStation (Apache-2.0,
// github.com/razvanzeces/flowstation, crates/tetra-entities/src/lmac).
#pragma once
#include <cstdint>

namespace tetra {

    // Soft bit: > 0 means '1', < 0 means '0', 0 is an erasure.
    using soft_t = int8_t;

    constexpr uint32_t SCRAMB_INIT = 3;
    uint32_t scrambInit(uint16_t mcc, uint16_t mnc, uint8_t colourCode);
    void scrambleSoft(uint32_t init, soft_t* bits, int n);
    void scrambleHard(uint32_t init, uint8_t* bits, int n);

    void blockInterleave(int k, int a, const uint8_t* in, uint8_t* out);
    void blockDeinterleave(int k, int a, const soft_t* in, soft_t* out);
    void matrixDeinterleave(int lines, int cols, const soft_t* in, soft_t* out);

    enum class Punct { Rate2_3, Rate112_168, Rate72_162 };
    // Writes 'len' punctured bits back into their mother-code positions; other positions are left untouched.
    void depuncture(Punct p, const soft_t* in, int len, soft_t* mother);
    void puncture(Punct p, const uint8_t* mother, int len, uint8_t* out);

    // Rate 1/4 mother code (control channels) and rate 1/3 (speech).
    void convEncode4(const uint8_t* in, int n, uint8_t* out);
    void convEncode3(const uint8_t* in, int n, uint8_t* out);
    // Soft-decision Viterbi, terminated trellis. Returns the path metric margin (higher is more reliable).
    int viterbi4(const soft_t* in, int nOut, uint8_t* out);
    int viterbi3(const soft_t* in, int nOut, uint8_t* out);

    uint16_t crc16(const uint8_t* bits, int n);
    constexpr uint16_t CRC_OK = 0x1d0f;

    // Reed-Muller (30,14) for the AACH.
    uint32_t rm3014Encode(uint16_t msg);
    // Maximum-likelihood decode; *dist receives the Hamming distance to the chosen codeword.
    uint16_t rm3014Decode(const soft_t* bits30, int* dist);

    struct BlockParams {
        int type345;
        int type2;
        int type1;
        int interleaveA;
    };
    constexpr BlockParams BSCH_P  = { 120, 80, 60, 11 };
    constexpr BlockParams SCH_HD_P = { 216, 144, 124, 101 };
    constexpr BlockParams SCH_F_P = { 432, 288, 268, 103 };

    // Decode a scrambled control block (type-5 soft bits) to type-1 bits. Returns true if the CRC passes.
    bool decodeControl(const BlockParams& p, const soft_t* type5, uint32_t scramb, uint8_t* type1);
    // Encode type-1 bits into a scrambled type-5 block (used by the self tests).
    void encodeControl(const BlockParams& p, const uint8_t* type1, uint32_t scramb, uint8_t* type5);

    // AACH: 30 type-5 bits to the 14-bit ACCESS-ASSIGN PDU.
    uint16_t decodeAach(const soft_t* type5, uint32_t scramb, int* dist);

    // TCH/S: 432 type-5 bits to 274 codec-order bits (2 x 137). Returns true if the class-2 CRC passes.
    bool decodeSpeech(const soft_t* type5, uint32_t scramb, uint8_t* codec274);

}
