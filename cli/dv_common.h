// Shared helpers for the digital-voice CLIs (dmr_decode, ysf_decode): IQ WAV in, 8 kHz PCM WAV out,
// plus carrier centring. The bit-placement tables live in core/dv_tables.h.
#pragma once
#include "../core/fsk4.h"
#include "../core/dv_tables.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using dv::cf;
using namespace dv;

static std::vector<cf> readIqWav(const char* path, int& rate) {
    std::vector<cf> out; FILE* f = fopen(path, "rb"); if (!f) { perror(path); return out; }
    uint8_t hdr[12]; if (fread(hdr, 1, 12, f) != 12) { fclose(f); return out; }
    int ch = 2, bits = 16; rate = 48000; long dataLen = 0;
    for (;;) { uint8_t ck[8]; if (fread(ck, 1, 8, f) != 8) break;
        uint32_t sz = ck[4] | ck[5] << 8 | ck[6] << 16 | (uint32_t)ck[7] << 24;
        if (!memcmp(ck, "fmt ", 4)) { uint8_t fm[16]; fread(fm, 1, sz < 16 ? sz : 16, f);
            ch = fm[2] | fm[3] << 8; rate = fm[4] | fm[5] << 8 | fm[6] << 16 | (uint32_t)fm[7] << 24; bits = fm[14] | fm[15] << 8;
            if (sz > 16) fseek(f, sz - 16, SEEK_CUR); }
        else if (!memcmp(ck, "data", 4)) { dataLen = sz; break; } else fseek(f, sz, SEEK_CUR); }
    (void)ch; (void)bits;
    long n = dataLen / 4; for (long i = 0; i < n; i++) { int16_t v[2]; if (fread(v, 2, 2, f) != 2) break; out.push_back(cf(v[0] / 32768.f, v[1] / 32768.f)); }
    fclose(f); return out;
}

static void writeWav(const char* path, const std::vector<short>& pcm) {
    FILE* f = fopen(path, "wb"); if (!f) { perror(path); return; }
    uint32_t n = (uint32_t)pcm.size(), rate = 8000, bytes = n * 2;
    auto w32 = [&](uint32_t v){ fwrite(&v, 4, 1, f); }; auto w16 = [&](uint16_t v){ fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); w32(36 + bytes); fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16); fwrite("data", 1, 4, f); w32(bytes);
    fwrite(pcm.data(), 2, n, f); fclose(f);
}

// Find the strongest ~10 kHz-wide signal in the capture (averaged Hann-windowed power spectrum,
// then the power centroid within +-6 kHz of the peak band) and mix it down to 0 Hz, so the demods'
// channel filters sit on the carrier even when the IQ was saved off-centre. Returns the offset.
static float centerCarrier(std::vector<cf>& x, float rate) {
    const int N = 4096;
    if ((int)x.size() < N) { return 0; }
    std::vector<double> P(N, 0.0);
    std::vector<cf> a(N);
    for (size_t off = 0; off + N <= x.size(); off += N) {
        for (int i = 0; i < N; i++) { a[i] = x[off + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / (N - 1))); }
        for (int i = 1, j = 0; i < N; i++) {            // iterative radix-2 FFT
            int bit = N >> 1; for (; j & bit; bit >>= 1) { j ^= bit; } j ^= bit;
            if (i < j) { std::swap(a[i], a[j]); }
        }
        for (int len = 2; len <= N; len <<= 1) {
            cf wl = std::polar(1.0f, (float)(-2 * M_PI / len));
            for (int i = 0; i < N; i += len) { cf w(1, 0);
                for (int k = 0; k < len / 2; k++) { cf u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
        }
        for (int i = 0; i < N; i++) { P[(i + N / 2) % N] += std::norm(a[i]); }   // fftshift
    }
    double bin = rate / N; int half = std::max(1, (int)(5000 / bin)), best = N / 2; double bestE = -1;
    for (int c = half; c < N - half; c++) { double e = 0; for (int k = -half; k <= half; k++) { e += P[c + k]; } if (e > bestE) { bestE = e; best = c; } }
    double num = 0, den = 0; int w6 = (int)(6000 / bin);
    for (int k = std::max(0, best - w6); k <= std::min(N - 1, best + w6); k++) { num += (k - N / 2) * bin * P[k]; den += P[k]; }
    float f0 = den > 0 ? (float)(num / den) : 0.0f;
    double ph = 0, dph = -2 * M_PI * f0 / rate;
    for (auto& s : x) { s *= cf((float)std::cos(ph), (float)std::sin(ph)); ph += dph; if (ph < -M_PI) { ph += 2 * M_PI; } }
    return f0;
}
