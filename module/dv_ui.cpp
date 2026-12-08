#include "dv_ui.h"
#include <gui/style.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>

using namespace dv;

namespace {

    // Same palette as the TETRA ribbon: one muted hue per meaning
    ImU32 actColor(Act a) {
        switch (a) {
        case Act::None: return IM_COL32(38, 40, 44, 255);
        case Act::Voice: return IM_COL32(226, 168, 56, 255);
        case Act::Data: return IM_COL32(62, 140, 128, 255);
        case Act::Idle: return IM_COL32(70, 74, 80, 255);
        case Act::Header: return IM_COL32(84, 104, 150, 255);
        case Act::Error: return IM_COL32(196, 60, 60, 255);
        }
        return 0;
    }

    const char* actName(Act a) {
        switch (a) {
        case Act::None: return "nothing decoded";
        case Act::Voice: return "voice";
        case Act::Data: return "data";
        case Act::Idle: return "idle";
        case Act::Header: return "header / sync";
        case Act::Error: return "FEC or CRC error";
        }
        return "";
    }

    const ImVec4 AMBER(0.89f, 0.66f, 0.22f, 1.0f);
    const ImVec4 DIM(0.55f, 0.57f, 0.60f, 1.0f);
    const ImVec4 GOOD(0.40f, 0.78f, 0.55f, 1.0f);

    std::string clock(std::chrono::system_clock::time_point t) {
        time_t tt = std::chrono::system_clock::to_time_t(t);
        struct tm lt;
#ifdef _WIN32
        localtime_s(&lt, &tt);
#else
        localtime_r(&tt, &lt);
#endif
        char b[16];
        strftime(b, sizeof(b), "%H:%M:%S", &lt);
        return b;
    }

    std::string duration(std::chrono::system_clock::duration d) {
        long long s = (long long)std::chrono::duration_cast<std::chrono::seconds>(d).count();
        char b[16];
        snprintf(b, sizeof(b), "%lld:%02lld", s / 60, s % 60);
        return b;
    }

    void dashed(ImDrawList* dl, float x0, float x1, float y, ImU32 col) {
        for (float x = x0; x < x1; x += 8) { dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 4, x1), y), col); }
    }

    const Heard* current(const DvModel& m) {
        for (auto it = m.heard.rbegin(); it != m.heard.rend(); ++it) {
            if (it->active) { return &*it; }
        }
        return nullptr;
    }

    std::string who(const Heard& h) {
        std::string s = (h.from.empty() ? "?" : h.from) + " -> " + (h.to.empty() ? "?" : h.to);
        if (h.slot) { s = "slot " + std::to_string(h.slot) + "  " + s; }
        return s;
    }

}

DvUi::DvUi(const std::string& n, DvModel& model, DvDecoder& decoder, bool& show) : name(n), m(model), dec(decoder), showWindow(show) {}

void DvUi::applyAudio() { dec.setAudio(dec.mode() == Mode::DMR ? dmrAudio : dvAudio); }

void DvUi::status() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (!m.locked) {
        ImGui::TextColored(DIM, "Searching for a %s signal", modeName(m.mode));
        return;
    }
    ImGui::TextColored(GOOD, "Locked");
    ImGui::SameLine();
    if (m.mode == Mode::DMR && m.colourCode >= 0) { ImGui::Text("colour code %d", m.colourCode); }
    else if (m.mode == Mode::YSF && !m.ysfMode.empty()) { ImGui::TextUnformatted(m.ysfMode.c_str()); }
    else { ImGui::TextUnformatted(modeName(m.mode)); }
    if (const Heard* h = current(m)) { ImGui::TextColored(AMBER, "%s", who(*h).c_str()); }
}

bool DvUi::audioSelector(bool compact) {
    bool changed = false;
    bool dmr = dec.mode() == Mode::DMR;
    if (compact) {
        ImGui::LeftLabel("Audio");
        ImGui::FillWidth();
        if (dmr) {
            int idx = dmrAudio < 0 ? 3 : dmrAudio;
            if (ImGui::Combo(("##dvaudio_dmr_" + name).c_str(), &idx, "Auto\0Slot 1\0Slot 2\0Off\0")) {
                dmrAudio = idx == 3 ? -1 : idx;
                changed = true;
            }
        }
        else {
            int idx = dvAudio < 0 ? 1 : 0;
            if (ImGui::Combo(("##dvaudio_" + name).c_str(), &idx, "On\0Off\0")) {
                dvAudio = idx ? -1 : 0;
                changed = true;
            }
        }
    }
    else {
        ImGui::TextColored(DIM, "Audio");
        ImGui::SameLine();
        if (dmr) {
            static const char* l[] = { "Auto", "Slot 1", "Slot 2", "Off" };
            int idx = dmrAudio < 0 ? 3 : dmrAudio;
            for (int i = 0; i < 4; i++) {
                if (ImGui::RadioButton((std::string(l[i]) + "##dvaud_" + name).c_str(), idx == i)) {
                    dmrAudio = i == 3 ? -1 : i;
                    changed = true;
                }
                ImGui::SameLine();
            }
        }
        else {
            if (ImGui::RadioButton(("On##dvaud_" + name).c_str(), dvAudio >= 0)) { dvAudio = 0; changed = true; }
            ImGui::SameLine();
            if (ImGui::RadioButton(("Off##dvaud_" + name).c_str(), dvAudio < 0)) { dvAudio = -1; changed = true; }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    if (changed) { applyAudio(); }

    std::lock_guard<std::mutex> lck(m.mtx);
    if (!m.codec) {
        ImGui::TextColored(AMBER, "No speech: built without the voice codec");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("DMR, YSF and D-STAR speech needs mbelib (third-party).\nConfigure the plugin with -DENABLE_AMBE=ON to include it.");
        }
    }
    else if (dmr && dmrAudio >= 0) {
        int playing = dmrAudio > 0 ? dmrAudio : m.audioSlot;
        bool active = false;
        for (auto& h : m.heard) { if (h.active && h.slot == playing) { active = true; } }
        if (playing && active) { ImGui::TextColored(AMBER, "Playing slot %d", playing); }
        else { ImGui::TextColored(DIM, "No voice on %s", dmrAudio > 0 ? (dmrAudio == 1 ? "slot 1" : "slot 2") : "either slot"); }
    }
    return changed;
}

// Recent symbol values over time; ideal levels solid, decision thresholds dashed
void DvUi::scope(float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(22, 23, 26, 255), 3.0f);
    std::lock_guard<std::mutex> lck(m.mtx);
    bool gmsk = m.mode == Mode::DSTAR;
    float range = gmsk ? 2.2f : 4.5f;
    auto Y = [&](float v) { return p.y + h / 2 - std::clamp(v, -range, range) / range * (h / 2 - 3); };
    if (refLines) {
        ImU32 lvl = IM_COL32(110, 112, 120, 170), thr = IM_COL32(150, 110, 60, 170);
        if (gmsk) {
            for (float l : { -1.0f, 1.0f }) { dl->AddLine(ImVec2(p.x, Y(l)), ImVec2(p.x + w, Y(l)), lvl); }
            dashed(dl, p.x, p.x + w, Y(0), thr);
        }
        else {
            for (float l : { -3.0f, -1.0f, 1.0f, 3.0f }) { dl->AddLine(ImVec2(p.x, Y(l)), ImVec2(p.x + w, Y(l)), lvl); }
            for (float t : { -2.0f, 0.0f, 2.0f }) { dashed(dl, p.x, p.x + w, Y(t), thr); }
        }
    }
    const int N = DvModel::EYE;
    for (int i = 0; i < N; i++) {
        float v = m.eye[(m.eyePos + i) % N];
        if (v == 0.0f) { continue; }
        float x = p.x + 2 + (w - 4) * i / (float)N, y = Y(v);
        dl->AddRectFilled(ImVec2(x - 1, y - 1), ImVec2(x + 1, y + 1), IM_COL32(120, 190, 230, 150));
    }
    ImGui::Dummy(ImVec2(w, h));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(gmsk ? "Bit values over time (GMSK).\nSolid: ideal +-1. Dashed: decision threshold."
                               : "Symbol values over time (4FSK).\nSolid: ideal +-1, +-3. Dashed: decision thresholds.");
    }
}

bool DvUi::drawMenu() {
    bool changed = false;
    float w = ImGui::GetContentRegionAvail().x;
    status();
    scope(w, w * 0.5f);
    {
        std::lock_guard<std::mutex> lck(m.mtx);
        if (std::fabs(m.offsetHz) > 1500) { ImGui::TextColored(AMBER, "offset %+.0f Hz: retune closer", m.offsetHz); }
        else { ImGui::Text("offset %+5.0f Hz", m.offsetHz); }
    }
    if (ImGui::Checkbox(("Reference lines##dv_" + name).c_str(), &refLines)) { changed = true; }
    changed |= audioSelector(true);
    return changed;
}

void DvUi::header() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (!m.locked) {
        ImGui::TextColored(DIM, "%s - no signal", modeName(m.mode));
        return;
    }
    if (m.mode == Mode::DMR) { ImGui::Text("DMR   colour code %d", m.colourCode); }
    else if (m.mode == Mode::YSF) { ImGui::Text("System Fusion   %s", m.ysfMode.empty() ? "" : m.ysfMode.c_str()); }
    else { ImGui::TextUnformatted("D-STAR   GMSK 4800 bit/s"); }
    if (const Heard* h = current(m)) {
        ImGui::SameLine(0, 24);
        ImGui::TextColored(AMBER, "%s", who(*h).c_str());
        if (!h->via.empty()) {
            ImGui::SameLine();
            ImGui::TextColored(DIM, m.mode == Mode::YSF ? "ID %s" : "via %s", h->via.c_str());
        }
        if (h->encrypted) {
            ImGui::SameLine();
            ImGui::TextColored(AMBER, "encrypted");
        }
    }
}

void DvUi::ribbon(float avail) {
    std::lock_guard<std::mutex> lck(m.mtx);
    const int N = DvModel::RIBBON;
    int rows = m.mode == Mode::DMR ? 2 : 1;
    float labelW = ImGui::CalcTextSize("Slot 2 ").x;
    float cell = std::max(3.0f, std::floor((avail - labelW) / N));
    float h = 18.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int hoverRow = -1, hoverIdx = -1;
    for (int r = 0; r < rows; r++) {
        float y = o.y + r * (h + 3);
        const char* lbl = rows == 2 ? (r ? "Slot 2" : "Slot 1") : "Frames";
        bool playing = rows == 2 && m.audioSlot == r + 1;
        dl->AddText(ImVec2(o.x, y + 2), playing ? ImGui::GetColorU32(AMBER) : ImGui::GetColorU32(DIM), lbl);
        for (int k = 0; k < N; k++) {
            int idx = (m.ribbonHead[r] - (N - 1 - k) + N) % N;
            float x = o.x + labelW + k * cell;
            ImVec2 a(x, y), b(x + cell - 1, y + h);
            dl->AddRectFilled(a, b, actColor(m.ribbon[r][idx]));
            if (mouse.x >= a.x && mouse.x < b.x + 1 && mouse.y >= a.y && mouse.y < b.y) { hoverRow = r; hoverIdx = idx; }
        }
    }
    float total = rows * (h + 3);
    float xn = o.x + labelW + (N - 1) * cell;
    dl->AddRect(ImVec2(xn - 1, o.y - 1), ImVec2(xn + cell, o.y + total - 2), IM_COL32(230, 230, 235, 120));
    ImGui::Dummy(ImVec2(avail, total));
    if (hoverRow >= 0) { ImGui::SetTooltip("%s", actName(m.ribbon[hoverRow][hoverIdx])); }

    const Act kinds[] = { Act::Voice, Act::Header, Act::Data, Act::Idle, Act::Error };
    const char* names[] = { "voice", "header / sync", "data", "idle", "error" };
    for (int i = 0; i < 5; i++) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(ImVec2(p.x, p.y + 4), ImVec2(p.x + 9, p.y + 13), actColor(kinds[i]));
        ImGui::Dummy(ImVec2(12, 16));
        ImGui::SameLine();
        ImGui::TextColored(DIM, "%s", names[i]);
        if (i < 4) { ImGui::SameLine(0, 14); }
    }
}

void DvUi::tabHeard() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (m.heard.empty()) {
        ImGui::TextColored(DIM, "Nothing heard yet.");
        return;
    }
    auto now = std::chrono::system_clock::now();
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    bool dmr = m.mode == Mode::DMR, ysf = m.mode == Mode::YSF;
    if (ImGui::BeginTable("##heard", 8, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Start");
        if (dmr) { ImGui::TableSetupColumn("Slot"); }
        ImGui::TableSetupColumn("From");
        ImGui::TableSetupColumn("To");
        if (ysf) { ImGui::TableSetupColumn("Radio ID"); }
        if (!dmr && !ysf) { ImGui::TableSetupColumn("Via"); }
        ImGui::TableSetupColumn("Type");
        ImGui::TableSetupColumn("Length");
        ImGui::TableSetupColumn("Frames");
        if (dmr || ysf) { ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch); }
        else { ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch); }
        ImGui::TableHeadersRow();
        for (auto it = m.heard.rbegin(); it != m.heard.rend(); ++it) {
            auto& h = *it;
            int c = 0;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(c++); ImGui::TextUnformatted(clock(h.start).c_str());
            if (dmr) { ImGui::TableSetColumnIndex(c++); ImGui::Text("%d", h.slot); }
            ImGui::TableSetColumnIndex(c++);
            if (h.active) { ImGui::TextColored(AMBER, "%s", h.from.empty() ? "?" : h.from.c_str()); }
            else { ImGui::TextUnformatted(h.from.empty() ? "?" : h.from.c_str()); }
            ImGui::TableSetColumnIndex(c++); ImGui::TextUnformatted(h.to.empty() ? "?" : h.to.c_str());
            if (!dmr) { ImGui::TableSetColumnIndex(c++); ImGui::TextUnformatted(h.via.empty() ? "-" : h.via.c_str()); }
            ImGui::TableSetColumnIndex(c++); ImGui::Text("%s%s", h.kind.c_str(), h.encrypted ? ", enc" : "");
            ImGui::TableSetColumnIndex(c++); ImGui::TextUnformatted(duration((h.active ? now : h.last) - h.start).c_str());
            ImGui::TableSetColumnIndex(c++);
            if (h.fecFrames) { ImGui::Text("%d (%d corrected)", h.frames, h.fecFrames); }
            else { ImGui::Text("%d", h.frames); }
            ImGui::TableSetColumnIndex(c++);
            if (!dmr && !ysf) { ImGui::TextUnformatted(h.text.c_str()); }
            else if (h.active) { ImGui::TextColored(GOOD, "active"); }
            else { ImGui::TextColored(DIM, "ended"); }
        }
        ImGui::EndTable();
    }
}

void DvUi::tabLog() {
    ImGui::SetNextItemWidth(180);
    ImGui::InputTextWithHint(("##dvfilter_" + name).c_str(), "filter (ID, callsign)", filter, sizeof(filter));
    typing = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::Checkbox(("Follow##dv_" + name).c_str(), &follow);
    ImGui::SameLine();
    bool clear = ImGui::Button(("Clear##dv_" + name).c_str());

    std::lock_guard<std::mutex> lck(m.mtx);
    if (clear) { m.log.clear(); }
    std::vector<const DvLogLine*> rows;
    std::string flt = filter;
    for (auto& l : m.log) {
        if (flt.empty() || l.text.find(flt) != std::string::npos) { rows.push_back(&l); }
    }
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("##dvlog", 2, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Time");
        ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin((int)rows.size());
        while (clip.Step()) {
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextColored(DIM, "%s", clock(rows[i]->wall).c_str());
                ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(rows[i]->text.c_str());
            }
        }
        if (follow && m.logSerial != seenSerial) {
            ImGui::SetScrollHereY(1.0f);
            seenSerial = m.logSerial;
        }
        ImGui::EndTable();
    }
}

void DvUi::tabSignal() {
    float w = ImGui::GetContentRegionAvail().x;
    scope(std::min(w, 520.0f), 200);
    ImGui::SameLine(0, 20);
    ImGui::BeginGroup();
    std::lock_guard<std::mutex> lck(m.mtx);
    if (ImGui::BeginTable("##dvstats", 2, ImGuiTableFlags_SizingFixedFit)) {
        auto row = [](const char* k, const std::string& v) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextColored(DIM, "%s", k);
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(v.c_str());
        };
        char b[96];
        snprintf(b, sizeof(b), "%+.0f Hz", m.offsetHz);
        row("Carrier offset", b);
        row("Syncs", std::to_string(m.syncs));
        row("Voice frames", std::to_string(m.frames));
        if (m.frames) {
            snprintf(b, sizeof(b), "%llu (%.1f %%)", (unsigned long long)m.fecFrames, 100.0 * m.fecFrames / m.frames);
            row("needing FEC", b);
        }
        snprintf(b, sizeof(b), "%llu ok, %llu failed", (unsigned long long)m.headerOk, (unsigned long long)m.headerBad);
        row(m.mode == Mode::DMR ? "Link control" : "Headers", b);
        row("Voice codec", m.codec ? "mbelib" : "not built (no speech)");
        ImGui::EndTable();
    }
    ImGui::EndGroup();
}

bool DvUi::wantsInput() {
    if (!winVisible) {
        captured = typing = false;
        return false;
    }
    ImVec2 mp = ImGui::GetMousePos();
    bool inside = mp.x >= winMin.x && mp.x < winMax.x && mp.y >= winMin.y && mp.y < winMax.y;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { captured = inside; }
    else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) { captured = false; }
    return inside || captured || typing;
}

bool DvUi::drawWindow() {
    winVisible = false;
    typing = false;
    if (!showWindow) { return false; }
    bool changed = false;
    ImGui::SetNextWindowSize(ImVec2(980, 640), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(340, 120), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(1.0f);
    bool open = true;
    if (ImGui::Begin(("Tetranosaurus##win_" + name).c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
        winMin = ImGui::GetWindowPos();
        winMax = ImVec2(winMin.x + ImGui::GetWindowSize().x, winMin.y + ImGui::GetWindowSize().y);
        winVisible = true;
        header();
        ImGui::Spacing();
        const float cs = 190.0f;
        float avail = ImGui::GetContentRegionAvail().x;
        ImGui::BeginGroup();
        ribbon(avail - cs - 16);
        ImGui::Spacing();
        changed |= audioSelector(false);
        ImGui::EndGroup();
        ImGui::SameLine(0, 16);
        ImGui::BeginGroup();
        scope(cs, cs * 0.55f);
        {
            std::lock_guard<std::mutex> lck(m.mtx);
            ImGui::TextColored(std::fabs(m.offsetHz) > 1500 ? AMBER : DIM, "offset %+.0f Hz", m.offsetHz);
        }
        if (ImGui::Checkbox(("Reference lines##dvwin_" + name).c_str(), &refLines)) { changed = true; }
        ImGui::EndGroup();
        if (ImGui::BeginTabBar(("##dvtabs_" + name).c_str())) {
            if (ImGui::BeginTabItem("Heard")) { tabHeard(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Log")) { tabLog(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Signal")) { tabSignal(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    if (!open) {
        showWindow = false;
        changed = true;
    }
    return changed;
}
