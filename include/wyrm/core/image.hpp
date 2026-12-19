#pragma once

#include <cstdint>
#include <vector>

namespace wyrm::core {

enum class ImageColorSpace : std::uint8_t { Linear, SRGB };

struct ImageData final {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba8{};
  ImageColorSpace colorSpace = ImageColorSpace::Linear;
};

}  // namespace wyrm::core
