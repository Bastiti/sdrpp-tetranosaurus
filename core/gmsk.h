// Binary GMSK demodulator for D-STAR (4800 bit/s, BT 0.5, about +-1.2 kHz deviation). Same shape as
// the 4FSK modem: FM discriminator + one-bit integrate matched filter + Gardner timing recovery,
// then a sign slicer. Carrier frequency offset is tracked as the slow mean of the bit centres.
#pragma once
#include "chanfilt.h"
#include <complex>
#include <cstdint>
#include <vector>

namespace dv {

    using cf = std::complex<float>;

    struct GmskConfig {
        float sampleRate = 48000.0f;
        float symbolRate = 4800.0f;
        float channelCutoff = 5000.0f; // Hz, complex low-pass ahead of the discriminator (0 = off)
    };

    class GmskDemod {
    public:
        explicit GmskDemod(const GmskConfig& c = {});
        // Feed baseband; append recovered bits (1 = positive deviation) to out.
        void process(const cf* x, int n, std::vector<uint8_t>& out);
        void reset();
        float offsetHz() const { return center; }   // carrier offset, Hz
        float amplitude() const { return amp; }     // mean |bit centre|, Hz
        std::vector<float> symVals;  // debug: centred bit-centre values

    private:
        GmskConfig cfg;
        int sps_;
        double spsf = 0;
        cf prevIq{ 0, 0 };
        ChanFilter chan;
        std::vector<float> mfBuf;  // boxcar history (one bit long)
        size_t mfPos = 0;
        float mfSum = 0.0f;
        double mu = 0.0;
        float prevSym = 0.0f;
        float center = 0.0f;       // carrier offset, Hz
        float amp = 0.0f;          // mean |bit centre|, for the normalised timing error
        std::vector<float> interp;
    };

}
