// 4-level FSK (C4FM) modem for the digital-voice modes: DMR and YSF (both 4800 sym/s). The
// modulator is used by the tests and for signal generation; the demodulator recovers symbols
// from complex baseband (FM discriminator + root-raised-cosine matched filter + Gardner timing
// recovery + adaptive 4-level slicer). D-STAR is GMSK and handled separately.
#pragma once
#include "chanfilt.h"
#include <complex>
#include <cstdint>
#include <vector>

namespace dv {

    using cf = std::complex<float>;

    // Symbol levels, outer to inner. Dibit->symbol per ETSI TS 102 361-1 (DMR) / TIA-102 (C4FM):
    //   01 -> +3 (+1944 Hz), 00 -> +1 (+648), 10 -> -1 (-648), 11 -> -3 (-1944)
    static constexpr int FSK4_SYMS = 4;

    struct Fsk4Config {
        float sampleRate = 48000.0f;   // baseband sample rate fed to the modem
        float symbolRate = 4800.0f;    // DMR/YSF
        float devOuter = 1944.0f;      // Hz, symbol +-3
        float devInner = 648.0f;       // Hz, symbol +-1
        float rrcAlpha = 0.2f;         // root-raised-cosine roll-off
        int rrcSpan = 8;               // filter span in symbols
        float channelCutoff = 5000.0f; // Hz, complex low-pass ahead of the discriminator (0 = off)
    };

    // dibit (0..3, i.e. 01/00/10/11 as 0/1/2/3) -> signed level {+3,+1,-1,-3}
    inline int dibitToLevel(int d) { static const int L[4] = { +3, +1, -1, -3 }; return L[d & 3]; }
    inline int levelToDibit(int s) { return s > 2 ? 0 : s > 0 ? 1 : s > -2 ? 2 : 3; }

    class Fsk4Mod {
    public:
        explicit Fsk4Mod(const Fsk4Config& c = {});
        // Modulate dibits (0..3) to complex baseband. Appends to out.
        void modulate(const uint8_t* dibits, int n, std::vector<cf>& out);
        int sps() const { return sps_; }

    private:
        Fsk4Config cfg;
        int sps_;
        std::vector<float> rrc;
        float phase = 0.0f;
    };

    class Fsk4Demod {
    public:
        explicit Fsk4Demod(const Fsk4Config& c = {});
        // Feed baseband; append recovered dibits (0..3) to out. Carries timing/level state across calls.
        void process(const cf* x, int n, std::vector<uint8_t>& out);
        void reset();
        float offsetHz() const { return center; }   // carrier offset (discriminator mean), Hz
        std::vector<float> symVals;  // debug: centred symbol-centre values

    private:
        Fsk4Config cfg;
        int sps_;
        double spsf = 0;   // exact (fractional) samples per symbol, for timing recovery
        std::vector<float> rrc;
        cf prevIq{ 0, 0 };
        ChanFilter chan;
        // DC block for the discriminator (removes carrier frequency offset)
        float dcState = 0.0f;
        // matched-filter history
        std::vector<float> mfBuf;
        size_t mfPos = 0;
        // Gardner timing recovery
        double mu = 0.0;          // fractional sample position
        double tErr = 0.0;
        float prevSym = 0.0f, prevHalf = 0.0f;
        std::vector<float> interp; // recent filtered samples for interpolation
        // adaptive magnitude centroids for the inner (+-1) and outer (+-3) symbol levels, so the
        // slicer tracks the real deviation whatever its scale, plus the symbol-level DC (offset)
        float innerLvl = 0.0f;
        float outerLvl = 0.0f;
        float center = 0.0f;
        bool seeded = false;
    };

    // Correlate a dibit stream against a known sync pattern (dibits). Returns index of the best
    // match with <= maxErr dibit errors, or -1. Searches out[0..len).
    int findSync(const uint8_t* out, int len, const uint8_t* sync, int syncLen, int maxErr);

}
