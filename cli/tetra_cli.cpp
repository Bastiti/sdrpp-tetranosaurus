// Offline driver for the Tetranosaurus core: decodes an IQ recording and prints the event log.
// usage: tetra_cli [--dmo] [--audio N] [--speech-out f.ser] [--traffic-out f.txt] [--quiet] <file> <cu8|cs16|cf32> <sample_rate> <offset_hz> [out.wav]
//   --traffic-out writes each traffic slot as 'tn fn <432 descrambled type-4 bits>' per line
//   --speech-out writes every decoded TCH/S frame in ETSI serial format (BFI + 137 bits as int16, per 30 ms frame)
#include "../core/decoder.h"
#include "iqsource.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <ctime>

using namespace tetra;

static void writeWav(const char* path, const std::vector<float>& pcm) {
    FILE* f = fopen(path, "wb");
    if (!f) { return; }
    uint32_t n = (uint32_t)pcm.size(), rate = 8000, bytes = n * 2;
    auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); w32(36 + bytes); fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    fwrite("data", 1, 4, f); w32(bytes);
    for (float s : pcm) { w16((uint16_t)(int16_t)std::lround(std::max(-32768.0f, std::min(32767.0f, s * 32768.0f)))); }
    fclose(f);
}

int main(int argc, char** argv) {
    bool dmo = false, quiet = false;
    int audioMode = 0;
    const char* speechOut = nullptr;
    const char* trafficOut = nullptr;
    Ksg ksg = Ksg::Off;
    const char* keyHex = nullptr;
    bool forceCrypt = false;
    std::vector<const char*> pos;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--dmo") { dmo = true; }
        else if (a == "--quiet") { quiet = true; }
        else if (a == "--audio" && i + 1 < argc) { audioMode = atoi(argv[++i]); }
        else if (a == "--speech-out" && i + 1 < argc) { speechOut = argv[++i]; }
        else if (a == "--traffic-out" && i + 1 < argc) { trafficOut = argv[++i]; }
        else if (a == "--tea1" && i + 1 < argc) { ksg = Ksg::TEA1; keyHex = argv[++i]; }
        else if (a == "--tea3" && i + 1 < argc) { ksg = Ksg::TEA3; keyHex = argv[++i]; }
        else if (a == "--force-crypt") { forceCrypt = true; }
        else { pos.push_back(argv[i]); }
    }
    if (pos.size() < 4) {
        fprintf(stderr, "usage: %s [--dmo] [--audio N] [--speech-out f.ser] [--tea1|--tea3 <sck_hex>] [--force-crypt] [--quiet] <file> <cu8|cs16|cf32> <sample_rate> <offset_hz> [out.wav]\n", argv[0]);
        return 2;
    }
    IqSource src;
    if (!src.open(pos[0], pos[1], atof(pos[2]), atof(pos[3]), Demod::SAMPLE_RATE)) {
        fprintf(stderr, "cannot open %s\n", pos[0]);
        return 1;
    }
    Model model;
    model.onLog = [quiet](const LogLine& l) {
        if (!quiet) { printf("%s %-5s %s\n", l.t.str().c_str(), layerName(l.layer), l.text.c_str()); }
    };
    Decoder dec(model);
    dec.setDmo(dmo);
    dec.setAudioMode(audioMode);
    if (ksg != Ksg::Off) {
        if (!dec.setCipher(ksg, keyHex)) {
            fprintf(stderr, "bad %s key: %s (expected 20 hex digits for an 80-bit SCK)\n", ksgName(ksg), keyHex);
            return 2;
        }
        fprintf(stderr, "decrypting with %s, SCK %s%s\n", ksgName(ksg), keyHex, forceCrypt ? " (forced on all traffic)" : "");
    }
    dec.setForceCrypt(forceCrypt);
    FILE* ser = speechOut ? fopen(speechOut, "wb") : nullptr;
    int speechTs[5] = { 0 };
    FILE* traf = trafficOut ? fopen(trafficOut, "w") : nullptr;
    if (traf) {
        dec.onTraffic = [&](const TdmaTime& t, const uint8_t* b) {
            fprintf(traf, "%d %d ", t.tn, t.fn);
            for (int i = 0; i < 432; i++) { fputc('0' + b[i], traf); }
            fputc('\n', traf);
        };
    }
    dec.onSpeech = [&](int tn, const uint8_t* codec, bool ok) {
        speechTs[tn]++;
        if (!ser) { return; }
        for (int fr = 0; fr < 2; fr++) {
            int16_t w[138];
            w[0] = ok ? 0 : 1;
            for (int i = 0; i < 137; i++) { w[1 + i] = codec[fr * 137 + i]; }
            fwrite(w, 2, 138, ser);
        }
    };
    std::vector<cf> iq;
    std::vector<float> audio, allAudio;
    double secs = 0;
    while (src.read(iq, 7200) > 0) {
        audio.clear();
        dec.process(iq.data(), (int)iq.size(), audio);
        allAudio.insert(allAudio.end(), audio.begin(), audio.end());
        secs += iq.size() / Demod::SAMPLE_RATE;
    }

    std::lock_guard<std::mutex> lck(model.mtx);
    auto& s = model.stats;
    printf("\n--- %.1f s, locked=%d, freq offset %.0f Hz, MER %.1f dB\n", secs, model.locked, dec.demod.freqOffsetHz(), dec.demod.merDb());
    printf("slots %llu, lost %llu\n", (unsigned long long)s.slots, (unsigned long long)s.lost);
    const char* names[] = { "BSCH", "SCH/HD", "SCH/F", "TCH/S" };
    for (int i = 0; i < 4; i++) {
        printf("%-7s ok %llu fail %llu\n", names[i], (unsigned long long)s.crcOk[i], (unsigned long long)s.crcFail[i]);
    }
    printf("AACH %llu, mean corrected bits %.2f\n", (unsigned long long)s.aach, s.aach ? (double)s.aachErrBits / s.aach : 0.0);
    auto& c = model.cell;
    printf("cell: MCC %u MNC %u CC %u LA %u carrier %u DL %.4f MHz UL %s services 0x%03X\n", c.mcc, c.mnc, c.colourCode, c.la, c.mainCarrier,
        c.dlHz / 1e6, c.duplexKnown ? std::to_string(c.ulHz / 1e6).c_str() : "unknown", c.bsServices);
    printf("calls %zu, sds %zu, audio %.1f s\n", model.calls.size(), model.sds.size(), allAudio.size() / 8000.0);
    for (auto& x : model.sds) { printf("  SDS %s %u -> %u: %s\n", x.kind.c_str(), x.from, x.to, x.text.c_str()); }
    printf("ribbon (last 18 frames, TS1..4):\n");
    const char* glyph = " xSCTsEU!";
    for (int t = 0; t < 4; t++) {
        printf("  TS%d ", t + 1);
        for (int k = 17; k >= 0; k--) {
            int idx = (model.ribbonHead - k + Model::RIBBON_FRAMES) % Model::RIBBON_FRAMES;
            putchar(glyph[(int)model.ribbon[t][idx]]);
        }
        putchar('\n');
    }
    printf("speech slots per TS: %d %d %d %d, audio from TS%d\n", speechTs[1], speechTs[2], speechTs[3], speechTs[4], model.audioTs);
    if (ser) { fclose(ser); }
    if (traf) { fclose(traf); }
    if (pos.size() > 4 && !allAudio.empty()) { writeWav(pos[4], allAudio); }
    return 0;
}
