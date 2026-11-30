// Decoded network state shared between the decoder (DSP thread) and the UI.
// All access goes through Model::mtx.
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace tetra {

    struct TdmaTime {
        int tn = 1; // 1..4
        int fn = 1; // 1..18
        int mn = 1; // 1..60
        int hn = 0; // 0..65535
        void advance() {
            if (++tn > 4) {
                tn = 1;
                if (++fn > 18) {
                    fn = 1;
                    if (++mn > 60) {
                        mn = 1;
                        hn = (hn + 1) & 0xFFFF;
                    }
                }
            }
        }
        std::string str() const;
    };

    enum class SlotKind : uint8_t {
        Empty,      // nothing received yet
        Lost,       // no training sequence found
        Sync,       // synchronisation burst (BSCH + SCH/HD or BNCH)
        Control,    // common/assigned control (MCCH, SCH/F or SCH/HD)
        Traffic,    // TCH with speech decoded
        Stolen,     // traffic slot with stolen half/full slot (STCH)
        Encrypted,  // traffic or signalling we can't read
        Unalloc,    // AACH says unallocated
        CrcError,
    };

    enum class Layer : uint8_t { Phy, Mac, Llc, Mle, Mm, Cmce, Sds, Sndcp };
    const char* layerName(Layer l);

    struct LogLine {
        std::chrono::system_clock::time_point wall;
        TdmaTime t;
        Layer layer;
        uint32_t ssi;
        std::string text;
    };

    struct Neighbour {
        int id;
        int carrier;
        int band = -1;
        int offset = 0;
        uint16_t la = 0;
        bool hasLa = false;
    };

    struct CellInfo {
        bool haveSync = false;
        bool haveSysinfo = false;
        uint16_t mcc = 0, mnc = 0;
        uint8_t colourCode = 0;
        uint8_t systemCode = 0;
        uint8_t sharingMode = 0;
        bool lateEntry = false;
        uint8_t cellLoad = 0;
        uint8_t neighbourBroadcast = 0;

        uint16_t mainCarrier = 0;
        uint8_t band = 0;
        uint8_t offsetIdx = 0;
        uint8_t duplexIdx = 0;
        bool reverse = false;
        bool duplexKnown = false;
        double dlHz = 0, ulHz = 0;
        uint8_t numCsch = 0;
        uint8_t msTxPwrMax = 0;
        uint8_t rxlevAccessMin = 0;
        uint8_t accessParam = 0;
        uint8_t radioDlTimeout = 0;
        bool hasHyperframe = false;
        uint16_t hyperframe = 0;
        bool hasCck = false;
        uint16_t cckId = 0;
        uint8_t optField = 0;

        // Extended services (option field 3)
        bool hasExt = false;
        bool authRequired = false;
        bool class1 = false, class2 = false, class3 = false;
        bool gckSupported = false;
        uint8_t sdstlAddressing = 0;

        // D-MLE-SYSINFO
        uint16_t la = 0;
        uint16_t subscriberClass = 0;
        uint16_t bsServices = 0; // 12 bits, MSB = registration required

        // D-NWRK-BROADCAST
        bool haveNetTime = false;
        std::string netTime;
        std::vector<Neighbour> neighbours;
        std::chrono::system_clock::time_point lastNwrk;
    };

    struct DmoInfo {
        bool seen = false;
        enum Chan { Free, Occupied, Reserved, SdsOccupied } chan = Free;
        uint32_t master = 0;   // SSI of the current master (talking) MS
        uint32_t dest = 0;
        uint16_t mcc = 0, mnc = 0;
        uint8_t commType = 0;  // 0 MS-MS, 1 via repeater, 2 via gateway, 3 repeater + gateway
        uint8_t aie = 0;       // air interface encryption state
        uint8_t abUsage = 0;
        bool traffic = false;
        bool encrypted = false;
        uint8_t priority = 0;
        uint8_t circuitType = 0;
        std::chrono::system_clock::time_point lastBurst;
    };

    struct Call {
        uint16_t id = 0;
        uint32_t dest = 0;      // MAC address the D-SETUP was sent to (group or individual)
        uint32_t caller = 0;
        uint32_t talker = 0;    // current transmitting party, 0 if idle
        int ts = 0;             // traffic timeslot, 0 if unknown
        uint8_t commType = 0;   // 0 p2p, 1 p2mp (group), 2 p2mp ack, 3 broadcast
        bool encrypted = false;
        bool duplex = false;
        uint8_t priority = 0;
        enum State { Setup, Active, Ended } state = Setup;
        std::string endReason;
        int voiceFrames = 0;
        std::chrono::system_clock::time_point start, lastSeen, end;
    };

    struct Sds {
        std::chrono::system_clock::time_point wall;
        uint32_t from = 0, to = 0;
        std::string kind; // "Status", "SDS-1".."SDS-4", "Text", "LIP" ...
        std::string text;
        std::vector<uint8_t> raw;
        int rawBits = 0;
    };

    struct Stats {
        uint64_t slots = 0, lost = 0;
        uint64_t crcOk[4] = { 0 }, crcFail[4] = { 0 }; // BSCH, SCH/HD, SCH/F, TCH
        uint64_t aach = 0, aachErrBits = 0;
        uint64_t voiceFrames = 0, voiceBad = 0;
    };

    class Model {
    public:
        static constexpr int RIBBON_FRAMES = 72; // 4 multiframes
        static constexpr size_t MAX_LOG = 4000;

        std::mutex mtx;

        bool locked = false;
        TdmaTime now;
        CellInfo cell;
        Stats stats;
        std::deque<Call> calls;
        std::deque<Sds> sds;
        std::deque<LogLine> log;
        uint64_t logSerial = 0; // total lines ever added, so the UI can tell what is new

        // Slot ribbon: kinds[tn-1][frame index], newest frame at ribbonHead
        std::array<std::array<SlotKind, RIBBON_FRAMES>, 4> ribbon{};
        std::array<TdmaTime, RIBBON_FRAMES> ribbonTime{};
        int ribbonHead = 0;
        // Per-timeslot info for the current frame
        std::array<std::string, 4> slotDesc{};
        std::array<uint8_t, 4> usageMarker{};

        int audioTs = 0; // timeslot currently feeding audio, 0 none
        bool dmoMode = false;
        DmoInfo dmo;

        // Callback invoked (with mtx held) for each new log line; used by the CLI.
        std::function<void(const LogLine&)> onLog;

        // Helpers; caller must hold mtx
        void addLog(Layer l, uint32_t ssi, const std::string& text);
        Call* findCall(uint16_t id);
        Call& upsertCall(uint16_t id);
        Call* activeCallOnTs(int tn);
        void setSlot(const TdmaTime& t, SlotKind k, const std::string& desc);
        void clear();
    };

    std::string fmtSsi(uint32_t ssi);

}
