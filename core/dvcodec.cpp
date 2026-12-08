#include "dvcodec.h"
#include <cstring>

#ifdef DV_AMBE
extern "C" {
#include "mbelib.h"
}
#endif

namespace dv {

#ifdef DV_AMBE
    struct MbeState { mbe_parms cur, prev, prevEnh; };

    static void toFloat(const short* s, float* out) { for (int i = 0; i < 160; i++) { out[i] = s[i] / 32768.0f; } }

    Vocoder::Vocoder() : st(new MbeState) { reset(); }
    Vocoder::~Vocoder() { delete (MbeState*)st; }
    bool Vocoder::available() { return true; }
    void Vocoder::reset() { auto* m = (MbeState*)st; mbe_initMbeParms(&m->cur, &m->prev, &m->prevEnh); }

    void Vocoder::ambe72(char fr[4][24], float* out, int& e0, int& e1, char* params) {
        auto* m = (MbeState*)st; short s[160]; char es[64], d[49];
        mbe_processAmbe3600x2450Frame(s, &e0, &e1, es, fr, d, &m->cur, &m->prev, &m->prevEnh, 3);
        toFloat(s, out);
        if (params) { memcpy(params, d, 49); }
    }

    void Vocoder::ambe49(char d[49], float* out, int& e0, int& e1) {
        auto* m = (MbeState*)st; short s[160]; char es[64];
        mbe_processAmbe2450Data(s, &e0, &e1, es, d, &m->cur, &m->prev, &m->prevEnh, 3);
        toFloat(s, out);
    }

    void Vocoder::dstar(char fr[4][24], float* out, int& e0, int& e1, char* params) {
        auto* m = (MbeState*)st; short s[160]; char es[64], d[49];
        mbe_processAmbe3600x2400Frame(s, &e0, &e1, es, fr, d, &m->cur, &m->prev, &m->prevEnh, 3);
        toFloat(s, out);
        if (params) { memcpy(params, d, 49); }
    }

    void Vocoder::imbe(char fr[8][23], float* out, int& e0, int& e1, char* params) {
        auto* m = (MbeState*)st; short s[160]; char es[64], d[88];
        mbe_processImbe7200x4400Frame(s, &e0, &e1, es, fr, d, &m->cur, &m->prev, &m->prevEnh, 3);
        toFloat(s, out);
        if (params) { memcpy(params, d, 88); }
    }
#else
    Vocoder::Vocoder() {}
    Vocoder::~Vocoder() {}
    bool Vocoder::available() { return false; }
    void Vocoder::reset() {}
    void Vocoder::ambe72(char[4][24], float* out, int& e0, int& e1, char*) { memset(out, 0, 160 * sizeof(float)); e0 = e1 = 0; }
    void Vocoder::ambe49(char[49], float* out, int& e0, int& e1) { memset(out, 0, 160 * sizeof(float)); e0 = e1 = 0; }
    void Vocoder::dstar(char[4][24], float* out, int& e0, int& e1, char*) { memset(out, 0, 160 * sizeof(float)); e0 = e1 = 0; }
    void Vocoder::imbe(char[8][23], float* out, int& e0, int& e1, char*) { memset(out, 0, 160 * sizeof(float)); e0 = e1 = 0; }
#endif

}
