#include "fsk4.h"
#include <algorithm>
#include <cstdio>
#include <cmath>

namespace dv {

    static std::vector<float> makeRrc(float alpha, int span, int sps) {
        int n = span * sps;
        if (n % 2 == 0) { n++; }            // odd length, symmetric
        std::vector<float> h(n);
        int mid = n / 2;
        double sum = 0;
        for (int i = 0; i < n; i++) {
            double t = (double)(i - mid) / sps;   // in symbols
            double v;
            if (std::fabs(t) < 1e-8) {
                v = 1.0 - alpha + 4.0 * alpha / M_PI;
            } else if (std::fabs(std::fabs(4.0 * alpha * t) - 1.0) < 1e-6) {
                double a = alpha;
                v = a / std::sqrt(2.0) * ((1 + 2 / M_PI) * std::sin(M_PI / (4 * a)) +
                                          (1 - 2 / M_PI) * std::cos(M_PI / (4 * a)));
            } else {
                double num = std::sin(M_PI * t * (1 - alpha)) +
                             4 * alpha * t * std::cos(M_PI * t * (1 + alpha));
                double den = M_PI * t * (1 - (4 * alpha * t) * (4 * alpha * t));
                v = num / den;
            }
            h[i] = (float)v;
            sum += v;
        }
        for (auto& x : h) { x = (float)(x / sum); }   // unit DC gain
        return h;
    }

    // ---- Modulator ----
    Fsk4Mod::Fsk4Mod(const Fsk4Config& c) : cfg(c) {
        sps_ = (int)std::lround(cfg.sampleRate / cfg.symbolRate);
        rrc = makeRrc(cfg.rrcAlpha, cfg.rrcSpan, sps_);
    }

    void Fsk4Mod::modulate(const uint8_t* dibits, int n, std::vector<cf>& out) {
        int L = n * sps_;
        std::vector<float> up(L + rrc.size(), 0.0f);
        for (int k = 0; k < n; k++) { up[k * sps_] = (float)dibitToLevel(dibits[k]); }
        // shaped baseband (in level units), then FM-integrate
        int taps = (int)rrc.size();
        for (int i = 0; i < (int)up.size(); i++) {
            float b = 0;
            int jmax = i < taps ? i : taps - 1;
            for (int j = 0; j <= jmax; j++) { b += up[i - j] * rrc[j]; }
            float freqHz = b * cfg.devInner;        // level 3 -> devOuter, level 1 -> devInner
            phase += 2.0f * (float)M_PI * freqHz / cfg.sampleRate;
            if (phase > (float)M_PI) { phase -= 2 * (float)M_PI; }
            else if (phase < -(float)M_PI) { phase += 2 * (float)M_PI; }
            out.push_back(cf(std::cos(phase), std::sin(phase)));
        }
    }

    // ---- Demodulator ----
    Fsk4Demod::Fsk4Demod(const Fsk4Config& c) : cfg(c) {
        sps_ = (int)std::lround(cfg.sampleRate / cfg.symbolRate);
        spsf = cfg.sampleRate / cfg.symbolRate;
        rrc = makeRrc(cfg.rrcAlpha, cfg.rrcSpan, sps_);
        mfBuf.assign(rrc.size(), 0.0f);
        reset();
    }

    void Fsk4Demod::reset() {
        prevIq = cf(0, 0);
        chan.init(cfg.sampleRate, cfg.channelCutoff, 4 * sps_ + 1);
        dcState = 0;
        std::fill(mfBuf.begin(), mfBuf.end(), 0.0f);
        mfPos = 0;
        interp.clear();
        mu = (double)rrc.size() - 1.0;  // mod+matched-filter group delay, so symbol 0 aligns
        prevSym = prevHalf = 0;
        innerLvl = outerLvl = 0;
        center = 0;
        seeded = false;
    }

    static inline float lerp(const std::vector<float>& b, double pos) {
        int i = (int)pos;
        double f = pos - i;
        if (i + 1 >= (int)b.size()) { return b[i]; }
        return (float)(b[i] * (1 - f) + b[i + 1] * f);
    }

    void Fsk4Demod::process(const cf* x, int n, std::vector<uint8_t>& out) {
        int taps = (int)rrc.size();
        for (int i = 0; i < n; i++) {
            // FM discriminator: instantaneous frequency in Hz
            cf xi = chan.push(x[i]);
            cf p = xi * std::conj(prevIq);
            prevIq = xi;
            float hp = std::atan2(p.imag(), p.real()) * cfg.sampleRate / (2.0f * (float)M_PI);
            // (carrier frequency offset is removed at symbol level via `center`, below)
            // RRC matched filter (streaming FIR)
            mfBuf[mfPos] = hp;
            float acc = 0;
            int idx = (int)mfPos;
            for (int j = 0; j < taps; j++) {
                acc += rrc[j] * mfBuf[idx];
                if (--idx < 0) { idx = taps - 1; }
            }
            mfPos = (mfPos + 1) % taps;
            interp.push_back(acc);
        }

        // Seed DC and the two level centroids from the first ~300 symbol-centre samples (at the
        // filter group delay). 2-means over the magnitudes (top 5% trimmed to reject FM clicks)
        // finds the inner (+-1) and outer (+-3) levels regardless of their relative frequency.
        const int NS = 2000;
        if (!seeded && interp.size() > (size_t)(mu + NS * spsf)) {
            float sum = 0;
            std::vector<float> mags;
            for (int k = 0; k < NS; k++) { sum += lerp(interp, mu + k * spsf); }
            center = sum / NS;
            for (int k = 0; k < NS; k++) { mags.push_back(std::fabs(lerp(interp, mu + k * spsf) - center)); }
            std::sort(mags.begin(), mags.end());
            // Estimate the outer (+-3) level as the 90th percentile of |cur|: above the inner
            // cluster AND any near-zero gap/idle population (bursty signals), below the click tail.
            // The inner (+-1) level is exactly outer/3 in C4FM/DMR.
            outerLvl = mags[NS * 90 / 100];
            if (outerLvl < 1e-6f) { outerLvl = 1.0f; }
            innerLvl = outerLvl / 3.0f;
            seeded = true;
        }

        // Gardner timing recovery + 4-level slicing over the filtered stream
        while (seeded && mu + 1 < interp.size()) {
            float cur = lerp(interp, mu) - center;
            float half = lerp(interp, mu - spsf / 2.0) - center;
            float mag = std::fabs(cur);
            // slice against the midpoint of the inner/outer centroids (handles any deviation scale)
            float thr = 0.5f * (innerLvl + outerLvl);
            int dibit = cur >= 0 ? (mag > thr ? 0 : 1) : (mag > thr ? 3 : 2);
            out.push_back((uint8_t)dibit);
            symVals.push_back(cur);
            // Gardner timing error (normalised, decision-free)
            float e = half * (cur - prevSym) / (outerLvl * outerLvl + 1e-6f);
            // track the carrier-offset DC and whichever level centroid this symbol is nearest
            center += 0.002f * (lerp(interp, mu) - center);
            // levels are frozen after the robust p90 seed: adapting them here caused a positive-
            // feedback runaway into the FM-click tail. The SDR front-end is AGC'd, so a fixed scale
            // over the capture is fine; (void) keeps the slicer threshold constant.
            (void)mag;
            prevSym = cur;
            float corr = 0.05f * e;
            if (corr > 0.3f) { corr = 0.3f; } else if (corr < -0.3f) { corr = -0.3f; }
            mu += spsf - corr;        // advance one symbol (fractional), corrected by timing error
            if (mu < 1) { mu = 1; }
        }

        // drop consumed samples, keep a guard window for the next lookbehind
        int drop = (int)mu - sps_;
        if (drop > 0) {
            interp.erase(interp.begin(), interp.begin() + drop);
            mu -= drop;
        }
    }

    int findSync(const uint8_t* out, int len, const uint8_t* sync, int syncLen, int maxErr) {
        for (int i = 0; i + syncLen <= len; i++) {
            int err = 0;
            for (int k = 0; k < syncLen && err <= maxErr; k++) {
                if (out[i + k] != sync[k]) { err++; }
            }
            if (err <= maxErr) { return i; }
        }
        return -1;
    }

}
