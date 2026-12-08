// Loopback test for the 4FSK (C4FM) modem used by DMR/YSF: modulate a dibit stream (carrying the
// real DMR BS-voice SYNC as an anchor), pass it through AWGN + a fractional timing phase + a
// carrier frequency offset, demodulate, and check the symbols come back bit-exact and the sync is
// found. This proves the demod DSP (discriminator, matched filter, Gardner timing, slicer, sync
// search); validation against an off-air capture is a separate step.
#include "../core/fsk4.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace dv;

// DMR BS-sourced voice sync 0x755FD7DF75F7 as symbol indices (info-bit pair -> index:
// 01->0(+3), 00->1(+1), 10->2(-1), 11->3(-3)); DMR sync uses only the outer +-3 symbols.
static const uint8_t DMR_BS_VOICE_SYNC[24] = {
    0, 3, 0, 0, 0, 0, 3, 3, 3, 0, 0, 3, 3, 0, 3, 3, 0, 3, 0, 0, 3, 3, 0, 3
};

static int g_fail = 0;
static void check(bool ok, const char* msg) {
    printf("  %-4s %s\n", ok ? "ok" : "FAIL", msg);
    if (!ok) { g_fail++; }
}

int main() {
    Fsk4Config cfg;  // 48 kHz, 4800 sym/s
    std::mt19937 rng(12345);

    // dibit stream: preamble + sync + random payload
    std::vector<uint8_t> tx;
    for (int i = 0; i < 24; i++) { tx.push_back(i & 1 ? 0 : 3); }   // alternating outer preamble
    for (int i = 0; i < 24; i++) { tx.push_back(DMR_BS_VOICE_SYNC[i]); }
    std::uniform_int_distribution<int> d4(0, 3);
    int payloadStart = (int)tx.size();
    // long enough for the demod to seed its slicer levels (it waits for 2000 locked symbols)
    for (int i = 0; i < 2400; i++) { tx.push_back((uint8_t)d4(rng)); }

    struct Scenario { const char* name; double snrDb; double freqHz; double tau; };
    Scenario scen[] = {
        { "clean",                  200,   0.0, 0.00 },
        { "frac timing 0.37 sym",   200,   0.0, 0.37 },
        { "freq offset +350 Hz",    200, 350.0, 0.37 },
        { "AWGN 20 dB",              20, 350.0, 0.37 },
        { "AWGN 12 dB",              12, 200.0, 0.60 },
    };

    for (auto& s : scen) {
        Fsk4Mod mod(cfg);
        std::vector<cf> iq;
        mod.modulate(tx.data(), (int)tx.size(), iq);

        // fractional timing phase: resample at (i + tau)
        std::vector<cf> rs;
        for (size_t i = 0; i + 1 < iq.size(); i++) {
            double pos = i + s.tau;
            int k = (int)pos; double f = pos - k;
            if (k + 1 >= (int)iq.size()) break;
            rs.push_back(iq[k] * (float)(1 - f) + iq[k + 1] * (float)f);
        }
        // carrier frequency offset + AWGN
        double sig = 0; for (auto& c : rs) { sig += std::norm(c); } sig /= rs.size();
        double npow = sig / std::pow(10.0, s.snrDb / 10.0);
        std::normal_distribution<float> gn(0.0f, (float)std::sqrt(npow / 2));
        double ph = 0, dph = 2 * M_PI * s.freqHz / cfg.sampleRate;
        for (auto& c : rs) {
            c *= cf((float)std::cos(ph), (float)std::sin(ph)); ph += dph;
            c += cf(gn(rng), gn(rng));
        }

        Fsk4Demod dem(cfg);
        std::vector<uint8_t> rx;
        dem.process(rs.data(), (int)rs.size(), rx);

        int at = findSync(rx.data(), (int)rx.size(), DMR_BS_VOICE_SYNC, 24, s.snrDb < 15 ? 2 : 0);
        printf("[%s] tx=%zu rx=%zu sync@%d\n", s.name, tx.size(), rx.size(), at);
        if (at < 0) { check(false, "sync found"); continue; }

        // compare payload dibits after the sync
        int syncInTx = 24;  // sync starts after the 24-dibit preamble
        int errs = 0, cmp = 0;
        for (int k = 0; k < 380; k++) {
            int ti = syncInTx + 24 + k, ri = at + 24 + k;
            if (ri >= (int)rx.size()) break;
            cmp++; if (tx[ti] != rx[ri]) errs++;
        }
        double ber = cmp ? (double)errs / cmp : 1.0;
        printf("        payload dibits compared=%d errors=%d (%.3f%%)\n", cmp, errs, 100 * ber);
        check(s.snrDb >= 15 ? errs == 0 : ber < 0.02, "payload recovered");
    }

    printf("%s\n", g_fail ? "FSK4 FAIL" : "FSK4 ok");
    return g_fail ? 1 : 0;
}
