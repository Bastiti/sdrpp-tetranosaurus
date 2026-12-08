// Drives core/dv (the plugin's streaming DMR / YSF / D-STAR decoder) from a 48 kHz IQ WAV, in
// 50 ms chunks as SDR++ would, and prints what it heard. DV_PARAMS=<file> dumps each voice frame's
// parameter bits in the same format as dmr_decode / ysf_decode / dstar_decode, so the live
// decoder can be diffed against those (validated) batch decoders.
#include "dv_common.h"
#include "../core/dv.h"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <dmr|ysf|dstar> <iq_48k.wav> <out.wav> [--centre]\n", argv[0]);
        return 2;
    }
    std::string mode = argv[1];
    dv::Mode md = mode == "dmr" ? dv::Mode::DMR : mode == "ysf" ? dv::Mode::YSF : mode == "dstar" ? dv::Mode::DSTAR : (dv::Mode)-1;
    if ((int)md < 0) { fprintf(stderr, "unknown mode %s\n", argv[1]); return 2; }
    int rate = 0;
    std::vector<cf> iq = readIqWav(argv[2], rate);
    if (iq.empty()) { fprintf(stderr, "no samples\n"); return 1; }
    if (rate != dv::DvDecoder::SAMPLE_RATE) { fprintf(stderr, "need %d Hz IQ, got %d\n", dv::DvDecoder::SAMPLE_RATE, rate); return 1; }
    if (argc > 4 && !strcmp(argv[4], "--centre")) { fprintf(stderr, "carrier offset %+.0f Hz, centred\n", centerCarrier(iq, (float)rate)); }

    dv::DvModel model;
    dv::DvDecoder dec(model);
    dec.setMode(md);
    FILE* params = getenv("DV_PARAMS") ? fopen(getenv("DV_PARAMS"), "w") : nullptr;
    if (params) {
        dec.onVoiceFrame = [&](const char* bits, int n, int e0, int e1) {
            for (int i = 0; i < n; i++) { fputc('0' + bits[i], params); }
            fprintf(params, " %d %d\n", e0, e1);
        };
    }
    std::vector<float> audio;
    const int CHUNK = rate / 20;
    for (size_t i = 0; i < iq.size(); i += CHUNK) {
        dec.process(iq.data() + i, (int)std::min<size_t>(CHUNK, iq.size() - i), audio);
    }
    if (params) { fclose(params); }

    std::vector<short> pcm(audio.size());
    for (size_t i = 0; i < audio.size(); i++) { pcm[i] = (short)std::max(-32768.f, std::min(32767.f, audio[i] * 32768.f)); }
    writeWav(argv[3], pcm);

    std::lock_guard<std::mutex> lck(model.mtx);
    for (auto& l : model.log) { printf("  %s\n", l.text.c_str()); }
    printf("%s: %llu syncs, %llu voice frames (%llu with FEC corrections), headers %llu ok / %llu bad, %.1f s audio%s\n",
        dv::modeName(md), (unsigned long long)model.syncs, (unsigned long long)model.frames, (unsigned long long)model.fecFrames,
        (unsigned long long)model.headerOk, (unsigned long long)model.headerBad, pcm.size() / 8000.0, model.codec ? "" : " (no codec: silence)");
    if (md == dv::Mode::DMR) { printf("colour code %d\n", model.colourCode); }
    for (auto& h : model.heard) {
        printf("heard: %s%s%s -> %s  %s%s%s  %d frames (%d corrected)%s\n", h.slot ? ("slot " + std::to_string(h.slot) + "  ").c_str() : "",
            h.from.empty() ? "?" : h.from.c_str(), "", h.to.empty() ? "?" : h.to.c_str(), h.kind.c_str(),
            h.via.empty() ? "" : ((md == dv::Mode::YSF ? "  ID " : "  via ") + h.via).c_str(), h.text.empty() ? "" : ("  \"" + h.text + "\"").c_str(),
            h.frames, h.fecFrames, h.encrypted ? "  encrypted" : "");
    }
    return 0;
}
