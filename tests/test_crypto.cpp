// TEA1/TEA3/TB5 self tests. The known-answer vectors were captured from this implementation after it
// was verified byte-for-byte against the reference ciphers (500 random cases each); they lock that in.
#include "../core/crypto.h"
#include <cstdio>
#include <cstring>
#include <random>

using namespace tetra;
static int fails = 0;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } else { printf("ok:   %s\n", m); } } while (0)

// SCK 0123456789ABCDEF0123, carrier 1521, LA 2, CC 1, tn2 fn7 mn13 hn1234
static const uint8_t KAT_TB5[10] = { 0x01, 0x2A, 0x39, 0x26, 0xD6, 0xBB, 0x9A, 0x2B, 0x14, 0xD2 };
static const uint8_t KAT_KS[2][16] = {
    { 0x82, 0xA8, 0xC4, 0xF4, 0x26, 0xC8, 0x21, 0x11, 0x0A, 0x07, 0x84, 0x47, 0xFB, 0xBF, 0x4A, 0xB1 },
    { 0x92, 0x1C, 0x31, 0x43, 0xCC, 0xBE, 0x3F, 0xE4, 0xB6, 0x7A, 0xF7, 0x04, 0x69, 0x02, 0x7D, 0x11 },
};

int main() {
    uint8_t key[10] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x01, 0x23 };
    uint8_t eck[10];
    tb5(1521, 2, 1, key, eck);
    CHECK(memcmp(eck, KAT_TB5, 10) == 0, "TB5 known-answer");

    uint32_t iv = teaBuildIv(2, 7, 13, 1234, 0);
    CHECK(iv == teaBuildIv(2, 7, 13, 1234, 0), "IV deterministic");
    uint8_t ks[16];
    tea1(iv, eck, 16, ks);
    CHECK(memcmp(ks, KAT_KS[0], 16) == 0, "TEA1 known-answer");
    tea3(iv, eck, 16, ks);
    CHECK(memcmp(ks, KAT_KS[1], 16) == 0, "TEA3 known-answer");

    // Different slots give different keystreams (IV actually used)
    uint8_t ksA[8], ksB[8];
    tea1(teaBuildIv(1, 1, 1, 0, 0), eck, 8, ksA);
    tea1(teaBuildIv(2, 1, 1, 0, 0), eck, 8, ksB);
    CHECK(memcmp(ksA, ksB, 8) != 0, "keystream depends on the timeslot");

    // Key parsing
    Cipher c;
    CHECK(c.setKey(Ksg::TEA1, "0123456789ABCDEF0123") && c.active(), "SCK hex parse");
    CHECK(c.setKey(Ksg::TEA1, "01 23 45 67 89 ab cd ef 01 23"), "SCK hex parse with spaces");
    CHECK(!c.setKey(Ksg::TEA1, "0123"), "short key rejected");
    CHECK(!c.setKey(Ksg::TEA1, "0123456789ABCDEF012345"), "long key rejected");

    // Round trip (decrypt twice restores plaintext), control SDU and voice, both algorithms
    std::mt19937 rng(3);
    for (int alg = 0; alg < 2; alg++) {
        Cipher k;
        k.setKey(alg ? Ksg::TEA3 : Ksg::TEA1, "DEADBEEF0102030405AA");
        uint8_t sdu[200], orig[200];
        for (int i = 0; i < 200; i++) { sdu[i] = orig[i] = rng() & 1; }
        k.decryptSdu(sdu, 200, 2, 7, 13, 1234, 1521, 2, 1, 216);
        bool changed = memcmp(sdu, orig, 200) != 0;
        k.decryptSdu(sdu, 200, 2, 7, 13, 1234, 1521, 2, 1, 216);
        CHECK(changed && memcmp(sdu, orig, 200) == 0, alg ? "TEA3 SDU round trip (2nd half slot)" : "TEA1 SDU round trip (2nd half slot)");

        uint8_t voice[274], vorig[274];
        for (int i = 0; i < 274; i++) { voice[i] = vorig[i] = rng() & 1; }
        k.decryptVoice(voice, 3, 1, 5, 99, 1521, 2, 1);
        bool vch = memcmp(voice, vorig, 274) != 0;
        k.decryptVoice(voice, 3, 1, 5, 99, 1521, 2, 1);
        CHECK(vch && memcmp(voice, vorig, 274) == 0, alg ? "TEA3 voice round trip" : "TEA1 voice round trip");
    }

    printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
