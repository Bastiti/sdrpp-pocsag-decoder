# sdrpp-pocsag-decoder

An [SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) module that decodes POCSAG pagers (ITU-R M.584) at
**512, 1200 and 2400 bd at the same time** on one 12.5 kHz FM channel, e.g. DAPNET on 439.9875 MHz.

- **Demodulator** written from scratch: FM discriminator, bit-long integrate-and-dump, level tracking (copes with
  carrier offset) and a bit-clock PLL per rate. Both FSK polarities are recognised from the sync word.
- **BCH(31,21) + parity** correction of up to two bit errors per codeword; batches are followed across the whole
  transmission, so long messages that span several batches come out whole.
- **Content**: numeric and 7-bit alphanumeric, chosen automatically (function code and plausibility) or forced in
  the menu; control characters are shown as `<LF>`, `<ETX>`, etc.
- **Window**: per-rate sync status and codeword error rate, a live strip of the **last batch** (address, message,
  idle and uncorrectable codewords, corrections outlined, grouped by frame), the **page log** (filter, hide
  tone-only pages, tooltip with the full text and numeric reading) and a **RIC list**.
- Optional log file (`pocsag_<instance>.log` in the SDR++ config folder).

No libraries beyond what SDR++ itself uses.

Tested on the POCSAG recordings published on the Signal Identification Wiki (512, 1200 and 2400 bd, including
real fire-dispatch traffic) and on synthetic transmissions with noise, ±1.5 kHz offset and inverted FSK.

## Use

1. Module Manager: add a `pocsag_decoder` instance.
2. Tune its VFO onto the paging channel. The module FM-demodulates the channel itself; no radio module needed.
3. Untick bit rates you don't need in the module menu, if any.

## Build

### Linux (out of tree, against an SDR++ build)

```sh
cmake -S . -B build-mod -DCMAKE_BUILD_TYPE=Release \
  -DSDRPP_MODULE_CMAKE=/path/to/SDRPlusPlus/build/sdrpp_module.cmake \
  -DSDRPP_CORE_ROOT=/path/to/SDRPlusPlus/core
cmake --build build-mod
cp build-mod/pocsag_decoder.so /usr/lib/sdrpp/plugins/   # or wherever your SDR++ loads modules from
```

The module must be built against the same SDR++ source as the SDR++ that loads it (SDR++ has no plugin ABI check).

### Windows

```powershell
powershell -ExecutionPolicy Bypass -File windows\build.ps1
```

Builds the DLL against the commit of the current SDR++ nightly and writes a ready-to-run SDR++ with the module to
`dist\sdrpp_windows_x64`. GitHub Actions runs the same script; the DLL and the bundled SDR++ are attached to each run
as artifacts.

### Offline decoder and tests

```sh
./build.sh
build/test_pocsag                              # BCH, content and loopback tests at all three rates
build/pocsag_cli audio.wav                     # FM discriminator audio (flat, no de-emphasis), any sample rate
build/pocsag_cli baseband.wav --offset 37500   # SDR++ I/Q recording; offset = channel - centre (Hz)
```

## Layout

| Path | Contents |
|------|----------|
| `core/` | Demodulator, framing, BCH, content decoding (plain C++17, no SDR++ headers) |
| `module/` | SDR++ glue, window, page store |
| `cli/` | Offline decoder |
| `tests/` | Unit and loopback tests |
| `windows/` | Windows build script |

## License

MIT, see [LICENSE](LICENSE). The module is loaded into SDR++, which is GPL-3.0: a built `.so`/`.dll` combined with
SDR++ is distributed under SDR++'s terms, which MIT permits.
