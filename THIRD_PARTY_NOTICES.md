# Third-party code

This repository's own code is MIT (see `LICENSE`). What it uses is below. Every
release carries the full texts in one file, `tcglense-card-display-<version>-LICENSES.txt`
(put together by `scripts/package_release.py`); those that no dependency ships
are in `licenses/`.

| What | How | Licence |
|---|---|---|
| [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) (`BoardConfig`, `FreeInkDisplay`, `XteinkDetect`, `PowerManager`, `InputManager`, `BatteryMonitor`) | git submodule `third_party/freeink-sdk`, pinned, unmodified | MIT, (c) 2026 FreeInk; derived in part from the OpenX4 E-Paper Community SDK, MIT, (c) 2025 Open X4 E-Paper Contributors. Full texts: its `LICENSE` and `NOTICE` |
| [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) v1.8.0 | vendored, unmodified, `lib/qrcodegen` | MIT, (c) Project Nayuki (file headers) |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) 7.2.1 | PlatformIO dependency | MIT, (c) 2014-2024 Benoit Blanchon |
| [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17 | PlatformIO dependency | MIT, (c) 2015 tzapu |
| [arduino-esp32](https://github.com/espressif/arduino-esp32) 3.3.12 | PlatformIO framework, linked into the firmware | LGPL-2.1-or-later (the core and most of its libraries; `licenses/arduino-esp32-LGPL-2.1.md`), other terms for some files |
| [ESP-IDF](https://github.com/espressif/esp-idf) 5.5.5 | precompiled libraries that come with arduino-esp32 | Apache-2.0, (c) Espressif Systems (`licenses/esp-idf-Apache-2.0.txt`, also Mbed TLS's licence). Its components, among them FreeRTOS, lwIP, wpa_supplicant, newlib and TLSF, have their own MIT and BSD terms: `licenses/esp-idf-COPYRIGHT.rst` lists them, and the texts of the first four are in `licenses/` |
| Mozilla's CA certificate list | `data/cert/cacert.pem` (the source form); names and keys from it are embedded | [MPL-2.0](https://mozilla.org/MPL/2.0/) |

- **Clone the submodule without `--recursive`.** The SDK has two submodules of
  its own; one, `libs/display/epdiy`, is LGPL-3.0. Nothing here needs either.
- **CrossPoint Reader** was read as a hardware reference. None of its code is
  copied. Its sources are MIT, but its *combined firmware* is GPLv3 because it
  links wolfSSL; this firmware uses mbedTLS from ESP-IDF instead.
- Giving out **binaries** means passing on these notices - give the
  `LICENSES.txt` along with the images - and meeting the LGPL terms of
  arduino-esp32: whoever has the binary must be able to change the library and
  link the firmware again. For that, everything is public: this repository at the
  release's tag (all sources and build scripts, with the versions pinned in
  `platformio.ini`), arduino-esp32 at
  <https://github.com/espressif/arduino-esp32/tree/3.3.12> and ESP-IDF at
  <https://github.com/espressif/esp-idf/tree/v5.5.5>. `pio run` rebuilds it.
