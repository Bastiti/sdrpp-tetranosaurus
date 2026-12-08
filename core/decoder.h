// Top-level downlink decoder: demodulator -> slot synchronisation -> lower MAC -> protocol -> model.
#pragma once
#include "demod.h"
#include "dmo_protocol.h"
#include "model.h"
#include "crypto.h"
#include "protocol.h"
#include "voice.h"
#include <atomic>
#include <functional>

namespace tetra {

    class Decoder {
    public:
        enum AudioMode { AUDIO_OFF = -1, AUDIO_AUTO = 0 }; // 1..4 = fixed timeslot

        explicit Decoder(Model& model);
        // 72 kS/s complex baseband in, 8 kHz mono audio appended to 'audio'
        void process(const cf* iq, int n, std::vector<float>& audio);
        void reset();

        void setAudioMode(int mode) { audioMode = mode; }
        // Direct Mode (DMO) instead of trunked downlink (TMO); takes effect on the next process() call
        void setDmo(bool on) { wantDmo = on; }
        bool isDmo() const { return dmo; }
        int getAudioMode() const { return audioMode; }
        // Air interface decryption with a static cipher key (SCK). Returns false if the key is malformed.
        bool setCipher(Ksg ksg, const std::string& keyHex);
        Ksg cipherAlgorithm() const { return cipher.algorithm(); }
        // Decrypt traffic even when no call setup flagged it encrypted (e.g. a capture started
        // mid-call). Only use on a network you know is encrypted with the set key.
        void setForceCrypt(bool on) { forceCrypt = on; }

        Demod demod;
        // Optional hook for every decoded TCH/S slot: timeslot, 274 codec-order bits, class-2 CRC result
        std::function<void(int, const uint8_t*, bool)> onSpeech;
        // Optional hook for every traffic slot before channel decoding: TDMA time, 432 descrambled type-4 bits
        std::function<void(const TdmaTime&, const uint8_t*)> onTraffic;

    private:
        enum Burst { LOST, SB, NDB1, NDB2 };

        Model& m;
        Protocol proto;
        DmoProtocol dmoProto;
        bool dmo = false;
        std::atomic<bool> wantDmo{ false };
        int idleSlots = 0;
        Voice voice;
        Cipher cipher;
        bool forceCrypt = false;

        std::vector<soft_t> bits;
        std::vector<soft_t> scratch;
        size_t rd = 0;
        bool locked = false;
        bool justSynced = false;
        int misses = 0;
        TdmaTime time;
        uint32_t colour = 0;
        uint64_t slotCounter = 0;
        uint64_t lastGoodVoice[4] = { 0, 0, 0, 0 };
        int curAudioTs = 0;
        std::atomic<int> audioMode{ AUDIO_AUTO };

        void search(std::vector<float>& audio);
        void track(std::vector<float>& audio);
        void handleSlot(const soft_t* s, Burst b, std::vector<float>& audio);
        void handleDmoSlot(const soft_t* s, Burst b, std::vector<float>& audio);
        void speech(const soft_t* full432, uint32_t scr, int tn, bool encrypted, const std::string& what, std::vector<float>& audio);
        void loseLock(const char* why);
        int pickAudioTs();
    };

}
