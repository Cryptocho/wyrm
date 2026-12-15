#pragma once

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>

#include <cstdint>
#include <optional>

namespace wyrm::platform::detail {

enum class TestSurfaceFormat : std::uint8_t { UNorm, SRgb };

struct VulkanPresenterTestAccess final {
  [[nodiscard]] static std::optional<graphics::Pixel> presentCenterColor(
      VulkanPresenter& presenter, TestSurfaceFormat format, graphics::Pixel color);
};

}  // namespace wyrm::platform::detail
