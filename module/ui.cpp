#include "ui.h"
#include <gui/style.h>
#include <chrono>
#include <algorithm>
#include <cmath>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <cstdarg>
#include <cstdio>
#include <ctime>

using namespace tetra;

namespace {

    // Slot colours: muted, one hue per meaning
    ImU32 kindColor(SlotKind k) {
        switch (k) {
        case SlotKind::Empty: return IM_COL32(38, 40, 44, 255);
        case SlotKind::Lost: return IM_COL32(90, 40, 40, 255);
        case SlotKind::Sync: return IM_COL32(84, 104, 150, 255);
        case SlotKind::Control: return IM_COL32(62, 140, 128, 255);
        case SlotKind::Traffic: return IM_COL32(226, 168, 56, 255);
        case SlotKind::Stolen: return IM_COL32(205, 112, 48, 255);
        case SlotKind::Encrypted: return IM_COL32(138, 92, 170, 255);
        case SlotKind::Unalloc: return IM_COL32(70, 74, 80, 255);
        case SlotKind::CrcError: return IM_COL32(196, 60, 60, 255);
        }
        return 0;
    }

    const char* kindName(SlotKind k) {
        switch (k) {
        case SlotKind::Empty: return "no burst";
        case SlotKind::Lost: return "no training sequence";
        case SlotKind::Sync: return "sync burst";
        case SlotKind::Control: return "control";
        case SlotKind::Traffic: return "traffic (speech)";
        case SlotKind::Stolen: return "traffic, stolen for signalling";
        case SlotKind::Encrypted: return "encrypted";
        case SlotKind::Unalloc: return "unallocated";
        case SlotKind::CrcError: return "CRC error";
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

    void row(const char* label, const char* fmt, ...) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextColored(DIM, "%s", label);
        ImGui::TableSetColumnIndex(1);
        char buf[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        ImGui::TextUnformatted(buf);
    }

    const char* AUDIO_ITEMS = "Auto\0TS 1\0TS 2\0TS 3\0TS 4\0Off\0";
    int audioToCombo(int mode) { return mode < 0 ? 5 : mode; }
    int comboToAudio(int idx) { return idx == 5 ? -1 : idx; }

}

TetraUi::TetraUi(const std::string& n, Model& model, Decoder& decoder) : name(n), m(model), dec(decoder) {}

void TetraUi::constellation(float size) {
    dec.demod.copyScope(scope, diffScope);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 c(p.x + size / 2, p.y + size / 2);
    dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), IM_COL32(22, 23, 26, 255), 3.0f);
    dl->AddLine(ImVec2(p.x, c.y), ImVec2(p.x + size, c.y), IM_COL32(60, 62, 68, 255));
    dl->AddLine(ImVec2(c.x, p.y), ImVec2(c.x, p.y + size), IM_COL32(60, 62, 68, 255));
    float r = size * 0.36f;
    // Ideal points: 8 symbol phases (multiples of pi/4) or 4 differential phases (odd multiples of pi/4)
    int npts = diffScope ? 4 : 8;
    for (int q = 0; q < npts; q++) {
        float ang = diffScope ? (float)(M_PI / 4 + q * M_PI / 2) : (float)(q * M_PI / 4);
        dl->AddCircle(ImVec2(c.x + std::cos(ang) * r, c.y - std::sin(ang) * r), size * 0.05f, IM_COL32(110, 112, 120, 160), 16);
    }
    for (auto& s : scope) {
        float x = std::clamp(s.real(), -1.35f, 1.35f), y = std::clamp(s.imag(), -1.35f, 1.35f);
        dl->AddRectFilled(ImVec2(c.x + x * r - 1, c.y - y * r - 1), ImVec2(c.x + x * r + 1, c.y - y * r + 1), IM_COL32(120, 190, 230, 150));
    }
    ImGui::Dummy(ImVec2(size, size));
}

bool TetraUi::applyCipher() {
    tetra::Ksg k = ksg == 1 ? tetra::Ksg::TEA1 : ksg == 2 ? tetra::Ksg::TEA3 : tetra::Ksg::Off;
    return dec.setCipher(k, sckHex);
}

bool TetraUi::drawMenu() {
    bool changed = false;
    float w = ImGui::GetContentRegionAvail().x;

    if (ImGui::RadioButton(("TMO##mode_" + name).c_str(), !dmo)) { dmo = false; changed = true; }
    ImGui::SameLine();
    if (ImGui::RadioButton(("DMO##mode_" + name).c_str(), dmo)) { dmo = true; changed = true; }
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8);
    if (ImGui::Checkbox(("Monitor window##" + name).c_str(), &showWindow)) { changed = true; }

    {
        std::lock_guard<std::mutex> lck(m.mtx);
        if (!m.locked) {
            ImGui::TextColored(DIM, dmo ? "Waiting for DMO bursts" : "Searching for a TETRA carrier");
        }
        else if (!m.dmoMode) {
            ImGui::TextColored(GOOD, "Locked");
            ImGui::SameLine();
            ImGui::Text("%u-%u  CC %u  LA %u", m.cell.mcc, m.cell.mnc, m.cell.colourCode, m.cell.la);
        }
        else {
            ImGui::TextColored(GOOD, "DMO");
            ImGui::SameLine();
            if (m.dmo.chan == DmoInfo::Occupied) { ImGui::Text("%s -> %s", fmtSsi(m.dmo.master).c_str(), fmtSsi(m.dmo.dest).c_str()); }
            else { ImGui::TextUnformatted("channel free"); }
        }
    }

    constellation(w);
    ImGui::Text("MER %4.1f dB   offset %+5.0f Hz", dec.demod.merDb(), dec.demod.freqOffsetHz());

    ImGui::LeftLabel("Audio");
    ImGui::FillWidth();
    int idx = audioToCombo(audioMode);
    if (dmo) {
        int d = audioMode < 0 ? 1 : 0;
        if (ImGui::Combo(("##audio_dmo_" + name).c_str(), &d, "On\0Off\0")) {
            audioMode = d ? -1 : 0;
            changed = true;
        }
    }
    else if (ImGui::Combo(("##audio_" + name).c_str(), &idx, AUDIO_ITEMS)) {
        audioMode = comboToAudio(idx);
        changed = true;
    }
    {
        std::lock_guard<std::mutex> lck(m.mtx);
        if (!dmo && audioMode == 0) {
            if (m.audioTs) { ImGui::TextColored(AMBER, "Playing timeslot %d", m.audioTs); }
            else { ImGui::TextColored(DIM, "No speech on any timeslot"); }
        }
    }

    ImGui::Spacing();
    ImGui::LeftLabel("Decrypt");
    ImGui::FillWidth();
    if (ImGui::Combo(("##ksg_" + name).c_str(), &ksg, "Off\0TEA1\0TEA3\0")) {
        applyCipher();
        changed = true;
    }
    if (ksg != 0) {
        ImGui::LeftLabel("Key");
        ImGui::FillWidth();
        ImGuiInputTextFlags f = ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase;
        if (ImGui::InputTextWithHint(("##sck_" + name).c_str(), "SCK, 20 hex digits", sckHex, sizeof(sckHex), f)) {
            applyCipher();
            changed = true;
        }
        if (dec.cipherAlgorithm() != tetra::Ksg::Off) { ImGui::TextColored(GOOD, "Key loaded (%s)", ksg == 1 ? "TEA1" : "TEA3"); }
        else { ImGui::TextColored(DIM, "Enter the 80-bit static cipher key"); }
    }
    return changed;
}

void TetraUi::header() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (!m.locked) {
        ImGui::TextColored(DIM, m.dmoMode ? "DMO - no transmission" : "No carrier locked");
    }
    else if (m.dmoMode) {
        if (m.dmo.chan == DmoInfo::Occupied) {
            ImGui::Text("DMO  %s  ->  %s", fmtSsi(m.dmo.master).c_str(), fmtSsi(m.dmo.dest).c_str());
        }
        else {
            ImGui::TextUnformatted("DMO  channel free");
        }
    }
    else {
        ImGui::Text("MCC %u  MNC %u   colour code %u   LA %u", m.cell.mcc, m.cell.mnc, m.cell.colourCode, m.cell.la);
    }
    if (m.locked && !m.dmoMode && m.cell.haveSysinfo) {
        ImGui::SameLine(0, 24);
        ImGui::TextColored(DIM, "DL %.4f MHz", m.cell.dlHz / 1e6);
        ImGui::SameLine();
        if (m.cell.duplexKnown) { ImGui::TextColored(DIM, "UL %.4f MHz", m.cell.ulHz / 1e6); }
        else { ImGui::TextColored(AMBER, "UL ? (duplex index %d not standard)", m.cell.duplexIdx); }
    }
}

void TetraUi::ribbon(float avail) {
    std::lock_guard<std::mutex> lck(m.mtx);
    const int N = Model::RIBBON_FRAMES;
    float labelW = ImGui::CalcTextSize("TS4 ").x;
    float cell = std::max(4.0f, std::floor((avail - labelW) / N));
    float h = 18.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int hoverTs = -1, hoverCol = -1;

    for (int t = 0; t < 4; t++) {
        float y = o.y + t * (h + 3);
        char lbl[8];
        snprintf(lbl, sizeof(lbl), "TS%d", t + 1);
        bool playing = m.audioTs == t + 1;
        dl->AddText(ImVec2(o.x, y + 2), playing ? ImGui::GetColorU32(AMBER) : ImGui::GetColorU32(DIM), lbl);
        for (int k = 0; k < N; k++) {
            int idx = (m.ribbonHead - (N - 1 - k) + N) % N;
            float x = o.x + labelW + k * cell;
            ImVec2 a(x, y), b(x + cell - 1, y + h);
            dl->AddRectFilled(a, b, kindColor(m.ribbon[t][idx]));
            if (m.ribbonTime[idx].fn == 18) { dl->AddLine(ImVec2(x, y + h + 1), ImVec2(x + cell - 1, y + h + 1), IM_COL32(150, 150, 160, 255)); }
            if (mouse.x >= a.x && mouse.x < b.x + 1 && mouse.y >= a.y && mouse.y < b.y) {
                hoverTs = t;
                hoverCol = idx;
            }
        }
    }
    float total = 4 * (h + 3);
    // newest column marker
    float xn = o.x + labelW + (N - 1) * cell;
    dl->AddRect(ImVec2(xn - 1, o.y - 1), ImVec2(xn + cell, o.y + total - 2), IM_COL32(230, 230, 235, 120));
    ImGui::Dummy(ImVec2(avail, total));

    if (hoverTs >= 0) {
        ImGui::BeginTooltip();
        TdmaTime t = m.ribbonTime[hoverCol];
        ImGui::Text("TS%d  frame %d  multiframe %d", hoverTs + 1, t.fn, t.mn);
        ImGui::TextUnformatted(kindName(m.ribbon[hoverTs][hoverCol]));
        if (hoverCol == m.ribbonHead && !m.slotDesc[hoverTs].empty()) { ImGui::TextColored(DIM, "%s", m.slotDesc[hoverTs].c_str()); }
        ImGui::EndTooltip();
    }

    // legend
    const SlotKind kinds[] = { SlotKind::Control, SlotKind::Sync, SlotKind::Traffic, SlotKind::Stolen, SlotKind::Encrypted, SlotKind::Unalloc, SlotKind::CrcError };
    const char* names[] = { "control", "sync", "speech", "stolen", "encrypted", "unallocated", "CRC error" };
    for (int i = 0; i < 7; i++) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(ImVec2(p.x, p.y + 4), ImVec2(p.x + 9, p.y + 13), kindColor(kinds[i]));
        ImGui::Dummy(ImVec2(12, 16));
        ImGui::SameLine();
        ImGui::TextColored(DIM, "%s", names[i]);
        if (i < 6) { ImGui::SameLine(0, 14); }
    }
}

void TetraUi::tabCell() {
    std::lock_guard<std::mutex> lck(m.mtx);
    auto& c = m.cell;
    if (!c.haveSync) {
        ImGui::TextColored(DIM, "No cell information yet.");
        return;
    }
    if (ImGui::BeginTable("##cell", 2, ImGuiTableFlags_SizingFixedFit)) {
        row("Network", "MCC %u  MNC %u", c.mcc, c.mnc);
        row("Colour code", "%u", c.colourCode);
        row("System code", "%u", c.systemCode);
        if (c.haveSysinfo) {
            row("Location area", "%u", c.la);
            row("Main carrier", "%u  (band %u, offset index %u)", c.mainCarrier, c.band, c.offsetIdx);
            row("Downlink", "%.4f MHz", c.dlHz / 1e6);
            if (c.duplexKnown) { row("Uplink", "%.4f MHz  (duplex index %u%s)", c.ulHz / 1e6, c.duplexIdx, c.reverse ? ", reverse" : ""); }
            else {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextColored(DIM, "Uplink");
                ImGui::TableSetColumnIndex(1);
                ImGui::TextColored(AMBER, "unknown: duplex index %u is not in the standard table for band %u", c.duplexIdx, c.band);
            }
            row("Secondary control channels", "%u", c.numCsch);
            row("MS max TX power", "index %u", c.msTxPwrMax);
            row("Min RX access level", "index %u", c.rxlevAccessMin);
            if (c.hasHyperframe) { row("Hyperframe", "%u", c.hyperframe); }
            if (c.hasCck) { row("CCK id", "%u", c.cckId); }
            if (c.hasExt) {
                std::string cls;
                if (c.class1) { cls += "1"; }
                if (c.class2) { cls += cls.empty() ? "2" : ", 2"; }
                if (c.class3) { cls += cls.empty() ? "3" : ", 3"; }
                row("Security", "class %s; authentication %s", cls.empty() ? "-" : cls.c_str(), c.authRequired ? "required" : "not required");
            }
            row("Subscriber class", "0x%04X", c.subscriberClass);
        }
        if (c.haveNetTime) { row("Network time", "%s", c.netTime.c_str()); }
        row("Late entry", "%s", c.lateEntry ? "supported" : "not supported");
        ImGui::EndTable();
    }
    if (c.haveSysinfo) {
        ImGui::Spacing();
        ImGui::TextColored(DIM, "Services");
        static const char* svc[] = { "registration required", "deregistration required", "priority cell", "no minimum mode", "migration",
                                     "system-wide services", "voice", "circuit mode data", "reserved", "packet data (SNDCP)",
                                     "air interface encryption", "advanced link" };
        for (int i = 0; i < 12; i++) {
            if (i == 8) { continue; }
            bool on = (c.bsServices >> (11 - i)) & 1;
            ImGui::TextColored(on ? ImVec4(0.85f, 0.86f, 0.88f, 1) : DIM, "%s %s", on ? "+" : "-", svc[i]);
        }
    }
    if (!c.neighbours.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(DIM, "Neighbour cells");
        for (auto& n : c.neighbours) {
            ImGui::Text("cell %d  carrier %d%s", n.id, n.carrier, n.hasLa ? (" LA " + std::to_string(n.la)).c_str() : "");
        }
    }
}

void TetraUi::tabDmo() {
    std::lock_guard<std::mutex> lck(m.mtx);
    auto& d = m.dmo;
    if (!d.seen) {
        ImGui::TextColored(DIM, "No DMO synchronisation burst received yet.");
        return;
    }
    static const char* chan[] = { "free", "occupied", "reserved", "SDS occupied" };
    static const char* comm[] = { "MS to MS", "via repeater", "via gateway", "via repeater and gateway" };
    if (ImGui::BeginTable("##dmo", 2, ImGuiTableFlags_SizingFixedFit)) {
        row("Channel", "%s", chan[d.chan]);
        row("Master", "%s", d.master ? fmtSsi(d.master).c_str() : "-");
        row("Destination", "%s", d.dest ? fmtSsi(d.dest).c_str() : "-");
        row("Network (MNI)", "MCC %u  MNC %u", d.mcc, d.mnc);
        row("Communication", "%s", comm[d.commType & 3]);
        row("Air encryption", "%s", d.aie ? "on" : "off");
        row("End-to-end", "%s", d.encrypted ? "encrypted" : "clear");
        row("Priority", "%u", d.priority);
        row("Last burst", "%s", clock(d.lastBurst).c_str());
        ImGui::EndTable();
    }
}

void TetraUi::tabCalls() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (m.calls.empty()) {
        ImGui::TextColored(DIM, "No calls seen yet.");
        return;
    }
    auto now = std::chrono::system_clock::now();
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##calls", 9, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* h : { "Start", "Call", "From", "To", "Type", "TS", "Talker", "Length", "State" }) { ImGui::TableSetupColumn(h); }
        ImGui::TableHeadersRow();
        for (auto it = m.calls.rbegin(); it != m.calls.rend(); ++it) {
            auto& c = *it;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(clock(c.start).c_str());
            ImGui::TableSetColumnIndex(1); ImGui::Text("%u", c.id);
            ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(c.caller ? fmtSsi(c.caller).c_str() : "?");
            ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(fmtSsi(c.dest).c_str());
            ImGui::TableSetColumnIndex(4);
            static const char* ct[] = { "individual", "group", "group ack", "broadcast" };
            ImGui::Text("%s%s", ct[c.commType & 3], c.encrypted ? ", enc" : "");
            ImGui::TableSetColumnIndex(5); ImGui::TextUnformatted(c.ts ? std::to_string(c.ts).c_str() : "-");
            ImGui::TableSetColumnIndex(6);
            if (c.talker) { ImGui::TextColored(AMBER, "%s", fmtSsi(c.talker).c_str()); }
            else { ImGui::TextColored(DIM, "-"); }
            ImGui::TableSetColumnIndex(7);
            ImGui::TextUnformatted(duration((c.state == Call::Ended ? c.end : now) - c.start).c_str());
            ImGui::TableSetColumnIndex(8);
            if (c.state == Call::Ended) { ImGui::TextColored(DIM, "ended: %s", c.endReason.c_str()); }
            else if (c.state == Call::Active) { ImGui::TextColored(GOOD, "active"); }
            else { ImGui::TextUnformatted("setup"); }
        }
        ImGui::EndTable();
    }
}

void TetraUi::tabSds() {
    std::lock_guard<std::mutex> lck(m.mtx);
    if (m.sds.empty()) {
        ImGui::TextColored(DIM, "No short data messages yet.");
        return;
    }
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##sds", 5, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Time");
        ImGui::TableSetupColumn("From");
        ImGui::TableSetupColumn("To");
        ImGui::TableSetupColumn("Type");
        ImGui::TableSetupColumn("Content", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (auto it = m.sds.rbegin(); it != m.sds.rend(); ++it) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(clock(it->wall).c_str());
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(fmtSsi(it->from).c_str());
            ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(fmtSsi(it->to).c_str());
            ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(it->kind.c_str());
            ImGui::TableSetColumnIndex(4); ImGui::TextWrapped("%s", it->text.c_str());
        }
        ImGui::EndTable();
    }
}

void TetraUi::tabLog() {
    static const char* names[] = { "PHY", "MAC", "LLC", "MLE", "MM", "CMCE", "SDS", "SNDCP" };
    for (int i = 0; i < 8; i++) {
        ImGui::Checkbox((std::string(names[i]) + "##log_" + name).c_str(), &layerOn[i]);
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(160);
    ImGui::InputTextWithHint(("##filter_" + name).c_str(), "filter (SSI, text)", filter, sizeof(filter));
    typing = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::Checkbox(("Follow##" + name).c_str(), &follow);
    ImGui::SameLine();
    bool clear = ImGui::Button(("Clear##" + name).c_str());

    std::lock_guard<std::mutex> lck(m.mtx);
    if (clear) { m.log.clear(); }
    std::vector<const LogLine*> rows;
    rows.reserve(m.log.size());
    std::string flt = filter;
    for (auto& l : m.log) {
        if (!layerOn[(int)l.layer]) { continue; }
        if (!flt.empty() && l.text.find(flt) == std::string::npos && std::to_string(l.ssi) != flt) { continue; }
        rows.push_back(&l);
    }
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("##log", 4, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Time");
        ImGui::TableSetupColumn("MN:FN:TN");
        ImGui::TableSetupColumn("Layer");
        ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin((int)rows.size());
        while (clip.Step()) {
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                auto* l = rows[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextColored(DIM, "%s", clock(l->wall).c_str());
                ImGui::TableSetColumnIndex(1); ImGui::TextColored(DIM, "%s", l->t.str().c_str());
                ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(layerName(l->layer));
                ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(l->text.c_str());
            }
        }
        if (follow && m.logSerial != seenSerial) {
            ImGui::SetScrollHereY(1.0f);
            seenSerial = m.logSerial;
        }
        ImGui::EndTable();
    }
}

void TetraUi::tabSignal() {
    float now = (float)ImGui::GetTime();
    if (now - lastMerSample > 0.25) {
        merHist[merPos] = dec.demod.merDb();
        merPos = (merPos + 1) % 240;
        lastMerSample = now;
    }
    ImGui::BeginGroup();
    constellation(260);
    ImGui::EndGroup();
    ImGui::SameLine(0, 20);
    ImGui::BeginGroup();
    ImGui::Text("MER %.1f dB    frequency offset %+.0f Hz    input %.1f dBFS%s", dec.demod.merDb(), dec.demod.freqOffsetHz(), dec.demod.levelDb(),
        dec.demod.inverted() ? "    spectrum inverted" : "");
    ImGui::PlotLines("##mer", merHist, 240, merPos, "MER, last minute", 0.0f, 30.0f, ImVec2(ImGui::GetContentRegionAvail().x, 80));
    std::lock_guard<std::mutex> lck(m.mtx);
    auto& s = m.stats;
    if (ImGui::BeginTable("##stats", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Channel");
        ImGui::TableSetupColumn("OK");
        ImGui::TableSetupColumn("CRC error");
        ImGui::TableSetupColumn("Success");
        ImGui::TableHeadersRow();
        const char* n[] = { "BSCH / SCH/S", "SCH/HD", "SCH/F", "TCH/S speech" };
        for (int i = 0; i < 4; i++) {
            uint64_t tot = s.crcOk[i] + s.crcFail[i];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(n[i]);
            ImGui::TableSetColumnIndex(1); ImGui::Text("%llu", (unsigned long long)s.crcOk[i]);
            ImGui::TableSetColumnIndex(2); ImGui::Text("%llu", (unsigned long long)s.crcFail[i]);
            ImGui::TableSetColumnIndex(3);
            if (tot) { ImGui::Text("%.1f %%", 100.0 * s.crcOk[i] / tot); }
            else { ImGui::TextColored(DIM, "-"); }
        }
        ImGui::EndTable();
    }
    ImGui::Text("Slots %llu, without training sequence %llu", (unsigned long long)s.slots, (unsigned long long)s.lost);
    if (s.aach) { ImGui::Text("AACH %llu, %.2f bits corrected on average", (unsigned long long)s.aach, (double)s.aachErrBits / s.aach); }
    ImGui::EndGroup();
}

bool TetraUi::wantsInput() {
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

bool TetraUi::drawWindow() {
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
        const float cs = 150.0f;
        float avail = ImGui::GetContentRegionAvail().x;
        ImGui::BeginGroup();
        ribbon(avail - cs - 16);
        ImGui::EndGroup();
        ImGui::SameLine(0, 16);
        ImGui::BeginGroup();
        constellation(cs);
        ImGui::TextColored(DIM, "MER %.1f dB  %+.0f Hz", dec.demod.merDb(), dec.demod.freqOffsetHz());
        ImGui::Checkbox(("Differential##scope_" + name).c_str(), &diffScope);
        ImGui::EndGroup();
        if (!dmo) {
            ImGui::TextColored(DIM, "Audio from");
            ImGui::SameLine();
            int idx = audioToCombo(audioMode);
            for (int i = 0; i < 6; i++) {
                static const char* l[] = { "Auto", "TS1", "TS2", "TS3", "TS4", "Off" };
                if (ImGui::RadioButton((std::string(l[i]) + "##aud_" + name).c_str(), idx == i)) {
                    audioMode = comboToAudio(i);
                    changed = true;
                }
                ImGui::SameLine();
            }
            ImGui::NewLine();
        }
        if (ImGui::BeginTabBar(("##tabs_" + name).c_str())) {
            if (ImGui::BeginTabItem(dmo ? "Channel" : "Cell")) {
                if (dmo) { tabDmo(); }
                else { tabCell(); }
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Calls")) { tabCalls(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("SDS")) { tabSds(); ImGui::EndTabItem(); }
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
