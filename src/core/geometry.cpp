#include <wyrm/core/geometry.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace wyrm::core {
namespace {

[[nodiscard]] bool finite(const glm::vec3& value) noexcept {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

[[nodiscard]] bool finite(const glm::vec2& value) noexcept {
  return std::isfinite(value.x) && std::isfinite(value.y);
}

[[nodiscard]] bool valid(const Ray& ray) noexcept {
  return finite(ray.origin) && finite(ray.direction) &&
         (ray.direction.x != 0.0f || ray.direction.y != 0.0f || ray.direction.z != 0.0f);
}

[[nodiscard]] bool valid(const Aabb& box) noexcept {
  return finite(box.min) && finite(box.max) && box.min.x <= box.max.x && box.min.y <= box.max.y &&
         box.min.z <= box.max.z;
}

}  // namespace

std::optional<float> rayIntersectPlane(const Ray& ray, const glm::vec3& planePoint,
                                       const glm::vec3& planeNormal) noexcept {
  if (!valid(ray) || !finite(planePoint) || !finite(planeNormal)) {
    return std::nullopt;
  }

  const float normalLengthSquared = glm::dot(planeNormal, planeNormal);
  if (!std::isfinite(normalLengthSquared) || normalLengthSquared == 0.0f) {
    return std::nullopt;
  }

  const float denominator = glm::dot(ray.direction, planeNormal);
  const float directionLengthSquared = glm::dot(ray.direction, ray.direction);
  const float parallelTolerance = 1.0e-6f * std::sqrt(normalLengthSquared * directionLengthSquared);
  if (!std::isfinite(denominator) || !std::isfinite(parallelTolerance) ||
      std::abs(denominator) <= parallelTolerance) {
    return std::nullopt;
  }

  const float distance = glm::dot(planePoint - ray.origin, planeNormal) / denominator;
  if (!std::isfinite(distance) || distance < 0.0f) {
    return std::nullopt;
  }
  return distance;
}

std::optional<float> rayIntersectAabb(const Ray& ray, const Aabb& box) noexcept {
  if (!valid(ray) || !valid(box)) {
    return std::nullopt;
  }

  float entry = -std::numeric_limits<float>::infinity();
  float exit = std::numeric_limits<float>::infinity();
  const bool inside = ray.origin.x > box.min.x && ray.origin.x < box.max.x && ray.origin.y > box.min.y &&
                      ray.origin.y < box.max.y && ray.origin.z > box.min.z && ray.origin.z < box.max.z;

  for (int axis = 0; axis < 3; ++axis) {
    const float origin = ray.origin[axis];
    const float direction = ray.direction[axis];
    const float lower = box.min[axis];
    const float upper = box.max[axis];
    if (direction == 0.0f) {
      if (origin < lower || origin > upper) {
        return std::nullopt;
      }
      continue;
    }

    float first = (lower - origin) / direction;
    float second = (upper - origin) / direction;
    if (first > second) {
      std::swap(first, second);
    }
    entry = std::max(entry, first);
    exit = std::min(exit, second);
    if (entry > exit) {
      return std::nullopt;
    }
  }

  if (exit < 0.0f) {
    return std::nullopt;
  }
  const float distance = inside ? exit : std::max(entry, 0.0f);
  if (!std::isfinite(distance)) {
    return std::nullopt;
  }
  return distance;
}

std::optional<float> rayIntersectSphere(const Ray& ray, const Sphere& sphere) noexcept {
  if (!valid(ray) || !finite(sphere.center) || !std::isfinite(sphere.radius) || sphere.radius < 0.0f) {
    return std::nullopt;
  }

  const glm::vec3 offset = ray.origin - sphere.center;
  const float a = glm::dot(ray.direction, ray.direction);
  const float halfB = glm::dot(offset, ray.direction);
  const float c = glm::dot(offset, offset) - sphere.radius * sphere.radius;
  const float discriminant = halfB * halfB - a * c;
  if (!std::isfinite(a) || !std::isfinite(halfB) || !std::isfinite(c) || !std::isfinite(discriminant) ||
      discriminant < 0.0f || a <= 0.0f) {
    return std::nullopt;
  }

  const float root = std::sqrt(discriminant);
  float distance = (-halfB - root) / a;
  if (distance < 0.0f) {
    distance = (-halfB + root) / a;
  }
  if (!std::isfinite(distance) || distance < 0.0f) {
    return std::nullopt;
  }
  return distance;
}

bool aabbIntersects(const Aabb& lhs, const Aabb& rhs) noexcept {
  return valid(lhs) && valid(rhs) && lhs.min.x <= rhs.max.x && lhs.max.x >= rhs.min.x &&
         lhs.min.y <= rhs.max.y && lhs.max.y >= rhs.min.y && lhs.min.z <= rhs.max.z && lhs.max.z >= rhs.min.z;
}

bool circleIntersects(const Circle2D& lhs, const Circle2D& rhs) noexcept {
  if (!finite(lhs.center) || !finite(rhs.center) || !std::isfinite(lhs.radius) || !std::isfinite(rhs.radius) ||
      lhs.radius < 0.0f || rhs.radius < 0.0f) {
    return false;
  }

  const float radii = lhs.radius + rhs.radius;
  const glm::vec2 separation = lhs.center - rhs.center;
  return glm::dot(separation, separation) <= radii * radii;
}

bool pointInRect(const glm::vec2& point, const Rect2D& rect) noexcept {
  return finite(point) && std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) &&
         std::isfinite(rect.height) && rect.width > 0.0f && rect.height > 0.0f && point.x >= rect.x &&
         point.y >= rect.y && point.x < rect.x + rect.width && point.y < rect.y + rect.height;
}

}  // namespace wyrm::core
