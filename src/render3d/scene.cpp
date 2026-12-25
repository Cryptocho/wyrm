#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace wyrm::render3d {
namespace {

[[nodiscard]] bool finite(float value) noexcept { return std::isfinite(value); }

[[nodiscard]] glm::vec3 safeNormalize(const glm::vec3& value, const char* name) {
  const float lengthSquared = glm::dot(value, value);
  if (!finite(value.x) || !finite(value.y) || !finite(value.z) || !finite(lengthSquared) ||
      lengthSquared < 1.0e-8f) {
    throw std::invalid_argument(std::string(name) + " must be a finite non-zero vector");
  }
  return value / std::sqrt(lengthSquared);
}

[[nodiscard]] glm::vec3 transformPoint(const glm::mat4& transform, glm::vec3 point) {
  const glm::vec4 transformed = transform * glm::vec4(point, 1.0f);
  if (!finite(transformed.w) || std::abs(transformed.w) <= std::numeric_limits<float>::epsilon()) {
    throw std::invalid_argument("debug axes transform maps points to infinity");
  }
  return glm::vec3(transformed) / transformed.w;
}

}  // namespace

glm::mat4 Camera::view() const {
  const glm::vec3 forward = safeNormalize(target - position, "camera target-position");
  const glm::vec3 normalizedUp = safeNormalize(up, "camera up");
  if (glm::length(glm::cross(forward, normalizedUp)) < 1.0e-5f) {
    throw std::invalid_argument("camera up must not be parallel to its view direction");
  }
  return glm::lookAtRH(position, target, normalizedUp);
}

glm::mat4 Camera::projection(float aspectRatio) const {
  if (!finite(aspectRatio) || aspectRatio <= 0.0f || !finite(verticalFovRadians) ||
      verticalFovRadians <= 0.0f || verticalFovRadians >= glm::pi<float>() || !finite(nearPlane) ||
      !finite(farPlane) || nearPlane <= 0.0f || farPlane <= nearPlane) {
    throw std::invalid_argument("camera projection requires a valid aspect, FOV and near/far range");
  }
  glm::mat4 result = glm::perspectiveRH_ZO(verticalFovRadians, aspectRatio, nearPlane, farPlane);
  result[1][1] *= -1.0f;
  return result;
}

core::Ray Camera::screenPointToRay(glm::vec2 pixelPosition, core::Extent2D viewport) const {
  if (viewport.empty()) {
    throw std::invalid_argument("camera ray requires a non-empty viewport");
  }
  if (!finite(pixelPosition.x) || !finite(pixelPosition.y)) {
    throw std::invalid_argument("camera ray pixel position must be finite");
  }
  const float width = static_cast<float>(viewport.width);
  const float height = static_cast<float>(viewport.height);
  const glm::vec2 ndc{2.0f * pixelPosition.x / width - 1.0f,
                      2.0f * pixelPosition.y / height - 1.0f};
  const glm::mat4 inverseProjection = glm::inverse(projection(width / height));
  const glm::vec4 viewFar = inverseProjection * glm::vec4(ndc, 1.0f, 1.0f);
  if (!finite(viewFar.w) || std::abs(viewFar.w) <= std::numeric_limits<float>::epsilon()) {
    throw std::invalid_argument("camera ray could not unproject the pixel position");
  }
  const glm::vec3 viewPoint = glm::vec3(viewFar) / viewFar.w;
  const glm::vec3 worldDirection = glm::vec3(glm::inverse(view()) * glm::vec4(viewPoint, 0.0f));
  const float directionLength = glm::length(worldDirection);
  if (!finite(directionLength) || directionLength <= std::numeric_limits<float>::epsilon()) {
    throw std::invalid_argument("camera ray has no finite direction");
  }
  return {position, worldDirection / directionLength};
}

ProjectedPoint Camera::worldToScreen(glm::vec3 worldPosition, core::Extent2D viewport) const {
  if (viewport.empty()) {
    throw std::invalid_argument("camera projection requires a non-empty viewport");
  }
  if (!finite(worldPosition.x) || !finite(worldPosition.y) || !finite(worldPosition.z)) {
    throw std::invalid_argument("camera world position must be finite");
  }

  const double width = static_cast<double>(viewport.width);
  const double height = static_cast<double>(viewport.height);
  const glm::mat4 viewMatrix = view();
  const glm::mat4 projectionMatrix = projection(static_cast<float>(width / height));
  const glm::vec4 viewPosition = viewMatrix * glm::vec4(worldPosition, 1.0f);
  const glm::vec4 clipPosition = projectionMatrix * viewPosition;
  if (!finite(viewPosition.x) || !finite(viewPosition.y) || !finite(viewPosition.z) ||
      !finite(clipPosition.x) || !finite(clipPosition.y) || !finite(clipPosition.z) ||
      !finite(clipPosition.w)) {
    throw std::invalid_argument("camera projection produced non-finite coordinates");
  }

  const double depth = -static_cast<double>(viewPosition.z);
  const double clipW = std::abs(static_cast<double>(clipPosition.w));
  double pixelX = 0.0;
  double pixelY = 0.0;
  if (clipW > 0.0) {
    const double ndcX = static_cast<double>(clipPosition.x) / clipW;
    const double ndcY = static_cast<double>(clipPosition.y) / clipW;
    pixelX = (ndcX * 0.5 + 0.5) * width;
    pixelY = (ndcY * 0.5 + 0.5) * height;
  } else {
    const double bearingX = static_cast<double>(clipPosition.x) * width;
    const double bearingY = static_cast<double>(clipPosition.y) * height;
    const double bearingLength = std::hypot(bearingX, bearingY);
    pixelX = width * 0.5;
    pixelY = height * 0.5;
    if (bearingLength > 0.0) {
      const double bearingPixels = std::max(width, height);
      pixelX += bearingX / bearingLength * bearingPixels;
      pixelY += bearingY / bearingLength * bearingPixels;
    }
  }

  const double maxPixel = static_cast<double>(std::numeric_limits<float>::max());
  const auto toPixel = [maxPixel](double pixel) {
    return static_cast<float>(std::clamp(pixel, -maxPixel, maxPixel));
  };
  const bool inViewport =
      pixelX >= 0.0 && pixelX <= width && pixelY >= 0.0 && pixelY <= height;
  const bool inDepthRange = depth >= static_cast<double>(nearPlane) &&
                            depth <= static_cast<double>(farPlane);
  return {{toPixel(pixelX), toPixel(pixelY)}, static_cast<float>(depth),
          inViewport && inDepthRange};
}

void DebugDraw3D::addLine(glm::vec3 from, glm::vec3 to, glm::vec4 color, DebugLineDepth depth) {
  lines.push_back({from, to, color, depth});
}

void DebugDraw3D::addWireBox(const core::Aabb& box, glm::vec4 color, DebugLineDepth depth) {
  const glm::vec3& lo = box.min;
  const glm::vec3& hi = box.max;
  const glm::vec3 corners[8] = {
      {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
      {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z},
  };
  constexpr std::uint8_t edgeIndices[12][2] = {
      {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
      {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
  };
  for (const auto& edge : edgeIndices) {
    addLine(corners[edge[0]], corners[edge[1]], color, depth);
  }
}

void DebugDraw3D::addWireSphere(glm::vec3 center, float radius, glm::vec4 color,
                                std::uint32_t segments, DebugLineDepth depth) {
  if (!finite(radius) || radius < 0.0f || segments < 3) {
    throw std::invalid_argument("wire sphere requires a finite non-negative radius and 3 segments");
  }
  constexpr glm::vec3 normals[3] = {
      {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
  };
  for (const glm::vec3 normal : normals) {
    glm::vec3 tangent = glm::cross(normal, glm::vec3(0.0f, 1.0f, 0.0f));
    if (glm::dot(tangent, tangent) < 0.5f) {
      tangent = glm::cross(normal, glm::vec3(1.0f, 0.0f, 0.0f));
    }
    tangent = glm::normalize(tangent);
    const glm::vec3 bitangent = glm::normalize(glm::cross(normal, tangent));
    glm::vec3 previous = center + radius * tangent;
    for (std::uint32_t segment = 1; segment <= segments; ++segment) {
      const float angle = glm::two_pi<float>() * static_cast<float>(segment) /
                          static_cast<float>(segments);
      const glm::vec3 next = center + radius *
          (std::cos(angle) * tangent + std::sin(angle) * bitangent);
      addLine(previous, next, color, depth);
      previous = next;
    }
  }
}

void DebugDraw3D::addAxes(const glm::mat4& transform, float size, DebugLineDepth depth) {
  if (!finite(size) || size < 0.0f) {
    throw std::invalid_argument("debug axes size must be finite and non-negative");
  }
  const glm::vec3 origin = transformPoint(transform, glm::vec3(0.0f));
  const glm::vec4 colors[3] = {
      {1.0f, 0.15f, 0.15f, 1.0f}, {0.15f, 1.0f, 0.15f, 1.0f}, {0.2f, 0.45f, 1.0f, 1.0f},
  };
  const glm::vec3 axes[3] = {
      {size, 0.0f, 0.0f}, {0.0f, size, 0.0f}, {0.0f, 0.0f, size},
  };
  for (std::size_t axis = 0; axis < 3; ++axis) {
    addLine(origin, transformPoint(transform, axes[axis]), colors[axis], depth);
  }
}

void DebugDraw3D::addGrid(glm::vec3 center, float halfExtent, float spacing, glm::vec4 color,
                          DebugLineDepth depth) {
  if (!finite(halfExtent) || halfExtent < 0.0f || !finite(spacing) || spacing <= 0.0f) {
    throw std::invalid_argument("debug grid requires a finite non-negative extent and positive spacing");
  }
  const double intervals = std::floor(static_cast<double>(halfExtent) / spacing);
  if (!std::isfinite(intervals) || intervals > 100000.0) {
    throw std::invalid_argument("debug grid resolution is too large");
  }
  const auto count = static_cast<std::int64_t>(intervals);
  for (std::int64_t i = -count; i <= count; ++i) {
    const float offset = static_cast<float>(i) * spacing;
    addLine({center.x - halfExtent, center.y, center.z + offset},
            {center.x + halfExtent, center.y, center.z + offset}, color, depth);
    addLine({center.x + offset, center.y, center.z - halfExtent},
            {center.x + offset, center.y, center.z + halfExtent}, color, depth);
  }
}

}  // namespace wyrm::render3d
