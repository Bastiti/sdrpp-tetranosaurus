// Channel coding checks against FlowStation's test vectors (lmac/components/errorcontrol.rs).
#include "../core/coding.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace tetra;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); failures++; } else { printf("ok:   %s\n", msg); } } while (0)

static std::vector<uint8_t> bits(const char* s) {
    std::vector<uint8_t> v;
    for (; *s; s++) { v.push_back(*s == '1'); }
    return v;
}
static std::vector<soft_t> soft(const std::vector<uint8_t>& b) {
    std::vector<soft_t> v;
    for (auto x : b) { v.push_back(x ? 64 : -64); }
    return v;
}
static std::string str(const uint8_t* b, int n) {
    std::string s;
    for (int i = 0; i < n; i++) { s += b[i] ? '1' : '0'; }
    return s;
}

int main() {
    // BNCH (SCH/HD coding): encode must match the reference type-5 bits exactly, and decode must round-trip.
    {
        const char* t1 = "1000001111101001010000000000101001101110011000000000000000001010000101010100000000000000000000101111111111111111110100100000";
        const char* t5 = "001101111110011111000110100001101110011100110000111100011000011100101011111100010101101001101001001110011100001010001101101010100000000011010001001101001010101100100110011001111100001011000001010010000011010110110110";
        uint32_t sc = scrambInit(204, 1337, 1);
        auto b1 = bits(t1);
        uint8_t out5[216];
        encodeControl(SCH_HD_P, b1.data(), sc, out5);
        CHECK(str(out5, 216) == t5, "BNCH encode matches FlowStation vector");
        auto s5 = soft(bits(t5));
        uint8_t dec[124];
        bool ok = decodeControl(SCH_HD_P, s5.data(), sc, dec);
        CHECK(ok && str(dec, 124) == t1, "BNCH decode + CRC");

        // Error tolerance: flip 12 of 216 bits and zero 20 more (erasures)
        std::mt19937 rng(1);
        auto noisy = s5;
        for (int i = 0; i < 3; i++) { int k = rng() % 216; noisy[k] = (soft_t)-noisy[k]; }
        for (int i = 0; i < 10; i++) { noisy[rng() % 216] = 0; }
        ok = decodeControl(SCH_HD_P, noisy.data(), sc, dec);
        CHECK(ok && str(dec, 124) == t1, "BNCH decode with 3 bit errors + 10 erasures");
    }

    // BSCH: round trip with SCRAMB_INIT
    {
        const char* t1 = "000100000111000010000010000000000110011000001010011100110001";
        auto b1 = bits(t1);
        uint8_t t5[120], dec[60];
        encodeControl(BSCH_P, b1.data(), SCRAMB_INIT, t5);
        auto s5 = soft(std::vector<uint8_t>(t5, t5 + 120));
        bool ok = decodeControl(BSCH_P, s5.data(), SCRAMB_INIT, dec);
        CHECK(ok && str(dec, 60) == t1, "BSCH round trip");
        s5[3] = (soft_t)-s5[3];
        s5[50] = (soft_t)-s5[50];
        s5[99] = (soft_t)-s5[99];
        ok = decodeControl(BSCH_P, s5.data(), SCRAMB_INIT, dec);
        CHECK(ok && str(dec, 60) == t1, "BSCH with 3 bit errors");
    }

    // SCH/F round trip
    {
        std::mt19937 rng(7);
        uint8_t t1[268], t5[432], dec[268];
        for (auto& b : t1) { b = rng() & 1; }
        uint32_t sc = scrambInit(901, 9999, 1);
        encodeControl(SCH_F_P, t1, sc, t5);
        auto s5 = soft(std::vector<uint8_t>(t5, t5 + 432));
        for (int i = 0; i < 4; i++) { int k = rng() % 432; s5[k] = (soft_t)-s5[k]; }
        bool ok = decodeControl(SCH_F_P, s5.data(), sc, dec);
        CHECK(ok && memcmp(dec, t1, 268) == 0, "SCH/F round trip with 4 bit errors");
    }

    // AACH
    {
        uint32_t sc = scrambInit(204, 1337, 1);
        auto s5 = soft(bits("100100100001011110111010111011"));
        int dist = -1;
        uint16_t v = decodeAach(s5.data(), sc, &dist);
        uint8_t b[14];
        for (int i = 0; i < 14; i++) { b[i] = (v >> (13 - i)) & 1; }
        CHECK(str(b, 14) == "00001010001010" && dist == 0, "AACH decode matches FlowStation vector");
        s5[5] = (soft_t)-s5[5];
        s5[17] = (soft_t)-s5[17];
        v = decodeAach(s5.data(), sc, &dist);
        for (int i = 0; i < 14; i++) { b[i] = (v >> (13 - i)) & 1; }
        CHECK(str(b, 14) == "00001010001010" && dist == 2, "AACH corrects 2 bit errors (ML)");
    }

    printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
