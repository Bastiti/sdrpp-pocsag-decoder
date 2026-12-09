// POCSAG pager decoder module for SDR++: 512, 1200 and 2400 bd in parallel on one 12.5 kHz FM channel,
// with a page log, a per-RIC summary, a live view of the last batch and an optional log file.
#include <imgui.h>
#include <config.h>
#include <core.h>
#include <gui/gui.h>
#include <gui/style.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <dsp/sink/handler_sink.h>
#include <utils/flog.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include "../core/decoder.h"
#include "store.h"
#include "ui.h"

SDRPP_MOD_INFO{
    /* Name:            */ "pocsag_decoder",
    /* Description:     */ "POCSAG pager decoder (512/1200/2400 bd)",
    /* Author:          */ "on4bcy",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ -1
};

ConfigManager config;

class PocsagModule : public ModuleManager::Instance {
public:
    PocsagModule(std::string name) : name(name), ui(name, store) {
        config.acquire();
        if (!config.conf.contains(name) || !config.conf[name].is_object()) { config.conf[name] = json::object(); }
        auto& c = config.conf[name];
        if (c.contains("window")) { ui.showWindow = c["window"]; }
        if (c.contains("rates")) {
            for (int i = 0; i < 3 && i < (int)c["rates"].size(); i++) { ui.rateOn[i] = c["rates"][i]; }
        }
        if (c.contains("content")) { ui.content = std::clamp((int)c["content"], 0, 2); }
        if (c.contains("log")) { ui.logToFile = c["log"]; }
        if (c.contains("hideTone")) { ui.hideTone = c["hideTone"]; }
        config.release();
        saveConfig();   // writes the defaults on first use
        ui.logPath = (std::filesystem::u8path(core::args["root"].s()) / ("pocsag_" + name + ".log")).u8string();
        applySettings();

        decoder.setOnMessage([this](const pocsag::Message& m) { onMessage(m); });
        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, 0, BANDWIDTH, pocsag::Decoder::SAMPLE_RATE, BANDWIDTH, BANDWIDTH, true);
        vfo->setSnapInterval(1);
        sink.init(vfo->output, handler, this);
        sink.start();

        redrawHandler.ctx = this;
        redrawHandler.handler = fftRedraw;
        gui::waterfall.onFFTRedraw.bindHandler(&redrawHandler);
        inputHandler.ctx = this;
        inputHandler.handler = waterfallInput;
        gui::waterfall.onInputProcess.bindHandler(&inputHandler);
        gui::menu.registerEntry(name, menuHandler, this, this);
    }

    ~PocsagModule() {
        gui::menu.removeEntry(name);
        gui::waterfall.onFFTRedraw.unbindHandler(&redrawHandler);
        gui::waterfall.onInputProcess.unbindHandler(&inputHandler);
        if (enabled) {
            sink.stop();
            sigpath::vfoManager.deleteVFO(vfo);
        }
        if (logFile) { fclose(logFile); }
    }

    void postInit() {}

    void enable() {
        double bw = gui::waterfall.getBandwidth();
        vfo = sigpath::vfoManager.createVFO(name, ImGui::WaterfallVFO::REF_CENTER, std::clamp<double>(0, -bw / 2.0, bw / 2.0), BANDWIDTH,
                                            pocsag::Decoder::SAMPLE_RATE, BANDWIDTH, BANDWIDTH, true);
        vfo->setSnapInterval(1);
        sink.setInput(vfo->output);
        sink.start();
        enabled = true;
    }

    void disable() {
        sink.stop();
        sigpath::vfoManager.deleteVFO(vfo);
        enabled = false;
    }

    bool isEnabled() { return enabled; }

private:
    static constexpr double BANDWIDTH = 12500;

    static void handler(dsp::complex_t* data, int count, void* ctx) {
        auto* _this = (PocsagModule*)ctx;
        std::lock_guard<std::mutex> lk(_this->decMtx);
        _this->decoder.processIq(reinterpret_cast<const pocsag::cf*>(data), count);
        _this->store.snapshot(_this->decoder.rx);
    }

    void onMessage(const pocsag::Message& m) {
        time_t now = time(nullptr);
        store.add(m, now);
        std::lock_guard<std::mutex> lk(logMtx);
        if (!logFile) { return; }
        char ts[32];
        struct tm tm;
#ifdef _WIN32
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
        fprintf(logFile, "%s %4d RIC %7u %c %s %s\n", ts, m.baud, m.ric, 'A' + m.function,
                m.toneOnly ? "tone " : m.numericChosen ? "num  " : "alpha", m.text.c_str());
        fflush(logFile);
    }

    // Rates, content type and log file from the settings
    void applySettings() {
        {
            std::lock_guard<std::mutex> lk(decMtx);
            for (int i = 0; i < 3; i++) {
                auto& r = *decoder.rx[i];
                if (r.enabled && !ui.rateOn[i]) { r.framer.flush(); }
                r.enabled = ui.rateOn[i];
            }
            decoder.setContent((pocsag::Content)ui.content);
        }
        std::lock_guard<std::mutex> lk(logMtx);
        if (ui.logToFile && !logFile) {
            logFile = fopen(ui.logPath.c_str(), "a");
            if (!logFile) { flog::error("POCSAG: cannot open {}", ui.logPath); }
        }
        else if (!ui.logToFile && logFile) {
            fclose(logFile);
            logFile = nullptr;
        }
    }

    static void menuHandler(void* ctx) {
        auto* _this = (PocsagModule*)ctx;
        if (!_this->enabled) { style::beginDisabled(); }
        if (_this->ui.drawMenu()) {
            _this->applySettings();
            _this->saveConfig();
        }
        if (!_this->enabled) { style::endDisabled(); }
    }

    static void fftRedraw(ImGui::WaterFall::FFTRedrawArgs args, void* ctx) {
        auto* _this = (PocsagModule*)ctx;
        if (!_this->enabled) { return; }
        bool hide = _this->ui.hideTone;
        if (_this->ui.drawWindow() || hide != _this->ui.hideTone) { _this->saveConfig(); }
    }

    // Runs before the waterfall handles the mouse: clicks and drags on the window must not tune the waterfall
    static void waterfallInput(ImGui::WaterFall::InputHandlerArgs args, void* ctx) {
        auto* _this = (PocsagModule*)ctx;
        if (_this->enabled && _this->ui.wantsInput()) { gui::waterfall.inputHandled = true; }
    }

    void saveConfig() {
        config.acquire();
        auto& c = config.conf[name];
        c["window"] = ui.showWindow;
        c["rates"] = { ui.rateOn[0], ui.rateOn[1], ui.rateOn[2] };
        c["content"] = ui.content;
        c["log"] = ui.logToFile;
        c["hideTone"] = ui.hideTone;
        config.release(true);
    }

    std::string name;
    bool enabled = true;
    pocsag::Decoder decoder;
    std::mutex decMtx;
    Store store;
    PocsagUi ui;
    std::mutex logMtx;
    FILE* logFile = nullptr;

    VFOManager::VFO* vfo;
    dsp::sink::Handler<dsp::complex_t> sink;
    EventHandler<ImGui::WaterFall::FFTRedrawArgs> redrawHandler;
    EventHandler<ImGui::WaterFall::InputHandlerArgs> inputHandler;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/pocsag_decoder_config.json");
    config.load(def);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) { return new PocsagModule(name); }

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) { delete (PocsagModule*)instance; }

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
