#pragma once
// Pages received, and a summary per RIC. Written from the DSP thread, read by the UI thread through `mtx`.
#include "../core/pocsag.h"
#include <array>
#include <ctime>
#include <memory>
#include <vector>
#include <deque>
#include <map>
#include <mutex>
#include <string>

struct PageEntry {
    uint64_t serial;
    time_t t;
    pocsag::Message m;
};

struct RicStat {
    uint32_t ric = 0;
    int pages = 0;
    time_t first = 0, last = 0;
    int baud = 0, function = 0;
    std::string lastText;
};

// Receiver state copied from the DSP thread after every block, for the header and the batch strip
struct RxStatus {
    int baud = 0;
    bool enabled = true;
    bool sync = false;
    uint64_t batches = 0, codewords = 0, bad = 0;
    std::array<pocsag::CwInfo, 16> lastBatch{};
};

class Store {
public:
    static constexpr size_t MAX_LOG = 5000;

    void add(const pocsag::Message& m, time_t now) {
        std::lock_guard<std::mutex> lk(mtx);
        log.push_back({ ++serial, now, m });
        if (log.size() > MAX_LOG) { log.pop_front(); }
        RicStat& r = rics[m.ric];
        if (!r.pages) { r.first = now; }
        r.ric = m.ric;
        r.pages++;
        r.last = now;
        r.baud = m.baud;
        r.function = m.function;
        if (!m.toneOnly) { r.lastText = m.text; }
    }

    void clear() {
        std::lock_guard<std::mutex> lk(mtx);
        log.clear();
        rics.clear();
    }

    void snapshot(const std::vector<std::unique_ptr<pocsag::Receiver>>& rx) {
        std::lock_guard<std::mutex> lk(mtx);
        for (size_t i = 0; i < rx.size() && i < 3; i++) {
            const pocsag::Receiver& r = *rx[i];
            status[i] = { r.baud, r.enabled, r.framer.inSync(), r.framer.batches, r.framer.codewordsTotal, r.framer.codewordsBad, r.framer.lastBatch };
        }
    }

    std::mutex mtx;
    RxStatus status[3];
    std::deque<PageEntry> log;
    std::map<uint32_t, RicStat> rics;
    uint64_t serial = 0;
};
