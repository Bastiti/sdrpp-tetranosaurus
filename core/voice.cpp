#include "voice.h"

namespace tetra {

    void Voice::decode(const uint8_t* codec274, bool bad, float* out480) {
        int16_t pcm[480];
        acelp.decode(codec274, bad, pcm);
        acelp.decode(codec274 + AcelpDecoder::FRAME_BITS, bad, pcm + AcelpDecoder::FRAME_SAMPLES);
        for (int i = 0; i < 480; i++) { out480[i] = pcm[i] / 32768.0f; }
    }

}
