// pi/4-DQPSK receiver for the TETRA downlink: RRC matched filter, Gardner timing recovery,
// differential detection and a 4th-power frequency loop. Emits two soft bits per symbol.
#pragma once
#include "coding.h"
#include <atomic>
#include <complex>
#include <mutex>
#include <vector>

namespace tetra {

    using cf = std::complex<float>;

    class Demod {
    public:
        static constexpr float SYMBOL_RATE = 18000.0f;
        static constexpr int SPS = 4;
        static constexpr float SAMPLE_RATE = SYMBOL_RATE * SPS;
        static constexpr int SCOPE_LEN = 1024;

        Demod();
        void reset();
        void process(const cf* in, int n, std::vector<soft_t>& out);

        // Coarse AFC (lag-1 autocorrelation) pulls in large offsets while not locked.
        void setAcquire(bool on) { acquire = on; }
        void setInvert(bool on) { invert = on; }
        // Bursty input (DMO): fast-attack AGC, and loops frozen while no carrier is present.
        void setBursty(bool on) { bursty = on; }
        bool carrier() const { return active; }
        bool inverted() const { return invert; }

        float freqOffsetHz() const { return freqHz.load(); }
        float merDb() const;
        float levelDb() const { return level.load(); }
        // Recent symbols for display. Default: the pi/4-DQPSK constellation (8 points, carrier phase removed);
        // differential = y[k] * conj(y[k-1]) (4 points), which is what the bit decisions use.
        void copyScope(std::vector<cf>& dst, bool differential = false);

    private:
        float rrc[41];
        // Delay line as separate I and Q arrays, each written twice so the window is always contiguous
        float firI[82], firQ[82];
        int firPos = 0;

        cf hist[64];
        int64_t nSamples = 0;
        double tNext = 0;
        double integ = 0;
        cf prevSym = 1.0f;
        cf prevStrobe = 0.0f;

        double phase = 0, omega = 0;
        cf rot = 1.0f, rotStep = 1.0f; // oscillator e^{-j phase}, advanced by multiplication
        double rotOmega = 0;
        int rotCount = 0;
        float agcPow = 1.0f, inPow = 1e-6f;
        float dAvg = 1.0f, errAvg = 0.1f;
        cf acqAcc = 0.0f;
        cf lastIn = 0.0f;
        int acqCount = 0;
        bool acquire = true;
        bool invert = false;
        bool bursty = false;
        bool active = true;
        float fastPow = 0.0f, noiseFloor = 1e-6f;

        std::atomic<float> freqHz{ 0 }, merErr{ 1.0f }, level{ -100 };
        std::mutex scopeMtx;
        cf scope[SCOPE_LEN];
        cf scopeSym[SCOPE_LEN];
        cf carrier8 = 0.0f;
        float ampAvg = 1.0f;
        int scopePos = 0;

        cf interp(double t) const;
        void symbol(cf y, std::vector<soft_t>& out);
    };

}
