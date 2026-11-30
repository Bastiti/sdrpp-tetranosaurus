// TETRA ACELP speech decoder (ETSI EN 300 395-2), 4.567 kbit/s, 30 ms frames of 137 bits.
// Bit-exact with the standard's fixed-point arithmetic; the state is per instance.
#pragma once
#include <cstdint>

namespace tetra {

    class AcelpDecoder {
    public:
        static constexpr int FRAME_BITS = 137;
        static constexpr int FRAME_SAMPLES = 240; // 8 kHz

        AcelpDecoder() { reset(); }
        void reset();

        // bits: 137 values 0/1 in codec order. bad: bad frame indicator (the decoder conceals it).
        void decode(const uint8_t* bits, bool bad, int16_t* pcm240);

    private:
        static constexpr int P = 10;            // LPC order
        static constexpr int L_FRAME = 240;
        static constexpr int L_SUBFR = 60;
        static constexpr int PIT_MAX = 143;
        static constexpr int L_INTER = 15;
        static constexpr int N_PARM = 23;

        int16_t oldExc[L_FRAME + PIT_MAX + L_INTER];
        int16_t lspOld[P];
        int16_t lspNew[P];
        int16_t memSyn[P];
        int16_t oldParm[N_PARM];
        int16_t oldT0;
        int16_t lastEnerPit, lastEnerCod;
        int16_t fGamma3[P], fGamma4[P];

        void decodeLsp(const int16_t* idx);
        int16_t decodeGains(int16_t index, bool bfi, const int16_t* a, const int16_t* pitchExc, const int16_t* code,
                            int16_t& gainPit, int16_t& gainCode);
    };

}
