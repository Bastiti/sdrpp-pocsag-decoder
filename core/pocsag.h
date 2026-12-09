#pragma once
// POCSAG (ITU-R M.584) paging: 2-FSK bit recovery, batch synchronisation, BCH(31,21) error correction and
// message assembly (numeric and 7-bit alphanumeric).
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pocsag {

constexpr uint32_t SYNC = 0x7CD215D8;
constexpr uint32_t IDLE = 0x7A89C197;

// BCH(31,21) + even parity. Corrects up to two bit errors; returns the number corrected, or -1 if uncorrectable.
int bchCorrect(uint32_t& cw);
// Builds a valid codeword from its 21 data bits (bit 31 = flag, then 20 bits) - for the test generator
uint32_t bchEncode(uint32_t data21);

enum class Content { Auto, Numeric, Alpha };

std::string decodeNumeric(const std::vector<uint8_t>& bits);
std::string decodeAlpha(const std::vector<uint8_t>& bits);

struct Message {
    uint32_t ric = 0;
    int function = 0;          // 0..3 (often shown as A..D)
    int baud = 0;
    bool toneOnly = false;     // address codeword without message codewords
    bool numericChosen = false;
    std::string text;          // decoded as chosen (see Framer::content)
    std::string numeric, alpha;
    int codewords = 0;         // message codewords
    int corrected = 0;         // bits corrected
    int uncorrectable = 0;     // codewords that failed BCH
};

// What each codeword of the current batch turned out to be, for the batch display
enum class CwKind : uint8_t { None, Address, Message, Idle, Bad };
struct CwInfo {
    CwKind kind = CwKind::None;
    uint8_t corrected = 0;
};

// Codeword framing for one bit rate: sync search (both polarities), batches, message assembly
class Framer {
public:
    explicit Framer(int baud) : baud(baud) {}
    void bit(int b);
    void flush();   // end of transmission: emit what is pending

    std::function<void(const Message&)> onMessage;
    Content content = Content::Auto;

    bool inSync() const { return state != State::Hunt; }
    uint64_t batches = 0;
    uint64_t codewordsTotal = 0, codewordsBad = 0;
    std::array<CwInfo, 16> lastBatch{};   // last complete batch, frame order

private:
    enum class State { Hunt, Batch, NextSync };
    void codeword(uint32_t cw, int index);
    void emit();

    int baud;
    State state = State::Hunt;
    uint32_t sr = 0;
    bool inverted = false;
    int nbits = 0, cwIndex = 0;
    std::array<CwInfo, 16> cur{};

    bool active = false;   // a message is being assembled
    Message msg;
    std::vector<uint8_t> payload;
};

// 2-FSK bit recovery from FM discriminator samples: bit-long moving average, level tracking and a clock PLL
class FskDemod {
public:
    FskDemod(double sampleRate, double baud);
    void process(const float* x, int n);
    std::function<void(int)> onBit;
    bool tracking = false;   // set while the framer is in sync: the clock then follows more slowly
    float eyeOpening() const { return peak - valley; }

private:
    double rate;
    int len;
    std::vector<float> hist;
    int pos = 0;
    double sum = 0;
    float peak = 0, valley = 0, decay;
    int32_t phase = 0, step;
    int last = 0;
};

// One bit rate: demodulator + framer
struct Receiver {
    Receiver(double sampleRate, int baud) : baud(baud), demod(sampleRate, baud), framer(baud) {
        demod.onBit = [this](int b) {
            framer.bit(b);
            demod.tracking = framer.inSync();
        };
    }
    int baud;
    bool enabled = true;
    FskDemod demod;
    Framer framer;
};

} // namespace pocsag
