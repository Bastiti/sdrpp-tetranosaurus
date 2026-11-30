#include <algorithm>
#include "dmo_protocol.h"
#include "protocol.h"
#include <cstdio>

namespace tetra {

    template <typename... A>
    static std::string fmt(const char* f, A... a) {
        char buf[384];
        snprintf(buf, sizeof(buf), f, a...);
        return buf;
    }

    static int stripFill(const uint8_t* b, int start, int end) {
        for (int i = end - 1; i >= start; i--) {
            if (b[i]) { return i; }
        }
        return start;
    }

    enum DmMsg {
        DM_RESERVED = 0, DM_SDS_OCCUPIED = 1, DM_TIMING_REQUEST = 2, DM_TIMING_ACK = 3,
        DM_SETUP = 8, DM_SETUP_PRES = 9, DM_CONNECT = 10, DM_DISCONNECT = 11, DM_CONNECT_ACK = 12,
        DM_OCCUPIED = 13, DM_RELEASE = 14, DM_TX_CEASED = 15, DM_TX_REQUEST = 16, DM_TX_ACCEPT = 17,
        DM_PREEMPT = 18, DM_PRE_ACCEPT = 19, DM_REJECT = 20, DM_INFO = 21, DM_SDS_UDATA = 22,
        DM_SDS_DATA = 23, DM_SDS_ACK = 24,
    };

    static const char* msgName(int t) {
        switch (t) {
        case DM_RESERVED: return "DM-RESERVED";
        case DM_SDS_OCCUPIED: return "DM-SDS OCCUPIED";
        case DM_TIMING_REQUEST: return "DM-TIMING REQUEST";
        case DM_TIMING_ACK: return "DM-TIMING ACK";
        case DM_SETUP: return "DM-SETUP";
        case DM_SETUP_PRES: return "DM-SETUP PRES";
        case DM_CONNECT: return "DM-CONNECT";
        case DM_DISCONNECT: return "DM-DISCONNECT";
        case DM_CONNECT_ACK: return "DM-CONNECT ACK";
        case DM_OCCUPIED: return "DM-OCCUPIED";
        case DM_RELEASE: return "DM-RELEASE";
        case DM_TX_CEASED: return "DM-TX CEASED";
        case DM_TX_REQUEST: return "DM-TX REQUEST";
        case DM_TX_ACCEPT: return "DM-TX ACCEPT";
        case DM_PREEMPT: return "DM-PREEMPT";
        case DM_PRE_ACCEPT: return "DM-PRE ACCEPT";
        case DM_REJECT: return "DM-REJECT";
        case DM_INFO: return "DM-INFO";
        case DM_SDS_UDATA: return "DM-SDS UDATA";
        case DM_SDS_DATA: return "DM-SDS DATA";
        case DM_SDS_ACK: return "DM-SDS ACK";
        default: return "DM-reserved";
        }
    }

    void DmoProtocol::reset() {
        frag = Frag();
        haveDcc = false;
        inTraffic = false;
        lastMsg = -1;
        idle = 0;
    }

    static uint32_t colourCode(uint32_t mni, uint32_t src) { return ((mni & 0x3F) << 24) | (src & 0xFFFFFF); }

    uint32_t DmoProtocol::scrambling(bool schF) const {
        uint32_t c = (schF && frag.active) || !haveDcc ? frag.dcc : dcc;
        return (c << 2) | 3;
    }

    void DmoProtocol::startFrag(const Hdr& h, const uint8_t* b, int start, int end, uint32_t dccFor) {
        frag.active = true;
        frag.hdr = h;
        frag.dcc = dccFor;
        frag.bits.assign(b + start, b + end);
    }

    bool DmoProtocol::callEncrypted() const { return m.dmo.encrypted; }

    void DmoProtocol::abortFragment() { frag.active = false; }

    bool DmoProtocol::addresses(BitReader& br, Hdr& h, uint32_t defaultSrc) {
        h.dstType = (int)br.get(2);
        h.dst = h.dstType != 2 ? (uint32_t)br.get(24) : 0;
        h.srcType = (int)br.get(2);
        h.src = h.srcType != 2 ? (uint32_t)br.get(24) : defaultSrc;
        if (h.commType <= 1) { h.mni = (uint32_t)br.get(24); }
        h.msgType = (int)br.get(5);
        return !br.err;
    }

    void DmoProtocol::sync(const uint8_t* pdu, TdmaTime& t) {
        BitReader br(pdu, 184);
        br.get(4); // system code
        int syncType = (int)br.get(2);
        auto& d = m.dmo;
        d.seen = true;
        d.lastBurst = std::chrono::system_clock::now();
        if (syncType != 0) {
            if (lastMsg != 100) { m.addLog(Layer::Mac, 0, "DPRES-SYNC: DM repeater or gateway presence signal"); }
            lastMsg = 100;
            return;
        }
        Hdr h;
        h.commType = (int)br.get(2);
        br.get(1); // master/slave link flag
        br.get(1); // gateway generated message flag
        d.abUsage = (uint8_t)br.get(2);
        int slot = (int)br.get(2);
        int frame = (int)br.get(5);
        h.aie = (int)br.get(2);
        br.skip(39);
        if (frame >= 1 && frame <= 18) {
            t.tn = slot + 1;
            t.fn = frame;
        }
        br.skip(10);
        bool fill = br.bit();
        h.frag = br.bit();
        if (h.frag) { br.get(4); }
        br.get(2); // frame countdown
        d.commType = (uint8_t)h.commType;
        d.aie = (uint8_t)h.aie;
        if (h.commType >= 2) {
            if (lastMsg != 101) { m.addLog(Layer::Mac, 0, "DMAC-SYNC via DM-GATE (not decoded)"); }
            lastMsg = 101;
            return;
        }
        if (h.aie != 0) {
            d.encrypted = true;
            if (lastMsg != 102) { m.addLog(Layer::Mac, 0, fmt("DMAC-SYNC with air interface encryption (state %d)", h.aie)); }
            lastMsg = 102;
            return;
        }
        if (!addresses(br, h, 0)) { return; }
        int end = fill ? stripFill(pdu, br.pos, 184) : 184;
        if (end < br.pos) { return; }
        int msgStart = br.pos - 5;
        if (h.frag) {
            if (frag.active && frag.hdr.src == h.src && frag.hdr.msgType == h.msgType) { return; } // repeated DSB
            startFrag(h, pdu, msgStart, end, colourCode(h.mni, h.src));
            return;
        }
        l3(h, pdu, msgStart, end);
    }

    bool DmoProtocol::data(const uint8_t* blk, int n, DmoLchan ch) {
        int type = (blk[0] << 1) | blk[1];
        if (type == 0) { // DMAC-DATA
            BitReader br(blk, n, 2);
            bool fill = br.bit();
            bool half2 = br.bit();
            bool stolen = ch == DmoLchan::STCH1 && half2;
            Hdr h;
            h.frag = br.bit();
            if (br.bit()) { return stolen; } // null PDU
            br.get(2); // frame countdown
            h.aie = (int)br.get(2);
            if (h.aie != 0) {
                m.dmo.encrypted = true;
                m.addLog(Layer::Mac, master, "Encrypted DMAC-DATA");
                return stolen;
            }
            if (!addresses(br, h, master)) { return stolen; }
            int end = fill ? stripFill(blk, br.pos, n) : n;
            if (end < br.pos) { return stolen; }
            int msgStart = br.pos - 5;
            if (h.frag) {
                startFrag(h, blk, msgStart, end, dcc);
                return stolen;
            }
            l3(h, blk, msgStart, end);
            return stolen;
        }
        if (type == 1) { // DMAC-FRAG / DMAC-END
            if (ch == DmoLchan::STCH1) { return false; }
            bool endPdu = blk[2];
            bool fill = blk[3];
            int end = fill ? stripFill(blk, 4, n) : n;
            if (!frag.active) { return false; }
            frag.bits.insert(frag.bits.end(), blk + 4, blk + end);
            if (frag.bits.size() > 4096) {
                frag.active = false;
                return false;
            }
            if (endPdu) {
                frag.active = false;
                l3(frag.hdr, frag.bits.data(), 0, (int)frag.bits.size());
            }
            return false;
        }
        if (type == 3) { return ch == DmoLchan::STCH1 && blk[2]; } // DMAC-U-SIGNAL
        return false;
    }

    void DmoProtocol::endCall(const char* why) {
        if (callId) {
            if (Call* c = m.findCall(callId)) {
                c->state = Call::Ended;
                c->talker = 0;
                c->end = std::chrono::system_clock::now();
                c->endReason = why;
            }
        }
        callId = 0;
        callDest = 0;
        inTraffic = false;
        haveDcc = false;
        m.dmo.traffic = false;
        m.dmo.chan = DmoInfo::Free;
        m.dmo.master = 0;
    }

    void DmoProtocol::idleSlots(int n) {
        idle = n;
        if (n == 18 * 4 * 3 && callId) {
            endCall("channel idle");
            m.addLog(Layer::Cmce, 0, "DMO channel idle for 3 s, call closed");
        }
    }

    void DmoProtocol::circuit(const Hdr& h, BitReader& br) {
        br.skip(11);
        int circuitType = (int)br.get(4);
        br.skip(4);
        int prio = (int)br.get(2);
        bool e2e = false, group = false;
        if (h.aie == 0) {
            e2e = br.bit();
            group = br.bit();
        }
        if (br.err) { return; }

        dcc = colourCode(h.mni, h.src);
        haveDcc = true;
        master = h.src;
        inTraffic = true;

        auto& d = m.dmo;
        d.chan = DmoInfo::Occupied;
        d.master = h.src;
        d.dest = h.dst;
        d.mcc = (uint16_t)(h.mni >> 14);
        d.mnc = (uint16_t)(h.mni & 0x3FFF);
        d.priority = (uint8_t)prio;
        d.circuitType = (uint8_t)circuitType;
        d.encrypted = e2e || h.aie != 0;
        d.traffic = true;

        auto now = std::chrono::system_clock::now();
        if (!callId || callDest != h.dst) {
            static uint16_t nextId = 1;
            if (callId) { endCall("new call on channel"); }
            callId = nextId++;
            callDest = h.dst;
            Call& c = m.upsertCall(callId);
            c.dest = h.dst;
            c.caller = h.src;
            c.talker = h.src;
            c.ts = 1;
            c.commType = group ? 1 : 0;
            c.encrypted = d.encrypted;
            c.priority = (uint8_t)prio;
            c.state = Call::Active;
            c.lastSeen = now;
            m.addLog(Layer::Cmce, h.dst, fmt("%s: DMO %s call from %s to %s, %s, priority %d%s", msgName(h.msgType), group ? "group" : "individual",
                fmtSsi(h.src).c_str(), fmtSsi(h.dst).c_str(), d.encrypted ? "encrypted" : "clear", prio,
                h.msgType == DM_OCCUPIED ? " (late entry)" : ""));
        }
        else if (Call* c = m.findCall(callId)) {
            if (c->talker != h.src) {
                m.addLog(Layer::Cmce, h.dst, fmt("%s: talker %s on call to %s", msgName(h.msgType), fmtSsi(h.src).c_str(), fmtSsi(h.dst).c_str()));
            }
            c->talker = h.src;
            c->encrypted = d.encrypted;
            c->lastSeen = now;
        }
    }

    void DmoProtocol::l3(const Hdr& h, const uint8_t* b, int start, int end) {
        BitReader br(b, end, start + 5);
        // DSBs repeat the same message several times: only treat identical content as a repeat
        uint32_t hash = 2166136261u;
        for (int i = start; i < end; i++) { hash = (hash ^ b[i]) * 16777619u; }
        hash ^= (uint32_t)(end - start);
        bool repeat = h.msgType == lastMsg && h.src == lastSrc && hash == lastHash;
        lastMsg = h.msgType;
        lastSrc = h.src;
        lastHash = hash;

        switch (h.msgType) {
        case DM_SETUP: case DM_CONNECT_ACK: case DM_OCCUPIED:
            circuit(h, br);
            break;
        case DM_SETUP_PRES:
            dcc = colourCode(h.mni, h.src);
            haveDcc = true;
            master = h.src;
            m.dmo.chan = DmoInfo::Occupied;
            m.dmo.master = h.src;
            if (!repeat) { m.addLog(Layer::Cmce, h.dst, fmt("DM-SETUP PRES from %s to %s", fmtSsi(h.src).c_str(), fmtSsi(h.dst).c_str())); }
            break;
        case DM_RELEASE: {
            int cause = h.aie == 0 ? (int)br.get(4) : 0;
            if (!repeat) { m.addLog(Layer::Cmce, h.dst, fmt("DM-RELEASE from %s, cause %d", fmtSsi(h.src).c_str(), cause)); }
            endCall(fmt("released (cause %d)", cause).c_str());
            break;
        }
        case DM_TX_CEASED:
            inTraffic = false;
            m.dmo.traffic = false;
            if (Call* c = m.findCall(callId)) { c->talker = 0; }
            if (!repeat) { m.addLog(Layer::Cmce, h.dst, fmt("DM-TX CEASED by %s", fmtSsi(h.src).c_str())); }
            break;
        case DM_RESERVED:
            inTraffic = false;
            m.dmo.chan = DmoInfo::Reserved;
            m.dmo.traffic = false;
            if (!repeat) { m.addLog(Layer::Cmce, h.dst, fmt("DM-RESERVED: channel reserved for call to %s", fmtSsi(h.dst).c_str())); }
            break;
        case DM_SDS_OCCUPIED:
            if (m.dmo.chan != DmoInfo::Occupied) { m.dmo.chan = DmoInfo::SdsOccupied; }
            break;
        case DM_SDS_UDATA: case DM_SDS_DATA: {
            if (repeat) { break; }
            br.get(4); // SDS time remaining
            br.get(1);
            br.get(2);
            bool fcs = br.bit();
            uint32_t from = h.src;
            if (br.bit() && br.get(4) == 1) {
                br.get(24);
                from = (uint32_t)br.get(24);
            }
            int sdti = (int)br.get(4);
            static const int len[5] = { 16, 32, 64, 0, 16 };
            if (sdti > 4) { break; }
            int n = sdti == 3 ? (int)br.get(11) : len[sdti];
            if (fcs) { n = std::min(n, br.left() - 32); }
            n = std::min(n, br.left());
            if (n <= 0 || br.err) { break; }
            auto raw = br.bytes(n);
            if (sdti == 4) {
                Sds s;
                s.wall = std::chrono::system_clock::now();
                s.from = from;
                s.to = h.dst;
                s.kind = "Status";
                uint16_t st = (uint16_t)((raw[0] << 8) | (raw.size() > 1 ? raw[1] : 0));
                s.text = fmt("status %u (0x%04X)", st, st);
                m.addLog(Layer::Sds, h.dst, fmt("%s status from %s to %s: %u", msgName(h.msgType), fmtSsi(from).c_str(), fmtSsi(h.dst).c_str(), st));
                m.sds.push_back(s);
            }
            else {
                addSds(m, sdti + 1, raw, n, from, h.dst, msgName(h.msgType));
            }
            break;
        }
        default:
            if (!repeat) { m.addLog(Layer::Cmce, h.dst, fmt("%s from %s to %s", msgName(h.msgType), fmtSsi(h.src).c_str(), fmtSsi(h.dst).c_str())); }
            break;
        }
    }

}
