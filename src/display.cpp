#include "display.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <XteinkDetect.h>
#include <esp_heap_caps.h>

#include "board.h"
#include "config.h"
#include "raster.h"

#if TCGE_PANEL_BITS == 2 && !defined(BOARD_HAS_PSRAM)
#error "TCGE_PANEL_BITS=2 needs a second full plane: only for models with PSRAM"
#endif

namespace tcge {

namespace {
constexpr size_t kPlaneBytes = (size_t)(kPanelWidth / 8) * kPanelHeight;
}

// The pin arguments are ignored: the SDK takes them from its board profile.
Display::Display() : epd_(-1, -1, -1, -1, -1, -1) {}

PanelSpec Display::panel() { return PanelSpec{kPanelWidth, kPanelHeight, TCGE_PANEL_BITS, TCGE_PANEL_ROTATION}; }

void Display::reserve() {
  // 48-52 KB in one piece is hard to find on an ESP32-C3 once Wi-Fi and TLS are
  // up. The SDK allocates its own buffer in begin(); this placeholder is freed
  // just before, so it lands in the same hole.
  reserved_ = malloc(kPlaneBytes);
  if (reserved_ == nullptr) log_e("no memory for the frame buffer");
}

bool Display::acquire(FrameTarget& out) {
  if (!up_) {
#if defined(BOARD_C3)
    // The SD card shares the display's SPI bus: deselect it. Its CS only - the
    // SDK's releaseSdRail() would let go of GPIO13 on the X3.
    pinMode(BoardConfig::ACTIVE.sd.cs, OUTPUT);
    digitalWrite(BoardConfig::ACTIVE.sd.cs, HIGH);
#endif
    // Which panel controller this unit has varies by production batch; the SDK
    // asks the panel. UNVERIFIED on hardware.
    freeink::applyXteinkDisplayController();
#ifdef BOARD_IS_X3
    if (BoardConfig::ACTIVE.displayController == BoardConfig::DisplayController::UC8279)
      BoardConfig::selectDevice(BoardConfig::Board::XteinkX3Uc8279);
    epd_.setDisplayX3();
#endif
    free(reserved_);
    reserved_ = nullptr;
    epd_.begin();
    if (!epd_.framebufferReady()) {
      log_e("frame buffer allocation failed (largest block %u)",
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
      return false;
    }
    if (epd_.getDisplayWidth() != kPanelWidth || epd_.getDisplayHeight() != kPanelHeight) {
      log_e("panel is %ux%u, this build expects %dx%d", epd_.getDisplayWidth(), epd_.getDisplayHeight(), kPanelWidth,
            kPanelHeight);
      return false;
    }
    up_ = true;
    log_i("panel controller %s", epd_.getControllerName() ? epd_.getControllerName() : "?");
  }
#if TCGE_PANEL_BITS == 2
  if (low_ == nullptr) low_ = (uint8_t*)heap_caps_malloc(kPlaneBytes, MALLOC_CAP_SPIRAM);
  if (low_ == nullptr) return false;
#endif
  out.hi = epd_.getFrameBuffer();
  out.lo = low_;
  out.oneIsWhite = true;  // the SDK's frame buffer: 1 = white
  return true;
}

bool Display::refresh(bool gray) {
  if (!up_) return false;
  epd_.requestResync();  // the controller lost its RAM in deep sleep
#if TCGE_PANEL_BITS == 2
  // The SDK's "absolute" planes are black (0,0), dark (1,0), light (0,1), white
  // (1,1) as (LSB, MSB): exactly our inverted low/high bits, and the high plane
  // is the black-and-white base it wants in the frame buffer.
  if (gray && epd_.displayGrayscaleBase(freeink::GrayscaleMode::Absolute)) {
    epd_.copyGrayscaleBuffers(low_, epd_.getFrameBuffer());
    epd_.displayGrayBuffer(/*turnOffScreen=*/true);
    return true;
  }
#else
  (void)gray;
#endif
  epd_.displayBuffer(EInkDisplay::FULL_REFRESH, /*turnOffScreen=*/true);
  // The SDK doesn't report a refresh that timed out, so neither can this.
  return true;
}

void Display::sleep() {
  if (up_) epd_.deepSleep();
}

}  // namespace tcge
