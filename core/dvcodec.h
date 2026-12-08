// Voice codec front for the digital-voice modes. The DVSI vocoders (AMBE, AMBE+2, IMBE) have no
// open specification, so speech needs mbelib, a reverse-engineered third-party library. It is only
// compiled in when the build defines DV_AMBE (CMake -DENABLE_AMBE=ON, build.sh ENABLE_AMBE=ON);
// otherwise every call returns silence and available() is false, and the modes still decode
// everything except speech.
#pragma once

namespace dv {

    class Vocoder {
    public:
        Vocoder();
        ~Vocoder();
        Vocoder(const Vocoder&) = delete;
        Vocoder& operator=(const Vocoder&) = delete;

        static bool available();
        void reset();   // start of a new transmission

        // Each call writes 160 samples at 8 kHz to out (-1..1), the corrected FEC error counts of
        // the two protected vectors to e0/e1, and the decoded parameter bits to params (49 bits,
        // 88 for IMBE) when params is not null.
        void ambe72(char fr[4][24], float* out, int& e0, int& e1, char* params);   // AMBE+2 3600x2450 (DMR, YSF V/D1)
        void ambe49(char d[49], float* out, int& e0, int& e1);                     // AMBE+2 2450 data (YSF V/D2)
        void dstar(char fr[4][24], float* out, int& e0, int& e1, char* params);    // AMBE 3600x2400 (D-STAR)
        void imbe(char fr[8][23], float* out, int& e0, int& e1, char* params);     // IMBE 7200x4400 (YSF VW)

    private:
        void* st = nullptr;
    };

}
