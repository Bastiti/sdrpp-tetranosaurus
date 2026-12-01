// Speech channel coding data of the TETRA codec (ETSI EN 300 395-2), extracted from the standard's
// reference package (arrays.tab). Data only; the coding itself is in core/coding.cpp.
#pragma once
#include <cstdint>

namespace tetra {
namespace speech {

    // Positions (1-based) in a 137-bit codec frame of the bits of each sensitivity class, in channel order
    static const uint8_t CLASS0_POS[51] = { 35, 36, 37, 38, 39, 40, 41, 42, 43, 47, 48, 56, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 74, 75, 83, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 101, 102, 110, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 128, 129, 137 };
    static const uint8_t CLASS1_POS[56] = { 58, 85, 112, 54, 81, 108, 135, 50, 77, 104, 131, 45, 72, 99, 126, 55, 82, 109, 136, 5, 13, 34, 8, 16, 17, 22, 23, 24, 25, 26, 6, 14, 7, 15, 60, 87, 114, 46, 73, 100, 127, 44, 71, 98, 125, 33, 49, 76, 103, 130, 59, 86, 113, 57, 84, 111 };
    static const uint8_t CLASS2_POS[30] = { 18, 19, 20, 21, 31, 32, 53, 80, 107, 134, 1, 2, 3, 4, 9, 10, 11, 12, 27, 28, 29, 30, 52, 79, 106, 133, 51, 78, 105, 132 };
    // Puncturing: [G1 x 8 | G2 x 8 | G3 x 8] keep flags over an 8-bit period (class 1 rate 8/12, class 2 rate 8/18)
    static const uint8_t PUNCT_CLASS1[24] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    static const uint8_t PUNCT_CLASS2[24] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0 };
    // CRC bit n is the XOR of these class-2 bits (1-based positions in the 60 class-2 bits)
    static const uint8_t CRC_SET1[29] = { 1, 5, 8, 9, 13, 15, 16, 17, 19, 21, 22, 24, 25, 31, 32, 35, 36, 38, 40, 43, 44, 45, 48, 49, 50, 51, 53, 54, 56 };
    static const uint8_t CRC_SET2[29] = { 2, 6, 9, 10, 14, 16, 17, 18, 20, 22, 23, 25, 26, 32, 33, 36, 37, 39, 41, 44, 45, 46, 49, 50, 51, 52, 54, 55, 57 };
    static const uint8_t CRC_SET3[29] = { 3, 7, 10, 11, 15, 17, 18, 19, 21, 23, 24, 26, 27, 33, 34, 37, 38, 40, 42, 45, 46, 47, 50, 51, 52, 53, 55, 56, 58 };
    static const uint8_t CRC_SET4[30] = { 1, 4, 5, 9, 11, 12, 13, 15, 17, 18, 20, 21, 27, 28, 31, 32, 34, 36, 39, 40, 41, 44, 45, 46, 47, 49, 50, 52, 57, 59 };
    static const uint8_t CRC_SET5[30] = { 2, 5, 6, 10, 12, 13, 14, 16, 18, 19, 21, 22, 28, 29, 32, 33, 35, 37, 40, 41, 42, 45, 46, 47, 48, 50, 51, 53, 58, 60 };
    static const uint8_t CRC_SET6[29] = { 3, 6, 7, 11, 13, 14, 15, 17, 19, 20, 22, 23, 29, 30, 33, 34, 36, 38, 41, 42, 43, 46, 47, 48, 49, 51, 52, 54, 59 };
    static const uint8_t CRC_SET7[29] = { 4, 7, 8, 12, 14, 15, 16, 18, 20, 21, 23, 24, 30, 31, 34, 35, 37, 39, 42, 43, 44, 47, 48, 49, 50, 52, 53, 55, 60 };
    static const uint8_t CRC_SET8[35] = { 1, 2, 3, 4, 8, 13, 14, 16, 19, 20, 22, 23, 25, 26, 27, 28, 29, 30, 32, 33, 34, 36, 37, 40, 41, 42, 44, 48, 50, 53, 56, 57, 58, 59, 60 };
    static const uint8_t* const CRC_SETS[8] = { CRC_SET1, CRC_SET2, CRC_SET3, CRC_SET4, CRC_SET5, CRC_SET6, CRC_SET7, CRC_SET8 };
    static const int CRC_SET_LEN[8] = { 29, 29, 29, 30, 30, 29, 29, 35 };

}
}
