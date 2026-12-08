#include "gmsk.h"
#include <algorithm>
#include <cmath>

namespace dv {

    GmskDemod::GmskDemod(const GmskConfig& c) : cfg(c) {
        sps_ = (int)std::lround(cfg.sampleRate / cfg.symbolRate);
        spsf = cfg.sampleRate / cfg.symbolRate;
        mfBuf.assign(sps_, 0.0f);
        reset();
    }

    void GmskDemod::reset() {
        prevIq = cf(0, 0);
        chan.init(cfg.sampleRate, cfg.channelCutoff, 4 * sps_ + 1);
        std::fill(mfBuf.begin(), mfBuf.end(), 0.0f);
        mfPos = 0;
        mfSum = 0;
        interp.clear();
        mu = sps_;
        prevSym = 0;
        center = 0;
        amp = 0;
    }

    static inline float lerp(const std::vector<float>& b, double pos) {
        int i = (int)pos;
        double f = pos - i;
        if (i + 1 >= (int)b.size()) { return b[i]; }
        return (float)(b[i] * (1 - f) + b[i + 1] * f);
    }

    void GmskDemod::process(const cf* x, int n, std::vector<uint8_t>& out) {
        for (int i = 0; i < n; i++) {
            // FM discriminator (Hz), then a running one-bit integrator as the matched filter
            cf xi = chan.push(x[i]);
            cf p = xi * std::conj(prevIq);
            prevIq = xi;
            float hz = std::atan2(p.imag(), p.real()) * cfg.sampleRate / (2.0f * (float)M_PI);
            mfSum += hz - mfBuf[mfPos];
            mfBuf[mfPos] = hz;
            mfPos = (mfPos + 1) % mfBuf.size();
            interp.push_back(mfSum / (float)sps_);
        }

        while (mu + 1 < interp.size()) {
            float raw = lerp(interp, mu);
            float cur = raw - center;
            float half = lerp(interp, mu - spsf / 2.0) - center;
            out.push_back(cur > 0 ? 1 : 0);
            symVals.push_back(cur);
            // slow trackers: carrier offset (bits are near-balanced) and bit amplitude
            center += 0.002f * (raw - center);
            amp += 0.01f * (std::fabs(cur) - amp);
            // Gardner timing error, normalised by the bit amplitude
            float e = half * (cur - prevSym) / (amp * amp + 1e-6f);
            prevSym = cur;
            float corr = 0.05f * e;
            if (corr > 0.3f) { corr = 0.3f; } else if (corr < -0.3f) { corr = -0.3f; }
            mu += spsf - corr;
            if (mu < 1) { mu = 1; }
        }

        int drop = (int)mu - sps_;
        if (drop > 0) {
            interp.erase(interp.begin(), interp.begin() + drop);
            mu -= drop;
        }
    }

}
