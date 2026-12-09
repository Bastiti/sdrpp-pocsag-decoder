// Unit and loopback tests: BCH(31,21), content decoding, and full transmissions at 512/1200/2400 bd through
// FSK -> complex baseband with noise, carrier offset and both polarities.
#include "../core/decoder.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <string>

using namespace pocsag;

static int fails = 0, checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

struct Page {
    uint32_t ric;
    int function;
    std::string text;
    bool alpha;
};

static void pushCw(std::vector<int>& bits, uint32_t cw) {
    for (int i = 31; i >= 0; i--) { bits.push_back((cw >> i) & 1); }
}

// Encodes pages into one transmission: 576-bit preamble, then batches of sync + 8 frames x 2 codewords
static std::vector<int> encode(const std::vector<Page>& pages) {
    std::vector<uint32_t> cws;   // codewords in transmission order, batch syncs added afterwards
    for (const Page& p : pages) {
        int frame = p.ric & 7;
        while ((int)(cws.size() % 16) / 2 != frame || cws.size() % 2) { cws.push_back(IDLE); }   // wait for our frame
        cws.push_back(bchEncode(((p.ric >> 3) << 2) | (uint32_t)p.function));
        std::vector<int> payload;
        if (p.text.empty()) { continue; }   // tone only: the address codeword alone
        if (p.alpha) {
            for (char c : p.text) {
                for (int k = 0; k < 7; k++) { payload.push_back((c >> k) & 1); }
            }
            for (int k = 0; k < 7; k++) { payload.push_back((4 >> k) & 1); }   // EOT
        }
        else {
            static const std::string tab = "0123456789.U -][";
            for (char c : p.text) {
                int v = (int)tab.find(c);
                for (int k = 0; k < 4; k++) { payload.push_back((v >> k) & 1); }
            }
            while (payload.size() % 20) {   // pad with spaces
                for (int k = 0; k < 4; k++) { payload.push_back((0xC >> k) & 1); }
            }
        }
        while (payload.size() % 20) { payload.push_back(0); }
        for (size_t i = 0; i < payload.size(); i += 20) {
            uint32_t d = 1u << 20;
            for (int k = 0; k < 20; k++) { d |= (uint32_t)payload[i + k] << (19 - k); }
            cws.push_back(bchEncode(d));
        }
    }
    cws.push_back(IDLE);   // terminate the last message
    while (cws.size() % 16) { cws.push_back(IDLE); }
    std::vector<int> bits;
    for (int i = 0; i < 576; i++) { bits.push_back(i & 1 ? 0 : 1); }
    for (size_t i = 0; i < cws.size(); i++) {
        if (i % 16 == 0) { pushCw(bits, SYNC); }
        pushCw(bits, cws[i]);
    }
    return bits;
}

static std::vector<cf> modulate(const std::vector<int>& bits, int baud, double snrDb, double offsetHz, bool invert, uint32_t seed) {
    const double rate = 48000, dev = 4500;
    std::vector<cf> iq;
    std::mt19937 rng(seed);
    double sigma = std::sqrt(std::pow(10, -snrDb / 10) / 2);
    std::normal_distribution<double> g(0, sigma);
    double ph = 0, t = 0;
    auto emit = [&](double f) {
        ph += 2 * PI * f / rate;
        iq.push_back(cf((float)(std::cos(ph) + g(rng)), (float)(std::sin(ph) + g(rng))));
    };
    for (int i = 0; i < 4800; i++) { emit(offsetHz); }
    // fractional samples per bit (512 bd = 93.75): advance on a running clock
    double sps = rate / baud;
    for (int b : bits) {
        int level = (b ^ (invert ? 1 : 0)) ? -1 : 1;   // POCSAG: 1 = lower frequency
        t += sps;
        while (t >= 1) {
            emit(offsetHz + level * dev);
            t -= 1;
        }
    }
    for (int i = 0; i < 4800; i++) { emit(offsetHz); }
    return iq;
}

static void testBch() {
    uint32_t cw = bchEncode(0x12345);
    uint32_t c = cw;
    CHECK(bchCorrect(c) == 0 && c == cw);
    CHECK(bchCorrect(c = SYNC) == 0 && c == SYNC);   // the sync and idle words are codewords themselves
    CHECK(bchCorrect(c = IDLE) == 0 && c == IDLE);
    int okAll = 0;
    for (int i = 0; i < 32; i++) {
        for (int j = i + 1; j < 32; j++) {
            c = cw ^ (1u << i) ^ (1u << j);
            okAll += bchCorrect(c) == 2 && c == cw;
        }
    }
    CHECK(okAll == 32 * 31 / 2);
    c = cw ^ 7u << 9;   // three errors: must not be "corrected" into something else silently
    int r = bchCorrect(c);
    CHECK(r == -1 || c != cw);
}

static void testContent() {
    std::vector<uint8_t> bits;
    for (char ch : std::string("Hi!")) {
        for (int k = 0; k < 7; k++) { bits.push_back((ch >> k) & 1); }
    }
    CHECK(decodeAlpha(bits) == "Hi!");
    bits.clear();
    for (int v : { 1, 2, 3, 0xD, 0xC, 0xC }) {
        for (int k = 0; k < 4; k++) { bits.push_back((v >> k) & 1); }
    }
    CHECK(decodeNumeric(bits) == "123-");
}

static void testLoopback() {
    const std::vector<Page> pages = {
        { 1234567, 3, "DAPNET test: the quick brown fox jumps over the lazy dog 0123456789", true },
        { 8, 0, "0475 123-456", false },
        { 2504, 3, "Short", true },
        { 200003, 1, "", true },   // tone only
        { 999999, 3, "A longer message that spans the end of one batch and runs on into the next batch of codewords, "
                     "so the sync codeword in the middle must be skipped without breaking the text.", true },
    };
    struct Case {
        const char* name;
        double snr, off;
        bool inv;
    };
    const Case cases[] = { { "clean", 40, 0, false }, { "inverted", 40, 0, true }, { "SNR 12 dB", 12, 0, false },
                           { "+1.5 kHz", 30, 1500, false }, { "-1.5 kHz", 30, -1500, true } };
    for (int baud : { 512, 1200, 2400 }) {
        auto bits = encode(pages);
        for (const Case& c : cases) {
            Decoder d;
            std::vector<Message> got;
            d.setOnMessage([&](const Message& m) { got.push_back(m); });
            auto iq = modulate(bits, baud, c.snr, c.off, c.inv, 7);
            for (size_t i = 0; i < iq.size(); i += 1024) { d.processIq(&iq[i], (int)std::min<size_t>(1024, iq.size() - i)); }
            d.flush();
            int ok = 0, wrongRate = 0;
            for (const Page& p : pages) {
                for (const Message& m : got) {
                    if (m.baud != baud) { continue; }
                    bool textOk = p.text.empty() ? m.toneOnly : m.text == p.text;
                    if (m.ric == p.ric && m.function == p.function && textOk) {
                        ok++;
                        break;
                    }
                }
            }
            for (const Message& m : got) { wrongRate += m.baud != baud; }
            printf("  %4d bd %-10s %d/%zu pages, %d false decodes on other rates\n", baud, c.name, ok, pages.size(), wrongRate);
            CHECK(ok == (int)pages.size());
            CHECK(wrongRate == 0);
        }
    }
}

int main() {
    testBch();
    testContent();
    testLoopback();
    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
