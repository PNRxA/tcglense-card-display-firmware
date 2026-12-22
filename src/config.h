// Build-time configuration. Every value can be overridden with a -D flag in
// platformio.ini. What differs per model lives in board.h, nowhere else.
#pragma once

#ifndef TCGE_FIRMWARE_VERSION
#define TCGE_FIRMWARE_VERSION "0.0.0-dev"
#endif
// Server used until the setup portal stores another one.
#ifndef TCGE_DEFAULT_SERVER
#define TCGE_DEFAULT_SERVER "https://tcglense.com"
#endif
// Grey depth asked of the server: 1 = black/white, 2 = four levels (PSRAM only).
#ifndef TCGE_PANEL_BITS
#define TCGE_PANEL_BITS 1
#endif
#ifndef TCGE_CHUNK_BYTES
#define TCGE_CHUNK_BYTES 4096
#endif
#ifndef TCGE_AWAKE_WINDOW_S
#define TCGE_AWAKE_WINDOW_S 120
#endif
#ifndef TCGE_LONG_PRESS_MS
#define TCGE_LONG_PRESS_MS 5000
#endif
// After a crash or brownout: sleep this long instead of looping on the battery.
#ifndef TCGE_CRASH_SLEEP_S
#define TCGE_CRASH_SLEEP_S 900
#endif
#define HTTP_CONNECT_TIMEOUT_MS 10000
// For a whole response body, once its headers are in. Connecting, the TLS
// handshake (30 s), a long poll's headers (40 s) and this must stay below the
// watchdog's limit together.
#define HTTP_BODY_TIMEOUT_MS 15000
#define WATCHDOG_TIMEOUT_S 120
