#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace wyrm::core {

struct Transform {
  glm::vec3 position{0.0f};
  glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
  glm::vec3 scale{1.0f};

  [[nodiscard]] glm::mat4 toMatrix() const noexcept;
  [[nodiscard]] glm::vec3 forward() const noexcept;
  [[nodiscard]] glm::vec3 right() const noexcept;
  [[nodiscard]] glm::vec3 up() const noexcept;

  // TRS cannot represent shear caused by non-uniform parent scale plus local rotation.
  // Use parent.toMatrix() * local.toMatrix() when the exact affine result is required.
  [[nodiscard]] static Transform compose(const Transform& parent, const Transform& local) noexcept;
};

}  // namespace wyrm::core
