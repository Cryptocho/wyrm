#include <wyrm/core/transform.hpp>

#include <glm/gtc/matrix_transform.hpp>

namespace wyrm::core {

glm::mat4 Transform::toMatrix() const noexcept {
  return glm::translate(glm::mat4{1.0f}, position) * glm::mat4_cast(rotation) *
         glm::scale(glm::mat4{1.0f}, scale);
}

glm::vec3 Transform::forward() const noexcept {
  return rotation * glm::vec3{0.0f, 0.0f, -1.0f};
}

glm::vec3 Transform::right() const noexcept {
  return rotation * glm::vec3{1.0f, 0.0f, 0.0f};
}

glm::vec3 Transform::up() const noexcept {
  return rotation * glm::vec3{0.0f, 1.0f, 0.0f};
}

Transform Transform::compose(const Transform& parent, const Transform& local) noexcept {
  return {
      parent.position + parent.rotation * (parent.scale * local.position),
      parent.rotation * local.rotation,
      parent.scale * local.scale,
  };
}

}  // namespace wyrm::core
