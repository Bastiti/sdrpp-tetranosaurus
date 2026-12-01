#include <algorithm>
#include "protocol.h"
#include <cstdio>

namespace tetra {

    template <typename... A>
    static std::string fmt(const char* f, A... a) {
        char buf[512];
        snprintf(buf, sizeof(buf), f, a...);
        return buf;
    }

    // ---- Frequencies ----

    // Duplex spacing in kHz, [duplex setting][frequency band]; -1 = not defined (TS 100 392-15 table 2)
    static const int DUPLEX_KHZ[8][16] = {
        { -1, 1600, 10000, 10000, 10000, 10000, 10000, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
        { -1, 4500, -1, 36000, 7000, -1, -1, -1, 45000, 45000, -1, -1, -1, -1, -1, -1 },
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        { -1, -1, -1, 8000, 8000, -1, -1, -1, 18000, 18000, -1, -1, -1, -1, -1, -1 },
        { -1, -1, -1, 18000, 5000, -1, 30000, 30000, -1, 39000, -1, -1, -1, -1, -1, -1 },
        { -1, -1, -1, -1, 9500, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
        { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
        { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
    };
    static const int OFFSET_HZ[4] = { 0, 6250, -6250, 12500 };

    bool carrierFreqs(int band, int carrier, int offsetIdx, int duplexIdx, bool reverse, double& dl, double& ul) {
        dl = band * 100e6 + carrier * 25e3 + OFFSET_HZ[offsetIdx & 3];
        int sp = DUPLEX_KHZ[duplexIdx & 7][band & 15];
        if (sp < 0) {
            ul = 0;
            return false;
        }
        ul = reverse ? dl + sp * 1e3 : dl - sp * 1e3;
        return true;
    }

    int ChanAlloc::firstTs() const {
        for (int i = 0; i < 4; i++) {
            if (tsMask & (8 >> i)) { return i + 1; }
        }
        return 0;
    }

    static const char* dlUsageName(int u) {
        switch (u) {
        case 0: return "unallocated";
        case 1: return "assigned control";
        case 2: return "common control";
        case 3: return "common + assigned control";
        default: return "traffic";
        }
    }

    std::string AachInfo::describe() const {
        if (dlUsage < 0) { return "frame 18 control"; }
        if (traffic()) { return fmt("traffic, usage marker %d", dlUsage); }
        return dlUsageName(dlUsage);
    }

    // Removes fill bits: '1' followed by zeros up to 'end'. Returns the new end.
    static int stripFill(const uint8_t* b, int start, int end) {
        for (int i = end - 1; i >= start; i--) {
            if (b[i]) { return i; }
        }
        return start;
    }

    void Protocol::reset() {
        for (auto& f : frag) { f = Frag(); }
        eventLabels.clear();
    }

    // ---- BSCH ----

    void Protocol::bsch(const uint8_t* b60, TdmaTime& t) {
        BitReader br(b60, 60);
        auto& c = m.cell;
        c.systemCode = (uint8_t)br.get(4);
        uint8_t cc = (uint8_t)br.get(6);
        t.tn = (int)br.get(2) + 1;
        t.fn = (int)br.get(5);
        t.mn = (int)br.get(6);
        c.sharingMode = (uint8_t)br.get(2);
        br.get(3); // TS reserved frames
        br.get(1); // U-plane DTX
        br.get(1); // frame 18 extension
        br.get(1);
        uint16_t mcc = (uint16_t)br.get(10);
        uint16_t mnc = (uint16_t)br.get(14);
        c.neighbourBroadcast = (uint8_t)br.get(2);
        c.cellLoad = (uint8_t)br.get(2);
        c.lateEntry = br.bit();
        m.now.tn = t.tn;
        m.now.fn = t.fn;
        m.now.mn = t.mn;
        if (!c.haveSync || c.mcc != mcc || c.mnc != mnc || c.colourCode != cc) {
            m.addLog(Layer::Mac, 0, fmt("SYNC: cell MCC %u MNC %u colour code %u, system code %u", mcc, mnc, cc, c.systemCode));
        }
        c.mcc = mcc;
        c.mnc = mnc;
        c.colourCode = cc;
        c.haveSync = true;
    }

    // ---- AACH ----

    AachInfo Protocol::aach(uint16_t v, const TdmaTime& t) {
        AachInfo a;
        a.header = (v >> 12) & 3;
        a.field1 = (v >> 6) & 0x3F;
        a.field2 = v & 0x3F;
        if (t.fn == 18) {
            a.dlUsage = -1;
        }
        else if (a.header == 0) {
            a.dlUsage = 2;
        }
        else {
            a.dlUsage = a.field1;
        }
        return a;
    }

    // ---- Upper MAC ----

    static void parseChanAlloc(BitReader& br, ChanAlloc& ca) {
        ca.present = true;
        ca.allocType = (int)br.get(2);
        ca.tsMask = (int)br.get(4);
        ca.ulDl = (int)br.get(2);
        br.get(1); // CLCH permission
        br.get(1); // cell change flag
        ca.carrier = (int)br.get(12);
        if (br.bit()) { br.skip(10); } // extended carrier numbering
        int mon = (int)br.get(2);
        if (mon == 0) { br.get(2); }
        // ul/dl == 0 is augmented channel allocation (QAM); we don't parse it and the caller stops at the header.
    }

    static const char* addrTypeName(int t) {
        static const char* n[] = { "null", "SSI", "event label", "USSI", "SMI", "SSI+event", "SSI+usage", "SMI+event" };
        return n[t & 7];
    }

    BlockResult Protocol::macBlock(const uint8_t* bits, int len, Lchan lc, const TdmaTime& t, int blk) {
        BlockResult r;
        int tsIdx = t.tn - 1;
        int pos = 0;
        while (len - pos >= 16) {
            BitReader br(bits, len, pos);
            int type = (int)br.get(2);

            if (type == 0) { // MAC-RESOURCE
                bool fill = br.bit();
                br.bit(); // position of grant
                int enc = (int)br.get(2);
                br.bit(); // random access flag
                int L = (int)br.get(6);
                int addrType = (int)br.get(3);
                if (addrType == 0) { break; } // null PDU: nothing more in this block
                r.nullOnly = false;

                SduCtx ctx;
                ctx.t = t;
                ctx.addrType = addrType;
                ctx.enc = enc;
                ctx.blk = blk;
                uint16_t ev = 0;
                switch (addrType) {
                case 1: case 3: case 4:
                    ctx.ssi = (uint32_t)br.get(24);
                    break;
                case 2:
                    ev = (uint16_t)br.get(10);
                    if (eventLabels.count(ev)) { ctx.ssi = eventLabels[ev]; }
                    break;
                case 5: case 7:
                    ctx.ssi = (uint32_t)br.get(24);
                    ev = (uint16_t)br.get(10);
                    eventLabels[ev] = ctx.ssi;
                    break;
                case 6:
                    ctx.ssi = (uint32_t)br.get(24);
                    m.usageMarker[tsIdx] = (uint8_t)br.get(6);
                    break;
                }
                if (br.bit()) { br.skip(4); } // power control
                if (br.bit()) { br.skip(8); } // basic slot granting
                if (br.bit()) { parseChanAlloc(br, ctx.ca); }
                if (br.err || (ctx.ca.present && ctx.ca.ulDl == 0)) {
                    m.addLog(Layer::Mac, ctx.ssi, "MAC-RESOURCE: header not parsed (augmented channel allocation or truncated)");
                    break;
                }
                int hdrEnd = br.pos;
                int pduEnd;
                bool fragStart = false;
                if (L == 62) {
                    pduEnd = len;
                    r.secondHalfStolen = true;
                }
                else if (L == 63) {
                    pduEnd = len;
                    fragStart = true;
                }
                else if (L == 0 || pos + L * 8 > len) {
                    m.addLog(Layer::Mac, ctx.ssi, fmt("MAC-RESOURCE: bad length indication %d", L));
                    break;
                }
                else {
                    pduEnd = pos + L * 8;
                }
                int sduEnd = fill ? stripFill(bits, hdrEnd, pduEnd) : pduEnd;
                if (sduEnd < hdrEnd) { sduEnd = hdrEnd; }
                if (enc) { r.encrypted = true; }

                if (ctx.ca.present) {
                    m.addLog(Layer::Mac, ctx.ssi, fmt("Channel allocation to %s %s: TS mask %d%d%d%d, carrier %d",
                        addrTypeName(addrType), fmtSsi(ctx.ssi).c_str(),
                        (ctx.ca.tsMask >> 3) & 1, (ctx.ca.tsMask >> 2) & 1, (ctx.ca.tsMask >> 1) & 1, ctx.ca.tsMask & 1, ctx.ca.carrier));
                }
                if (fragStart) {
                    frag[tsIdx].active = true;
                    frag[tsIdx].ctx = ctx;
                    frag[tsIdx].bits.assign(bits + hdrEnd, bits + sduEnd);
                }
                else if (sduEnd > hdrEnd) {
                    deliver(bits + hdrEnd, sduEnd - hdrEnd, ctx);
                }
                pos = pduEnd;
                continue;
            }

            if (type == 1) {
                bool sub = br.bit();
                if (!sub) { // MAC-FRAG: rest of the block
                    bool fill = br.bit();
                    int hdrEnd = br.pos;
                    int sduEnd = fill ? stripFill(bits, hdrEnd, len) : len;
                    if (frag[tsIdx].active) {
                        frag[tsIdx].bits.insert(frag[tsIdx].bits.end(), bits + hdrEnd, bits + sduEnd);
                        if (frag[tsIdx].bits.size() > 4096) { frag[tsIdx].active = false; }
                    }
                    r.nullOnly = false;
                    break;
                }
                // MAC-END
                bool fill = br.bit();
                br.bit(); // position of grant
                int L = (int)br.get(6);
                if (br.bit()) { br.skip(8); }
                ChanAlloc ca;
                if (br.bit()) { parseChanAlloc(br, ca); }
                if (br.err) { break; }
                int hdrEnd = br.pos;
                int pduEnd = (L >= 62 || L == 0 || pos + L * 8 > len) ? len : pos + L * 8;
                int sduEnd = fill ? stripFill(bits, hdrEnd, pduEnd) : pduEnd;
                if (sduEnd < hdrEnd) { sduEnd = hdrEnd; }
                r.nullOnly = false;
                if (frag[tsIdx].active) {
                    auto& f = frag[tsIdx];
                    f.bits.insert(f.bits.end(), bits + hdrEnd, bits + sduEnd);
                    if (ca.present) { f.ctx.ca = ca; }
                    f.active = false;
                    deliver(f.bits.data(), (int)f.bits.size(), f.ctx);
                }
                pos = pduEnd;
                continue;
            }

            if (type == 2) { // broadcast
                int bt = (int)br.get(2);
                r.nullOnly = false;
                if (bt == 0) {
                    sysinfo(br, t);
                    break;
                }
                if (bt == 1) {
                    accessDefine(br);
                    if (br.err) { break; }
                    pos = br.pos;
                    continue;
                }
                break;
            }

            // type 3: MAC-D-BLCK
            if (br.bit()) { break; }
            bool fill = br.bit();
            SduCtx ctx;
            ctx.t = t;
            ctx.blk = blk;
            ctx.enc = (int)br.get(2);
            uint16_t ev = (uint16_t)br.get(10);
            ctx.addrType = 2;
            if (eventLabels.count(ev)) { ctx.ssi = eventLabels[ev]; }
            br.bit(); // immediate napping permission
            if (br.bit()) { br.skip(8); }
            int hdrEnd = br.pos;
            int sduEnd = fill ? stripFill(bits, hdrEnd, len) : len;
            r.nullOnly = false;
            if (ctx.enc) { r.encrypted = true; }
            if (sduEnd > hdrEnd) { deliver(bits + hdrEnd, sduEnd - hdrEnd, ctx); }
            break;
        }
        return r;
    }

    void Protocol::sysinfo(BitReader& br, const TdmaTime& t) {
        auto& c = m.cell;
        CellInfo prev = c;
        c.mainCarrier = (uint16_t)br.get(12);
        c.band = (uint8_t)br.get(4);
        c.offsetIdx = (uint8_t)br.get(2);
        c.duplexIdx = (uint8_t)br.get(3);
        c.reverse = br.bit();
        c.numCsch = (uint8_t)br.get(2);
        c.msTxPwrMax = (uint8_t)br.get(3);
        c.rxlevAccessMin = (uint8_t)br.get(4);
        c.accessParam = (uint8_t)br.get(4);
        c.radioDlTimeout = (uint8_t)br.get(4);
        bool cck = br.bit();
        uint16_t v16 = (uint16_t)br.get(16);
        c.hasCck = cck;
        c.hasHyperframe = !cck;
        if (cck) { c.cckId = v16; }
        else { c.hyperframe = v16; }
        c.optField = (uint8_t)br.get(2);
        if (c.optField == 3) {
            c.hasExt = true;
            c.authRequired = br.bit();
            c.class1 = br.bit();
            c.class2 = !br.bit();
            c.class3 = !c.class2;
            if (c.class2) { br.get(5); }
            else { br.get(5); }
            c.sdstlAddressing = (uint8_t)br.get(2);
            c.gckSupported = br.bit();
            br.get(2);
            br.get(7);
        }
        else {
            br.get(20); // keep the last extended services seen; the BS alternates option fields
        }
        // D-MLE-SYSINFO
        c.la = (uint16_t)br.get(14);
        c.subscriberClass = (uint16_t)br.get(16);
        c.bsServices = (uint16_t)br.get(12);
        if (br.err) { return; }

        c.duplexKnown = carrierFreqs(c.band, c.mainCarrier, c.offsetIdx, c.duplexIdx, c.reverse, c.dlHz, c.ulHz);
        bool first = !c.haveSysinfo;
        c.haveSysinfo = true;
        if (first || prev.mainCarrier != c.mainCarrier || prev.la != c.la || prev.duplexIdx != c.duplexIdx || prev.bsServices != c.bsServices) {
            std::string ul = c.duplexKnown ? fmt("%.4f MHz", c.ulHz / 1e6) : fmt("unknown (duplex index %d not in table)", c.duplexIdx);
            m.addLog(Layer::Mac, 0, fmt("SYSINFO: carrier %u (DL %.4f MHz, UL %s), LA %u, services 0x%03X",
                c.mainCarrier, c.dlHz / 1e6, ul.c_str(), c.la, c.bsServices));
        }
        (void)t;
    }

    void Protocol::accessDefine(BitReader& br) {
        br.get(1);
        br.get(2);
        br.skip(4 + 4 + 4 + 1 + 4 + 3);
        int opt = (int)br.get(2);
        if (opt == 1) { br.skip(16); }
        else if (opt == 2) { br.skip(24); }
        br.skip(3);
    }

    // ---- LLC ----

    void Protocol::deliver(const uint8_t* b, int len, const SduCtx& ctx) {
        if (ctx.enc) {
            auto& c = m.cell;
            bool haveParams = c.haveSysinfo && c.hasHyperframe;
            if (cipher && cipher->active() && haveParams) {
                std::vector<uint8_t> sdu(b, b + len);
                int skip = ctx.blk == 2 ? 216 : 0;
                cipher->decryptSdu(sdu.data(), len, ctx.t.tn, ctx.t.fn, ctx.t.mn, c.hyperframe, c.mainCarrier, c.la, c.colourCode, skip);
                llc(sdu.data(), len, ctx);
                return;
            }
            const char* why = !cipher || !cipher->active() ? "no key set" : "no hyperframe/SYSINFO yet";
            m.addLog(Layer::Mac, ctx.ssi, fmt("Encrypted TM-SDU (%d bits) to %s, mode %d, not decrypted (%s)", len, fmtSsi(ctx.ssi).c_str(), ctx.enc, why));
            return;
        }
        llc(b, len, ctx);
    }

    void Protocol::llc(const uint8_t* b, int len, const SduCtx& ctx) {
        BitReader br(b, len);
        int t = (int)br.get(4);
        if (t >= 8) {
            static const char* names[] = { "AL-SETUP", "AL-DATA/AL-FINAL", "AL-UDATA/AL-UFINAL", "AL-ACK/AL-RNR", "AL-RECONNECT", "supplementary LLC PDU", "layer 2 signalling PDU", "AL-DISC" };
            m.addLog(Layer::Llc, ctx.ssi, fmt("%s (advanced link, not decoded)", names[t - 8]));
            return;
        }
        bool fcs = t & 4;
        switch (t & 3) {
        case 0: br.get(2); break; // BL-ADATA: N(R), N(S)
        case 1: br.get(1); break; // BL-DATA: N(S)
        case 2: break;            // BL-UDATA
        case 3: br.get(1); break; // BL-ACK: N(R)
        }
        if (fcs) { br.end = std::max(br.pos, br.end - 32); }
        if (br.left() < 3) { return; } // BL-ACK without payload
        mle(br, ctx);
    }

    void Protocol::mle(BitReader& br, const SduCtx& ctx) {
        int pd = (int)br.get(3);
        switch (pd) {
        case 1: mm(br, ctx); break;
        case 2: cmce(br, ctx); break;
        case 4: {
            static const char* n[] = { "SN-ACTIVATE PDP ACCEPT", "SN-DEACTIVATE PDP ACCEPT", "SN-DEACTIVATE PDP DEMAND", "SN-ACTIVATE PDP REJECT",
                                       "SN-UNITDATA", "SN-DATA", "SN-DATA TRANSMIT REQUEST", "SN-DATA TRANSMIT RESPONSE", "SN-END OF DATA",
                                       "SN-RECONNECT", "SN-PAGE REQUEST", "SN-NOT SUPPORTED", "SN-DATA PRIORITY", "SN-MODIFY", "reserved", "reserved" };
            int st = (int)br.get(4);
            m.addLog(Layer::Sndcp, ctx.ssi, fmt("%s to %s (%d bits)", n[st], fmtSsi(ctx.ssi).c_str(), br.left()));
            break;
        }
        case 5: mleProto(br, ctx); break;
        case 6: m.addLog(Layer::Mle, ctx.ssi, "TETRA management entity PDU"); break;
        default: m.addLog(Layer::Mle, ctx.ssi, fmt("MLE protocol discriminator %d (%d bits)", pd, br.left())); break;
        }
    }

    // ---- MLE ----

    // Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant's algorithm; no OS time functions)
    static int64_t daysFromCivil(int64_t y, int m, int d) {
        y -= m <= 2;
        int64_t era = (y >= 0 ? y : y - 399) / 400;
        int64_t yoe = y - era * 400;
        int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + doe - 719468;
    }

    static void civilFromDays(int64_t z, int& y, int& m, int& d) {
        z += 719468;
        int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        int64_t doe = z - era * 146097;
        int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        int64_t mp = (5 * doy + 2) / 153;
        d = (int)(doy - (153 * mp + 2) / 5 + 1);
        m = (int)(mp < 10 ? mp + 3 : mp - 9);
        y = (int)(yoe + era * 400 + (m <= 2));
    }

    // TETRA network time: 24-bit UTC in 2 s units since the start of the year, sign, 15-minute local offset, year since 2000
    static std::string netTime(uint64_t v) {
        uint32_t utc2s = (uint32_t)(v >> 24);
        bool neg = (v >> 23) & 1;
        int off = (int)((v >> 17) & 0x3F);
        int year = 2000 + (int)((v >> 11) & 0x3F);
        int64_t secs = daysFromCivil(year, 1, 1) * 86400 + (int64_t)utc2s * 2;
        int64_t days = secs / 86400, rem = secs % 86400;
        int y, mo, d;
        civilFromDays(days, y, mo, d);
        return fmt("%04d-%02d-%02d %02d:%02d:%02d UTC, local %c%02d:%02d", y, mo, d, (int)(rem / 3600), (int)(rem / 60 % 60), (int)(rem % 60),
            neg ? '-' : '+', off * 15 / 60, off * 15 % 60);
    }

    void Protocol::mleProto(BitReader& br, const SduCtx& ctx) {
        int t = (int)br.get(3);
        static const char* names[] = { "D-NEW-CELL", "D-PREPARE-FAIL", "D-NWRK-BROADCAST", "D-NWRK-BROADCAST-EXT", "D-RESTORE-ACK", "D-RESTORE-FAIL", "D-CHANNEL-RESPONSE", "MLE extension" };
        if (t != 2) {
            m.addLog(Layer::Mle, ctx.ssi, fmt("%s to %s", names[t], fmtSsi(ctx.ssi).c_str()));
            return;
        }
        auto& c = m.cell;
        br.get(16); // cell reselection parameters
        br.get(2);  // cell load
        bool o = br.bit();
        uint64_t v;
        std::string desc = "D-NWRK-BROADCAST";
        if (br.opt(o, 48, v)) {
            c.haveNetTime = true;
            c.netTime = netTime(v);
            desc += ": time " + c.netTime;
        }
        std::vector<Neighbour> nb;
        if (br.opt(o, 3, v)) {
            int n = (int)v;
            for (int i = 0; i < n && !br.err; i++) {
                Neighbour x;
                x.id = (int)br.get(5);
                br.get(2);
                br.get(1);
                br.get(2);
                x.carrier = (int)br.get(12);
                bool no = br.bit();
                uint64_t e;
                if (br.opt(no, 10, e)) {
                    x.band = (int)(e >> 6);
                    x.offset = (int)((e >> 4) & 3);
                }
                br.opt(no, 10, e);
                br.opt(no, 14, e);
                if (br.opt(no, 14, e)) {
                    x.la = (uint16_t)e;
                    x.hasLa = true;
                }
                br.opt(no, 3, e);
                br.opt(no, 4, e);
                br.opt(no, 16, e);
                br.opt(no, 12, e);
                br.opt(no, 5, e);
                br.opt(no, 6, e);
                if (!br.err) { nb.push_back(x); }
            }
            desc += fmt(", %d neighbour cell(s)", (int)nb.size());
        }
        c.neighbours = nb;
        auto now = std::chrono::system_clock::now();
        if (now - c.lastNwrk > std::chrono::seconds(30)) {
            m.addLog(Layer::Mle, ctx.ssi, desc);
            c.lastNwrk = now;
        }
    }

    // ---- MM ----

    std::string Protocol::groupList(BitReader& br, int count) {
        std::string out;
        for (int i = 0; i < count && !br.err; i++) {
            bool detach = br.bit();
            if (!detach) { br.get(2); br.get(3); }
            else { br.get(2); }
            int at = (int)br.get(2);
            uint32_t g = 0;
            if (at == 0 || at == 2) { g = (uint32_t)br.get(24); }
            else if (at == 1) { g = (uint32_t)br.get(24); br.get(24); }
            else { g = (uint32_t)br.get(24); br.get(24); br.get(24); }
            if (!out.empty()) { out += ", "; }
            out += (detach ? "-" : "+") + fmtSsi(g);
        }
        return out;
    }

    // Walks the type-3/4 elements of an MM PDU looking for group identity lists.
    void Protocol::scanMmElements(BitReader& br, std::string& out) {
        for (int guard = 0; guard < 8 && br.left() > 16 && br.bit(); guard++) {
            int id = (int)br.get(4);
            int len = (int)br.get(11);
            int start = br.pos;
            if (len > br.left()) { return; }
            if (id == 7) { // group identity downlink (type 4)
                int n = (int)br.get(6);
                std::string g = groupList(br, n);
                if (!g.empty()) { out += " groups " + g; }
            }
            else if (id == 5) { // group identity location accept (type 3)
                br.get(1);
                br.get(1);
                if (br.bit()) { scanMmElements(br, out); }
            }
            br.pos = start + len;
        }
    }

    void Protocol::mm(BitReader& br, const SduCtx& ctx) {
        int t = (int)br.get(4);
        static const char* names[] = { "D-OTAR", "D-AUTHENTICATION", "D-CK CHANGE DEMAND", "D-DISABLE", "D-ENABLE", "D-LOCATION UPDATE ACCEPT",
                                       "D-LOCATION UPDATE COMMAND", "D-LOCATION UPDATE REJECT", "reserved", "D-LOCATION UPDATE PROCEEDING",
                                       "D-ATTACH/DETACH GROUP IDENTITY", "D-ATTACH/DETACH GROUP IDENTITY ACK", "D-MM STATUS", "reserved", "reserved",
                                       "MM FUNCTION NOT SUPPORTED" };
        std::string s = fmt("%s to %s", names[t], fmtSsi(ctx.ssi).c_str());
        if (t == 5) {
            static const char* lu[] = { "roaming", "temporary registration", "periodic", "ITSI attach", "call restoration roaming", "migrating", "demand", "disabled MS" };
            s += fmt(" (%s)", lu[br.get(3)]);
            bool o = br.bit();
            uint64_t v;
            if (br.opt(o, 24, v)) { s += fmt(", assigned SSI %u", (unsigned)v); }
            br.opt(o, 24, v);
            br.opt(o, 16, v);
            br.opt(o, 14, v);
            br.opt(o, 6, v);
            if (o && !br.err) { scanMmElements(br, s); }
        }
        else if (t == 7) {
            br.get(3);
            s += fmt(", cause %u", (unsigned)br.get(5));
        }
        else if (t == 10 || t == 11) {
            br.get(1);
            br.get(1);
            if (t == 10) { br.get(1); }
            if (br.bit()) { scanMmElements(br, s); }
        }
        m.addLog(Layer::Mm, ctx.ssi, s);
    }

    // ---- CMCE ----

    static const char* disconnectCause(int c) {
        static const char* n[] = {
            "not defined", "user requested", "called party busy", "called party not reachable", "called party does not support encryption",
            "congestion", "traffic case not allowed", "incompatible traffic case", "service not available", "pre-emptive use of resource",
            "invalid call identifier", "rejected by called party", "no idle CC entity", "timer expiry", "SwMI requested disconnection",
            "acknowledged service not completed", "unknown TETRA identity", "SS-specific disconnection", "unknown external subscriber",
            "call restoration failed", "called party requires encryption", "concurrent set-up not supported", "called party under same DM-GATE",
        };
        return c < (int)(sizeof(n) / sizeof(n[0])) ? n[c] : "reserved";
    }

    static const char* commTypeName(int c) {
        static const char* n[] = { "individual", "group", "group (acked)", "broadcast" };
        return n[c & 3];
    }

    static const char* txGrantName(int g) {
        static const char* n[] = { "granted", "not granted", "queued", "granted to another user" };
        return n[g & 3];
    }

    // Reads an optional calling/transmitting party (type identifier + SSI [+ extension]).
    static uint32_t readParty(BitReader& br, bool o) {
        uint64_t ti;
        if (!br.opt(o, 2, ti)) { return 0; }
        uint32_t ssi = 0;
        if (ti == 1 || ti == 2) { ssi = (uint32_t)br.get(24); }
        if (ti == 2) { br.get(24); }
        return ssi;
    }

    void Protocol::cmce(BitReader& br, const SduCtx& ctx) {
        int t = (int)br.get(5);
        auto now = std::chrono::system_clock::now();
        std::string to = fmtSsi(ctx.ssi);
        uint64_t v;

        switch (t) {
        case 7: { // D-SETUP
            uint16_t id = (uint16_t)br.get(14);
            br.get(4);
            br.get(1);
            bool duplex = br.bit();
            int bsi = (int)br.get(8);
            int grant = (int)br.get(2);
            br.get(1);
            int prio = (int)br.get(4);
            bool o = br.bit();
            br.opt(o, 6, v);
            br.opt(o, 24, v);
            uint32_t caller = readParty(br, o);
            Call& c = m.upsertCall(id);
            c.dest = ctx.ssi;
            if (caller) { c.caller = caller; }
            c.commType = (uint8_t)(bsi >> 2) & 3;
            c.encrypted = (bsi >> 4) & 1;
            c.duplex = duplex;
            c.priority = (uint8_t)prio;
            c.lastSeen = now;
            if (ctx.ca.present) { c.ts = ctx.ca.firstTs(); }
            if ((grant == 3 || grant == 0) && caller) { c.talker = caller; }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-SETUP call %u to %s from %s: %s, %s, prio %d, transmission %s%s",
                id, to.c_str(), caller ? fmtSsi(caller).c_str() : "?", commTypeName(c.commType), c.encrypted ? "encrypted" : "clear",
                prio, txGrantName(grant), c.ts ? fmt(", TS%d", c.ts).c_str() : ""));
            break;
        }
        case 2: { // D-CONNECT
            uint16_t id = (uint16_t)br.get(14);
            br.get(4);
            br.get(1);
            br.get(1);
            int grant = (int)br.get(2);
            Call& c = m.upsertCall(id);
            c.state = Call::Active;
            c.lastSeen = now;
            if (ctx.ca.present) { c.ts = ctx.ca.firstTs(); }
            if (grant == 0) { c.talker = ctx.ssi; }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-CONNECT call %u to %s, transmission %s%s", id, to.c_str(), txGrantName(grant),
                c.ts ? fmt(", TS%d", c.ts).c_str() : ""));
            break;
        }
        case 3: { // D-CONNECT ACKNOWLEDGE
            uint16_t id = (uint16_t)br.get(14);
            Call& c = m.upsertCall(id);
            c.state = Call::Active;
            c.lastSeen = now;
            if (ctx.ca.present) { c.ts = ctx.ca.firstTs(); }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-CONNECT-ACK call %u to %s", id, to.c_str()));
            break;
        }
        case 11: { // D-TX-GRANTED
            uint16_t id = (uint16_t)br.get(14);
            int grant = (int)br.get(2);
            br.get(1);
            bool encCtl = br.bit();
            br.get(1);
            bool o = br.bit();
            br.opt(o, 6, v);
            uint32_t party = readParty(br, o);
            Call& c = m.upsertCall(id);
            if (c.dest == 0) { c.dest = ctx.ssi; }
            c.state = Call::Active;
            c.lastSeen = now;
            if (ctx.ca.present) { c.ts = ctx.ca.firstTs(); }
            if (grant == 0) { c.talker = ctx.ssi; }
            else if (grant == 3 && party) { c.talker = party; }
            if (encCtl) { c.encrypted = true; }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-TX-GRANTED call %u to %s: %s%s", id, to.c_str(), txGrantName(grant),
                party ? fmt(", talker %s", fmtSsi(party).c_str()).c_str() : ""));
            break;
        }
        case 9: { // D-TX-CEASED
            uint16_t id = (uint16_t)br.get(14);
            if (Call* c = m.findCall(id)) {
                c->talker = 0;
                c->lastSeen = now;
            }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-TX-CEASED call %u", id));
            break;
        }
        case 6: case 4: { // D-RELEASE, D-DISCONNECT
            uint16_t id = (uint16_t)br.get(14);
            int cause = (int)br.get(5);
            if (Call* c = m.findCall(id)) {
                c->state = Call::Ended;
                c->talker = 0;
                c->end = now;
                c->endReason = disconnectCause(cause);
            }
            m.addLog(Layer::Cmce, ctx.ssi, fmt("%s call %u to %s: %s", t == 6 ? "D-RELEASE" : "D-DISCONNECT", id, to.c_str(), disconnectCause(cause)));
            break;
        }
        case 0: case 1: { // D-ALERT, D-CALL-PROCEEDING
            uint16_t id = (uint16_t)br.get(14);
            Call& c = m.upsertCall(id);
            c.lastSeen = now;
            m.addLog(Layer::Cmce, ctx.ssi, fmt("%s call %u to %s", t == 0 ? "D-ALERT" : "D-CALL-PROCEEDING", id, to.c_str()));
            break;
        }
        case 12: case 13: case 10: { // D-TX-WAIT, D-TX-INTERRUPT, D-TX-CONTINUE
            uint16_t id = (uint16_t)br.get(14);
            const char* n = t == 12 ? "D-TX-WAIT" : t == 13 ? "D-TX-INTERRUPT" : "D-TX-CONTINUE";
            m.addLog(Layer::Cmce, ctx.ssi, fmt("%s call %u", n, id));
            break;
        }
        case 5: { // D-INFO
            uint16_t id = (uint16_t)br.get(14);
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-INFO call %u to %s", id, to.c_str()));
            break;
        }
        case 15: { // D-SDS-DATA
            int ti = (int)br.get(2);
            uint32_t from = 0;
            if (ti == 1 || ti == 2) { from = (uint32_t)br.get(24); }
            if (ti == 2) { br.get(24); }
            int sdti = (int)br.get(2);
            sdsPayload(sdti, br, from, ctx.ssi);
            break;
        }
        case 8: { // D-STATUS
            int ti = (int)br.get(2);
            uint32_t from = 0;
            if (ti == 1 || ti == 2) { from = (uint32_t)br.get(24); }
            if (ti == 2) { br.get(24); }
            uint16_t st = (uint16_t)br.get(16);
            Sds s;
            s.wall = now;
            s.from = from;
            s.to = ctx.ssi;
            s.kind = "Status";
            s.text = fmt("status %u (0x%04X)", st, st);
            m.sds.push_back(s);
            m.addLog(Layer::Sds, ctx.ssi, fmt("D-STATUS from %s to %s: %u", fmtSsi(from).c_str(), to.c_str(), st));
            break;
        }
        case 16:
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-FACILITY to %s", to.c_str()));
            break;
        case 14:
            m.addLog(Layer::Cmce, ctx.ssi, fmt("D-CALL-RESTORE to %s", to.c_str()));
            break;
        default:
            m.addLog(Layer::Cmce, ctx.ssi, fmt("CMCE PDU type %d to %s", t, to.c_str()));
            break;
        }
        while (m.sds.size() > 500) { m.sds.pop_front(); }
    }

    // ---- SDS ----

    static std::string latin1ToUtf8(const std::vector<uint8_t>& b, size_t from) {
        std::string s;
        for (size_t i = from; i < b.size(); i++) {
            uint8_t c = b[i];
            if (c < 0x20 && c != '\n') { s += '.'; }
            else if (c < 0x80) { s += (char)c; }
            else {
                s += (char)(0xC0 | (c >> 6));
                s += (char)(0x80 | (c & 0x3F));
            }
        }
        return s;
    }

    static std::string ucs2ToUtf8(const std::vector<uint8_t>& b, size_t from) {
        std::string s;
        for (size_t i = from; i + 1 < b.size(); i += 2) {
            uint32_t u = ((uint32_t)b[i] << 8) | b[i + 1];
            if (u < 0x80) { s += (char)u; }
            else if (u < 0x800) {
                s += (char)(0xC0 | (u >> 6));
                s += (char)(0x80 | (u & 0x3F));
            }
            else {
                s += (char)(0xE0 | (u >> 12));
                s += (char)(0x80 | ((u >> 6) & 0x3F));
                s += (char)(0x80 | (u & 0x3F));
            }
        }
        return s;
    }

    static std::string gsm7ToUtf8(const std::vector<uint8_t>& b, size_t from, int nbits) {
        std::string s;
        int total = nbits - (int)from * 8;
        for (int i = 0; i + 7 <= total; i += 7) {
            int c = 0;
            for (int k = 0; k < 7; k++) {
                int bit = (int)from * 8 + i + k;
                c = (c << 1) | ((b[bit / 8] >> (7 - bit % 8)) & 1);
            }
            s += (c >= 0x20 && c < 0x7F) ? (char)c : '.';
        }
        return s;
    }

    static std::string hexOf(const std::vector<uint8_t>& b) {
        std::string s;
        char h[4];
        for (auto x : b) {
            snprintf(h, sizeof(h), "%02X ", x);
            s += h;
        }
        if (!s.empty()) { s.pop_back(); }
        return s;
    }

    static std::string decodeText(const std::vector<uint8_t>& b, size_t at, int nbits) {
        if (at >= b.size()) { return ""; }
        int tcs = b[at] & 0x7F;
        bool ts = b[at] & 0x80;
        size_t start = at + 1 + (ts ? 3 : 0);
        if (tcs == 0) { return gsm7ToUtf8(b, start, nbits); }
        if (tcs == 0x1A) { return ucs2ToUtf8(b, start); }
        return latin1ToUtf8(b, start);
    }

    void addSds(Model& m, int udType, const std::vector<uint8_t>& raw, int nbits, uint32_t from, uint32_t to, const char* pdu) {
        Sds s;
        s.wall = std::chrono::system_clock::now();
        s.from = from;
        s.to = to;
        s.raw = raw;
        s.rawBits = nbits;
        s.kind = fmt("SDS-%d", udType);
        s.text = hexOf(raw);
        if (udType == 4 && !raw.empty()) {
            uint8_t pid = raw[0];
            switch (pid) {
            case 0x02: case 0x09: // simple (immediate) text messaging
                s.kind = "Text";
                s.text = decodeText(raw, 1, nbits);
                break;
            case 0x82: case 0x89: { // SDS-TL text messaging
                int mt = raw.size() > 1 ? raw[1] >> 4 : -1;
                if (mt == 0 && raw.size() > 3) {
                    bool sfc = raw[1] & 1;
                    s.kind = "Text";
                    s.text = sfc ? hexOf(raw) : decodeText(raw, 3, nbits);
                }
                else if (mt == 1 && raw.size() > 3) {
                    s.kind = "Report";
                    s.text = fmt("delivery status 0x%02X for message %u", raw[2], raw[3]);
                }
                else {
                    s.kind = "SDS-TL";
                }
                break;
            }
            case 0x0A: case 0x8A:
                s.kind = "LIP";
                break;
            default:
                s.text = fmt("PID 0x%02X: ", pid) + hexOf(raw);
                break;
            }
        }
        m.addLog(Layer::Sds, to, fmt("%s %s from %s to %s: %s", pdu, s.kind.c_str(), fmtSsi(from).c_str(), fmtSsi(to).c_str(), s.text.c_str()));
        m.sds.push_back(std::move(s));
        while (m.sds.size() > 500) { m.sds.pop_front(); }
    }

    void Protocol::sdsPayload(int sdti, BitReader& br, uint32_t from, uint32_t to) {
        int n;
        if (sdti < 3) {
            static const int sz[] = { 16, 32, 64 };
            n = sz[sdti];
        }
        else {
            n = (int)br.get(11);
        }
        n = std::min(n, br.left());
        addSds(m, sdti + 1, br.bytes(n), n, from, to, "D-SDS-DATA");
    }

}
