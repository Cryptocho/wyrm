#include <cmath>
#include <stdexcept>

#include <wyrm/render2d.hpp>

namespace wyrm::render2d {
namespace {

void validateCamera(const Camera2D& camera, core::Extent2D viewport) {
  if (viewport.empty()) {
    throw std::invalid_argument("Camera2D viewport must be non-zero");
  }
  if (!std::isfinite(camera.position.x) || !std::isfinite(camera.position.y) ||
      !std::isfinite(camera.origin.x) || !std::isfinite(camera.origin.y) ||
      !std::isfinite(camera.zoom) || camera.zoom <= 0.0f || !std::isfinite(camera.rotationRadians)) {
    throw std::invalid_argument("Camera2D position, origin, rotation, and positive zoom must be finite");
  }
}

glm::vec2 rotate(glm::vec2 point, float radians) {
  const float cosine = std::cos(radians);
  const float sine = std::sin(radians);
  return {cosine * point.x - sine * point.y, sine * point.x + cosine * point.y};
}

}  // namespace

glm::vec2 Camera2D::screenToWorld(glm::vec2 screenPosition, core::Extent2D viewport) const {
  validateCamera(*this, viewport);
  if (!std::isfinite(screenPosition.x) || !std::isfinite(screenPosition.y)) {
    throw std::invalid_argument("Camera2D screen position must be finite");
  }
  const glm::vec2 world = position + rotate((screenPosition - origin) / zoom, rotationRadians);
  if (!std::isfinite(world.x) || !std::isfinite(world.y)) {
    throw std::invalid_argument("Camera2D screen-to-world result overflows");
  }
  return world;
}

glm::vec2 Camera2D::worldToScreen(glm::vec2 worldPosition, core::Extent2D viewport) const {
  validateCamera(*this, viewport);
  if (!std::isfinite(worldPosition.x) || !std::isfinite(worldPosition.y)) {
    throw std::invalid_argument("Camera2D world position must be finite");
  }
  const glm::vec2 screen = origin + rotate((worldPosition - position) * zoom, -rotationRadians);
  if (!std::isfinite(screen.x) || !std::isfinite(screen.y)) {
    throw std::invalid_argument("Camera2D world-to-screen result overflows");
  }
  return screen;
}

}  // namespace wyrm::render2d
