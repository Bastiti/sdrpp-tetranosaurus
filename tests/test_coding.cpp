// Channel coding unit tests: round trips through the encoders with bit errors and erasures.
// Interoperability with other implementations is covered by tests/e2e.py (libtetra, ETSI reference).
#include "../core/coding.h"
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace tetra;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); failures++; } else { printf("ok:   %s\n", msg); } } while (0)

static std::mt19937 rng(1);

static std::vector<soft_t> toSoft(const uint8_t* b, int n) {
    std::vector<soft_t> v(n);
    for (int i = 0; i < n; i++) { v[i] = b[i] ? 64 : -64; }
    return v;
}

static void damage(std::vector<soft_t>& v, int flips, int erasures) {
    for (int i = 0; i < flips; i++) { int k = rng() % v.size(); v[k] = (soft_t)-v[k]; }
    for (int i = 0; i < erasures; i++) { v[rng() % v.size()] = 0; }
}

static bool controlRoundTrip(const BlockParams& p, uint32_t colour, int flips, int erasures) {
    std::vector<uint8_t> t1(p.type1), t5(p.type5), dec(p.type1);
    for (auto& b : t1) { b = rng() & 1; }
    encodeControl(p, t1.data(), colour, t5.data());
    auto s = toSoft(t5.data(), p.type5);
    damage(s, flips, erasures);
    return decodeControl(p, s.data(), colour, dec.data()) && dec == t1;
}

int main() {
    const uint32_t cell = tmoColourCode(901, 9999, 1);
    const uint32_t dmo = dmoColourCode((262u << 14) | 1, 2002);

    // Scrambling is its own inverse and depends on the colour code
    {
        uint8_t a[432], b[432];
        for (auto& x : a) { x = rng() & 1; }
        memcpy(b, a, sizeof(a));
        scramble(cell, b, 432);
        bool changed = memcmp(a, b, 432) != 0;
        scramble(cell, b, 432);
        CHECK(changed && memcmp(a, b, 432) == 0, "scrambling round trip");
        uint8_t z1[64] = { 0 }, z2[64] = { 0 };
        scramble(cell, z1, 64);
        scramble(tmoColourCode(901, 9999, 2), z2, 64);
        CHECK(memcmp(z1, z2, 64) != 0, "different colour codes give different sequences");
    }

    // CRC: any single bit error is detected
    {
        uint8_t m[124];
        for (auto& x : m) { x = rng() & 1; }
        uint16_t c = crc16(m, 124);
        bool all = true;
        for (int i = 0; i < 124; i++) {
            m[i] ^= 1;
            all &= crc16(m, 124) != c;
            m[i] ^= 1;
        }
        CHECK(all, "CRC-16 detects every single-bit error");
    }

    // Control channels
    for (int i = 0; i < 50; i++) {
        if (!controlRoundTrip(BSCH_P, NULL_COLOUR, 0, 0) || !controlRoundTrip(SCH_HD_P, cell, 0, 0) || !controlRoundTrip(SCH_F_P, dmo, 0, 0)) {
            CHECK(false, "clean round trips (BSCH, SCH/HD, SCH/F)");
            break;
        }
        if (i == 49) { CHECK(true, "clean round trips (BSCH, SCH/HD, SCH/F), 50 each"); }
    }
    {
        int ok = 0;
        for (int i = 0; i < 200; i++) { ok += controlRoundTrip(SCH_F_P, cell, 3, 20); }
        printf("      SCH/F with 3 bit errors + 20 erasures: %d/200 decoded\n", ok);
        CHECK(ok >= 190, "SCH/F corrects 3 errors + 20 erasures (>= 95 %)");
        ok = 0;
        for (int i = 0; i < 200; i++) { ok += controlRoundTrip(SCH_HD_P, cell, 2, 10); }
        CHECK(ok >= 190, "SCH/HD corrects 2 errors + 10 erasures (>= 95 %)");
    }
    {
        // Corrupted beyond repair must fail the CRC, not decode to something else
        int wrongButPassing = 0;
        for (int i = 0; i < 300; i++) {
            uint8_t t1[124], t5[216], dec[124];
            for (auto& b : t1) { b = rng() & 1; }
            encodeControl(SCH_HD_P, t1, cell, t5);
            auto s = toSoft(t5, 216);
            damage(s, 60, 0);
            if (decodeControl(SCH_HD_P, s.data(), cell, dec) && memcmp(dec, t1, 124) != 0) { wrongButPassing++; }
        }
        CHECK(wrongButPassing == 0, "heavily damaged blocks are rejected by the CRC");
    }

    // AACH: RM(30,14) corrects up to 2 errors by maximum likelihood
    {
        bool all = true;
        for (int i = 0; i < 300; i++) {
            uint16_t pdu = rng() & 0x3FFF;
            uint8_t t5[30];
            encodeAach(pdu, cell, t5);
            auto s = toSoft(t5, 30);
            int nflip = i % 3;
            for (int k = 0; k < nflip; k++) { int j = (k * 13 + i) % 30; s[j] = (soft_t)-s[j]; }
            int dist;
            all &= decodeAach(s.data(), cell, &dist) == pdu && dist == nflip;
        }
        CHECK(all, "AACH decodes with 0, 1 and 2 bit errors and reports the distance");
    }

    // TCH/S speech
    {
        bool all = true;
        for (int i = 0; i < 100; i++) {
            uint8_t codec[274], t5[432], dec[274];
            for (auto& b : codec) { b = rng() & 1; }
            encodeSpeech(codec, cell, t5);
            auto s = toSoft(t5, 432);
            all &= decodeSpeech(s.data(), cell, dec) && memcmp(dec, codec, 274) == 0;
        }
        CHECK(all, "speech round trip, 100 frames");
        int ok = 0;
        for (int i = 0; i < 200; i++) {
            uint8_t codec[274], t5[432], dec[274];
            for (auto& b : codec) { b = rng() & 1; }
            encodeSpeech(codec, cell, t5);
            auto s = toSoft(t5, 432);
            // errors only in the protected part (class 0 is sent uncoded and cannot be corrected)
            // position i of the deinterleaved frame (24 x 18 matrix, row by row) is sent at column-major index
            for (int k = 0; k < 3; k++) {
                int i = 102 + rng() % 330;
                int j = (i % 18) * 24 + i / 18;
                s[j] = (soft_t)-s[j];
            }
            ok += decodeSpeech(s.data(), cell, dec) && memcmp(dec, codec, 274) == 0;
        }
        printf("      speech with 3 errors in the protected classes: %d/200 corrected\n", ok);
        CHECK(ok >= 180, "speech: 3 errors in the protected classes corrected (>= 90 %)");
    }

    printf("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
