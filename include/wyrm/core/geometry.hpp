#pragma once

#include <glm/glm.hpp>

#include <optional>

namespace wyrm::core {

struct Ray {
  glm::vec3 origin{};
  glm::vec3 direction{};
};

struct Aabb {
  glm::vec3 min{};
  glm::vec3 max{};
};

struct Sphere {
  glm::vec3 center{};
  float radius = 0.0f;
};

// Screen-space rectangles use a top-left origin, +x right, and +y down.
struct Rect2D {
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
};

struct Circle2D {
  glm::vec2 center{};
  float radius = 0.0f;
};

// Ray-query results are the non-negative parameter t in origin + t * direction.
[[nodiscard]] std::optional<float> rayIntersectPlane(const Ray& ray, const glm::vec3& planePoint,
                                                     const glm::vec3& planeNormal) noexcept;
[[nodiscard]] std::optional<float> rayIntersectAabb(const Ray& ray, const Aabb& box) noexcept;
[[nodiscard]] std::optional<float> rayIntersectSphere(const Ray& ray, const Sphere& sphere) noexcept;
[[nodiscard]] bool aabbIntersects(const Aabb& lhs, const Aabb& rhs) noexcept;
[[nodiscard]] bool circleIntersects(const Circle2D& lhs, const Circle2D& rhs) noexcept;

// Rectangles are half-open: left/top included, right/bottom excluded.
[[nodiscard]] bool pointInRect(const glm::vec2& point, const Rect2D& rect) noexcept;

}  // namespace wyrm::core
