// Speech output for one traffic channel: two ACELP frames per TCH/S slot.
#pragma once
#include "acelp.h"
#include <cstdint>

namespace tetra {

    class Voice {
    public:
        // 274 codec-order bits (two 137-bit frames) to 480 samples at 8 kHz, range -1..1
        void decode(const uint8_t* codec274, bool bad, float* out480);
        void reset() { acelp.reset(); }

    private:
        AcelpDecoder acelp;
    };

}
