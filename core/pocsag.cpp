#include "pocsag.h"
#include <cmath>
#include <cstdio>

namespace pocsag {

static int popcount32(uint32_t v) {
    int n = 0;
    for (; v; v &= v - 1) { n++; }
    return n;
}

// ---- BCH(31,21), generator x^10+x^9+x^8+x^6+x^5+x^3+1 ----

static constexpr uint32_t GEN = 0x769;

static uint32_t syndrome(uint32_t w31) {
    for (int i = 30; i >= 10; i--) {
        if (w31 & (1u << i)) { w31 ^= GEN << (i - 10); }
    }
    return w31 & 0x3FF;
}

// syndrome -> error pattern of every one- and two-bit error in the 31-bit word (distance 5: all unique)
static const std::vector<uint32_t>& errorTable() {
    static const std::vector<uint32_t> t = [] {
        std::vector<uint32_t> v(1024, 0);
        for (int i = 0; i < 31; i++) {
            v[syndrome(1u << i)] = 1u << i;
            for (int j = i + 1; j < 31; j++) { v[syndrome((1u << i) | (1u << j))] = (1u << i) | (1u << j); }
        }
        return v;
    }();
    return t;
}

int bchCorrect(uint32_t& cw) {
    uint32_t w = cw >> 1;
    int errs = 0;
    if (uint32_t s = syndrome(w)) {
        uint32_t e = errorTable()[s];
        if (!e) { return -1; }
        w ^= e;
        errs = popcount32(e);
    }
    uint32_t out = (w << 1) | (cw & 1);
    if (popcount32(out) & 1) {   // even parity over all 32 bits
        if (errs >= 2) { return -1; }
        out ^= 1;
        errs++;
    }
    cw = out;
    return errs;
}

uint32_t bchEncode(uint32_t data21) {
    uint32_t w = (data21 & 0x1FFFFF) << 10;
    w |= syndrome(w);
    uint32_t cw = w << 1;
    return cw | (popcount32(cw) & 1);
}

// ---- content ----

std::string decodeNumeric(const std::vector<uint8_t>& bits) {
    static const char table[] = "0123456789.U -][";
    std::string s;
    for (size_t i = 0; i + 4 <= bits.size(); i += 4) {
        int v = bits[i] | (bits[i + 1] << 1) | (bits[i + 2] << 2) | (bits[i + 3] << 3);   // sent LSB first
        s += table[v];
    }
    while (!s.empty() && s.back() == ' ') { s.pop_back(); }   // padding
    return s;
}

std::string decodeAlpha(const std::vector<uint8_t>& bits) {
    std::vector<int> chars;
    for (size_t i = 0; i + 7 <= bits.size(); i += 7) {
        int c = 0;
        for (int k = 0; k < 7; k++) { c |= bits[i + k] << k; }   // sent LSB first
        chars.push_back(c);
    }
    // padding and terminators at the end
    while (!chars.empty() && (chars.back() == 0 || chars.back() == 3 || chars.back() == 4 || chars.back() == 0x7F)) { chars.pop_back(); }
    static const char* names[32] = { "NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS", "HT", "LF", "VT", "FF", "CR", "SO", "SI",
                                     "DLE", "DC1", "DC2", "DC3", "DC4", "NAK", "SYN", "ETB", "CAN", "EM", "SUB", "ESC", "FS", "GS", "RS", "US" };
    std::string s;
    for (int c : chars) {
        if (c >= 0x20 && c < 0x7F) { s += (char)c; }
        else if (c < 0x20) { s += std::string("<") + names[c] + ">"; }
        else { s += "<DEL>"; }
    }
    return s;
}

// Share of characters that look like real text / real numbers, to pick a content type automatically
static double alphaScore(const std::vector<uint8_t>& bits) {
    int good = 0, n = 0;
    for (size_t i = 0; i + 7 <= bits.size(); i += 7) {
        int c = 0;
        for (int k = 0; k < 7; k++) { c |= bits[i + k] << k; }
        if (c == 0 || c == 3 || c == 4) { continue; }
        n++;
        good += (c >= 0x20 && c < 0x7F) || c == '\n' || c == '\r';
    }
    return n ? (double)good / n : 0;
}

static double numericScore(const std::string& s) {
    if (s.empty()) { return 0; }
    int good = 0;
    for (char c : s) { good += (c >= '0' && c <= '9') || c == ' ' || c == '-'; }
    return (double)good / s.size();
}

// ---- framing ----

void Framer::bit(int b) {
    sr = (sr << 1) | (b & 1);
    switch (state) {
    case State::Hunt:
        if (popcount32(sr ^ SYNC) <= 2) { inverted = false; }
        else if (popcount32(~sr ^ SYNC) <= 2) { inverted = true; }
        else { return; }
        state = State::Batch;
        nbits = cwIndex = 0;
        cur.fill(CwInfo());
        return;
    case State::Batch:
        if (++nbits < 32) { return; }
        nbits = 0;
        codeword(inverted ? ~sr : sr, cwIndex++);
        if (cwIndex == 16) {
            lastBatch = cur;
            batches++;
            state = State::NextSync;
        }
        return;
    case State::NextSync:
        if (++nbits < 32) { return; }
        nbits = 0;
        if (popcount32((inverted ? ~sr : sr) ^ SYNC) <= 4) {
            state = State::Batch;
            cwIndex = 0;
            cur.fill(CwInfo());
        }
        else { flush(); }   // no further batch: end of transmission
        return;
    }
}

void Framer::codeword(uint32_t cw, int index) {
    codewordsTotal++;
    int c = bchCorrect(cw);
    CwInfo& info = cur[index];
    if (c < 0) {
        codewordsBad++;
        info.kind = CwKind::Bad;
        if (active) {
            msg.uncorrectable++;
            if (cw & 0x80000000) {   // most likely still message data: keep the bits so the text keeps its length
                for (int i = 30; i >= 11; i--) { payload.push_back((cw >> i) & 1); }
                msg.codewords++;
            }
        }
        return;
    }
    info.corrected = (uint8_t)c;
    if (cw == IDLE) {
        info.kind = CwKind::Idle;
        emit();
        return;
    }
    if (cw & 0x80000000) {
        info.kind = CwKind::Message;
        if (!active) { return; }   // its address codeword was lost
        for (int i = 30; i >= 11; i--) { payload.push_back((cw >> i) & 1); }
        msg.codewords++;
        msg.corrected += c;
        return;
    }
    info.kind = CwKind::Address;
    emit();
    msg = Message();
    // 18 address bits from the codeword, the low 3 bits of the RIC from the frame position
    msg.ric = (((cw >> 13) & 0x3FFFF) << 3) | (uint32_t)(index / 2);
    msg.function = (cw >> 11) & 3;
    msg.baud = baud;
    msg.corrected = c;
    payload.clear();
    active = true;
}

void Framer::emit() {
    if (!active) { return; }
    active = false;
    msg.toneOnly = payload.empty();
    if (!msg.toneOnly) {
        msg.numeric = decodeNumeric(payload);
        msg.alpha = decodeAlpha(payload);
        bool num;
        if (content == Content::Numeric) { num = true; }
        else if (content == Content::Alpha) { num = false; }
        else {
            double ns = numericScore(msg.numeric), as = alphaScore(payload);
            // function 0 is the usual numeric function; otherwise numeric only when the text makes no sense
            num = (msg.function == 0 && ns >= 0.9) || (as < 0.85 && ns >= 0.9) || payload.size() < 7;
        }
        msg.numericChosen = num;
        msg.text = num ? msg.numeric : msg.alpha;
    }
    if (onMessage) { onMessage(msg); }
}

void Framer::flush() {
    emit();
    state = State::Hunt;
}

// ---- 2-FSK bit recovery ----

FskDemod::FskDemod(double sampleRate, double baud) : rate(sampleRate) {
    len = std::max(2, (int)std::lround(rate / baud));
    hist.assign(len, 0.0f);
    step = (int32_t)std::llround(4294967296.0 * baud / rate);
    decay = (float)(1.0 - std::exp(-1.0 / (64.0 * rate / baud)));   // levels forget over ~64 bits
}

void FskDemod::process(const float* x, int n) {
    const float attack = 4.0f / len;
    for (int i = 0; i < n; i++) {
        // moving average over one bit = integrate and dump once the clock samples at the right moment
        sum += x[i] - hist[pos];
        hist[pos] = x[i];
        if (++pos == len) { pos = 0; }
        float y = (float)(sum / len);
        peak += (y - peak) * (y > peak ? attack : decay);
        valley += (y - valley) * (y < valley ? attack : decay);
        int b = y > 0.5f * (peak + valley);
        int32_t prev = phase;
        phase = (int32_t)((uint32_t)phase + (uint32_t)step);
        if (prev > 0 && phase < 0 && onBit) { onBit(b); }
        if (b != last) {
            phase = (int32_t)(phase * (tracking ? 0.8f : 0.5f));
            last = b;
        }
    }
}

} // namespace pocsag
