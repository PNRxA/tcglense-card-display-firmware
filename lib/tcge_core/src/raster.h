// The raster wire format and a chunked receiver that writes straight into the
// panel's own frame buffer - there is never a second full-frame copy.
//
// Wire format: row-major, top to bottom, each row padded to a whole byte.
//   bits=1: MSB = leftmost pixel, 1 = black.
//   bits=2: most significant pair = leftmost, value = darkness (0 white .. 3 black).
//
// The frame buffer is one or two 1-bit planes (MSB = leftmost, rows padded to
// a byte). A 2-bit pixel is split into its high bit (plane `hi`) and its low
// bit (plane `lo`); `hi` alone is the image thresholded to black and white.
//
// Overwriting the frame buffer while a download may still fail is safe on
// e-paper: the glass keeps its image until a refresh is asked for, and the App
// only asks once the whole raster has arrived.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "platform.h"
#include "url.h"

namespace tcge {

constexpr uint32_t rowBytes(int width, int bits) { return ((uint32_t)width * (uint32_t)bits + 7) / 8; }
constexpr uint32_t rasterSize(const PanelSpec& p) { return rowBytes(p.width, p.bits) * (uint32_t)p.height; }

// The bounds the server enforces (422 outside them).
bool validPanel(const PanelSpec& p);

class RasterReceiver : public BodySink {
 public:
  // Start a frame. False if the panel is invalid or a needed plane is missing.
  bool start(const PanelSpec& p, const FrameTarget& t);
  // Expect `len` bytes at `offset` next. Restarting a chunk is fine: the same
  // bytes are simply written again.
  void beginChunk(uint32_t offset, uint32_t len);
  // BodySink. False = more bytes than the chunk asked for (nothing past the
  // chunk is ever written).
  bool write(const uint8_t* data, size_t n) override;
  // Exactly the expected number of bytes arrived.
  bool chunkComplete() const { return !overflow_ && got_ == len_; }
  bool overflowed() const { return overflow_; }
  uint32_t received() const { return got_; }

 private:
  void put(uint32_t offset, uint8_t v);
  PanelSpec panel_;
  FrameTarget target_;
  uint32_t size_ = 0, rowIn_ = 0, rowOut_ = 0;
  uint32_t offset_ = 0, len_ = 0, got_ = 0;
  bool overflow_ = false;
};

}  // namespace tcge
