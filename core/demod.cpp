#include "demod.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace tetra {

    static constexpr double PI = 3.14159265358979323846;

    // Timing loop (Gardner) and frequency loop gains. TED error is ~unit scale after AGC.
    static constexpr double TIMING_KP = 0.05;
    static constexpr double TIMING_KI = 0.0002;
    static constexpr double AFC_K = 0.004;
    static constexpr int ACQ_BLOCK = 3600; // 50 ms of samples per coarse estimate

    Demod::Demod() {
        // Root raised cosine, alpha 0.35, 4 samples per symbol, 10 symbol span
        const double a = 0.35;
        const int n = 41, mid = n / 2;
        double sum = 0;
        for (int i = 0; i < n; i++) {
            double t = (double)(i - mid) / SPS;
            double h;
            if (std::fabs(t) < 1e-9) {
                h = 1.0 - a + 4.0 * a / PI;
            }
            else if (std::fabs(std::fabs(4.0 * a * t) - 1.0) < 1e-9) {
                h = a / std::sqrt(2.0) * ((1 + 2 / PI) * std::sin(PI / (4 * a)) + (1 - 2 / PI) * std::cos(PI / (4 * a)));
            }
            else {
                h = (std::sin(PI * t * (1 - a)) + 4 * a * t * std::cos(PI * t * (1 + a))) / (PI * t * (1 - std::pow(4 * a * t, 2)));
            }
            rrc[i] = (float)h;
            sum += h;
        }
        for (auto& v : rrc) { v = (float)(v / sum); }
        reset();
    }

    void Demod::reset() {
        for (auto& v : firI) { v = 0.0f; }
        for (auto& v : firQ) { v = 0.0f; }
        for (auto& v : hist) { v = 0.0f; }
        firPos = 0;
        nSamples = 0;
        tNext = 3;
        integ = 0;
        prevSym = 1.0f;
        prevStrobe = 0.0f;
        phase = omega = 0;
        agcPow = 1.0f;
        dAvg = 1.0f;
        errAvg = 0.5f;
        acqAcc = 0.0f;
        acqCount = 0;
        rot = rotStep = 1.0f;
        rotOmega = 0;
        rotCount = 0;
        fastPow = 0.0f;
        noiseFloor = 1e-6f;
        freqHz = 0;
        merErr = 1.0f;
    }

    cf Demod::interp(double t) const {
        int64_t i = (int64_t)std::floor(t);
        float mu = (float)(t - (double)i);
        cf c0 = hist[(i - 1) & 63], c1 = hist[i & 63], c2 = hist[(i + 1) & 63], c3 = hist[(i + 2) & 63];
        // Catmull-Rom cubic
        cf a0 = c1;
        cf a1 = 0.5f * (c2 - c0);
        cf a2 = c0 - 2.5f * c1 + 2.0f * c2 - 0.5f * c3;
        cf a3 = 1.5f * (c1 - c2) + 0.5f * (c3 - c0);
        return a0 + mu * (a1 + mu * (a2 + mu * a3));
    }

    void Demod::process(const cf* in, int n, std::vector<soft_t>& out) {
        for (int k = 0; k < n; k++) {
            float pin = std::norm(in[k]);
            inPow += 0.0002f * (pin - inPow);
            if (bursty) {
                // Carrier detect: fast power estimate against a slowly rising minimum (noise floor)
                fastPow += 0.02f * (pin - fastPow);
                if (fastPow < noiseFloor) { noiseFloor = fastPow; }
                else { noiseFloor *= 1.00002f; }
                active = fastPow > noiseFloor * 6.0f;
            }
            else {
                active = true;
            }

            // Oscillator: one complex multiply per sample; the step is recomputed when the frequency loop moves,
            // and the phasor is renormalised now and then so rounding can't change its amplitude
            if (omega != rotOmega) {
                rotStep = cf((float)std::cos(omega), (float)-std::sin(omega));
                rotOmega = omega;
            }
            cf x = in[k] * rot;
            rot *= rotStep;
            if (++rotCount == 1024) {
                rot /= std::abs(rot);
                rotCount = 0;
            }

            if (acquire && active) {
                acqAcc += x * std::conj(lastIn);
                if (++acqCount == ACQ_BLOCK) {
                    omega += 0.5 * std::arg(acqAcc);
                    acqAcc = 0.0f;
                    acqCount = 0;
                }
            }
            lastIn = x;

            firPos = (firPos + 1) % 41;
            firI[firPos] = firI[firPos + 41] = x.real();
            firQ[firPos] = firQ[firPos + 41] = x.imag();
            // Real, symmetric taps: fold the two halves, filter I and Q separately (vectorisable)
            const float* wi = &firI[firPos + 1];
            const float* wq = &firQ[firPos + 1];
            float yi = rrc[20] * wi[20], yq = rrc[20] * wq[20];
            for (int j = 0; j < 20; j++) {
                yi += rrc[j] * (wi[j] + wi[40 - j]);
                yq += rrc[j] * (wq[j] + wq[40 - j]);
            }
            cf y(yi, yq);

            float py = std::norm(y);
            agcPow += ((bursty && py > agcPow) ? 0.02f : 0.0005f) * (py - agcPow);
            y *= 1.0f / std::sqrt(agcPow + 1e-20f);
            hist[nSamples & 63] = y;
            nSamples++;

            while (std::floor(tNext) <= (double)(nSamples - 3)) {
                cf yk = interp(tNext);
                cf ym = interp(tNext - SPS / 2.0);
                double e = std::real(std::conj(ym) * (prevStrobe - yk));
                e = active ? std::clamp(e, -1.0, 1.0) : 0.0;
                integ = std::clamp(integ + TIMING_KI * e, -0.5, 0.5);
                tNext += SPS + std::clamp(TIMING_KP * e + integ, -1.0, 1.0);
                prevStrobe = yk;
                symbol(yk, out);
            }

            // Keep the absolute sample counter from growing without bound
            if (nSamples > (int64_t)1 << 40) {
                int64_t shift = nSamples - 64;
                nSamples -= shift;
                tNext -= (double)shift;
            }
        }
        freqHz = (float)(omega * SAMPLE_RATE / (2 * PI));
        level = 10.0f * std::log10(inPow + 1e-12f);
    }

    void Demod::symbol(cf y, std::vector<soft_t>& out) {
        cf d = y * std::conj(prevSym);
        prevSym = y;
        if (active) { dAvg += (bursty ? 0.05f : 0.01f) * (std::abs(d) - dAvg); }
        cf dn = d / std::max(dAvg, 1e-6f);

        // 4th power removes the modulation: arg(-dn^4)/4 is the residual phase step per symbol
        cf q = dn * dn;
        q = q * q;
        double ef = std::arg(-q) / 4.0;
        if (active) { omega += AFC_K * ef / SPS; }

        cf ideal((dn.real() >= 0 ? 1.0f : -1.0f) * 0.70710678f, (dn.imag() >= 0 ? 1.0f : -1.0f) * 0.70710678f);
        if (active) { errAvg += 0.003f * (std::norm(dn - ideal) - errAvg); }
        merErr = errAvg;

        float s1 = -dn.imag() * 90.0f;
        float s2 = -dn.real() * 90.0f;
        if (invert) { s1 = -s1; }
        out.push_back((soft_t)std::clamp(s1, -127.0f, 127.0f));
        out.push_back((soft_t)std::clamp(s2, -127.0f, 127.0f));

        // Carrier phase for display: the 8th power strips the pi/4-DQPSK modulation (phases are multiples of pi/4)
        float a = std::abs(y);
        if (active) { ampAvg += 0.02f * (a - ampAvg); }
        cf u = a > 1e-9f ? y / a : cf(1.0f);
        cf u2 = u * u, u4 = u2 * u2;
        if (active) { carrier8 += 0.02f * (u4 * u4 - carrier8); }
        cf rot = std::polar(1.0f, -std::arg(carrier8) / 8.0f);

        std::lock_guard<std::mutex> lck(scopeMtx);
        scope[scopePos] = dn;
        scopeSym[scopePos] = y * rot / std::max(ampAvg, 1e-6f);
        scopePos = (scopePos + 1) % SCOPE_LEN;
    }

    float Demod::merDb() const { return -10.0f * std::log10(merErr.load() + 1e-6f); }

    void Demod::copyScope(std::vector<cf>& dst, bool differential) {
        std::lock_guard<std::mutex> lck(scopeMtx);
        const cf* src = differential ? scope : scopeSym;
        dst.assign(src, src + SCOPE_LEN);
    }

}
