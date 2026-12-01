// Upper MAC (EN 300 392-2 clause 21), LLC, MLE, MM and CMCE parsing for the downlink.
// Every call expects Model::mtx to be held by the caller.
#pragma once
#include "bits.h"
#include "crypto.h"
#include "model.h"
#include <map>

namespace tetra {

    enum class Lchan { BSCH, SCH_HD, SCH_F, STCH, BNCH };

    struct AachInfo {
        int header = 0;
        int field1 = 0, field2 = 0;
        int dlUsage = -1; // -1 frame 18 / not applicable, 0 unallocated, 1 assigned ctrl, 2 common ctrl, 3 common+assigned, >=4 traffic marker
        bool traffic() const { return dlUsage >= 4; }
        std::string describe() const;
    };

    struct ChanAlloc {
        bool present = false;
        int allocType = 0;
        int tsMask = 0;  // bit 3 = TS1 ... bit 0 = TS4
        int ulDl = 0;
        int carrier = 0;
        int firstTs() const;
    };

    struct BlockResult {
        bool secondHalfStolen = false;
        bool encrypted = false;
        bool nullOnly = true;
    };

    class Protocol {
    public:
        explicit Protocol(Model& m) : m(m) {}

        // BSCH: MAC-SYNC + D-MLE-SYNC. Fills the slot time; updates the cell info.
        void bsch(const uint8_t* b60, TdmaTime& t);
        AachInfo aach(uint16_t v, const TdmaTime& t);
        // blk: 1 = full slot or first half-slot block, 2 = second half-slot block (for the keystream offset)
        BlockResult macBlock(const uint8_t* bits, int len, Lchan lc, const TdmaTime& t, int blk = 1);
        void setCipher(const Cipher* c) { cipher = c; }
        void reset();

    private:
        Model& m;

        struct SduCtx {
            TdmaTime t;
            uint32_t ssi = 0;
            int addrType = 0;
            int enc = 0;
            int blk = 1;
            ChanAlloc ca;
        };
        struct Frag {
            bool active = false;
            std::vector<uint8_t> bits;
            SduCtx ctx;
        };
        Frag frag[4];
        const Cipher* cipher = nullptr;
        std::map<uint16_t, uint32_t> eventLabels;

        void sysinfo(BitReader& br, const TdmaTime& t);
        void accessDefine(BitReader& br);
        void deliver(const uint8_t* b, int len, const SduCtx& ctx);
        void llc(const uint8_t* b, int len, const SduCtx& ctx);
        void mle(BitReader& br, const SduCtx& ctx);
        void mleProto(BitReader& br, const SduCtx& ctx);
        void mm(BitReader& br, const SduCtx& ctx);
        void cmce(BitReader& br, const SduCtx& ctx);
        void sdsPayload(int sdti, BitReader& br, uint32_t from, uint32_t to);
        std::string groupList(BitReader& br, int count);
        void scanMmElements(BitReader& br, std::string& out);
    };

    // Records an SDS (user defined data type 1..4) in the model, decoding text where the protocol id allows.
    void addSds(Model& m, int udType, const std::vector<uint8_t>& raw, int nbits, uint32_t from, uint32_t to, const char* pdu);

    // Frequency of a carrier per EN 300 392-2 / TS 100 392-15. Returns false if the duplex setting is not in the table.
    bool carrierFreqs(int band, int carrier, int offsetIdx, int duplexIdx, bool reverse, double& dl, double& ul);

}
