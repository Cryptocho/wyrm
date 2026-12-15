#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace wyrm::render3d {

struct MeshData;

namespace primitives {

// CPU-only indexed meshes with UV0 and tangent space.
[[nodiscard]] MeshData box(glm::vec3 size);
[[nodiscard]] MeshData sphere(float radius, std::uint32_t segments = 24,
                              std::uint32_t rings = 16);
[[nodiscard]] MeshData plane(glm::vec2 size, std::uint32_t subdivisions = 1);
[[nodiscard]] MeshData cylinder(float radius, float height, std::uint32_t segments = 24);

}  // namespace primitives
}  // namespace wyrm::render3d
