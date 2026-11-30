#include "model.h"
#include <cstdio>

namespace tetra {

    std::string TdmaTime::str() const {
        char b[32];
        snprintf(b, sizeof(b), "%02d:%02d:%d", mn, fn, tn);
        return b;
    }

    const char* layerName(Layer l) {
        switch (l) {
        case Layer::Phy: return "PHY";
        case Layer::Mac: return "MAC";
        case Layer::Llc: return "LLC";
        case Layer::Mle: return "MLE";
        case Layer::Mm: return "MM";
        case Layer::Cmce: return "CMCE";
        case Layer::Sds: return "SDS";
        case Layer::Sndcp: return "SNDCP";
        }
        return "?";
    }

    std::string fmtSsi(uint32_t ssi) {
        if (ssi == 0xFFFFFF) { return "ALL"; }
        return std::to_string(ssi);
    }

    void Model::addLog(Layer l, uint32_t ssi, const std::string& text) {
        LogLine line{ std::chrono::system_clock::now(), now, l, ssi, text };
        if (onLog) { onLog(line); }
        log.push_back(std::move(line));
        logSerial++;
        while (log.size() > MAX_LOG) { log.pop_front(); }
    }

    Call* Model::findCall(uint16_t id) {
        for (auto it = calls.rbegin(); it != calls.rend(); ++it) {
            if (it->id == id && it->state != Call::Ended) { return &*it; }
        }
        return nullptr;
    }

    Call& Model::upsertCall(uint16_t id) {
        if (Call* c = findCall(id)) { return *c; }
        Call c;
        c.id = id;
        c.start = c.lastSeen = std::chrono::system_clock::now();
        calls.push_back(c);
        while (calls.size() > 300) { calls.pop_front(); }
        return calls.back();
    }

    Call* Model::activeCallOnTs(int tn) {
        for (auto it = calls.rbegin(); it != calls.rend(); ++it) {
            if (it->state != Call::Ended && it->ts == tn) { return &*it; }
        }
        return nullptr;
    }

    void Model::setSlot(const TdmaTime& t, SlotKind k, const std::string& desc) {
        // A new frame starts at TN 1: advance the ribbon column
        if (t.tn == 1 || ribbonTime[ribbonHead].fn != t.fn || ribbonTime[ribbonHead].mn != t.mn) {
            if (!(ribbonTime[ribbonHead].fn == t.fn && ribbonTime[ribbonHead].mn == t.mn)) {
                ribbonHead = (ribbonHead + 1) % RIBBON_FRAMES;
                ribbonTime[ribbonHead] = t;
                for (auto& row : ribbon) { row[ribbonHead] = SlotKind::Empty; }
            }
        }
        ribbon[t.tn - 1][ribbonHead] = k;
        slotDesc[t.tn - 1] = desc;
    }

    void Model::clear() {
        locked = false;
        cell = CellInfo();
        stats = Stats();
        calls.clear();
        sds.clear();
        log.clear();
        for (auto& row : ribbon) { row.fill(SlotKind::Empty); }
        ribbonTime.fill(TdmaTime());
        slotDesc.fill("");
        usageMarker.fill(0);
        audioTs = 0;
        dmo = DmoInfo();
    }

}
