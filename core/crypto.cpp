// TETRA air interface encryption. The TEA1/TEA3 generators and TB5 follow the published cipher
// descriptions (EN 300 392-7 for the framing); the keystream is XORed onto the decoded type-1 bits.
#include "crypto.h"
#include "crypto_tables.h"
#include <cstring>

namespace tetra {

    const char* ksgName(Ksg k) {
        switch (k) {
        case Ksg::TEA1: return "TEA1";
        case Ksg::TEA3: return "TEA3";
        default: return "off";
        }
    }

    // ---- IV (29 bits): (tn-1) | fn<<2 | mn<<7 | (hn&0x7FFF)<<13 | dir<<28 ----
    uint32_t teaBuildIv(int tn, int fn, int mn, int hn, int dir) {
        return ((uint32_t)(tn - 1)) | ((uint32_t)fn << 2) | ((uint32_t)mn << 7) | (((uint32_t)hn & 0x7FFF) << 13) | ((uint32_t)dir << 28);
    }

    // ---- TB5: expand the 80-bit cipher key into the effective key with carrier/LA/colour code ----
    void tb5(int cn, int la, int cc, const uint8_t ck[10], uint8_t eck[10]) {
        uint32_t ck0 = ((uint32_t)ck[0] << 8) | ck[1];
        uint32_t ck1 = ((uint32_t)ck[2] << 24) | ((uint32_t)ck[3] << 16) | ((uint32_t)ck[4] << 8) | ck[5];
        uint32_t ck2 = ((uint32_t)ck[6] << 24) | ((uint32_t)ck[7] << 16) | ((uint32_t)ck[8] << 8) | ck[9];
        uint32_t wCn = (uint32_t)(cn & 0xFFF), wLa = (uint32_t)(la & 0x3FFF), bCc = (uint32_t)(cc & 0x3F);

        uint32_t m0 = (wLa << 2) | (wCn >> 10);
        uint32_t m1 = (wCn << 22) | (bCc << 16) | (wCn << 4) | (bCc >> 2);
        uint32_t m2 = (bCc << 30) | (wCn << 18) | (bCc << 12) | wCn;
        uint32_t e0 = ck0 ^ m0, e1 = ck1 ^ m1, e2 = ck2 ^ m2;

        eck[0] = (uint8_t)(e0 >> 8);
        eck[1] = (uint8_t)e0;
        eck[2] = (uint8_t)(e1 >> 24);
        eck[3] = (uint8_t)(e1 >> 16);
        eck[4] = (uint8_t)(e1 >> 8);
        eck[5] = (uint8_t)e1;
        eck[6] = (uint8_t)(e2 >> 24);
        eck[7] = (uint8_t)(e2 >> 16);
        eck[8] = (uint8_t)(e2 >> 8);
        eck[9] = (uint8_t)e2;
    }

    // ---- TEA1 ----
    namespace {
        uint64_t tea1ExpandIv(uint32_t iv) {
            uint32_t x = iv ^ 0x96724FA1u;
            x = (x << 8) | (x >> 24);
            uint64_t q = ((uint64_t)iv << 32) | x;
            return (q >> 8) | (q << 56);
        }
        uint8_t tea1Word(uint16_t st, const uint16_t* lut) {
            uint8_t s0 = (uint8_t)st, s1 = (uint8_t)(st >> 8), out = 0;
            for (int i = 0; i < 8; i++) {
                uint8_t d = (uint8_t)(((s0 >> 7) & 1) | ((s0 << 1) & 2) | ((s1 << 1) & 12));
                if (lut[i] & (1 << d)) { out |= 1 << i; }
                s0 = (uint8_t)((s0 >> 1) | (s0 << 7));
                s1 = (uint8_t)((s1 >> 1) | (s1 << 7));
            }
            return out;
        }
        uint8_t tea1Reorder(uint8_t b) {
            uint8_t o = 0;
            o |= (b << 6) & 0x40;
            o |= (b << 1) & 0x20;
            o |= (b << 2) & 0x08;
            o |= (b >> 3) & 0x14;
            o |= (b >> 2) & 0x01;
            o |= (b >> 5) & 0x02;
            o |= (b << 4) & 0x80;
            return o;
        }
        uint32_t tea1InitKey(const uint8_t* key) {
            uint32_t r = 0;
            for (int i = 0; i < 10; i++) { r = (r << 8) | crypto::TEA1_SBOX[((r >> 24) ^ key[i] ^ r) & 0xff]; }
            return r;
        }
    }

    void tea1(uint32_t iv, const uint8_t eck[10], int nBytes, uint8_t* out) {
        uint64_t st = tea1ExpandIv(iv);
        uint32_t kr = tea1InitKey(eck);
        unsigned skip = 54;
        for (int i = 0; i < nBytes; i++) {
            for (unsigned j = 0; j < skip; j++) {
                uint8_t sb = crypto::TEA1_SBOX[((kr >> 24) ^ kr) & 0xff];
                kr = (kr << 8) | sb;
                uint8_t d12 = tea1Word((st >> 8) & 0xffff, crypto::TEA1_LUT_A);
                uint8_t d56 = tea1Word((st >> 40) & 0xffff, crypto::TEA1_LUT_B);
                uint8_t r4 = tea1Reorder((st >> 32) & 0xff);
                uint8_t nb = (uint8_t)(d56 ^ (st >> 56) ^ r4 ^ sb);
                uint8_t mb = d12;
                st = ((st << 8) ^ ((uint64_t)mb << 32)) | nb;
            }
            out[i] = (uint8_t)(st >> 56);
            skip = 19;
        }
    }

    // ---- TEA3 ----
    namespace {
        uint64_t tea3ExpandIv(uint32_t iv) {
            uint32_t x = iv ^ 0xC43A7D51u;
            x = (x << 8) | (x >> 24);
            uint64_t q = ((uint64_t)iv << 32) | x;
            return (q >> 8) | (q << 56);
        }
        uint8_t tea3Word(uint16_t st, const uint16_t* lut) {
            uint8_t s0 = (uint8_t)st, s1 = (uint8_t)(st >> 8), out = 0;
            for (int i = 0; i < 8; i++) {
                uint8_t d = (uint8_t)(((s0 >> 5) & 3) | ((s1 >> 3) & 12));
                if (lut[i] & (1 << d)) { out |= 1 << i; }
                s0 = (uint8_t)((s0 >> 1) | (s0 << 7));
                s1 = (uint8_t)((s1 >> 1) | (s1 << 7));
            }
            return out;
        }
        uint8_t tea3Reorder(uint8_t b) {
            uint8_t o = 0;
            o |= (b << 6) & 0x40;
            o |= (b << 1) & 0x20;
            o |= (b << 2) & 0x98;
            o |= (b >> 4) & 0x04;
            o |= (b >> 3) & 0x01;
            o |= (b >> 6) & 0x02;
            return o;
        }
    }

    void tea3(uint32_t iv, const uint8_t eck[10], int nBytes, uint8_t* out) {
        uint8_t kr[10];
        memcpy(kr, eck, 10);
        uint64_t st = tea3ExpandIv(iv);
        unsigned skip = 51;
        for (int i = 0; i < nBytes; i++) {
            for (unsigned j = 0; j < skip; j++) {
                uint8_t sb = (uint8_t)(crypto::TEA3_SBOX[kr[7] ^ kr[2]] ^ kr[0]);
                memmove(kr, kr + 1, 9);
                kr[9] = sb;
                uint8_t d12 = tea3Word((st >> 8) & 0xffff, crypto::TEA3_LUT_A);
                uint8_t d56 = tea3Word((st >> 40) & 0xffff, crypto::TEA3_LUT_B);
                uint8_t r4 = tea3Reorder((st >> 32) & 0xff);
                uint8_t nb = (uint8_t)((st >> 56) ^ r4 ^ d12 ^ sb);
                uint8_t mb = d56;
                st = ((st << 8) ^ ((uint64_t)mb << 40)) | nb;
            }
            out[i] = (uint8_t)(st >> 56);
            skip = 19;
        }
    }

    // ---- Cipher ----

    bool Cipher::setKey(Ksg k, const std::string& hex) {
        if (k == Ksg::Off) {
            ksg = Ksg::Off;
            return true;
        }
        uint8_t tmp[10];
        int n = 0;
        for (char c : hex) {
            int v;
            if (c >= '0' && c <= '9') { v = c - '0'; }
            else if (c >= 'a' && c <= 'f') { v = c - 'a' + 10; }
            else if (c >= 'A' && c <= 'F') { v = c - 'A' + 10; }
            else { continue; } // skip spaces, separators
            if (n >= 20) { return false; }
            if (n & 1) { tmp[n / 2] = (uint8_t)((tmp[n / 2] << 4) | v); }
            else { tmp[n / 2] = (uint8_t)v; }
            n++;
        }
        if (n != 20) { return false; }
        memcpy(key, tmp, 10);
        ksg = k;
        return true;
    }

    void Cipher::keystream(uint8_t* out, int nbits, int tn, int fn, int mn, int hn, int cn, int la, int cc) const {
        uint8_t eck[10];
        tb5(cn, la, cc, key, eck);
        uint32_t iv = teaBuildIv(tn, fn, mn, hn, 0);
        int nbytes = (nbits + 7) / 8;
        uint8_t bytes[1024];
        if (ksg == Ksg::TEA1) { tea1(iv, eck, nbytes, bytes); }
        else { tea3(iv, eck, nbytes, bytes); }
        for (int i = 0; i < nbits; i++) { out[i] = (bytes[i / 8] >> (7 - (i % 8))) & 1; }
    }

    void Cipher::decryptSdu(uint8_t* sdu, int nbits, int tn, int fn, int mn, int hn, int cn, int la, int cc, int skip) const {
        if (ksg == Ksg::Off || nbits <= 0 || skip + nbits > 1024 * 8) { return; }
        uint8_t ks[1024 * 8];
        keystream(ks, skip + nbits, tn, fn, mn, hn, cn, la, cc);
        for (int i = 0; i < nbits; i++) { sdu[i] ^= ks[i + skip]; }
    }

    void Cipher::decryptVoice(uint8_t* codec274, int tn, int fn, int mn, int hn, int cn, int la, int cc) const {
        if (ksg == Ksg::Off) { return; }
        uint8_t ks[274];
        keystream(ks, 274, tn, fn, mn, hn, cn, la, cc);
        for (int i = 0; i < 274; i++) { codec274[i] ^= ks[i]; }
    }

}
