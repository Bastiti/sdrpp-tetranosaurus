#pragma once
#include "../core/decoder.h"
#include <imgui.h>
#include <string>

class TetraUi {
public:
    TetraUi(const std::string& name, tetra::Model& model, tetra::Decoder& decoder);

    // Both return true when a persisted setting changed. The menu starts with the TMO/DMO choice; the
    // system selector (TETRA/DMR/YSF/D-STAR) and the monitor window toggle are drawn by the module.
    bool drawMenu();
    bool drawWindow();
    // True when mouse or keyboard input belongs to the monitor window, so the waterfall behind it must ignore it
    bool wantsInput();

    bool dmo = false;
    int audioMode = 0;
    bool showWindow = true;
    bool diffScope = false;
    int ksg = 0;              // 0 off, 1 TEA1, 2 TEA3
    char sckHex[48] = "";     // 80-bit static cipher key as hex

    // Push the current KSG + key into the decoder; returns false if the key is malformed
    bool applyCipher();

private:
    std::string name;
    tetra::Model& m;
    tetra::Decoder& dec;

    std::vector<tetra::cf> scope;
    float merHist[240] = { 0 };
    int merPos = 0;
    double lastMerSample = 0;

    bool layerOn[8] = { true, true, true, true, true, true, true, true };
    char filter[64] = "";
    bool follow = true;
    uint64_t seenSerial = 0;

    ImVec2 winMin{ 0, 0 }, winMax{ 0, 0 };
    bool winVisible = false;
    bool captured = false; // a click or drag started inside the window and is still held
    bool typing = false;

    void constellation(float size);
    void ribbon(float width);
    void header();
    void tabCell();
    void tabCalls();
    void tabSds();
    void tabLog();
    void tabSignal();
    void tabDmo();
};
