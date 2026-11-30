// ACELP speech decoding through the ETSI EN 300 395-2 reference source decoder.
// The reference code keeps global state, so only one Voice instance should decode at a time.
#pragma once
#include <cstdint>

namespace tetra {

    class Voice {
    public:
        Voice();
        // 274 codec-order bits (two 137-bit frames) to 480 samples at 8 kHz
        void decode(const uint8_t* codec274, bool bad, float* out480);
    };

}
