// The e-paper panel, through the FreeInk SDK's drivers. The panel is left
// asleep until something has to be drawn: a check that finds nothing new never
// touches it.
#pragma once
#include <EInkDisplay.h>

#include "canvas.h"
#include "platform.h"

namespace tcge {

class Display : public FrameProvider {
 public:
  Display();
  // At boot: set the frame buffer's memory aside while the heap is still whole.
  void reserve();
  // Wakes the controller on first use; the glass doesn't change.
  bool acquire(FrameTarget& out) override;
  // Full refresh of whatever is in the frame buffer. Blocks for seconds.
  bool refresh(bool gray);
  // Power the panel down, if it was used.
  void sleep();
  static PanelSpec panel();

 private:
  EInkDisplay epd_;
  void* reserved_ = nullptr;
  uint8_t* low_ = nullptr;  // second plane, 2-bit builds only
  bool up_ = false;
};

}  // namespace tcge
