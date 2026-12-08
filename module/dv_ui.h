#pragma once
#include "../core/dv.h"
#include <imgui.h>
#include <string>

// Menu panel and monitor window for the digital-voice modes (DMR, YSF, D-STAR)
class DvUi {
public:
    DvUi(const std::string& name, dv::DvModel& model, dv::DvDecoder& decoder, bool& showWindow);

    // Both return true when a persisted setting changed
    bool drawMenu();
    bool drawWindow();
    // True when mouse or keyboard input belongs to the monitor window
    bool wantsInput();

    int dmrAudio = 0;     // 0 automatic, 1/2 that slot, -1 off
    int dvAudio = 0;      // YSF and D-STAR: 0 on, -1 off
    bool refLines = true; // ideal levels and decision thresholds on the symbol scope

    // Push the audio selection for the current mode into the decoder
    void applyAudio();

private:
    std::string name;
    dv::DvModel& m;
    dv::DvDecoder& dec;
    bool& showWindow;

    char filter[64] = "";
    bool follow = true;
    uint64_t seenSerial = 0;

    ImVec2 winMin{ 0, 0 }, winMax{ 0, 0 };
    bool winVisible = false;
    bool captured = false;
    bool typing = false;

    void status();
    bool audioSelector(bool compact);
    void scope(float width, float height);
    void ribbon(float width);
    void header();
    void tabHeard();
    void tabLog();
    void tabSignal();
};
