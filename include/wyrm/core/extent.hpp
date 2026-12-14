#pragma once

#include <cstdint>

namespace wyrm::core {

struct Extent2D {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  [[nodiscard]] constexpr bool empty() const noexcept {
    return width == 0 || height == 0;
  }
};

}  // namespace wyrm::core
