#include "dv.h"
#include "dv_tables.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dv {

    const char* modeName(Mode m) {
        switch (m) {
        case Mode::DMR: return "DMR";
        case Mode::YSF: return "YSF";
        case Mode::DSTAR: return "D-STAR";
        }
        return "";
    }

    // ---------------------------------------------------------------- model

    void DvModel::clear() {
        locked = false;
        colourCode = -1;
        ysfMode.clear();
        audioSlot = 0;
        memset(ribbon, 0, sizeof(ribbon));
        ribbonHead[0] = ribbonHead[1] = 0;
        memset(eye, 0, sizeof(eye));
        eyePos = 0;
        offsetHz = 0;
        syncs = frames = fecFrames = headerOk = headerBad = 0;
        heard.clear();
        log.clear();
        logSerial++;
    }

    void DvModel::addLog(const std::string& s) {
        log.push_back({ std::chrono::system_clock::now(), s });
        if (log.size() > 2000) { log.pop_front(); }
        logSerial++;
    }

    void DvModel::push(int row, Act a) {
        ribbonHead[row] = (ribbonHead[row] + 1) % RIBBON;
        ribbon[row][ribbonHead[row]] = a;
    }

    // ---------------------------------------------------------------- shared coding helpers

    namespace {

        // portable popcount (MSVC has no popcount; std::popcount needs C++20)
        inline int popcount(uint32_t v) {
            v = v - ((v >> 1) & 0x55555555u);
            v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
            return (int)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
        }

        // Golay(24,12) as used by YSF: 12 data bits | 11 parity bits (g = 0xC75) | even overall parity
        uint32_t golay24Encode(uint32_t d) {
            uint32_t r = d << 11;
            for (int i = 22; i >= 11; i--) { if (r >> i & 1) { r ^= 0xC75u << (i - 11); } }
            uint32_t c = d << 11 | r;
            return c << 1 | (uint32_t)(popcount(c) & 1);
        }

        // Nearest-codeword decode; returns the corrected error count, -1 if more than maxErr
        int golay24Decode(uint32_t w, uint32_t& data, int maxErr = 3) {
            static std::vector<uint32_t> cw;
            if (cw.empty()) { for (uint32_t d = 0; d < 4096; d++) { cw.push_back(golay24Encode(d)); } }
            int best = 99;
            for (uint32_t d = 0; d < 4096; d++) {
                int e = popcount(cw[d] ^ w);
                if (e < best) { best = e; data = d; }
            }
            return best <= maxErr ? best : -1;
        }

        // DMR slot type, Golay(20,8): the (24,12) code shortened by four leading zero data bits
        int golay2087Decode(uint32_t w, uint32_t& data) {
            static std::vector<uint32_t> cw;
            if (cw.empty()) { for (uint32_t d = 0; d < 256; d++) { cw.push_back(golay24Encode(d) & 0xFFFFF); } }
            int best = 99;
            for (uint32_t d = 0; d < 256; d++) {
                int e = popcount(cw[d] ^ w);
                if (e < best) { best = e; data = d; }
            }
            return best <= 3 ? best : -1;
        }

        int crc16ysf(const uint8_t* b, int n) {
            uint32_t crc = 0;
            for (int i = 0; i < n; i++) {
                crc = ((crc << 1) | (b[i] & 1)) & 0x1ffff;
                if (crc & 0x10000) { crc = (crc & 0xffff) ^ 0x1021; }
            }
            return (int)((crc ^ 0xffff) & 0xffff);
        }

        // K=5 rate-1/2 convolutional code of YSF (g1 = 1+D^3+D^4, g2 = 1+D+D^2+D^4), hard Viterbi
        int viterbiK5(const uint8_t* in, int nOut, uint8_t* out) {
            const int INF = 1 << 28;
            int pm[16], npm[16];
            std::vector<uint8_t> bp((size_t)nOut * 16);
            for (int s = 0; s < 16; s++) { pm[s] = s ? INF : 0; }
            for (int t = 0; t < nOut; t++) {
                for (int s = 0; s < 16; s++) { npm[s] = INF; }
                for (int s = 0; s < 16; s++) {
                    if (pm[s] >= INF) { continue; }
                    int d1 = s >> 3 & 1, d2 = s >> 2 & 1, d3 = s >> 1 & 1, d4 = s & 1;
                    for (int d = 0; d < 2; d++) {
                        int g1 = d ^ d3 ^ d4, g2 = d ^ d1 ^ d2 ^ d4, ns = d << 3 | s >> 1;
                        int mt = pm[s] + (g1 != in[2 * t]) + (g2 != in[2 * t + 1]);
                        if (mt < npm[ns]) { npm[ns] = mt; bp[(size_t)t * 16 + ns] = (uint8_t)(s << 1 | d); }
                    }
                }
                memcpy(pm, npm, sizeof pm);
            }
            int s = (int)(std::min_element(pm, pm + 16) - pm), best = pm[s];
            for (int t = nOut - 1; t >= 0; t--) {
                uint8_t b = bp[(size_t)t * 16 + s];
                out[t] = b & 1;
                s = b >> 1;
            }
            return best;
        }

        // YSF whitening sequence (9-bit LFSR, seed 0x1C9)
        const uint8_t* pn9() {
            static uint8_t pn[512];
            static bool init = false;
            if (!init) {
                int l = 0x1c9;
                for (int i = 0; i < 512; i++) { pn[i] = l & 1; int b = ((l >> 4) ^ l) & 1; l = (l >> 1) | (b << 8); }
                init = true;
            }
            return pn;
        }

        // GF(256) with x^8+x^4+x^3+x^2+1, for DMR's RS(12,9) LC check
        uint8_t gfMul(uint8_t a, uint8_t b) {
            static uint8_t lg[256], ex[512];
            static bool init = false;
            if (!init) {
                int x = 1;
                for (int i = 0; i < 255; i++) { ex[i] = (uint8_t)x; lg[x] = (uint8_t)i; x <<= 1; if (x & 0x100) { x ^= 0x11D; } }
                for (int i = 255; i < 512; i++) { ex[i] = ex[i - 255]; }
                init = true;
            }
            return a && b ? ex[lg[a] + lg[b]] : 0;
        }

        // RS(12,9) parity of the 9 LC bytes, g(x) = (x+a)(x+a^2)(x+a^3) = x^3 + 14x^2 + 56x + 64
        void rs129(const uint8_t* msg, uint8_t par[3]) {
            static const uint8_t G[3] = { 64, 56, 14 };
            par[0] = par[1] = par[2] = 0;
            for (int i = 0; i < 9; i++) {
                uint8_t fb = msg[i] ^ par[2];
                par[2] = par[1] ^ gfMul(G[2], fb);
                par[1] = par[0] ^ gfMul(G[1], fb);
                par[0] = gfMul(G[0], fb);
            }
        }

        // D-STAR header check: CRC-16/X.25 (reflected CCITT, init and final XOR 0xFFFF), sent low byte first
        uint16_t crcX25(const uint8_t* b, int n) {
            uint16_t c = 0xFFFF;
            for (int i = 0; i < n; i++) {
                c ^= b[i];
                for (int k = 0; k < 8; k++) { c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1); }
            }
            return (uint16_t)~c;
        }

        std::string trimmed(const char* s, int n) {
            std::string r;
            for (int i = 0; i < n; i++) { char c = s[i]; r += (c >= 0x20 && c < 0x7F) ? c : ' '; }
            while (!r.empty() && r.back() == ' ') { r.pop_back(); }
            while (!r.empty() && r.front() == ' ') { r.erase(r.begin()); }
            return r;
        }

        // C4FM levels of the dibit values 0..3 (00 -> +1, 01 -> +3, 10 -> -1, 11 -> -3)
        const int LEVEL[4] = { +1, +3, -1, -3 };
        inline uint8_t sliceLevel(float x) { return x >= 0 ? (x > 2 ? 1 : 0) : (x < -2 ? 3 : 2); }

        // DMR BS voice sync 755FD7DF75F7 as dibits (BS data sync is its exact level inverse)
        const uint8_t DMR_SYNC[24] = { 1,3,1,1,1,1,3,3,3,1,1,3,3,1,3,3,1,3,1,1,3,3,1,3 };
        // YSF sync D471C9634D as dibits
        const uint8_t YSF_SYNC[20] = { 3,1,1,0,1,3,0,1,3,0,2,1,1,2,0,3,1,0,3,1 };
        const uint32_t DSTAR_SYNC = 0xAAB468, DSTAR_END = 0xAAAAAA;

        const int DMR_BURST = 144;   // symbols between bursts (both slots), sync to sync
        const int YSF_FRAME = 480;
        const int DS_FRAME = 96, DS_SUPER = 21;

    }

    // ---------------------------------------------------------------- decoder state

    struct DvDecoder::Impl {
        DvModel& m;
        DvDecoder& o;
        Fsk4Demod fsk;
        GmskDemod gmsk;
        Vocoder voc[2];

        // demodulated stream: 4FSK symbol values or GMSK soft bits, sv[i] is absolute index base+i
        std::vector<float> sv;
        std::vector<uint8_t> scratch;
        int64_t base = 0;
        int64_t scan = 0;            // next position to search for sync
        int64_t sinceSync = 1 << 30; // symbols since the last sync
        float frameOut[160];
        std::vector<float>* audio = nullptr;

        // ---- DMR
        struct Slot {
            int vIdx = -1;                 // burst A..F index while in a voice superframe, -1 otherwise
            int heard = -1;                // index into m.heard of the running call
        } slot[2];
        bool dmrGrid = false;
        int64_t dmrNext = 0;               // sync position of the next burst
        int dmrNoSync = 0;                 // bursts since the last sync on the grid
        int64_t dmrRef = 0;                // a burst whose slot is known, for the slot parity
        int dmrRefSlot = 0, dmrVotes = 0;
        bool dmrSlotInit = false;
        bool dmrInv = false;
        int dmrLastSyncKind[2] = { 0, 0 }; // +1 voice, -1 data, 0 none, per slot
        float lvA = 1, lvB = 0;            // level fit from the last sync: value = A * level + B

        // ---- YSF
        int64_t ysfExpect = -1;            // next frame position while tracking
        int64_t ysfLast = -1;              // last frame handled
        int ysfMiss = 0, ysfLastDt = -1, ysfLastFi = -1;
        int ysfHeard = -1;

        // ---- D-STAR
        bool dsTx = false, dsInv = false;
        int64_t dsSync = 0;                // slow-data position of the current superframe's sync
        int dsK = 0, dsMissed = 0;
        uint8_t dsSlow[60];
        int dsHeard = -1;
        char dsText[21];

        Impl(DvModel& mm, DvDecoder& oo) : m(mm), o(oo) { reset(); }

        void reset() {
            fsk.reset();
            gmsk.reset();
            fsk.symVals.clear();
            gmsk.symVals.clear();
            voc[0].reset();
            voc[1].reset();
            sv.clear();
            base = scan = 0;
            sinceSync = 1 << 30;
            slot[0] = slot[1] = Slot();
            dmrGrid = false;
            dmrNoSync = 0;
            dmrVotes = 0;
            dmrSlotInit = false;
            dmrInv = false;
            dmrLastSyncKind[0] = dmrLastSyncKind[1] = 0;
            lvA = 1;
            lvB = 0;
            ysfExpect = ysfLast = -1;
            ysfMiss = 0;
            ysfLastDt = ysfLastFi = -1;
            ysfHeard = -1;
            dsTx = dsInv = false;
            dsK = dsMissed = 0;
            dsHeard = -1;
            memset(dsText, 0, sizeof(dsText));
        }

        float V(int64_t i) const { return sv[(size_t)(i - base)]; }
        int64_t end() const { return base + (int64_t)sv.size(); }

        void trim(int64_t keepFrom) {
            int64_t drop = keepFrom - base;
            if (drop > 16384) {
                sv.erase(sv.begin(), sv.begin() + drop);
                base += drop;
            }
        }

        // normalised correlation of the stream at S with a level template (sign gives the polarity)
        double corr(int64_t S, const uint8_t* sync, int n) const {
            double vl = 0, vv = 0, ll = 0;
            for (int k = 0; k < n; k++) {
                double v = V(S + k), l = LEVEL[sync[k]];
                vl += v * l; vv += v * v; ll += l * l;
            }
            return vv > 0 ? vl / std::sqrt(vv * ll) : 0.0;
        }

        // least-squares fit value = a * level + b over a known sync, for slicing the frame around it
        void fitLevels(int64_t S, const uint8_t* sync, int n, float sign) {
            double sl = 0, sv2 = 0, sll = 0, slv = 0;
            for (int k = 0; k < n; k++) {
                double l = sign * LEVEL[sync[k]], v = V(S + k);
                sl += l; sv2 += v; sll += l * l; slv += l * v;
            }
            double a = (n * slv - sl * sv2) / (n * sll - sl * sl), b = (sv2 - a * sl) / n;
            if (a > 1e-3) { lvA = (float)a; lvB = (float)b; }
        }

        // slice n symbols from S with the current level fit; also feeds the eye display
        void slice(int64_t S, int n, uint8_t* out, bool invert, std::vector<float>& eye) {
            for (int k = 0; k < n; k++) {
                float x = (V(S + k) - lvB) / lvA;
                if (invert) { x = -x; }
                out[k] = sliceLevel(x);
                eye.push_back(x);
            }
        }

        void pushEye(const std::vector<float>& e) {
            for (float x : e) { m.eye[m.eyePos] = x; m.eyePos = (m.eyePos + 1) % DvModel::EYE; }
        }

        void emit(int audioSlot) {
            if (!audio) { return; }
            bool on = o.audioSel >= 0;
            int sel = o.audioSel.load();
            if (o.mode_ == Mode::DMR) { on = on && audioSlot == (sel > 0 ? sel : m.audioSlot); }
            if (on) { audio->insert(audio->end(), frameOut, frameOut + 160); }
        }

        void voiceStats(const char* bits, int n, int e0, int e1, int heardIdx) {
            m.frames++;
            bool fec = e0 + e1 > 0;
            if (fec) { m.fecFrames++; }
            if (heardIdx >= 0 && heardIdx < (int)m.heard.size()) {
                auto& h = m.heard[heardIdx];
                h.frames++;
                if (fec) { h.fecFrames++; }
                h.last = std::chrono::system_clock::now();
            }
            if (o.onVoiceFrame) { o.onVoiceFrame(bits, n, e0, e1); }
        }

        int startHeard(int slotNo, const std::string& kind) {
            Heard h;
            h.start = h.last = std::chrono::system_clock::now();
            h.slot = slotNo;
            h.kind = kind;
            m.heard.push_back(h);
            if (m.heard.size() > 300) {
                m.heard.erase(m.heard.begin());
                for (auto& s : slot) { if (s.heard >= 0) { s.heard--; } }
                if (ysfHeard >= 0) { ysfHeard--; }
                if (dsHeard >= 0) { dsHeard--; }
            }
            return (int)m.heard.size() - 1;
        }

        void endHeard(int& idx) {
            if (idx >= 0 && idx < (int)m.heard.size()) { m.heard[idx].active = false; }
            idx = -1;
        }

        // ================================================================ DMR

        // Full link control (voice LC header / terminator): BPTC(196,96) deinterleave and extract,
        // then the RS(12,9) check with the burst type's mask. d = 144 dibits from the CACH start.
        bool dmrFullLc(const uint8_t* d, uint8_t mask, uint8_t lc[12]) {
            uint8_t raw[196], di[196], bits[96];
            int k = 0;
            for (int i = 12; i <= 60; i++) { raw[k++] = d[i] >> 1; raw[k++] = d[i] & 1; }
            for (int i = 95; i <= 143; i++) { raw[k++] = d[i] >> 1; raw[k++] = d[i] & 1; }
            for (int a = 0; a < 196; a++) { di[a] = raw[(a * 181) % 196]; }
            int pos = 0;
            for (int a = 4; a <= 11; a++) { bits[pos++] = di[a]; }
            for (int row = 1; row <= 8; row++) {
                for (int a = row * 15 + 1; a <= row * 15 + 11; a++) { bits[pos++] = di[a]; }
            }
            for (int i = 0; i < 12; i++) {
                uint8_t b = 0;
                for (int j = 0; j < 8; j++) { b = (uint8_t)(b << 1 | bits[i * 8 + j]); }
                lc[i] = b;
            }
            uint8_t par[3];
            rs129(lc, par);
            return (lc[9] ^ mask) == par[2] && (lc[10] ^ mask) == par[1] && (lc[11] ^ mask) == par[0];
        }

        void dmrVoiceBurst(int s, const uint8_t* d) {
            // three AMBE+2 frames: 36 dibits | 18 + [sync/EMB] + 18 | 36
            static const int start[3][2] = { { 12, -1 }, { 48, 90 }, { 108, -1 } };
            for (int f = 0; f < 3; f++) {
                char fr[4][24] = { { 0 } };
                auto put = [&](int at, int cnt, int off) {
                    for (int k = 0; k < cnt; k++) {
                        int dib = d[at + k], i = off + k;
                        fr[rW[i]][rX[i]] = (char)(dib >> 1 & 1);
                        fr[rY[i]][rZ[i]] = (char)(dib & 1);
                    }
                };
                if (f == 1) { put(start[1][0], 18, 0); put(start[1][1], 18, 18); }
                else { put(start[f][0], 36, 0); }
                char params[49];
                int e0 = 0, e1 = 0;
                voc[s].ambe72(fr, frameOut, e0, e1, params);
                voiceStats(params, 49, e0, e1, slot[s].heard);
                emit(s + 1);
            }
        }

        // Returns false when this only repeated the header of the call already open on the slot
        bool dmrStartCall(int s, const std::string& kind, const std::string& from, const std::string& to, bool enc) {
            if (slot[s].heard >= 0) {
                auto& h = m.heard[slot[s].heard];
                if (h.frames == 0 && h.from == from && h.to == to) { return false; }
                endHeard(slot[s].heard);
            }
            voc[s].reset();
            slot[s].heard = startHeard(s + 1, kind);
            auto& h = m.heard[slot[s].heard];
            h.from = from;
            h.to = to;
            h.encrypted = enc;
            if (m.audioSlot == 0) { m.audioSlot = s + 1; }
            return true;
        }

        void dmrEndCall(int s) {
            slot[s].vIdx = -1;
            endHeard(slot[s].heard);
            if (m.audioSlot == s + 1) {
                m.audioSlot = slot[s ^ 1].heard >= 0 ? (s ^ 1) + 1 : 0;
            }
        }

        void dmrBurst(int64_t B) {
            double c = corr(B, DMR_SYNC, 24) * (dmrInv ? -1 : 1);
            int kind = c > 0.7 ? 1 : c < -0.7 ? -1 : 0;   // voice sync, data sync, none (EMB burst)
            if (kind) { fitLevels(B, DMR_SYNC, 24, (float)kind * (dmrInv ? -1.0f : 1.0f)); }

            uint8_t d[144];
            std::vector<float> eye;
            slice(B - 66, 144, d, dmrInv, eye);

            // slot from the CACH TDMA channel bit, checked against the strict burst alternation
            int tc = d[2] >> 1;
            if (!dmrSlotInit) { dmrRef = B; dmrRefSlot = tc; dmrVotes = 0; dmrSlotInit = true; }
            int predicted = (int)(((B - dmrRef) / DMR_BURST + dmrRefSlot) & 1);
            if (tc == predicted) { dmrVotes = std::min(dmrVotes + 1, 8); }
            else if (--dmrVotes < -3) { dmrRef = B; dmrRefSlot = tc; dmrVotes = 0; predicted = tc; }
            int s = predicted;

            // polarity: a slot never carries voice sync in two consecutive bursts (BS data sync is
            // the exact inverse of voice sync, so that pattern means we are reading it upside down)
            std::lock_guard<std::mutex> lck(m.mtx);
            if (kind == 1 && dmrLastSyncKind[s] == 1 && slot[s].vIdx == 0) {
                dmrInv = !dmrInv;
                m.addLog(std::string("DMR: polarity ") + (dmrInv ? "inverted" : "normal"));
                for (int k = 0; k < 2; k++) {
                    if (slot[k].heard >= 0 && slot[k].heard < (int)m.heard.size()) { m.heard.erase(m.heard.begin() + slot[k].heard); }
                    slot[k] = Slot();
                }
                m.audioSlot = 0;
                dmrLastSyncKind[0] = dmrLastSyncKind[1] = 0;
                return;
            }
            pushEye(eye);
            m.offsetHz = fsk.offsetHz();
            if (kind) {
                m.syncs++;
                sinceSync = 0;
                dmrNoSync = 0;
                dmrLastSyncKind[s] = kind;
            }
            else {
                dmrNoSync++;
                dmrLastSyncKind[s] = 0;
            }

            Act act = Act::None;
            if (kind == 1) {
                if (slot[s].heard < 0) {
                    dmrStartCall(s, "voice", "", "", false);
                    m.addLog("DMR slot " + std::to_string(s + 1) + ": voice (late entry)");
                }
                slot[s].vIdx = 0;
                dmrVoiceBurst(s, d);
                act = Act::Voice;
            }
            else if (kind == -1) {
                uint32_t w = 0, data = 0;
                for (int i = 61; i <= 65; i++) { w = w << 2 | d[i]; }
                for (int i = 90; i <= 94; i++) { w = w << 2 | d[i]; }
                int dt = -1;
                if (golay2087Decode(w, data) >= 0) {
                    m.colourCode = (int)(data >> 4);
                    dt = (int)(data & 0xF);
                }
                if (slot[s].vIdx >= 0 && dt != 1) { slot[s].vIdx = -1; }
                act = dt == 9 ? Act::Idle : dt < 0 ? Act::Error : Act::Data;
                if (dt == 1 || dt == 2) {
                    uint8_t lc[12];
                    bool ok = dmrFullLc(d, dt == 1 ? 0x96 : 0x99, lc);
                    act = ok ? Act::Header : Act::Error;
                    if (ok) {
                        m.headerOk++;
                        int flco = lc[0] & 0x3F;
                        bool enc = (lc[2] >> 6) & 1;
                        uint32_t dst = (uint32_t)lc[3] << 16 | lc[4] << 8 | lc[5], src = (uint32_t)lc[6] << 16 | lc[7] << 8 | lc[8];
                        std::string to = (flco == 0 ? "TG " : "") + std::to_string(dst), from = std::to_string(src);
                        const char* kindName = flco == 0 ? "group" : flco == 3 ? "private" : "other";
                        if (dt == 1) {
                            if (dmrStartCall(s, kindName, from, to, enc)) {
                                m.addLog("DMR slot " + std::to_string(s + 1) + ": " + kindName + " call " + from + " -> " + to + (enc ? " (encrypted)" : ""));
                            }
                        }
                        else {
                            if (slot[s].heard >= 0) {
                                auto& h = m.heard[slot[s].heard];
                                if (h.from.empty()) { h.from = from; h.to = to; h.kind = kindName; }
                                m.addLog("DMR slot " + std::to_string(s + 1) + ": end of call " + from + " -> " + to);
                            }
                            dmrEndCall(s);
                        }
                    }
                    else { m.headerBad++; }
                }
                else if (slot[s].heard >= 0 && dt != 1) { dmrEndCall(s); }
            }
            else if (slot[s].vIdx >= 0 && slot[s].vIdx < 5) {
                slot[s].vIdx++;
                dmrVoiceBurst(s, d);
                act = Act::Voice;
            }
            else if (slot[s].vIdx == 5) {
                // burst A of the next superframe without a readable sync: carry on if it still looks like voice
                if (c > 0.4) { slot[s].vIdx = 0; dmrVoiceBurst(s, d); act = Act::Voice; }
                else { dmrEndCall(s); act = Act::Error; }
            }
            m.push(s, act);
        }

        void dmrRun() {
            for (;;) {
                if (!dmrGrid) {
                    bool found = false;
                    while (scan - 66 < base) { scan++; }
                    while (scan + 78 <= end()) {
                        double c = std::fabs(corr(scan, DMR_SYNC, 24));
                        if (c > 0.85 && c >= std::fabs(corr(scan + 1, DMR_SYNC, 24)) && c >= std::fabs(corr(scan - 1, DMR_SYNC, 24))) {
                            dmrGrid = true;
                            dmrNext = scan;
                            dmrRef = scan;
                            dmrSlotInit = false;   // take the slot from this burst's CACH
                            found = true;
                            break;
                        }
                        scan++;
                        sinceSync++;
                    }
                    if (!found) { break; }
                }
                int64_t B = dmrNext;
                if (B + 79 > end()) { break; }
                // follow timing slips: re-centre on a sync within +-1 symbol
                double best = std::fabs(corr(B, DMR_SYNC, 24));
                for (int d = -1; d <= 1; d += 2) {
                    double c = std::fabs(corr(B + d, DMR_SYNC, 24));
                    if (c > 0.7 && c > best + 0.05) { best = c; B = B + d; }
                }
                dmrBurst(B);
                dmrNext = B + DMR_BURST;
                scan = dmrNext;
                sinceSync += DMR_BURST;
                if (dmrNoSync > 16) {
                    dmrGrid = false;
                    std::lock_guard<std::mutex> lck(m.mtx);
                    for (int s = 0; s < 2; s++) { if (slot[s].heard >= 0) { dmrEndCall(s); } }
                }
            }
            trim(scan - 400);
        }

        // ================================================================ YSF

        struct Fich { bool ok = false; int fi = 0, cm = 0, fn = 0, ft = 0, dt = 0; };

        Fich ysfFich(const uint8_t* dib) {
            uint8_t buf[100], bits[200], dec[100], fb[48];
            for (int i = 0; i < 20; i++) { for (int j = 0; j < 5; j++) { buf[j + i * 5] = dib[i + j * 20]; } }
            for (int i = 0; i < 100; i++) { bits[2 * i] = buf[i] >> 1; bits[2 * i + 1] = buf[i] & 1; }
            viterbiK5(bits, 100, dec);
            Fich f;
            for (int k = 0; k < 4; k++) {
                uint32_t w = 0, data = 0;
                for (int j = 0; j < 24; j++) { w = w << 1 | dec[24 * k + j]; }
                if (golay24Decode(w, data) < 0) { return f; }
                for (int j = 0; j < 12; j++) { fb[12 * k + j] = data >> (11 - j) & 1; }
            }
            if (crc16ysf(fb, 48) != 0) { return f; }
            auto val = [&](int a, int n) { int v = 0; for (int i = 0; i < n; i++) { v = v << 1 | fb[a + i]; } return v; };
            f.ok = true;
            f.fi = val(0, 2);
            f.cm = val(4, 2);
            f.fn = val(10, 3);
            f.ft = val(13, 3);
            f.dt = val(22, 2);
            return f;
        }

        // DCH: interleave depth 20, K=5 code, CRC-16 over data + CRC, PN9 whitening on the data.
        // Full rate (header/terminator, V/D1): 180 dibits -> 20 bytes; V/D2: 100 dibits -> 10 bytes.
        bool ysfDch(const uint8_t* dib, int ndib, uint8_t* bytes) {
            int cols = ndib / 20, nb = ndib * 2, nOut = ndib, nData = ndib == 180 ? 160 : 80;
            std::vector<uint8_t> buf(ndib), bits(nb), dec(nOut);
            for (int i = 0; i < 20; i++) { for (int j = 0; j < cols; j++) { buf[j + i * cols] = dib[i + j * 20]; } }
            for (int i = 0; i < ndib; i++) { bits[2 * i] = buf[i] >> 1; bits[2 * i + 1] = buf[i] & 1; }
            viterbiK5(bits.data(), nOut, dec.data());
            if (crc16ysf(dec.data(), nData + 16) != 0) { return false; }
            const uint8_t* pn = pn9();
            for (int i = 0; i < nData / 8; i++) {
                uint8_t b = 0;
                for (int j = 0; j < 8; j++) { b = (uint8_t)(b << 1 | (dec[i * 8 + j] ^ pn[i * 8 + j])); }
                bytes[i] = b;
            }
            return true;
        }

        static const char* ysfModeName(int dt) {
            static const char* n[4] = { "V/D mode 1", "data FR", "V/D mode 2", "voice FR" };
            return n[dt & 3];
        }

        void ysfCallsigns(const uint8_t* csd1, int cm) {
            if (ysfHeard < 0) { return; }
            auto& h = m.heard[ysfHeard];
            if (cm == 1) {   // radio ID mode: 5-character IDs, then the source callsign
                h.to = trimmed((const char*)csd1, 5);
                std::string rid = trimmed((const char*)csd1 + 5, 5);
                h.from = trimmed((const char*)csd1 + 10, 10);
                if (!rid.empty() && rid.find('*') == std::string::npos) { h.via = rid; }
            }
            else {
                h.to = trimmed((const char*)csd1, 10);
                h.from = trimmed((const char*)csd1 + 10, 10);
            }
        }

        // Decode the frame at S (a sync position). force: decode voice with the last data type even
        // if the FICH fails (flywheel inside a transmission). Returns whether the FICH was valid.
        bool ysfFrame(int64_t S, bool force) {
            fitLevels(S, YSF_SYNC, 20, 1.0f);
            uint8_t dib[YSF_FRAME];
            std::vector<float> eye;
            slice(S, YSF_FRAME, dib, false, eye);
            Fich f = ysfFich(dib + 20);
            if (!f.ok && !force) { return false; }

            std::lock_guard<std::mutex> lck(m.mtx);
            pushEye(eye);
            m.offsetHz = fsk.offsetHz();
            m.syncs++;
            sinceSync = 0;
            if (!f.ok) { f.fi = 1; f.dt = ysfLastDt; f.fn = -1; }
            const uint8_t* p = dib + 120;
            Act act = Act::Data;

            if (f.fi == 0 || f.fi == 2) {   // header / terminator: two full-rate DCHs, CSD1 then CSD2
                uint8_t dch[2][180], csd1[20];
                for (int i = 0; i < 10; i++) { memcpy(dch[i % 2] + (i / 2) * 36, p + i * 36, 36); }
                if (f.fi == 0) {
                    if (ysfHeard >= 0) { endHeard(ysfHeard); }
                    voc[0].reset();
                    ysfHeard = startHeard(0, ysfModeName(f.dt));
                }
                bool ok = ysfDch(dch[0], 180, csd1);
                if (ok) { m.headerOk++; ysfCallsigns(csd1, f.cm); }
                else { m.headerBad++; }
                if (ysfHeard >= 0) {
                    auto& h = m.heard[ysfHeard];
                    m.addLog(std::string("YSF ") + (f.fi == 0 ? "header" : "terminator") + ": " + (h.from.empty() ? "?" : h.from) + " -> " + (h.to.empty() ? "?" : h.to));
                }
                if (f.fi == 2) { endHeard(ysfHeard); }
                act = Act::Header;
            }
            else if (f.fi == 1 && (f.dt == 0 || f.dt == 2 || f.dt == 3)) {
                if (ysfHeard < 0) {
                    voc[0].reset();
                    ysfHeard = startHeard(0, ysfModeName(f.dt));
                    m.addLog(std::string("YSF: ") + ysfModeName(f.dt) + " voice (late entry)");
                }
                m.ysfMode = ysfModeName(f.dt);
                act = Act::Voice;
                if (f.dt == 2) {   // V/D mode 2: 5 x (20-dibit DCH + 52-dibit VeCH)
                    static int il[104];
                    static bool init = false;
                    if (!init) { for (int r = 0; r < 26; r++) { for (int c = 0; c < 4; c++) { il[r * 4 + c] = c * 26 + r; } } init = true; }
                    const uint8_t* pn = pn9();
                    uint8_t dch[100];
                    for (int k = 0; k < 5; k++) {
                        memcpy(dch + k * 20, p + k * 72, 20);
                        const uint8_t* ve = p + k * 72 + 20;
                        uint8_t vb[104];
                        for (int j = 0; j < 52; j++) {
                            int a = il[2 * j], b = il[2 * j + 1];
                            vb[a] = (ve[j] >> 1 & 1) ^ pn[a];
                            vb[b] = (ve[j] & 1) ^ pn[b];
                        }
                        char ad[49];
                        int dis = 0;
                        for (int j = 0; j < 27; j++) {
                            int s3 = vb[3 * j] + vb[3 * j + 1] + vb[3 * j + 2];
                            ad[j] = (char)(s3 >= 2);
                            dis += s3 == 1 || s3 == 2;
                        }
                        for (int j = 0; j < 22; j++) { ad[27 + j] = (char)vb[81 + j]; }
                        int e0 = 0, e1 = 0;
                        voc[0].ambe49(ad, frameOut, e0, e1);
                        voiceStats(ad, 49, dis + vb[103], 0, ysfHeard);
                        emit(0);
                    }
                    uint8_t txt[10];
                    if (f.fn >= 0 && f.fn <= 1 && ysfDch(dch, 100, txt) && ysfHeard >= 0) {
                        auto& h = m.heard[ysfHeard];
                        if (f.fn == 0 && f.cm != 1) { h.to = trimmed((const char*)txt, 10); }
                        if (f.fn == 1) { h.from = trimmed((const char*)txt, 10); }
                    }
                }
                else if (f.dt == 0) {   // V/D mode 1: 5 x (36-dibit DCH + 36-dibit VCH)
                    for (int k = 0; k < 5; k++) {
                        const uint8_t* vc = p + k * 72 + 36;
                        char fr[4][24] = { { 0 } }, params[49];
                        for (int i = 0; i < 36; i++) { fr[rW[i]][rX[i]] = (char)(vc[i] >> 1 & 1); fr[rY[i]][rZ[i]] = (char)(vc[i] & 1); }
                        int e0 = 0, e1 = 0;
                        voc[0].ambe72(fr, frameOut, e0, e1, params);
                        voiceStats(params, 49, e0, e1, ysfHeard);
                        emit(0);
                    }
                }
                else {   // voice FR: 5 IMBE frames (2 after the CSD3 sub-header)
                    bool csd3 = f.ft == 1 && f.fn == 0;
                    int first = csd3 ? 6 * 36 : 0, nv = csd3 ? 2 : 5;
                    for (int k = 0; k < nv; k++) {
                        const uint8_t* vc = p + first + k * 72;
                        uint8_t rawb[144], vch[144];
                        for (int j = 0; j < 72; j++) { rawb[2 * j] = vc[j] >> 1 & 1; rawb[2 * j + 1] = vc[j] & 1; }
                        for (int j = 0; j < 144; j++) { vch[j] = rawb[FR_INTERLEAVE[j]]; }
                        char fr[8][23] = { { 0 } }, params[88];
                        int q = 0;
                        for (int n = 0; n < 4; n++) { for (int mm = 22; mm >= 0; mm--) { fr[n][mm] = (char)vch[q++]; } }
                        for (int n = 4; n < 7; n++) { for (int mm = 14; mm >= 0; mm--) { fr[n][mm] = (char)vch[q++]; } }
                        for (int mm = 6; mm >= 0; mm--) { fr[7][mm] = (char)vch[q++]; }
                        int e0 = 0, e1 = 0;
                        voc[0].imbe(fr, frameOut, e0, e1, params);
                        voiceStats(params, 88, e0, e1, ysfHeard);
                        emit(0);
                    }
                }
            }
            if (!f.ok) { act = Act::Error; }
            m.push(0, act);
            if (f.ok) { ysfLastDt = f.dt; ysfLastFi = f.fi; }
            ysfLast = S;
            return f.ok;
        }

        void ysfRun() {
            for (;;) {
                if (ysfExpect >= 0) {
                    int64_t S0 = ysfExpect;
                    if (S0 + 2 + YSF_FRAME > end()) { break; }
                    int64_t S = S0;
                    double best = corr(S0, YSF_SYNC, 20);
                    for (int d = -2; d <= 2; d++) {
                        if (!d) { continue; }
                        double c = corr(S0 + d, YSF_SYNC, 20);
                        if (c > best + 0.05) { best = c; S = S0 + d; }
                    }
                    if (ysfFrame(S, false)) { ysfExpect = S + YSF_FRAME; ysfMiss = 0; }
                    else if (ysfLastFi == 1 && ysfLastDt != 1 && ysfLastDt >= 0 && ysfMiss < 2) {
                        ysfMiss++;
                        ysfFrame(S0, true);
                        ysfExpect = S0 + YSF_FRAME;
                    }
                    else {
                        std::lock_guard<std::mutex> lck(m.mtx);
                        endHeard(ysfHeard);
                        ysfExpect = -1;
                        ysfLastFi = ysfLastDt = -1;
                        scan = S0 + 1;
                    }
                    continue;
                }
                bool found = false;
                while (scan + YSF_FRAME + 3 <= end()) {
                    double c = corr(scan, YSF_SYNC, 20);
                    if (c >= 0.6 && c >= corr(scan + 1, YSF_SYNC, 20) && c >= corr(scan + 2, YSF_SYNC, 20) &&
                        (scan - 1 < base || c >= corr(scan - 1, YSF_SYNC, 20))) {
                        uint8_t dib[YSF_FRAME];
                        std::vector<float> eye;
                        fitLevels(scan, YSF_SYNC, 20, 1.0f);
                        slice(scan, YSF_FRAME, dib, false, eye);
                        if (ysfFich(dib + 20).ok) {
                            // acquired: first pick up to three earlier frames still in the buffer
                            std::vector<int64_t> back;
                            for (int j = 1; j <= 3; j++) {
                                int64_t P = scan - (int64_t)j * YSF_FRAME;
                                if (P < base || P <= ysfLast) { break; }
                                fitLevels(P, YSF_SYNC, 20, 1.0f);
                                std::vector<float> e2;
                                slice(P, YSF_FRAME, dib, false, e2);
                                if (!ysfFich(dib + 20).ok) { break; }
                                back.push_back(P);
                            }
                            for (auto it = back.rbegin(); it != back.rend(); ++it) { ysfFrame(*it, false); }
                            ysfFrame(scan, false);
                            ysfExpect = scan + YSF_FRAME;
                            ysfMiss = 0;
                            found = true;
                            break;
                        }
                    }
                    scan++;
                    sinceSync++;
                }
                if (!found) { break; }
            }
            int64_t keep = ysfExpect >= 0 ? ysfExpect : scan;
            trim(keep - 3 * YSF_FRAME - 100);
        }

        // ================================================================ D-STAR

        uint8_t dsBit(int64_t i) const { return (uint8_t)((sv[(size_t)(i - base)] > 0) ^ dsInv); }
        uint32_t dsWord(int64_t p) const { uint32_t w = 0; for (int k = 0; k < 24; k++) { w = w << 1 | dsBit(p + k); } return w; }

        void dsSlowData() {
            // 10 blocks of 6 bytes: a type byte, then 5 data bytes
            uint8_t hdr[60];
            int hn = 0;
            for (int b = 0; b < 10; b++) {
                const uint8_t* blk = dsSlow + b * 6;
                int type = blk[0] >> 4, low = blk[0] & 0xF;
                if (type == 0x5) {
                    int n = std::min(low, 5);
                    for (int i = 0; i < n && hn < 60; i++) { hdr[hn++] = blk[1 + i]; }
                }
                else if (type == 0x4) {
                    int seg = low & 3;
                    memcpy(dsText + seg * 5, blk + 1, 5);
                }
            }
            if (dsHeard < 0) { return; }
            auto& h = m.heard[dsHeard];
            std::string text = trimmed(dsText, 20);
            if (!text.empty() && text != h.text) {
                h.text = text;
                m.addLog("D-STAR message: " + text);
            }
            if (hn >= 41) {
                uint16_t crc = crcX25(hdr, 39);
                if ((hdr[39] | hdr[40] << 8) == crc) {
                    m.headerOk++;
                    std::string rpt2 = trimmed((const char*)hdr + 3, 8), rpt1 = trimmed((const char*)hdr + 11, 8);
                    std::string ur = trimmed((const char*)hdr + 19, 8), my = trimmed((const char*)hdr + 27, 8), sfx = trimmed((const char*)hdr + 35, 4);
                    std::string from = my + (sfx.empty() ? "" : " /" + sfx);
                    std::string via = rpt1.empty() && rpt2.empty() ? "" : rpt1 + " -> " + rpt2;
                    if (from != h.from || ur != h.to || via != h.via) {
                        h.from = from;
                        h.to = ur;
                        h.via = via;
                        h.kind = (hdr[0] & 0x40) ? "via repeater" : "simplex";
                        m.addLog("D-STAR header: " + from + " -> " + ur + (via.empty() ? "" : "  via " + via));
                    }
                }
                else { m.headerBad++; }
            }
        }

        void dsEnd() {
            std::lock_guard<std::mutex> lck(m.mtx);
            endHeard(dsHeard);
            dsTx = false;
        }

        void dstarRun() {
            for (;;) {
                if (!dsTx) {
                    bool found = false;
                    while (scan + 24 <= end()) {
                        if (scan - 72 >= base) {
                            for (int inv = 0; inv < 2 && !found; inv++) {
                                dsInv = inv;
                                if (popcount(dsWord(scan) ^ DSTAR_SYNC) <= 1) { found = true; }
                            }
                        }
                        if (found) { break; }
                        scan++;
                        sinceSync++;
                    }
                    if (!found) { break; }
                    dsTx = true;
                    dsSync = scan;
                    dsK = 0;
                    dsMissed = 0;
                    memset(dsText, 0, sizeof(dsText));
                    voc[0].reset();
                    std::lock_guard<std::mutex> lck(m.mtx);
                    dsHeard = startHeard(0, "voice");
                    m.addLog("D-STAR: voice");
                }
                if (dsK == DS_SUPER) {
                    // next superframe: its sync should sit 21 frames on, within a bit or two
                    int64_t nx = dsSync + DS_SUPER * DS_FRAME;
                    if (nx + 26 > end()) { break; }
                    int64_t got = -1;
                    for (int d = 0; d <= 2 && got < 0; d++) {
                        if (popcount(dsWord(nx + d) ^ DSTAR_SYNC) <= 2) { got = nx + d; }
                        else if (d && popcount(dsWord(nx - d) ^ DSTAR_SYNC) <= 2) { got = nx - d; }
                    }
                    if (got >= 0) { dsSync = got; dsMissed = 0; }
                    else if (++dsMissed > 2) { dsEnd(); scan = nx; continue; }
                    else { dsSync = nx; }
                    dsK = 0;
                }
                int64_t v = dsSync - 72 + (int64_t)dsK * DS_FRAME, sd = v + 72;
                if (sd + 24 > end()) { break; }

                char fr[4][24] = { { 0 } }, params[49];
                std::vector<float> eye;
                float amp = std::max(gmsk.amplitude(), 1.0f);
                for (int i = 0; i < 72; i++) {
                    fr[dW[i]][dX[i]] = (char)dsBit(v + i);
                    eye.push_back(V(v + i) / amp * (dsInv ? -1.0f : 1.0f));
                }
                int e0 = 0, e1 = 0;
                voc[0].dstar(fr, frameOut, e0, e1, params);
                uint32_t slow = dsWord(sd);
                bool isEnd = dsK > 0 && popcount(slow ^ DSTAR_END) <= 2;
                {
                    std::lock_guard<std::mutex> lck(m.mtx);
                    pushEye(eye);
                    m.offsetHz = gmsk.offsetHz();
                    if (dsK == 0) { m.syncs++; sinceSync = 0; }
                    voiceStats(params, 49, e0, e1, dsHeard);
                    emit(0);
                    if (dsK > 0 && !isEnd) {
                        // slow data: 3 bytes per frame, LSB first, scrambled with 70 4F 93
                        static const uint8_t SCR[3] = { 0x70, 0x4F, 0x93 };
                        for (int j = 0; j < 3; j++) {
                            uint8_t b = 0;
                            for (int i = 0; i < 8; i++) { b |= (uint8_t)(dsBit(sd + j * 8 + i) << i); }
                            dsSlow[(dsK - 1) * 3 + j] = b ^ SCR[j];
                        }
                        if (dsK == DS_SUPER - 1) { dsSlowData(); }
                    }
                    m.push(0, dsK == 0 ? Act::Header : Act::Voice);
                }
                dsK++;
                if (isEnd) {
                    dsEnd();
                    std::lock_guard<std::mutex> lck(m.mtx);
                    m.addLog("D-STAR: end of transmission");
                    scan = sd + 24;
                }
            }
            int64_t keep = dsTx ? dsSync - 200 : scan - 200;
            trim(keep);
        }
    };

    // ---------------------------------------------------------------- public

    DvDecoder::DvDecoder(DvModel& mm) : m(mm), p(new Impl(mm, *this)) {
        std::lock_guard<std::mutex> lck(m.mtx);
        m.codec = Vocoder::available();
    }

    DvDecoder::~DvDecoder() { delete p; }

    void DvDecoder::setMode(Mode md) {
        mode_ = md;
        p->reset();
        std::lock_guard<std::mutex> lck(m.mtx);
        m.clear();
        m.mode = md;
        m.codec = Vocoder::available();
    }

    void DvDecoder::process(const cf* x, int n, std::vector<float>& audio) {
        p->audio = &audio;
        p->scratch.clear();
        if (mode_ == Mode::DSTAR) {
            p->gmsk.process(x, n, p->scratch);
            p->sv.insert(p->sv.end(), p->gmsk.symVals.begin(), p->gmsk.symVals.end());
            p->gmsk.symVals.clear();
            p->dstarRun();
        }
        else {
            p->fsk.process(x, n, p->scratch);
            p->sv.insert(p->sv.end(), p->fsk.symVals.begin(), p->fsk.symVals.end());
            p->fsk.symVals.clear();
            if (mode_ == Mode::DMR) { p->dmrRun(); }
            else { p->ysfRun(); }
        }
        std::lock_guard<std::mutex> lck(m.mtx);
        m.locked = p->sinceSync < SAMPLE_RATE / 10;   // a sync in the last second (4800 symbols)
        if (!m.locked) { m.offsetHz = mode_ == Mode::DSTAR ? p->gmsk.offsetHz() : p->fsk.offsetHz(); }
        p->audio = nullptr;
    }

}
