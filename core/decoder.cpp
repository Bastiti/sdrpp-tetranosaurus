#include "decoder.h"
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace tetra {

    // Training sequences (EN 300 392-2 9.4.4.3) and their positions in a 510-bit downlink slot
    static const uint8_t SEQ_Y[38] = { 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1 };
    static const uint8_t SEQ_N[22] = { 1, 1, 0, 1, 0, 0, 0, 0, 1, 1, 1, 0, 1, 0, 0, 1, 1, 1, 0, 1, 0, 0 };
    static const uint8_t SEQ_P[22] = { 0, 1, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0 };
    static constexpr int SLOT_BITS = 510;
    static constexpr int POS_Y = 214;
    static constexpr int POS_NP = 244;
    static constexpr int DMO_POS_NP = 230;
    static constexpr int DMO_BLK2 = 252;

    static int hamming(const uint8_t* seq, const soft_t* s, int n, bool invertFirst = false) {
        int e = 0;
        for (int i = 0; i < n; i++) {
            int b = s[i] > 0;
            if (invertFirst && (i % 2) == 0) { b ^= 1; }
            e += b != seq[i];
        }
        return e;
    }

    template <typename... A>
    static std::string fmt(const char* f, A... a) {
        char buf[256];
        snprintf(buf, sizeof(buf), f, a...);
        return buf;
    }

    Decoder::Decoder(Model& model) : m(model), proto(model), dmoProto(model) { proto.setCipher(&cipher); }

    bool Decoder::setCipher(Ksg ksg, const std::string& keyHex) {
        std::lock_guard<std::mutex> lck(m.mtx);
        return cipher.setKey(ksg, keyHex);
    }

    void Decoder::reset() {
        demod.reset();
        demod.setAcquire(true);
        bits.clear();
        rd = 0;
        locked = false;
        misses = 0;
        curAudioTs = 0;
        memset(lastGoodVoice, 0, sizeof(lastGoodVoice));
        idleSlots = 0;
        std::lock_guard<std::mutex> lck(m.mtx);
        proto.reset();
        dmoProto.reset();
        m.locked = false;
    }

    void Decoder::process(const cf* iq, int n, std::vector<float>& audio) {
        if (wantDmo != dmo) {
            dmo = wantDmo;
            reset();
            demod.setBursty(dmo);
            std::lock_guard<std::mutex> lck(m.mtx);
            m.dmoMode = dmo;
            m.addLog(Layer::Phy, 0, dmo ? "Mode: DMO (direct mode)" : "Mode: TMO (trunked downlink)");
        }
        demod.process(iq, n, bits);
        if (!locked) { search(audio); }
        if (locked) { track(audio); }
        if (rd > 1 << 16) {
            bits.erase(bits.begin(), bits.begin() + (std::ptrdiff_t)rd);
            rd = 0;
        }
    }

    void Decoder::search(std::vector<float>& audio) {
        for (; rd + 38 <= bits.size(); rd += 2) {
            int e = hamming(SEQ_Y, &bits[rd], 38);
            int ei = hamming(SEQ_Y, &bits[rd], 38, true);
            if ((e > 4 && ei > 4) || rd < POS_Y) { continue; }
            size_t start = rd - POS_Y;
            if (start + SLOT_BITS > bits.size()) { return; } // wait for the rest of the slot

            bool flip = e > 4;
            if (flip) {
                for (size_t i = start; i < bits.size(); i += 2) { bits[i] = (soft_t)-bits[i]; }
            }
            uint8_t t1[60];
            if (!decodeControl(BSCH_P, &bits[start + 94], NULL_COLOUR, t1)) {
                if (flip) {
                    for (size_t i = start; i < bits.size(); i += 2) { bits[i] = (soft_t)-bits[i]; }
                }
                continue;
            }
            if (flip) { demod.setInvert(!demod.inverted()); }
            if (dmo) {
                std::lock_guard<std::mutex> lck(m.mtx);
                time.tn = (int)(((t1[12] << 1) | t1[13]) + 1);
                int fn = 0;
                for (int i = 14; i < 19; i++) { fn = (fn << 1) | t1[i]; }
                if (fn >= 1 && fn <= 18) { time.fn = fn; }
                m.locked = true;
                m.now = time;
                m.addLog(Layer::Phy, 0, fmt("DMO burst timing acquired at %s, frequency offset %.0f Hz", time.str().c_str(), demod.freqOffsetHz()));
            }
            else {
                std::lock_guard<std::mutex> lck(m.mtx);
                proto.bsch(t1, time);
                colour = tmoColourCode(m.cell.mcc, m.cell.mnc, m.cell.colourCode);
                m.locked = true;
                m.now = time;
                m.addLog(Layer::Phy, 0, fmt("Synchronised at %s%s, frequency offset %.0f Hz", time.str().c_str(),
                    flip ? " (inverted spectrum, corrected)" : "", demod.freqOffsetHz()));
            }
            locked = true;
            justSynced = true;
            misses = 0;
            demod.setAcquire(false);
            rd = start;
            return;
        }
    }

    void Decoder::track(std::vector<float>& audio) {
        static const int DELTAS[] = { 0, -2, 2, -4, 4 };
        while (locked && bits.size() >= rd + SLOT_BITS + 4) {
            Burst best = LOST;
            double bestScore = 1e9;
            int bestDelta = 0;
            // DMO normal bursts only occur in slot 1 (EN 300 396-2 table 21); elsewhere only sync bursts
            int nextTn = justSynced ? time.tn : time.tn % 4 + 1;
            bool normalAllowed = !dmo || nextTn == 1;
            for (int d : DELTAS) {
                if ((std::ptrdiff_t)rd + d < 0) { continue; }
                const soft_t* p = &bits[rd + d];
                int np = dmo ? DMO_POS_NP : POS_NP;
                int ey = hamming(SEQ_Y, p + POS_Y, 38);
                int en = hamming(SEQ_N, p + np, 22);
                int ep = hamming(SEQ_P, p + np, 22);
                if (ey <= 5 && ey / 38.0 < bestScore) { best = SB; bestScore = ey / 38.0; bestDelta = d; }
                if (normalAllowed && en <= 3 && en / 22.0 < bestScore) { best = NDB1; bestScore = en / 22.0; bestDelta = d; }
                if (normalAllowed && ep <= 3 && ep / 22.0 < bestScore) { best = NDB2; bestScore = ep / 22.0; bestDelta = d; }
            }
            if (best != LOST) {
                rd += bestDelta;
                misses = 0;
            }
            else {
                misses++;
            }
            if (dmo) {
                handleDmoSlot(&bits[rd], best, audio);
                rd += SLOT_BITS;
                // Between transmissions there is no timing reference: drop back to searching for the next DSB
                if (misses > 8) { loseLock("no bursts"); }
                continue;
            }
            handleSlot(&bits[rd], best, audio);
            rd += SLOT_BITS;
            if (misses > 36) { loseLock("training sequences lost"); }
        }
    }

    void Decoder::loseLock(const char* why) {
        locked = false;
        misses = 0;
        demod.setAcquire(true);
        std::lock_guard<std::mutex> lck(m.mtx);
        m.locked = false;
        proto.reset();
        if (!dmo) { m.addLog(Layer::Phy, 0, std::string("Lost synchronisation: ") + why); }
    }

    int Decoder::pickAudioTs() {
        int mode = audioMode;
        if (mode == AUDIO_OFF) { return curAudioTs = 0; }
        if (mode >= 1 && mode <= 4) { return curAudioTs = mode; }
        auto active = [&](int t) { return lastGoodVoice[t - 1] && slotCounter - lastGoodVoice[t - 1] < 80; };
        if (curAudioTs && active(curAudioTs)) { return curAudioTs; }
        int best = 0;
        uint64_t bestLast = 0;
        for (int t = 1; t <= 4; t++) {
            if (active(t) && lastGoodVoice[t - 1] > bestLast) {
                best = t;
                bestLast = lastGoodVoice[t - 1];
            }
        }
        return curAudioTs = best;
    }

    void Decoder::handleSlot(const soft_t* s, Burst b, std::vector<float>& audio) {
        std::lock_guard<std::mutex> lck(m.mtx);
        int prevMn = time.mn;
        if (!justSynced) { time.advance(); }
        justSynced = false;
        slotCounter++;
        if (m.cell.hasHyperframe && prevMn == 60 && time.mn == 1) { m.cell.hyperframe = (m.cell.hyperframe + 1) & 0xFFFF; }
        m.now = time;
        m.stats.slots++;
        int ts = time.tn - 1;

        if (b == LOST) {
            m.stats.lost++;
            m.setSlot(time, SlotKind::Lost, "no training sequence found");
            return;
        }

        if (b == SB) {
            uint8_t t1[124];
            bool ok = decodeControl(BSCH_P, s + 94, NULL_COLOUR, t1);
            (ok ? m.stats.crcOk[0] : m.stats.crcFail[0])++;
            if (ok) {
                TdmaTime st = time;
                proto.bsch(t1, st);
                if (st.tn != time.tn || st.fn != time.fn || st.mn != time.mn) {
                    m.addLog(Layer::Phy, 0, fmt("Slot time corrected %s -> %s", time.str().c_str(), st.str().c_str()));
                    time.tn = st.tn;
                    time.fn = st.fn;
                    time.mn = st.mn;
                    m.now = time;
                    ts = time.tn - 1;
                }
                colour = tmoColourCode(m.cell.mcc, m.cell.mnc, m.cell.colourCode);
            }
            int dist;
            AachInfo a = proto.aach(decodeAach(s + 252, colour, &dist), time);
            m.stats.aach++;
            m.stats.aachErrBits += dist;
            bool ok2 = decodeControl(SCH_HD_P, s + 282, colour, t1);
            (ok2 ? m.stats.crcOk[1] : m.stats.crcFail[1])++;
            std::string what = "SCH/HD";
            if (ok2) {
                bool bnch = t1[0] == 1 && t1[1] == 0 && t1[2] == 0 && t1[3] == 0;
                if (bnch) { what = "BNCH (SYSINFO)"; }
                proto.macBlock(t1, 124, bnch ? Lchan::BNCH : Lchan::SCH_HD, time);
            }
            m.setSlot(time, SlotKind::Sync, fmt("Sync burst: BSCH %s, %s %s, AACH %s", ok ? "ok" : "CRC error", what.c_str(),
                ok2 ? "ok" : "CRC error", a.describe().c_str()));
            return;
        }

        soft_t aachBits[30];
        memcpy(aachBits, s + 230, 14);
        memcpy(aachBits + 14, s + 266, 16);
        int dist;
        AachInfo a = proto.aach(decodeAach(aachBits, colour, &dist), time);
        m.stats.aach++;
        m.stats.aachErrBits += dist;
        bool traffic = a.traffic();
        if (traffic) { m.usageMarker[ts] = (uint8_t)a.dlUsage; }

        if (b == NDB1) {
            soft_t full[432];
            memcpy(full, s + 14, 216);
            memcpy(full + 216, s + 282, 216);
            if (traffic) {
                Call* call = m.activeCallOnTs(time.tn);
                std::string who = call ? fmt(", call %u%s", call->id, call->talker ? fmt(", talker %s", fmtSsi(call->talker).c_str()).c_str() : "") : "";
                speech(full, colour, time.tn, call && call->encrypted, fmt("Traffic (TCH/S, usage marker %d)", a.dlUsage) + who, audio);
                return;
            }
            uint8_t t1[268];
            bool ok = decodeControl(SCH_F_P, full, colour, t1);
            (ok ? m.stats.crcOk[2] : m.stats.crcFail[2])++;
            BlockResult r;
            if (ok) { r = proto.macBlock(t1, 268, Lchan::SCH_F, time); }
            SlotKind k = !ok ? SlotKind::CrcError : r.encrypted ? SlotKind::Encrypted : (a.dlUsage == 0 && r.nullOnly) ? SlotKind::Unalloc : SlotKind::Control;
            m.setSlot(time, k, fmt("Full slot SCH/F %s, %s%s", ok ? "ok" : "CRC error", a.describe().c_str(), ok && r.nullOnly ? ", null PDU" : ""));
            return;
        }

        // NDB2: two half-slot channels
        uint8_t t1[124];
        bool ok1 = decodeControl(SCH_HD_P, s + 14, colour, t1);
        (ok1 ? m.stats.crcOk[1] : m.stats.crcFail[1])++;
        BlockResult r1, r2;
        if (ok1) { r1 = proto.macBlock(t1, 124, traffic ? Lchan::STCH : Lchan::SCH_HD, time); }
        bool second = !traffic || r1.secondHalfStolen;
        bool ok2 = false;
        if (second) {
            ok2 = decodeControl(SCH_HD_P, s + 282, colour, t1);
            (ok2 ? m.stats.crcOk[1] : m.stats.crcFail[1])++;
            if (ok2) { r2 = proto.macBlock(t1, 124, traffic ? Lchan::STCH : Lchan::SCH_HD, time, 2); }
        }
        SlotKind k;
        if (traffic) { k = SlotKind::Stolen; }
        else if (!ok1 && !ok2) { k = SlotKind::CrcError; }
        else if (r1.encrypted || r2.encrypted) { k = SlotKind::Encrypted; }
        else if (a.dlUsage == 0 && r1.nullOnly && r2.nullOnly) { k = SlotKind::Unalloc; }
        else { k = SlotKind::Control; }
        m.setSlot(time, k, fmt("Half slots %s: SCH/HD %s / %s, %s", traffic ? "(stolen from traffic)" : "", ok1 ? "ok" : "CRC error",
            second ? (ok2 ? "ok" : "CRC error") : "speech", a.describe().c_str()));
    }


    void Decoder::speech(const soft_t* full, uint32_t scr, int tn, bool enc, const std::string& what, std::vector<float>& audio) {
        if (onTraffic) {
            soft_t t4[432];
            uint8_t hard[432];
            memcpy(t4, full, 432);
            scramble(scr, t4, 432);
            for (int i = 0; i < 432; i++) { hard[i] = t4[i] > 0; }
            onTraffic(time, hard);
        }
        uint8_t codec[274];
        bool ok = decodeSpeech(full, scr, codec);
        (ok ? m.stats.crcOk[3] : m.stats.crcFail[3])++;
        bool decrypted = false;
        if ((enc || forceCrypt) && cipher.active() && m.cell.haveSysinfo && m.cell.hasHyperframe) {
            cipher.decryptVoice(codec, time.tn, time.fn, time.mn, m.cell.hyperframe, m.cell.mainCarrier, m.cell.la, m.cell.colourCode);
            decrypted = true;
        }
        if (onSpeech) { onSpeech(tn, codec, ok); }
        if (ok) {
            lastGoodVoice[tn - 1] = slotCounter;
            m.stats.voiceFrames++;
        }
        else {
            m.stats.voiceBad++;
        }
        if (Call* call = m.activeCallOnTs(tn)) {
            call->voiceFrames++;
            call->lastSeen = std::chrono::system_clock::now();
        }
        int sel = pickAudioTs();
        bool playing = sel == tn && (!enc || decrypted);
        if (playing) {
            float pcm[480];
            voice.decode(codec, !ok, pcm);
            audio.insert(audio.end(), pcm, pcm + 480);
        }
        m.audioTs = curAudioTs;
        m.setSlot(time, enc ? SlotKind::Encrypted : SlotKind::Traffic,
            what + fmt(": speech %s%s", ok ? "ok" : "CRC error", playing ? ", playing" : ""));
    }

    void Decoder::handleDmoSlot(const soft_t* s, Burst b, std::vector<float>& audio) {
        std::lock_guard<std::mutex> lck(m.mtx);
        if (!justSynced) { time.advance(); }
        justSynced = false;
        slotCounter++;
        m.now = time;
        m.stats.slots++;

        if (b == LOST) {
            dmoProto.idleSlots(++idleSlots);
            m.setSlot(time, SlotKind::Empty, "no burst");
            return;
        }
        idleSlots = 0;
        m.dmo.lastBurst = std::chrono::system_clock::now();

        if (b == SB) { // DM synchronisation burst
            uint8_t sch[60 + 124];
            bool ok1 = decodeControl(BSCH_P, s + 94, NULL_COLOUR, sch);
            bool ok2 = ok1 && decodeControl(SCH_HD_P, s + DMO_BLK2, NULL_COLOUR, sch + 60);
            (ok1 ? m.stats.crcOk[0] : m.stats.crcFail[0])++;
            if (ok1) { (ok2 ? m.stats.crcOk[1] : m.stats.crcFail[1])++; }
            if (ok2) {
                TdmaTime st = time;
                dmoProto.sync(sch, st);
                if (st.tn != time.tn || st.fn != time.fn) {
                    time.tn = st.tn;
                    time.fn = st.fn;
                    m.now = time;
                }
            }
            m.setSlot(time, ok2 ? SlotKind::Sync : SlotKind::CrcError, fmt("DM sync burst: SCH/S %s, SCH/H %s", ok1 ? "ok" : "CRC error",
                ok1 ? (ok2 ? "ok" : "CRC error") : "-"));
            return;
        }

        if (!dmoProto.haveScrambling()) {
            m.setSlot(time, SlotKind::Encrypted, "DM normal burst, waiting for a sync burst to learn the scrambling code");
            return;
        }
        uint32_t scr = dmoProto.scrambling();
        soft_t full[432];
        memcpy(full, s + 14, 216);
        memcpy(full + 216, s + DMO_BLK2, 216);

        if (b == NDB1) {
            if (dmoProto.traffic()) {
                Call* call = m.activeCallOnTs(1);
                std::string who = call && call->talker ? fmt(", talker %s", fmtSsi(call->talker).c_str()) : "";
                speech(full, scr, time.tn, dmoProto.callEncrypted(), "DMO traffic (TCH/S)" + who, audio);
                return;
            }
            uint8_t t1[268];
            bool ok = decodeControl(SCH_F_P, full, dmoProto.scrambling(true), t1);
            (ok ? m.stats.crcOk[2] : m.stats.crcFail[2])++;
            if (ok) { dmoProto.data(t1, 268, DmoLchan::SCH_F); }
            else { dmoProto.abortFragment(); }
            m.setSlot(time, ok ? SlotKind::Control : SlotKind::CrcError, fmt("DM normal burst SCH/F %s", ok ? "ok" : "CRC error"));
            return;
        }

        // Training sequence 2: first half slot is STCH
        uint8_t t1[124];
        bool ok1 = decodeControl(SCH_HD_P, s + 14, scr, t1);
        (ok1 ? m.stats.crcOk[1] : m.stats.crcFail[1])++;
        bool stolen2 = false;
        if (ok1) { stolen2 = dmoProto.data(t1, 124, DmoLchan::STCH1); }
        bool second = !ok1 || stolen2 || !dmoProto.traffic();
        bool ok2 = false;
        if (second) {
            ok2 = decodeControl(SCH_HD_P, s + DMO_BLK2, scr, t1);
            (ok2 ? m.stats.crcOk[1] : m.stats.crcFail[1])++;
            if (ok2) { dmoProto.data(t1, 124, DmoLchan::STCH2); }
        }
        m.setSlot(time, dmoProto.traffic() ? SlotKind::Stolen : SlotKind::Control, fmt("DM normal burst, stolen half slots: STCH %s / %s",
            ok1 ? "ok" : "CRC error", second ? (ok2 ? "ok" : "CRC error") : "speech"));
    }

}
