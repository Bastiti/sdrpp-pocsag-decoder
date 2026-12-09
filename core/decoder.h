#pragma once
// Complex baseband (12.5 kHz channel) -> FM discriminator -> POCSAG receivers at 512, 1200 and 2400 bd in parallel
#include "dsp.h"
#include "pocsag.h"
#include <memory>
#include <vector>

namespace pocsag {

class Decoder {
public:
    static constexpr double SAMPLE_RATE = 48000;
    static constexpr int RATES[3] = { 512, 1200, 2400 };

    explicit Decoder(double rate = SAMPLE_RATE) : chan(lowpassTaps(rate, 7000, ((int)(rate / 1000)) | 1)) {
        for (int b : RATES) { rx.push_back(std::make_unique<Receiver>(rate, b)); }
    }

    void setOnMessage(std::function<void(const Message&)> f) {
        for (auto& r : rx) { r->framer.onMessage = f; }
    }
    void setContent(Content c) {
        for (auto& r : rx) { r->framer.content = c; }
    }

    // Complex baseband centred on the channel
    void processIq(const cf* iq, int n) {
        disc.resize(n);
        for (int i = 0; i < n; i++) { disc[i] = fm.process(chan.process(iq[i])); }
        processDiscriminator(disc.data(), n);
    }

    // Discriminator output (or FM-demodulated audio taken before de-emphasis)
    void processDiscriminator(const float* x, int n) {
        for (auto& r : rx) {
            if (r->enabled) { r->demod.process(x, n); }
        }
    }

    // End of input: emit messages still being assembled
    void flush() {
        for (auto& r : rx) { r->framer.flush(); }
    }

    std::vector<std::unique_ptr<Receiver>> rx;

private:
    Fir<cf> chan;
    FmDiscriminator fm;
    std::vector<float> disc;
};

} // namespace pocsag
