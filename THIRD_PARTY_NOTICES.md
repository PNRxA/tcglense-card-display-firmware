# Third-party code

This repository's own code is MIT (see `LICENSE`). What it uses:

| What | How | Licence |
|---|---|---|
| [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) (`BoardConfig`, `FreeInkDisplay`, `XteinkDetect`, `PowerManager`, `InputManager`, `BatteryMonitor`) | git submodule `third_party/freeink-sdk`, pinned, unmodified | MIT, (c) 2026 FreeInk; derived in part from the OpenX4 E-Paper Community SDK, MIT, (c) 2025 Open X4 E-Paper Contributors. Full texts: its `LICENSE` and `NOTICE` |
| [QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) v1.8.0 | vendored, unmodified, `lib/qrcodegen` | MIT, (c) Project Nayuki (file headers) |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) 7.2.1 | PlatformIO dependency | MIT |
| [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17 | PlatformIO dependency | MIT |
| [arduino-esp32](https://github.com/espressif/arduino-esp32) 3.3.12 | PlatformIO framework, linked into the firmware | LGPL-2.1-or-later (the core), other terms for some files; ESP-IDF underneath is Apache-2.0 plus component terms |
| Mozilla's CA certificate list | `data/cert/cacert.pem` | MPL-2.0 |

- **Clone the submodule without `--recursive`.** The SDK has two submodules of
  its own; one, `libs/display/epdiy`, is LGPL-3.0. Nothing here needs either.
- **CrossPoint Reader** was read as a hardware reference. None of its code is
  copied. Its sources are MIT, but its *combined firmware* is GPLv3 because it
  links wolfSSL; this firmware uses mbedTLS from ESP-IDF instead.
- Giving out **binaries** means passing on these notices and meeting the LGPL
  terms of arduino-esp32 (in practice: the corresponding source and build
  scripts available, so the binary can be relinked).
