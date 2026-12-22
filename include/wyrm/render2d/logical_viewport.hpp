#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/render2d/types.hpp>

#include <glm/vec2.hpp>

#include <optional>

namespace wyrm::render2d {

// Fits a logical playfield into a framebuffer without depending on a window or GPU.
// framebufferToLogical() returns no value for a point outside the content rectangle.
class LogicalViewport final {
 public:
  LogicalViewport(core::Extent2D logicalExtent, core::Extent2D framebufferExtent,
                  bool integerScaling = false);

  void setFramebufferExtent(core::Extent2D framebufferExtent) noexcept;

  [[nodiscard]] core::Extent2D logicalExtent() const noexcept;
  [[nodiscard]] core::Extent2D framebufferExtent() const noexcept;
  [[nodiscard]] Rect contentRect() const noexcept;
  [[nodiscard]] glm::vec2 logicalToFramebuffer(glm::vec2 position) const noexcept;
  [[nodiscard]] std::optional<glm::vec2> framebufferToLogical(glm::vec2 position) const noexcept;

 private:
  core::Extent2D logicalExtent_;
  core::Extent2D framebufferExtent_;
  bool integerScaling_ = false;
};

}  // namespace wyrm::render2d
