#pragma once

#include <wyrm/render2d/types.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace wyrm::render2d::detail {

class LocalTransform final {
 public:
  LocalTransform();

  void reset();
  void push(glm::vec2 translation, float rotationRadians, glm::vec2 scale);
  void pop();
  [[nodiscard]] glm::vec2 apply(glm::vec2 point) const;

 private:
  struct Affine final {
    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    glm::vec2 translation{0.0f};
  };

  std::vector<Affine> stack_;
};

struct Triangle final {
  glm::vec2 a{};
  glm::vec2 b{};
  glm::vec2 c{};
};

using TriangleMesh = std::vector<Triangle>;

[[nodiscard]] TriangleMesh tessellateRoundedRect(Rect rectangle, float radius,
                                                  std::uint32_t segmentsPerCorner);
[[nodiscard]] TriangleMesh tessellateRoundedRectOutline(Rect rectangle, float radius, float thickness,
                                                         std::uint32_t segmentsPerCorner);
[[nodiscard]] TriangleMesh tessellateEllipse(glm::vec2 center, glm::vec2 radii,
                                              std::uint32_t segments);
[[nodiscard]] TriangleMesh tessellateEllipseOutline(glm::vec2 center, glm::vec2 radii, float thickness,
                                                     std::uint32_t segments);
[[nodiscard]] TriangleMesh tessellatePolygon(std::span<const glm::vec2> points);
[[nodiscard]] TriangleMesh tessellatePolygonOutline(std::span<const glm::vec2> points, float thickness);
[[nodiscard]] TriangleMesh tessellateArc(glm::vec2 center, float radius, float startRadians,
                                          float sweepRadians, float thickness,
                                          std::uint32_t segments);
[[nodiscard]] TriangleMesh tessellateSector(glm::vec2 center, float radius, float startRadians,
                                             float sweepRadians, std::uint32_t segments);
[[nodiscard]] TriangleMesh tessellatePolyline(std::span<const glm::vec2> points, float thickness);

}  // namespace wyrm::render2d::detail
