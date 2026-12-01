// TETRA channel coding: EN 300 392-2 clause 8 (control channels, AACH) and the speech channel
// coding of EN 300 395-2 (TCH/S).
#pragma once
#include <cstdint>

namespace tetra {

    // Soft bit: > 0 means '1', < 0 means '0', 0 is an erasure.
    using soft_t = int8_t;

    // ---- Scrambling (8.2.5), keyed by a 30-bit extended colour code ----

    // TMO: MCC (10 bits) | MNC (14) | colour code (6)
    uint32_t tmoColourCode(uint16_t mcc, uint16_t mnc, uint8_t cc);
    // DMO: 6 low bits of the MNI | source SSI (24)
    uint32_t dmoColourCode(uint32_t mni, uint32_t ssi);
    // Synchronisation blocks (BSCH, DMO SCH/S and SCH/H) use the all-zero code
    constexpr uint32_t NULL_COLOUR = 0;

    void scramble(uint32_t colour, soft_t* bits, int n);   // flips the sign of soft bits
    void scramble(uint32_t colour, uint8_t* bits, int n);  // XORs hard bits

    // ---- Block codes ----

    struct BlockParams {
        int type5;       // bits on air
        int type2;       // after convolutional decoding: type-1 + 16 CRC + 4 tail
        int type1;       // MAC block
        int interleaveA; // block interleaver parameter a
    };
    constexpr BlockParams BSCH_P = { 120, 80, 60, 11 };
    constexpr BlockParams SCH_HD_P = { 216, 144, 124, 101 };
    constexpr BlockParams SCH_F_P = { 432, 288, 268, 103 };

    // Control channel block: type-5 soft bits to type-1 bits. Returns true if the CRC is right.
    bool decodeControl(const BlockParams& p, const soft_t* type5, uint32_t colour, uint8_t* type1);
    void encodeControl(const BlockParams& p, const uint8_t* type1, uint32_t colour, uint8_t* type5);

    // AACH: 30 type-5 bits to the 14-bit ACCESS-ASSIGN PDU, maximum-likelihood RM(30,14) decoding.
    // *dist receives the number of corrected bits.
    uint16_t decodeAach(const soft_t* type5, uint32_t colour, int* dist);
    void encodeAach(uint16_t pdu, uint32_t colour, uint8_t* type5);

    // TCH/S: 432 type-5 bits to 274 codec bits (two 137-bit frames). Returns true if the class-2 CRC is right.
    bool decodeSpeech(const soft_t* type5, uint32_t colour, uint8_t* codec274);
    void encodeSpeech(const uint8_t* codec274, uint32_t colour, uint8_t* type5);

    // Exposed for tests
    uint16_t crc16(const uint8_t* bits, int n); // the 16 CRC bits (already complemented) of n bits
    uint32_t rm3014Encode(uint16_t pdu);

}
