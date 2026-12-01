// TETRA Direct Mode (EN 300 396-3) MAC and call control parsing. Caller holds Model::mtx.
#pragma once
#include "bits.h"
#include "model.h"

namespace tetra {

    enum class DmoLchan { SCH_F, STCH1, STCH2 };

    class DmoProtocol {
    public:
        explicit DmoProtocol(Model& m) : m(m) {}

        // DMAC-SYNC (SCH/S 60 bits + SCH/H 124 bits). Updates slot/frame number in t.
        void sync(const uint8_t* pdu184, TdmaTime& t);
        // DMAC-DATA/FRAG/END/U-SIGNAL in a DNB block. Returns true if the second half slot is stolen.
        bool data(const uint8_t* blk, int nbits, DmoLchan ch);
        void abortFragment();
        // Frame boundary: ends the call after a long silence
        void idleSlots(int n);
        void reset();

        bool haveScrambling() const { return haveDcc || frag.active; }
        // DMO colour code for descrambling. SCH/F carrying the rest of a fragmented message uses that message's source.
        uint32_t scrambling(bool schF = false) const;
        bool traffic() const { return inTraffic; }
        bool callEncrypted() const;

    private:
        Model& m;

        struct Hdr {
            int commType = 0;
            int aie = 0;
            bool frag = false;
            int dstType = 2, srcType = 2;
            uint32_t dst = 0, src = 0, mni = 0;
            int msgType = 0;
        };
        struct Frag {
            bool active = false;
            Hdr hdr;
            uint32_t dcc = 0;
            std::vector<uint8_t> bits;
        } frag;

        bool haveDcc = false;
        uint32_t dcc = 0;
        uint32_t master = 0;
        bool inTraffic = false;
        uint16_t callId = 0;     // synthetic id for the current DMO call
        uint32_t callDest = 0;
        int lastMsg = -1;
        uint32_t lastSrc = 0;
        uint32_t lastHash = 0;
        int idle = 0;

        bool addresses(BitReader& br, Hdr& h, uint32_t defaultSrc);
        void l3(const Hdr& h, const uint8_t* b, int start, int end);
        void circuit(const Hdr& h, BitReader& br);
        void endCall(const char* why);
        void startFrag(const Hdr& h, const uint8_t* b, int start, int end, uint32_t dccFor);
    };

}
