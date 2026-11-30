// IQ file reader + frequency shift + decimation to the demodulator rate (test tooling).
#pragma once
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

class IqSource {
public:
    // format: "cu8", "cs16" or "cf32"
    bool open(const std::string& path, const std::string& format, double rate, double offsetHz, double outRate) {
        f = fopen(path.c_str(), "rb");
        if (!f) { return false; }
        cu8 = (format == "cu8");
        cs16 = (format == "cs16");
        decim = (int)std::lround(rate / outRate);
        if (std::fabs(rate / decim - outRate) > 1) { fprintf(stderr, "input rate must be an integer multiple of %.0f\n", outRate); return false; }
        step = -2.0 * M_PI * offsetHz / rate;
        // Channel filter: windowed sinc, flat to +-12.5 kHz. Skipped when no decimation is needed
        // (the demodulator's RRC filter does the rest).
        if (decim == 1) {
            taps.assign(1, 1.0f);
            buf.assign(1, 0.0f);
            return true;
        }
        int n = decim * 64 + 1;
        taps.resize(n);
        double fc = 16500.0 / rate, sum = 0;
        for (int i = 0; i < n; i++) {
            double m = i - (n - 1) / 2.0;
            double s = m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m);
            double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (n - 1)) + 0.08 * std::cos(4 * M_PI * i / (n - 1));
            taps[i] = (float)(s * w);
            sum += taps[i];
        }
        for (auto& t : taps) { t = (float)(t / sum); }
        buf.assign(n, 0.0f);
        return true;
    }
    // Returns number of output samples (0 at EOF)
    int read(std::vector<std::complex<float>>& out, int maxOut) {
        out.clear();
        std::vector<uint8_t> raw8(decim * 2);
        std::vector<float> rawf(decim * 2);
        while ((int)out.size() < maxOut) {
            for (int k = 0; k < decim; k++) {
                std::complex<float> x;
                if (cs16) {
                    int16_t v[2];
                    if (fread(v, 2, 2, f) != 2) { return (int)out.size(); }
                    x = { v[0] / 32768.0f, v[1] / 32768.0f };
                }
                else if (cu8) {
                    if (fread(raw8.data(), 1, 2, f) != 2) { return (int)out.size(); }
                    x = { (raw8[0] - 127.5f) / 128.0f, (raw8[1] - 127.5f) / 128.0f };
                }
                else {
                    if (fread(rawf.data(), 4, 2, f) != 2) { return (int)out.size(); }
                    x = { rawf[0], rawf[1] };
                }
                x *= std::complex<float>((float)std::cos(ph), (float)std::sin(ph));
                ph += step;
                if (ph > M_PI) { ph -= 2 * M_PI; } else if (ph < -M_PI) { ph += 2 * M_PI; }
                buf[pos] = x;
                pos = (pos + 1) % buf.size();
            }
            std::complex<float> acc = 0;
            size_t n = taps.size();
            for (size_t i = 0; i < n; i++) { acc += taps[i] * buf[(pos + i) % n]; }
            out.push_back(acc);
        }
        return (int)out.size();
    }
private:
    FILE* f = nullptr;
    bool cu8 = true;
    bool cs16 = false;
    int decim = 1;
    double step = 0, ph = 0;
    std::vector<float> taps;
    std::vector<std::complex<float>> buf;
    size_t pos = 0;
};
