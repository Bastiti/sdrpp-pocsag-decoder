// Offline POCSAG decoder: FM-demodulated audio (mono WAV, taken before de-emphasis or from a flat data output)
// or complex baseband (stereo I/Q WAV, e.g. an SDR++ baseband recording) in, one line per page out.
//
//   pocsag_cli recording.wav [--offset HZ] [--numeric | --alpha] [--quiet]
#include "../core/decoder.h"
#include "wav.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace pocsag;

static void usage() {
    fprintf(stderr, "usage: pocsag_cli <file.wav> [--offset HZ] [--numeric | --alpha] [--quiet]\n"
                    "  mono WAV: FM discriminator audio; stereo WAV: complex baseband (I/Q)\n");
}

int main(int argc, char** argv) {
    std::string path;
    double offset = 0;
    bool quiet = false;
    Content content = Content::Auto;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--offset") && i + 1 < argc) { offset = atof(argv[++i]); }
        else if (!strcmp(argv[i], "--numeric")) { content = Content::Numeric; }
        else if (!strcmp(argv[i], "--alpha")) { content = Content::Alpha; }
        else if (!strcmp(argv[i], "--quiet")) { quiet = true; }
        else if (argv[i][0] == '-') {
            usage();
            return 2;
        }
        else { path = argv[i]; }
    }
    if (path.empty()) {
        usage();
        return 2;
    }
    Wav w;
    if (!readWav(path, w)) {
        fprintf(stderr, "cannot read %s\n", path.c_str());
        return 1;
    }

    int count = 0;
    double t = 0;
    auto onMessage = [&](const Message& m) {
        count++;
        if (quiet) { return; }
        int mm = (int)(t / 60), ss = (int)std::fmod(t, 60);
        printf("[%02d:%02d] %4d bd  RIC %7u  %c  ", mm, ss, m.baud, m.ric, 'A' + m.function);
        if (m.toneOnly) { printf("tone\n"); }
        else { printf("%-5s %s\n", m.numericChosen ? "num" : "alpha", m.text.c_str()); }
        if (m.corrected || m.uncorrectable) { printf("        %d bits corrected, %d codewords uncorrectable\n", m.corrected, m.uncorrectable); }
    };

    double rate = w.rate;
    size_t n = w.data.size() / w.channels;
    if (w.channels == 1) {
        Decoder dec(rate);
        dec.setOnMessage(onMessage);
        dec.setContent(content);
        for (size_t i = 0; i < n; i += 4096) {
            t = (double)i / rate;
            dec.processDiscriminator(&w.data[i], (int)std::min<size_t>(4096, n - i));
        }
        dec.flush();
    }
    else {
        // I/Q: shift, then decimate by an integer factor to 40..96 kS/s
        int decim = std::max(1, (int)(rate / 40000));
        Fir<cf> aa(lowpassTaps(rate, 9000, decim > 1 ? (((int)(rate / 1500)) | 1) : 1));
        Decoder dec(rate / decim);
        dec.setOnMessage(onMessage);
        dec.setContent(content);
        cf rot = std::polar(1.0f, (float)(-2 * PI * offset / rate)), osc{ 1, 0 };
        std::vector<cf> out;
        int phase = 0;
        for (size_t i = 0; i < n; i++) {
            cf x(w.data[i * w.channels], w.data[i * w.channels + 1]);
            x *= osc;
            osc *= rot;
            if ((i & 4095) == 0) { osc /= std::abs(osc); }
            aa.push(x);
            if (++phase == decim) {
                phase = 0;
                out.push_back(aa.output());
            }
            if (out.size() == 4096) {
                t = (double)i / rate;
                dec.processIq(out.data(), (int)out.size());
                out.clear();
            }
        }
        if (!out.empty()) { dec.processIq(out.data(), (int)out.size()); }
        dec.flush();
    }
    fprintf(stderr, "%d pages\n", count);
    return 0;
}
