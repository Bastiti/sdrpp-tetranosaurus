// Complex channel low-pass applied ahead of an FM discriminator (windowed sinc, real taps on I and
// Q). Band-limiting to the channel before discriminating keeps out-of-channel noise from turning
// into FM clicks, so a weak signal decodes the same whatever bandwidth the IQ was captured at.
#pragma once
#include <cmath>
#include <complex>
#include <vector>

namespace dv {

    class ChanFilter {
    public:
        // cutoffHz <= 0 disables the filter (push() returns its input)
        void init(float sampleRate, float cutoffHz, int taps) {
            h.clear(); buf.clear(); pos = 0;
            if (cutoffHz <= 0) { return; }
            if (taps % 2 == 0) { taps++; }
            h.resize(taps);
            double fc = cutoffHz / sampleRate, sum = 0;
            int mid = taps / 2;
            for (int i = 0; i < taps; i++) {
                double n = i - mid;
                double s = n == 0 ? 2 * fc : std::sin(2 * M_PI * fc * n) / (M_PI * n);
                double w = 0.54 - 0.46 * std::cos(2 * M_PI * i / (taps - 1));
                h[i] = (float)(s * w);
                sum += h[i];
            }
            for (auto& v : h) { v = (float)(v / sum); }
            buf.assign(taps, std::complex<float>(0, 0));
        }
        std::complex<float> push(std::complex<float> x) {
            if (h.empty()) { return x; }
            buf[pos] = x;
            std::complex<float> acc(0, 0);
            int idx = (int)pos, n = (int)h.size();
            for (int j = 0; j < n; j++) {
                acc += h[j] * buf[idx];
                if (--idx < 0) { idx = n - 1; }
            }
            pos = (pos + 1) % n;
            return acc;
        }
    private:
        std::vector<float> h;
        std::vector<std::complex<float>> buf;
        size_t pos = 0;
    };

}
