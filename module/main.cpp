// Tetranosaurus: TETRA TMO/DMO, DMR, YSF and D-STAR decoder module for SDR++, wrapping the in-house
// decoder cores (core/decoder for TETRA, core/dv for the digital-voice modes).
#include <imgui.h>
#include <config.h>
#include <core.h>
#include <gui/gui.h>
#include <gui/style.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <dsp/processor.h>
#include <dsp/multirate/rational_resampler.h>
#include <algorithm>
#include <cstring>
#include "../core/decoder.h"
#include "../core/dv.h"
#include "dv_ui.h"
#include "ui.h"

SDRPP_MOD_INFO{
    /* Name:            */ "tetranosaurus",
    /* Description:     */ "TETRA TMO/DMO, DMR, YSF and D-STAR decoder and monitor (Tetranosaurus)",
    /* Author:          */ "on4bcy",
    /* Version:         */ 0, 2, 0,
    /* Max instances    */ -1
};

ConfigManager config;

// Decoder modes (saved in the config); TMO and DMO both run the TETRA decoder and share one menu entry
enum { MODE_TMO, MODE_DMO, MODE_DMR, MODE_YSF, MODE_DSTAR, MODE_COUNT };
static bool isTetra(int m) { return m == MODE_TMO || m == MODE_DMO; }
static dv::Mode dvMode(int m) { return m == MODE_DMR ? dv::Mode::DMR : m == MODE_YSF ? dv::Mode::YSF : dv::Mode::DSTAR; }
static double modeRate(int m) { return isTetra(m) ? tetra::Demod::SAMPLE_RATE : dv::DvDecoder::SAMPLE_RATE; }
static double modeBandwidth(int m) { return isTetra(m) ? 25000 : 12500; }

// DSP block: VFO baseband in (72 kS/s TETRA, 48 kS/s DMR/YSF/D-STAR), decoded speech (8 kHz) out
class DecoderBlock : public dsp::Processor<dsp::complex_t, dsp::stereo_t> {
    using base_type = dsp::Processor<dsp::complex_t, dsp::stereo_t>;
public:
    DecoderBlock(tetra::Decoder* t, dv::DvDecoder* d) : dec(t), dvDec(d) {}
    void setTetra(bool on) { tetra = on; }   // only while the block is stopped

    int run() {
        int count = base_type::_in->read();
        if (count < 0) { return -1; }
        audio.clear();
        if (tetra) { dec->process(reinterpret_cast<const tetra::cf*>(base_type::_in->readBuf), count, audio); }
        else { dvDec->process(reinterpret_cast<const dv::cf*>(base_type::_in->readBuf), count, audio); }
        base_type::_in->flush();
        int n = (int)std::min<size_t>(audio.size(), STREAM_BUFFER_SIZE);
        if (n) {
            for (int i = 0; i < n; i++) { base_type::out.writeBuf[i] = { audio[i], audio[i] }; }
            if (!base_type::out.swap(n)) { return -1; }
        }
        return count;
    }

private:
    tetra::Decoder* dec;
    dv::DvDecoder* dvDec;
    bool tetra = true;
    std::vector<float> audio;
};

class TetranosaurusModule : public ModuleManager::Instance {
public:
    TetranosaurusModule(std::string name)
        : name(name), decoder(model), dvDecoder(dvModel), block(&decoder, &dvDecoder), ui(name, model, decoder),
          dvUi(name, dvModel, dvDecoder, ui.showWindow) {
        config.acquire();
        if (!config.conf.contains(name)) {
            config.conf[name]["dmo"] = false;
            config.conf[name]["audio"] = 0;
            config.conf[name]["window"] = true;
            config.conf[name]["ksg"] = 0;
            config.conf[name]["sck"] = "";
        }
        auto& c = config.conf[name];
        ui.dmo = c["dmo"];
        mode = c.contains("mode") ? (int)c["mode"] : (ui.dmo ? MODE_DMO : MODE_TMO);
        if (mode < 0 || mode >= MODE_COUNT) { mode = MODE_TMO; }
        ui.audioMode = c["audio"];
        ui.showWindow = c["window"];
        if (c.contains("ksg")) { ui.ksg = c["ksg"]; }
        if (c.contains("sck")) {
            std::string sck = c["sck"];
            strncpy(ui.sckHex, sck.c_str(), sizeof(ui.sckHex) - 1);
        }
        if (c.contains("dmrAudio")) { dvUi.dmrAudio = c["dmrAudio"]; }
        if (c.contains("dvAudio")) { dvUi.dvAudio = c["dvAudio"]; }
        if (c.contains("refLines")) { dvUi.refLines = c["refLines"]; }
        config.release(true);
        ui.dmo = mode == MODE_DMO;
        decoder.setDmo(ui.dmo);
        decoder.setAudioMode(ui.audioMode);
        if (!isTetra(mode)) { dvDecoder.setMode(dvMode(mode)); }
        dvUi.applyAudio();
        block.setTetra(isTetra(mode));

        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, 0, modeBandwidth(mode), modeRate(mode),
            modeBandwidth(mode), modeBandwidth(mode), true);
        vfo->setSnapInterval(1);
        block.init(vfo->output);
        resamp.init(&block.out, 8000, audioSampRate);
        block.start();
        resamp.start();

        srChangeHandler.ctx = this;
        srChangeHandler.handler = sampleRateChangeHandler;
        stream.init(&resamp.out, &srChangeHandler, audioSampRate);
        core::configManager.acquire();
        newStream = !core::configManager.conf["streams"].contains(name);
        core::configManager.release();
        sigpath::sinkManager.registerStream(name, &stream);
        stream.start();

        redrawHandler.ctx = this;
        redrawHandler.handler = fftRedraw;
        gui::waterfall.onFFTRedraw.bindHandler(&redrawHandler);
        inputHandler.ctx = this;
        inputHandler.handler = waterfallInput;
        gui::waterfall.onInputProcess.bindHandler(&inputHandler);
        gui::menu.registerEntry(name, menuHandler, this, this);
    }

    ~TetranosaurusModule() {
        gui::menu.removeEntry(name);
        gui::waterfall.onFFTRedraw.unbindHandler(&redrawHandler);
        gui::waterfall.onInputProcess.unbindHandler(&inputHandler);
        stream.stop();
        if (enabled) {
            block.stop();
            resamp.stop();
            sigpath::vfoManager.deleteVFO(vfo);
        }
        sigpath::sinkManager.unregisterStream(name);
    }

    // SDR++ sends a stream it has no saved settings for to the "None" sink, so a new instance stays silent
    // until its sink is changed in the Sinks menu. Default to the audio device instead (the audio sink module
    // has registered it by post-init). Once a sink, volume or mute is set in the Sinks menu, SDR++ saves it and
    // that choice is kept.
    void postInit() {
        if (newStream) { sigpath::sinkManager.setStreamSink(name, "Audio"); }
    }

    void enable() {
        double bw = gui::waterfall.getBandwidth();
        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, std::clamp<double>(0, -bw / 2.0, bw / 2.0), modeBandwidth(mode),
            modeRate(mode), modeBandwidth(mode), modeBandwidth(mode), true);
        vfo->setSnapInterval(1);
        block.setInput(vfo->output);
        block.start();
        resamp.start();
        enabled = true;
    }

    void disable() {
        block.stop();
        resamp.stop();
        sigpath::vfoManager.deleteVFO(vfo);
        enabled = false;
    }

    bool isEnabled() { return enabled; }

private:
    static void menuHandler(void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        if (!_this->enabled) { style::beginDisabled(); }
        bool changed = _this->drawModeSelector();
        if (isTetra(_this->mode)) {
            changed |= _this->ui.drawMenu();
            _this->mode = _this->ui.dmo ? MODE_DMO : MODE_TMO;   // TMO/DMO is picked in the TETRA panel
        }
        else { changed |= _this->dvUi.drawMenu(); }
        if (changed) { _this->saveConfig(); }
        if (!_this->enabled) { style::endDisabled(); }
    }

    // System radio buttons in columns, like SDR++'s own demodulator selector, plus the window toggle.
    // TETRA returns to whichever of TMO/DMO was used last.
    bool drawModeSelector() {
        static const char* names[4] = { "TETRA", "DMR", "YSF", "D-STAR" };
        static const int modes[4] = { MODE_TMO, MODE_DMR, MODE_YSF, MODE_DSTAR };
        int sel = mode;
        ImGui::Columns(2, ("TetranosaurusModes##" + name).c_str(), false);   // two per row: fits the default menu width
        for (int i = 0; i < 4; i++) {
            bool on = i == 0 ? isTetra(mode) : mode == modes[i];
            if (ImGui::RadioButton((std::string(names[i]) + "##mode_" + name).c_str(), on) && !on) {
                sel = i == 0 ? (ui.dmo ? MODE_DMO : MODE_TMO) : modes[i];
            }
            ImGui::NextColumn();
        }
        ImGui::Columns(1, ("EndTetranosaurusModes##" + name).c_str(), false);
        bool changed = ImGui::Checkbox(("Monitor window##" + name).c_str(), &ui.showWindow);
        if (sel != mode) {
            selectMode(sel);
            changed = true;
        }
        return changed;
    }

    // Switch decoder; TETRA and the digital-voice modes need different VFO rates and bandwidths
    void selectMode(int m) {
        bool retune = isTetra(m) != isTetra(mode);
        if (enabled) { block.stop(); }
        mode = m;
        if (isTetra(mode)) {
            ui.dmo = mode == MODE_DMO;
            decoder.setDmo(ui.dmo);
        }
        if (!isTetra(mode)) {
            dvDecoder.setMode(dvMode(mode));
            dvUi.applyAudio();
        }
        block.setTetra(isTetra(mode));
        if (enabled && retune) {
            vfo->setBandwidthLimits(modeBandwidth(mode), modeBandwidth(mode), true);
            vfo->setSampleRate(modeRate(mode), modeBandwidth(mode));
        }
        if (enabled) { block.start(); }
    }

    static void fftRedraw(ImGui::WaterFall::FFTRedrawArgs args, void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        if (!_this->enabled) { return; }
        if (isTetra(_this->mode) ? _this->ui.drawWindow() : _this->dvUi.drawWindow()) { _this->saveConfig(); }
    }

    // Runs before the waterfall handles the mouse: clicks on the monitor window must not tune or drag the waterfall
    static void waterfallInput(ImGui::WaterFall::InputHandlerArgs args, void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        bool wants = isTetra(_this->mode) ? _this->ui.wantsInput() : _this->dvUi.wantsInput();
        if (_this->enabled && wants) { gui::waterfall.inputHandled = true; }
    }

    static void sampleRateChangeHandler(float sampleRate, void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        _this->audioSampRate = sampleRate;
        _this->resamp.tempStop();
        _this->resamp.setOutSamplerate(sampleRate);
        _this->resamp.tempStart();
    }

    void saveConfig() {
        decoder.setDmo(ui.dmo);
        decoder.setAudioMode(ui.audioMode);
        config.acquire();
        config.conf[name]["mode"] = mode;
        config.conf[name]["dmo"] = ui.dmo;
        config.conf[name]["audio"] = ui.audioMode;
        config.conf[name]["window"] = ui.showWindow;
        config.conf[name]["ksg"] = ui.ksg;
        config.conf[name]["sck"] = std::string(ui.sckHex);
        config.conf[name]["dmrAudio"] = dvUi.dmrAudio;
        config.conf[name]["dvAudio"] = dvUi.dvAudio;
        config.conf[name]["refLines"] = dvUi.refLines;
        config.release(true);
    }

    std::string name;
    bool enabled = true;
    int mode = MODE_TMO;
    tetra::Model model;
    tetra::Decoder decoder;
    dv::DvModel dvModel;
    dv::DvDecoder dvDecoder;
    DecoderBlock block;
    TetraUi ui;
    DvUi dvUi;

    VFOManager::VFO* vfo;
    dsp::multirate::RationalResampler<dsp::stereo_t> resamp;
    SinkManager::Stream stream;
    EventHandler<float> srChangeHandler;
    EventHandler<ImGui::WaterFall::FFTRedrawArgs> redrawHandler;
    EventHandler<ImGui::WaterFall::InputHandlerArgs> inputHandler;
    double audioSampRate = 48000;
    bool newStream = false;   // no saved sink settings for this instance's audio stream
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/tetranosaurus_config.json");
    config.load(def);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new TetranosaurusModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (TetranosaurusModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
