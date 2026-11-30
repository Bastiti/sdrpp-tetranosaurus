#pragma once
#include "../core/decoder.h"
#include <imgui.h>
#include <string>

class TetraUi {
public:
    TetraUi(const std::string& name, tetra::Model& model, tetra::Decoder& decoder);

    // Both return true when a persisted setting changed
    bool drawMenu();
    bool drawWindow();

    bool dmo = false;
    int audioMode = 0;
    bool showWindow = true;
    bool diffScope = false;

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
