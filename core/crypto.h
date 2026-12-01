// TETRA air interface encryption (EN 300 392-7): TEA1 and TEA3 keystream generators, TB5 key
// expansion and keystream application. For decrypting a network with a known static cipher key (SCK).
#pragma once
#include <cstdint>
#include <string>

namespace tetra {

    enum class Ksg { Off, TEA1, TEA3 };

    const char* ksgName(Ksg k);

    class Cipher {
    public:
        // Parse an 80-bit SCK as 20 hex characters (spaces and separators ignored). Returns false if malformed.
        bool setKey(Ksg ksg, const std::string& hex);
        void clear() { ksg = Ksg::Off; }
        bool active() const { return ksg != Ksg::Off; }
        Ksg algorithm() const { return ksg; }

        // Decrypt a control-channel TM-SDU in place (hard bits 0/1). skip is the keystream offset
        // (0 for the first/only block, 216 for the second half-slot block). Needs carrier/LA/colour code.
        void decryptSdu(uint8_t* sdu, int nbits, int tn, int fn, int mn, int hn, int cn, int la, int cc, int skip = 0) const;
        // Decrypt the two 137-bit speech frames of a TCH/S slot in place.
        void decryptVoice(uint8_t* codec274, int tn, int fn, int mn, int hn, int cn, int la, int cc) const;

        // Keystream bits for the given slot, MSB-first (test and internal use).
        void keystream(uint8_t* out, int nbits, int tn, int fn, int mn, int hn, int cn, int la, int cc) const;

    private:
        Ksg ksg = Ksg::Off;
        uint8_t key[10] = { 0 };
    };

    // Primitives, exposed for the self tests.
    uint32_t teaBuildIv(int tn, int fn, int mn, int hn, int dir); // dir 0 = downlink
    void tb5(int cn, int la, int cc, const uint8_t ck[10], uint8_t eck[10]);
    void tea1(uint32_t iv, const uint8_t eck[10], int nBytes, uint8_t* out);
    void tea3(uint32_t iv, const uint8_t eck[10], int nBytes, uint8_t* out);

}
