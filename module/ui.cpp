#include "ui.h"
#include <gui/style.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

using namespace pocsag;

static const ImVec4 DIM(0.62f, 0.62f, 0.62f, 1.0f);
static const ImVec4 GOOD(0.45f, 0.82f, 0.45f, 1.0f);
static const ImVec4 WARN(0.95f, 0.65f, 0.25f, 1.0f);
static const int RATES[3] = { 512, 1200, 2400 };

static std::string clockStr(time_t t) {
    char b[16];
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    strftime(b, sizeof b, "%H:%M:%S", &tm);
    return b;
}

static std::string ago(time_t then, time_t now) {
    long d = (long)(now - then);
    char b[32];
    if (d < 60) { snprintf(b, sizeof b, "%ld s", std::max(0L, d)); }
    else if (d < 3600) { snprintf(b, sizeof b, "%ld min", d / 60); }
    else if (d < 86400) { snprintf(b, sizeof b, "%ld h %02ld", d / 3600, (d % 3600) / 60); }
    else { snprintf(b, sizeof b, "%ld d", d / 86400); }
    return b;
}

static bool matches(const std::string& hay, const char* needle) {
    if (!needle[0]) { return true; }
    std::string h = hay, n = needle;
    for (auto& c : h) { c = (char)tolower((unsigned char)c); }
    for (auto& c : n) { c = (char)tolower((unsigned char)c); }
    return h.find(n) != std::string::npos;
}

PocsagUi::PocsagUi(const std::string& name, Store& store) : name(name), st(store) {}

bool PocsagUi::drawMenu() {
    bool changed = false;
    changed |= ImGui::Checkbox(("Show window##pocsag_win_" + name).c_str(), &showWindow);
    ImGui::TextUnformatted("Bit rates");
    for (int i = 0; i < 3; i++) {
        ImGui::SameLine();
        changed |= ImGui::Checkbox((std::to_string(RATES[i]) + "##pocsag_rate_" + name).c_str(), &rateOn[i]);
    }
    ImGui::LeftLabel("Content");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    changed |= ImGui::Combo(("##pocsag_content_" + name).c_str(), &content, "Auto\0Numeric\0Alphanumeric\0");
    changed |= ImGui::Checkbox(("Log pages to file##pocsag_log_" + name).c_str(), &logToFile);
    if (logToFile && !logPath.empty()) {
        ImGui::TextColored(DIM, "%s", logPath.c_str());
        if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", logPath.c_str()); }
    }
    RxStatus s[3];
    size_t pages;
    {
        std::lock_guard<std::mutex> lk(st.mtx);
        for (int i = 0; i < 3; i++) { s[i] = st.status[i]; }
        pages = st.log.size();
    }
    for (int i = 0; i < 3; i++) {
        if (i) { ImGui::SameLine(); }
        ImGui::TextColored(!rateOn[i] ? ImVec4(0.4f, 0.4f, 0.4f, 1) : s[i].sync ? GOOD : DIM, "%d", RATES[i]);
    }
    ImGui::SameLine();
    ImGui::Text("  %zu pages", pages);
    return changed;
}

bool PocsagUi::wantsInput() {
    if (!winVisible) {
        captured = typing = false;
        return false;
    }
    ImVec2 mp = ImGui::GetMousePos();
    bool inside = mp.x >= winMin.x && mp.x < winMax.x && mp.y >= winMin.y && mp.y < winMax.y;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { captured = inside; }
    else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) { captured = false; }
    return inside || captured || typing;
}

bool PocsagUi::drawWindow() {
    winVisible = false;
    typing = false;
    if (!showWindow) { return false; }
    bool changed = false;
    ImGui::SetNextWindowSize(ImVec2(940, 560), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(360, 130), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(1.0f);
    bool open = true;
    if (ImGui::Begin(("POCSAG##pocsag_window_" + name).c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
        winMin = ImGui::GetWindowPos();
        winMax = ImVec2(winMin.x + ImGui::GetWindowSize().x, winMin.y + ImGui::GetWindowSize().y);
        winVisible = true;
        header();
        batchStrip();
        ImGui::Spacing();
        if (ImGui::BeginTabBar(("##pocsag_tabs_" + name).c_str())) {
            if (ImGui::BeginTabItem(("Pages##pocsag_tp_" + name).c_str())) {
                pagesTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(("RICs##pocsag_tr_" + name).c_str())) {
                ricsTab();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        typing = ImGui::GetIO().WantTextInput && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    }
    ImGui::End();
    if (!open) {
        showWindow = false;
        changed = true;
    }
    return changed;
}

// One line per bit rate: sync state, batches, share of codewords that needed or failed correction
void PocsagUi::header() {
    RxStatus s[3];
    size_t pages, rics;
    {
        std::lock_guard<std::mutex> lk(st.mtx);
        for (int i = 0; i < 3; i++) { s[i] = st.status[i]; }
        pages = st.log.size();
        rics = st.rics.size();
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = ImGui::GetTextLineHeight();
    for (int i = 0; i < 3; i++) {
        if (i) { ImGui::SameLine(0, 22); }
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImU32 c = !rateOn[i] ? IM_COL32(60, 60, 60, 255) : s[i].sync ? IM_COL32(70, 200, 80, 255) : IM_COL32(100, 100, 100, 255);
        dl->AddCircleFilled(ImVec2(p.x + h / 2, p.y + h / 2), h / 2 - 2, c);
        ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine(0, 4);
        ImGui::Text("%d bd", RATES[i]);
        ImGui::SameLine();
        if (!rateOn[i]) { ImGui::TextColored(DIM, "off"); }
        else if (s[i].codewords) {
            ImGui::TextColored(DIM, "%llu batches, %.1f %% bad", (unsigned long long)s[i].batches, 100.0 * s[i].bad / s[i].codewords);
        }
        else { ImGui::TextColored(DIM, "no batches"); }
    }
    ImGui::SameLine(0, 22);
    ImGui::Text("%zu pages  %zu RICs", pages, rics);
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 60);
    if (ImGui::Button(("Clear##pocsag_clear_" + name).c_str(), ImVec2(60, 0))) { st.clear(); }
}

// The 16 codewords of the most recent batch, in frame order: what was on air, and how clean it was
void PocsagUi::batchStrip() {
    RxStatus s[3];
    {
        std::lock_guard<std::mutex> lk(st.mtx);
        for (int i = 0; i < 3; i++) { s[i] = st.status[i]; }
    }
    for (int i = 0; i < 3; i++) {
        if (s[i].batches != stripBatches[i]) {
            stripBatches[i] = s[i].batches;
            stripRate = i;
        }
    }
    const RxStatus& r = s[stripRate];
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float label = 130, cell = std::max(18.0f, (w - label - 8 - 7 * 5) / 16 - 3), ch = 22;   // frames (pairs) 5 px apart
    ImGui::Dummy(ImVec2(w, ch + ImGui::GetTextLineHeight() + 4));
    char lb[48];
    snprintf(lb, sizeof lb, "Last batch, %d bd", RATES[stripRate]);
    dl->AddText(ImVec2(p.x, p.y + 3), ImGui::GetColorU32(DIM), lb);
    for (int k = 0; k < 16; k++) {
        const CwInfo& c = r.lastBatch[k];
        ImVec2 a(p.x + label + k * (cell + 3) + (k / 2) * 5, p.y), b(a.x + cell, a.y + ch);
        ImU32 fill;
        const char* t;
        switch (c.kind) {
        case CwKind::Address: fill = IM_COL32(52, 101, 196, 255), t = "ADR"; break;
        case CwKind::Message: fill = IM_COL32(36, 140, 70, 255), t = "MSG"; break;
        case CwKind::Idle: fill = IM_COL32(70, 70, 70, 255), t = "idle"; break;
        case CwKind::Bad: fill = IM_COL32(190, 50, 40, 255), t = "BAD"; break;
        default: fill = IM_COL32(40, 40, 40, 255), t = ""; break;
        }
        dl->AddRectFilled(a, b, fill, 2.0f);
        if (c.corrected) { dl->AddRect(a, b, IM_COL32(240, 170, 50, 255), 2.0f, 0, 2.0f); }
        ImVec2 ts = ImGui::CalcTextSize(t);
        if (ts.x < cell - 2) { dl->AddText(ImVec2(a.x + (cell - ts.x) / 2, a.y + (ch - ts.y) / 2), IM_COL32(235, 235, 235, 255), t); }
        if (k % 2 == 0) {   // frame number under each pair
            char fn[4];
            snprintf(fn, sizeof fn, "%d", k / 2);
            dl->AddText(ImVec2(a.x + cell + 1 - ImGui::CalcTextSize(fn).x / 2, b.y + 1), ImGui::GetColorU32(DIM), fn);
        }
    }
    if (ImGui::IsMouseHoveringRect(ImVec2(p.x + label, p.y), ImVec2(p.x + w, p.y + ch))) {
        ImGui::SetTooltip("Codewords of the last batch in frame order (frame = RIC mod 8).\n"
                          "Blue: address, green: message, grey: idle, red: uncorrectable.\nOrange border: bits corrected.");
    }
}

void PocsagUi::pagesTab() {
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint(("##pocsag_filter_" + name).c_str(), "filter (RIC or text)", filter, sizeof(filter));
    ImGui::SameLine();
    ImGui::Checkbox(("Hide tone-only##pocsag_hide_" + name).c_str(), &hideTone);
    ImGui::SameLine();
    ImGui::Checkbox(("Follow##pocsag_follow_" + name).c_str(), &follow);
    std::lock_guard<std::mutex> lk(st.mtx);
    std::vector<const PageEntry*> rows;
    for (auto& e : st.log) {
        if (hideTone && e.m.toneOnly) { continue; }
        if (filter[0] && !matches(std::to_string(e.m.ric) + " " + e.m.text, filter)) { continue; }
        rows.push_back(&e);
    }
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable |
                        ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable(("##pocsag_pages_" + name).c_str(), 6, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        auto w = [](const char* s) { return ImGui::CalcTextSize(s).x + 8; };
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, w("00:00:00"));
        ImGui::TableSetupColumn("RIC", ImGuiTableColumnFlags_WidthFixed, w("0000000"));
        ImGui::TableSetupColumn("Fn", ImGuiTableColumnFlags_WidthFixed, w("Fn"));
        ImGui::TableSetupColumn("Baud", ImGuiTableColumnFlags_WidthFixed, w("Baud"));
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, w("alpha"));
        ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin((int)rows.size());
        while (clip.Step()) {
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                const PageEntry& e = *rows[i];
                const Message& m = e.m;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextColored(DIM, "%s", clockStr(e.t).c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%u", m.ric);
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%c", 'A' + m.function);
                ImGui::TableSetColumnIndex(3);
                ImGui::TextColored(DIM, "%d", m.baud);
                ImGui::TableSetColumnIndex(4);
                ImGui::TextUnformatted(m.toneOnly ? "tone" : m.numericChosen ? "num" : "alpha");
                ImGui::TableSetColumnIndex(5);
                if (m.toneOnly) { ImGui::TextColored(DIM, "-"); }
                else if (m.uncorrectable) { ImGui::TextColored(WARN, "%s", m.text.c_str()); }
                else { ImGui::TextUnformatted(m.text.c_str()); }
                if (!m.toneOnly && ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(560);
                    ImGui::TextUnformatted(m.text.c_str());
                    ImGui::Separator();
                    ImGui::TextColored(DIM, "numeric: %s", m.numeric.c_str());
                    ImGui::TextColored(DIM, "%d codewords, %d bits corrected, %d uncorrectable", m.codewords, m.corrected, m.uncorrectable);
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }
        }
        if (follow && st.serial != seenSerial) {
            ImGui::SetScrollHereY(1.0f);
            seenSerial = st.serial;
        }
        ImGui::EndTable();
    }
}

void PocsagUi::ricsTab() {
    time_t now = time(nullptr);
    std::lock_guard<std::mutex> lk(st.mtx);
    std::vector<const RicStat*> rows;
    for (auto& [k, r] : st.rics) { rows.push_back(&r); }
    ImGuiTableFlags f = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable |
                        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable;
    if (ImGui::BeginTable(("##pocsag_rics_" + name).c_str(), 5, f, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("RIC", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("0000000").x + 8);
        ImGui::TableSetupColumn("Pages", ImGuiTableColumnFlags_PreferSortDescending);
        ImGui::TableSetupColumn("Last", ImGuiTableColumnFlags_DefaultSort);
        ImGui::TableSetupColumn("Baud");
        ImGui::TableSetupColumn("Last message", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoSort);
        ImGui::TableHeadersRow();
        if (ImGuiTableSortSpecs* ss = ImGui::TableGetSortSpecs(); ss && ss->SpecsCount) {
            int col = ss->Specs[0].ColumnIndex;
            bool asc = ss->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
            auto key = [&](const RicStat* r) -> long long { return col == 0 ? r->ric : col == 1 ? r->pages : col == 2 ? -(long long)r->last : r->baud; };
            std::stable_sort(rows.begin(), rows.end(), [&](const RicStat* a, const RicStat* b) { return asc ? key(a) < key(b) : key(a) > key(b); });
        }
        for (const RicStat* r : rows) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable((std::to_string(r->ric) + "##pocsag_ric_" + name).c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                snprintf(filter, sizeof filter, "%u", r->ric);
            }
            if (ImGui::IsItemHovered()) { ImGui::SetTooltip("Click to filter the pages on this RIC"); }
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%d", r->pages);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextColored(DIM, "%s", ago(r->last, now).c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::TextColored(DIM, "%d", r->baud);
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(r->lastText.c_str());
        }
        ImGui::EndTable();
    }
}
