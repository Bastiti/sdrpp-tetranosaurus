// Placeholder until the in-house ACELP decoder lands: outputs silence.
#include "voice.h"
#include <cstring>

namespace tetra {

    Voice::Voice() {}

    void Voice::decode(const uint8_t* codec274, bool bad, float* out480) {
        (void)codec274;
        (void)bad;
        memset(out480, 0, 480 * sizeof(float));
    }

}
