#!/usr/bin/env bash
# Build tools/sim (cardsim) on the host from the same lib/tcge_core the firmware
# uses. Needs a C++17 compiler and PlatformIO (only to fetch the pinned
# ArduinoJson into .pio/libdeps/native). Output: .pio/sim/cardsim
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
AJ=.pio/libdeps/native/ArduinoJson/src
[[ -f "$AJ/ArduinoJson.h" ]] || pio pkg install -e native >/dev/null
OUT=.pio/sim
mkdir -p "$OUT"
"${CC:-cc}" -O2 -c lib/qrcodegen/src/qrcodegen.c -Ilib/qrcodegen/src -o "$OUT/qrcodegen.o"
"${CXX:-c++}" -std=gnu++17 -O2 -Wall -Wextra -pthread -DTCGE_FIRMWARE_VERSION='"0.1.0-sim"' \
  -Ilib/tcge_core/src -Ilib/qrcodegen/src -I"$AJ" -Itools/sim \
  lib/tcge_core/src/*.cpp tools/sim/*.cpp "$OUT/qrcodegen.o" -o "$OUT/cardsim"
echo "$OUT/cardsim"
