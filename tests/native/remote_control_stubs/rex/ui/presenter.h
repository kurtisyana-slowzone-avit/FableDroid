#pragma once

#include <cstdint>
#include <vector>

namespace rex::ui {

struct RawImage {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t stride = 0;
  std::vector<uint8_t> data;
};

class Presenter {
 public:
  virtual ~Presenter() = default;
  virtual bool CaptureGuestOutput(RawImage& out) = 0;
};

}  // namespace rex::ui
