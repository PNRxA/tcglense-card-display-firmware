#include "raster.h"

namespace tcge {

bool validPanel(const PanelSpec& p) {
  if (p.width < 64 || p.width > 1600 || p.height < 64 || p.height > 1600) return false;
  if ((long)p.width * p.height > 1000000L) return false;
  if (p.bits != 1 && p.bits != 2) return false;
  return p.rotation == 0 || p.rotation == 90 || p.rotation == 180 || p.rotation == 270;
}

bool RasterReceiver::start(const PanelSpec& p, const FrameTarget& t) {
  size_ = offset_ = len_ = got_ = 0;
  overflow_ = false;
  if (!validPanel(p) || t.hi == nullptr || (p.bits == 2 && t.lo == nullptr)) return false;
  panel_ = p;
  target_ = t;
  size_ = rasterSize(p);
  rowIn_ = rowBytes(p.width, p.bits);
  rowOut_ = rowBytes(p.width, 1);
  return true;
}

void RasterReceiver::beginChunk(uint32_t offset, uint32_t len) {
  got_ = 0;
  overflow_ = false;
  if (offset > size_) offset = size_;
  if (len > size_ - offset) len = size_ - offset;
  offset_ = offset;
  len_ = len;
}

bool RasterReceiver::write(const uint8_t* data, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (got_ >= len_) {
      overflow_ = true;
      return false;
    }
    put(offset_ + got_, data[i]);
    got_++;
  }
  return true;
}

void RasterReceiver::put(uint32_t offset, uint8_t v) {
  const uint32_t row = offset / rowIn_, col = offset % rowIn_;
  const uint8_t flip = target_.oneIsWhite ? 0xFF : 0x00;
  if (panel_.bits == 1) {
    // Padding bits are 0 on the wire; force that so they always come out white.
    const int valid = panel_.width - (int)col * 8;
    if (valid < 8) v &= (uint8_t)(0xFF << (8 - valid));
    target_.hi[row * rowOut_ + col] = v ^ flip;
    return;
  }
  const int valid = panel_.width - (int)col * 4;
  if (valid < 4) v &= (uint8_t)(0xFF << (2 * (4 - valid)));
  uint8_t hi = 0, lo = 0;
  for (int i = 0; i < 4; i++) {
    const uint8_t px = (v >> (6 - 2 * i)) & 3;
    hi = (uint8_t)((hi << 1) | (px >> 1));
    lo = (uint8_t)((lo << 1) | (px & 1));
  }
  const uint32_t out = row * rowOut_ + col / 2;
  const bool right = col & 1;  // two raster bytes share one plane byte
  const uint8_t keep = right ? 0xF0 : 0x0F;
  hi = (uint8_t)(right ? hi : hi << 4) ^ (uint8_t)(flip & ~keep);
  lo = (uint8_t)(right ? lo : lo << 4) ^ (uint8_t)(flip & ~keep);
  // A row ending in the left half never gets its right half written: it is
  // padding, so make it white now.
  const bool lastHalf = !right && col + 1 == rowIn_;
  const uint8_t pad = lastHalf ? (uint8_t)(flip & 0x0F) : 0;
  target_.hi[out] = (uint8_t)((lastHalf ? pad : target_.hi[out] & keep) | hi);
  target_.lo[out] = (uint8_t)((lastHalf ? pad : target_.lo[out] & keep) | lo);
}

}  // namespace tcge
