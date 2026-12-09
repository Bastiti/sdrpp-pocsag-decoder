#pragma once
#include "store.h"
#include <imgui.h>
#include <string>

class PocsagUi {
public:
    PocsagUi(const std::string& name, Store& store);

    // Both return true when a persisted setting changed
    bool drawMenu();
    bool drawWindow();
    // True when mouse or keyboard input belongs to the window, so the waterfall behind it must ignore it
    bool wantsInput();

    // Settings (persisted by the module)
    bool showWindow = true;
    bool rateOn[3] = { true, true, true };
    int content = 0;   // pocsag::Content
    bool logToFile = false;
    bool hideTone = false;
    std::string logPath;

private:
    void header();
    void batchStrip();
    void pagesTab();
    void ricsTab();

    std::string name;
    Store& st;
    char filter[64] = "";
    bool follow = true;
    uint64_t seenSerial = 0;
    int stripRate = 1;   // receiver whose last batch is shown (the most recently active one)
    uint64_t stripBatches[3] = { 0, 0, 0 };

    bool winVisible = false, typing = false, captured = false;
    ImVec2 winMin, winMax;
};
