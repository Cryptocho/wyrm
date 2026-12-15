#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace wyrm::graphics::detail {

struct RgbaImage final {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> pixels;
};

[[nodiscard]] RgbaImage loadRgbaImage(const std::filesystem::path& path);

}  // namespace wyrm::graphics::detail
