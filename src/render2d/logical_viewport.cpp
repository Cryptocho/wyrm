#include <wyrm/render2d/logical_viewport.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace wyrm::render2d {
namespace {

struct Layout final {
  double scale = 0.0;
  double left = 0.0;
  double top = 0.0;
  double width = 0.0;
  double height = 0.0;
};

Layout makeLayout(core::Extent2D logicalExtent, core::Extent2D framebufferExtent,
                  bool integerScaling) noexcept {
  if (logicalExtent.empty() || framebufferExtent.empty()) {
    return {};
  }

  const double scale = std::min(static_cast<double>(framebufferExtent.width) / logicalExtent.width,
                                static_cast<double>(framebufferExtent.height) / logicalExtent.height);
  const double selectedScale = integerScaling && scale >= 1.0 ? std::floor(scale) : scale;
  Layout layout;
  layout.scale = selectedScale;
  layout.width = static_cast<double>(logicalExtent.width) * selectedScale;
  layout.height = static_cast<double>(logicalExtent.height) * selectedScale;
  layout.left = (static_cast<double>(framebufferExtent.width) - layout.width) * 0.5;
  layout.top = (static_cast<double>(framebufferExtent.height) - layout.height) * 0.5;
  return layout;
}

}  // namespace

LogicalViewport::LogicalViewport(core::Extent2D logicalExtent, core::Extent2D framebufferExtent,
                                 bool integerScaling)
    : logicalExtent_(logicalExtent),
      framebufferExtent_(framebufferExtent),
      integerScaling_(integerScaling) {
  if (logicalExtent_.empty()) {
    throw std::invalid_argument("logical viewport extent must be positive");
  }
}

void LogicalViewport::setFramebufferExtent(core::Extent2D framebufferExtent) noexcept {
  framebufferExtent_ = framebufferExtent;
}

core::Extent2D LogicalViewport::logicalExtent() const noexcept { return logicalExtent_; }

core::Extent2D LogicalViewport::framebufferExtent() const noexcept { return framebufferExtent_; }

Rect LogicalViewport::contentRect() const noexcept {
  const Layout layout = makeLayout(logicalExtent_, framebufferExtent_, integerScaling_);
  return {static_cast<float>(layout.left), static_cast<float>(layout.top),
          static_cast<float>(layout.width), static_cast<float>(layout.height)};
}

glm::vec2 LogicalViewport::logicalToFramebuffer(glm::vec2 position) const noexcept {
  const Rect content = contentRect();
  const double scaleX = static_cast<double>(content.width) / logicalExtent_.width;
  const double scaleY = static_cast<double>(content.height) / logicalExtent_.height;
  return {static_cast<float>(static_cast<double>(content.x) + position.x * scaleX),
          static_cast<float>(static_cast<double>(content.y) + position.y * scaleY)};
}

std::optional<glm::vec2> LogicalViewport::framebufferToLogical(glm::vec2 position) const noexcept {
  const Rect content = contentRect();
  if (content.width <= 0.0f || content.height <= 0.0f || !std::isfinite(position.x) ||
      !std::isfinite(position.y)) {
    return std::nullopt;
  }
  const double x = position.x;
  const double y = position.y;
  if (x < content.x || y < content.y || x >= static_cast<double>(content.x) + content.width ||
      y >= static_cast<double>(content.y) + content.height) {
    return std::nullopt;
  }
  const double scaleX = static_cast<double>(content.width) / logicalExtent_.width;
  const double scaleY = static_cast<double>(content.height) / logicalExtent_.height;
  return glm::vec2{static_cast<float>((x - content.x) / scaleX),
                   static_cast<float>((y - content.y) / scaleY)};
}

}  // namespace wyrm::render2d
