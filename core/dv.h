// Streaming digital-voice decoder for DMR, YSF (System Fusion) and D-STAR: 48 kHz complex baseband
// in, 8 kHz speech out, plus a model of what is on the channel for the UI. It is the live
// counterpart of cli/dmr_decode, cli/ysf_decode and cli/dstar_decode (which work on whole files)
// and uses the same demods (core/fsk4, core/gmsk), layouts and tables.
#pragma once
#include "dvcodec.h"
#include "fsk4.h"
#include "gmsk.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace dv {

    enum class Mode { DMR, YSF, DSTAR };
    const char* modeName(Mode m);

    // What one burst (DMR) or frame (YSF, D-STAR) carried, for the activity ribbon
    enum class Act : uint8_t { None, Voice, Data, Idle, Header, Error };

    // One transmission heard on the channel
    struct Heard {
        std::chrono::system_clock::time_point start, last;
        int slot = 0;          // DMR timeslot 1/2, 0 for the single-channel modes
        std::string from, to;  // DMR: radio IDs / talkgroup; YSF, D-STAR: callsigns
        std::string via;       // D-STAR: RPT1 -> RPT2; YSF: source radio ID (radio ID mode)
        std::string kind;      // "group", "private", "V/D mode 2", ...
        std::string text;      // D-STAR 20-character message
        bool active = true;
        bool encrypted = false;
        int frames = 0;        // voice frames
        int fecFrames = 0;     // voice frames that needed error correction
    };

    struct DvLogLine {
        std::chrono::system_clock::time_point wall;
        std::string text;
    };

    // Shared with the UI thread: lock mtx while reading or writing
    struct DvModel {
        std::mutex mtx;
        Mode mode = Mode::DMR;
        bool locked = false;            // sync seen in the last second
        bool codec = false;             // speech decoding compiled in

        int colourCode = -1;            // DMR, from the slot type of data bursts
        std::string ysfMode;            // YSF: data type of the last voice frame
        int audioSlot = 0;              // DMR slot being played, 0 = none

        static constexpr int RIBBON = 120;
        Act ribbon[2][RIBBON] = {};     // newest at ribbonHead[row]; DMR uses both rows (slots)
        int ribbonHead[2] = { 0, 0 };

        static constexpr int EYE = 960;
        float eye[EYE] = {};            // recent symbol values, scaled so the ideal levels are +-1/+-3 (4FSK) or +-1 (GMSK)
        int eyePos = 0;
        float offsetHz = 0;             // carrier offset seen by the demod

        uint64_t syncs = 0, frames = 0, fecFrames = 0, headerOk = 0, headerBad = 0;

        std::vector<Heard> heard;       // oldest first, capped
        std::deque<DvLogLine> log;
        uint64_t logSerial = 0;

        void clear();
        void addLog(const std::string& s);
        void push(int row, Act a);
    };

    class DvDecoder {
    public:
        static constexpr int SAMPLE_RATE = 48000;

        explicit DvDecoder(DvModel& m);
        ~DvDecoder();

        void setMode(Mode m);           // resets the demod, framing and model
        Mode mode() const { return mode_; }
        // DMR: 0 = automatic, 1/2 = that slot, -1 = off. YSF, D-STAR: 0 = on, -1 = off.
        void setAudio(int sel) { audioSel = sel; }

        // Feed 48 kHz baseband; appends any decoded speech (8 kHz) to audio
        void process(const cf* x, int n, std::vector<float>& audio);

        // Validation hook: every voice frame's decoded parameter bits (49, or 88 for IMBE) and FEC counts
        std::function<void(const char* bits, int n, int e0, int e1)> onVoiceFrame;

    private:
        struct Impl;
        DvModel& m;
        Mode mode_ = Mode::DMR;
        std::atomic<int> audioSel{ 0 };   // set from the UI thread, read while decoding
        Impl* p;
    };

}
