#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace tetra {

    // MSB-first reader over an array of 0/1 bytes. Reading past the end sets 'err' and returns 0.
    struct BitReader {
        const uint8_t* b;
        int pos;
        int end;
        bool err = false;

        BitReader(const uint8_t* bits, int len, int start = 0) : b(bits), pos(start), end(len) {}

        uint64_t get(int n) {
            if (n <= 0) { return 0; }
            if (pos + n > end) {
                err = true;
                pos = end;
                return 0;
            }
            uint64_t v = 0;
            for (int i = 0; i < n; i++) { v = (v << 1) | (b[pos++] & 1); }
            return v;
        }
        bool bit() { return get(1) != 0; }
        int left() const { return end - pos; }
        void skip(int n) {
            if (pos + n > end) {
                err = true;
                pos = end;
            }
            else {
                pos += n;
            }
        }
        // Type-2 element: p-bit then value when the o-bit was set
        bool opt(bool obit, int n, uint64_t& v) {
            if (!obit || !bit()) { return false; }
            v = get(n);
            return !err;
        }
        std::vector<uint8_t> bytes(int nbits) {
            std::vector<uint8_t> out((nbits + 7) / 8, 0);
            for (int i = 0; i < nbits; i++) {
                if (get(1)) { out[i / 8] |= (uint8_t)(0x80 >> (i % 8)); }
            }
            return out;
        }
    };

}
