// Probe a real C4FM/4FSK capture (DMR or YSF): demodulate with core/fsk4 and search the recovered
// symbol stream for the standards' frame-sync patterns. Finding syncs at the right spacing is the
// on-air validation of the demodulator. Input: 48 kHz, 16-bit, 2-channel (I/Q) WAV.
#include "../core/fsk4.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace dv;

static std::vector<cf> readIqWav(const char* path, int& rate) {
    std::vector<cf> out;
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return out; }
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) { fclose(f); return out; }
    int ch = 2, bits = 16; rate = 48000;
    long dataLen = 0;
    for (;;) {
        uint8_t ck[8];
        if (fread(ck, 1, 8, f) != 8) break;
        uint32_t sz = ck[4] | ck[5] << 8 | ck[6] << 16 | (uint32_t)ck[7] << 24;
        if (!memcmp(ck, "fmt ", 4)) {
            uint8_t fmt[16]; fread(fmt, 1, sz < 16 ? sz : 16, f);
            ch = fmt[2] | fmt[3] << 8;
            rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16 | (uint32_t)fmt[7] << 24;
            bits = fmt[14] | fmt[15] << 8;
            if (sz > 16) fseek(f, sz - 16, SEEK_CUR);
        } else if (!memcmp(ck, "data", 4)) {
            dataLen = sz; break;
        } else { fseek(f, sz, SEEK_CUR); }
    }
    if (ch != 2 || bits != 16) { fprintf(stderr, "need 16-bit stereo IQ (got ch=%d bits=%d)\n", ch, bits); fclose(f); return out; }
    long nframes = dataLen / 4;
    for (long i = 0; i < nframes; i++) {
        int16_t v[2];
        if (fread(v, 2, 2, f) != 2) break;
        out.push_back(cf(v[0] / 32768.0f, v[1] / 32768.0f));
    }
    fclose(f);
    return out;
}

static void invert(std::vector<uint8_t>& p) { for (auto& x : p) x = 3 - x; }
static std::vector<uint8_t> rev(std::vector<uint8_t> p) { std::vector<uint8_t> r(p.rbegin(), p.rend()); return r; }

struct Hit { int count; int medianSpacing; const char* variant; };

static Hit scan(const std::vector<uint8_t>& sym, std::vector<uint8_t> pat, int maxErr) {
    const char* names[4] = { "as-is", "inverted", "reversed", "rev+inv" };
    std::vector<uint8_t> variants[4] = { pat, pat, rev(pat), rev(pat) };
    invert(variants[1]); invert(variants[3]);
    Hit best{ 0, 0, "" };
    for (int vi = 0; vi < 4; vi++) {
        auto& v = variants[vi];
        std::vector<int> pos;
        for (int i = 0; i + (int)v.size() <= (int)sym.size(); i++) {
            int e = 0;
            for (int k = 0; k < (int)v.size() && e <= maxErr; k++) if (sym[i + k] != v[k]) e++;
            if (e <= maxErr) pos.push_back(i);
        }
        if ((int)pos.size() > best.count) {
            std::vector<int> d;
            for (size_t k = 1; k < pos.size(); k++) d.push_back(pos[k] - pos[k - 1]);
            int med = 0;
            if (!d.empty()) { std::sort(d.begin(), d.end()); med = d[d.size() / 2]; }
            best = { (int)pos.size(), med, names[vi] };
        }
    }
    return best;
}

// Expand a hex sync word to C4FM symbol indices (MSB-first bit pairs; info-bit->symbol per the
// TIA C4FM map, the same convention that matches YSF: 01->+3=0, 00->+1=1, 10->-1=2, 11->-3=3).
static std::vector<uint8_t> hexToSyms(const char* hex) {
    static const int map[4] = { 1, 0, 2, 3 };   // index = map[2*b1 + b0]
    std::vector<int> bits;
    for (const char* p = hex; *p; p++) {
        int v = (*p >= '0' && *p <= '9') ? *p - '0' : (*p | 32) - 'a' + 10;
        for (int b = 3; b >= 0; b--) bits.push_back((v >> b) & 1);
    }
    std::vector<uint8_t> s;
    for (size_t i = 0; i + 1 < bits.size(); i += 2) s.push_back((uint8_t)map[bits[i] * 2 + bits[i + 1]]);
    return s;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <iq_48k.wav>\n", argv[0]); return 2; }
    int rate = 0;
    std::vector<cf> iq = readIqWav(argv[1], rate);
    if (iq.empty()) { fprintf(stderr, "no samples\n"); return 1; }

    Fsk4Config cfg; cfg.sampleRate = (float)rate;
    Fsk4Demod dem(cfg);
    std::vector<uint8_t> rawsym;
    dem.process(iq.data(), (int)iq.size(), rawsym);
    // Re-slice from the Gardner-locked symbol-centre values using a GLOBAL robust level: outer =
    // p90 of |cur| (above the inner cluster and any gap/idle population, below the FM-click tail),
    // inner = outer/3 (C4FM/DMR physics), threshold = 2*inner. Avoids the pre-lock seed problem.
    std::vector<uint8_t> sym;
    {
        std::vector<float> am;
        for (float v : dem.symVals) am.push_back(std::fabs(v));
        std::sort(am.begin(), am.end());
        float outer = am.empty() ? 1.0f : am[(size_t)(am.size() * 0.90)];
        float thr = 2.0f * outer / 3.0f;
        for (float v : dem.symVals) {
            float m = std::fabs(v);
            sym.push_back(v >= 0 ? (m > thr ? 0 : 1) : (m > thr ? 3 : 2));
        }
    }

    int hist[4] = { 0, 0, 0, 0 };
    for (uint8_t s : sym) hist[s]++;
    printf("%s: %zu IQ @ %d Hz -> %zu symbols\n", argv[1], iq.size(), rate, sym.size());
    printf("  symbol histogram 0/1/2/3 = %d %d %d %d\n", hist[0], hist[1], hist[2], hist[3]);

    struct S { const char* name; const char* hex; };
    S syncs[] = {
        { "DMR BS voice",    "755FD7DF75F7" },
        { "DMR BS data",     "DFF57D75DF5D" },
        { "DMR MS voice",    "7F7D5DD57DFD" },
        { "DMR MS data",     "D5D7F77FD757" },
        { "DMR MS RC",       "77D55F7DFD77" },
        { "DMR dir1 voice",  "5D577F7757FF" },
        { "DMR dir1 data",   "F7FDD5DDFD55" },
        { "DMR dir2 voice",  "7DFFD5F55D5F" },
        { "DMR dir2 data",   "D7557F5FF7F5" },
        { "YSF",             "D471C9634D"   },
    };
    printf("  sync search (maxErr=2):\n");
    for (auto& s : syncs) {
        std::vector<uint8_t> p = hexToSyms(s.hex);
        Hit h = scan(sym, p, 2);
        if (h.count > 0)
            printf("    %-16s %3d hits  variant=%-8s spacing~%d\n", s.name, h.count, h.variant, h.medianSpacing);
    }

    // Symbol-stream autocorrelation: a real 4FSK signal is periodic (sync/burst cadence); random
    // symbols sit at 0.25. Peaks reveal the frame period independent of the sync constants.
    int N = (int)sym.size();
    printf("  symbol autocorrelation peaks (match fraction, >0.25 = structure):\n");
    std::vector<std::pair<float,int>> ac;
    for (int lag = 24; lag <= 600; lag++) {
        long m = 0; for (int i = 0; i + lag < N; i++) if (sym[i] == sym[i + lag]) m++;
        ac.push_back({ (float)m / (N - lag), lag });
    }
    std::sort(ac.begin(), ac.end(), [](auto& a, auto& b){ return a.first > b.first; });
    for (int i = 0; i < 6; i++) printf("    lag=%3d frac=%.3f\n", ac[i].second, ac[i].first);
    return 0;
}
