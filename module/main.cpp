// Tetranosaurus: TETRA TMO/DMO decoder module for SDR++, wrapping the in-house decoder core.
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
#include "ui.h"

SDRPP_MOD_INFO{
    /* Name:            */ "tetranosaurus",
    /* Description:     */ "TETRA TMO/DMO decoder and network monitor (Tetranosaurus)",
    /* Author:          */ "on4bcy",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ -1
};

ConfigManager config;

// DSP block: VFO baseband (72 kS/s) in, decoded speech (8 kHz) out
class TetraBlock : public dsp::Processor<dsp::complex_t, dsp::stereo_t> {
    using base_type = dsp::Processor<dsp::complex_t, dsp::stereo_t>;
public:
    TetraBlock(tetra::Decoder* d) : dec(d) {}

    int run() {
        int count = base_type::_in->read();
        if (count < 0) { return -1; }
        audio.clear();
        dec->process(reinterpret_cast<const tetra::cf*>(base_type::_in->readBuf), count, audio);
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
    std::vector<float> audio;
};

class TetranosaurusModule : public ModuleManager::Instance {
public:
    TetranosaurusModule(std::string name) : name(name), decoder(model), block(&decoder), ui(name, model, decoder) {
        config.acquire();
        if (!config.conf.contains(name)) {
            config.conf[name]["dmo"] = false;
            config.conf[name]["audio"] = 0;
            config.conf[name]["window"] = true;
            config.conf[name]["ksg"] = 0;
            config.conf[name]["sck"] = "";
        }
        ui.dmo = config.conf[name]["dmo"];
        ui.audioMode = config.conf[name]["audio"];
        ui.showWindow = config.conf[name]["window"];
        if (config.conf[name].contains("ksg")) { ui.ksg = config.conf[name]["ksg"]; }
        if (config.conf[name].contains("sck")) {
            std::string sck = config.conf[name]["sck"];
            strncpy(ui.sckHex, sck.c_str(), sizeof(ui.sckHex) - 1);
        }
        config.release(true);
        decoder.setDmo(ui.dmo);
        decoder.setAudioMode(ui.audioMode);

        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, 0, 25000, tetra::Demod::SAMPLE_RATE, 25000, 25000, true);
        vfo->setSnapInterval(1);
        block.init(vfo->output);
        resamp.init(&block.out, 8000, audioSampRate);
        block.start();
        resamp.start();

        srChangeHandler.ctx = this;
        srChangeHandler.handler = sampleRateChangeHandler;
        stream.init(&resamp.out, &srChangeHandler, audioSampRate);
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

    void postInit() {}

    void enable() {
        double bw = gui::waterfall.getBandwidth();
        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, std::clamp<double>(0, -bw / 2.0, bw / 2.0), 25000,
            tetra::Demod::SAMPLE_RATE, 25000, 25000, true);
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
        if (_this->ui.drawMenu()) { _this->saveConfig(); }
        if (!_this->enabled) { style::endDisabled(); }
    }

    static void fftRedraw(ImGui::WaterFall::FFTRedrawArgs args, void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        if (!_this->enabled) { return; }
        if (_this->ui.drawWindow()) { _this->saveConfig(); }
    }

    // Runs before the waterfall handles the mouse: clicks on the monitor window must not tune or drag the waterfall
    static void waterfallInput(ImGui::WaterFall::InputHandlerArgs args, void* ctx) {
        auto* _this = (TetranosaurusModule*)ctx;
        if (_this->enabled && _this->ui.wantsInput()) { gui::waterfall.inputHandled = true; }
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
        config.conf[name]["dmo"] = ui.dmo;
        config.conf[name]["audio"] = ui.audioMode;
        config.conf[name]["window"] = ui.showWindow;
        config.conf[name]["ksg"] = ui.ksg;
        config.conf[name]["sck"] = std::string(ui.sckHex);
        config.release(true);
    }

    std::string name;
    bool enabled = true;
    tetra::Model model;
    tetra::Decoder decoder;
    TetraBlock block;
    TetraUi ui;

    VFOManager::VFO* vfo;
    dsp::multirate::RationalResampler<dsp::stereo_t> resamp;
    SinkManager::Stream stream;
    EventHandler<float> srChangeHandler;
    EventHandler<ImGui::WaterFall::FFTRedrawArgs> redrawHandler;
    EventHandler<ImGui::WaterFall::InputHandlerArgs> inputHandler;
    double audioSampRate = 48000;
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
