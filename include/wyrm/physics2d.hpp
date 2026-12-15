#pragma once

#include <glm/vec2.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace wyrm::physics2d {

struct BoxShape {
  glm::vec2 halfExtents{0.5f};
  glm::vec2 center{0.0f};
  float rotationRadians = 0.0f;
};

struct CircleShape {
  float radius = 0.5f;
  glm::vec2 center{0.0f};
};

struct CapsuleShape {
  glm::vec2 pointA{0.0f, -0.5f};
  glm::vec2 pointB{0.0f, 0.5f};
  float radius = 0.25f;
};

struct PolygonShape {
  std::vector<glm::vec2> vertices;
  float radius = 0.0f;
};

using ShapeGeometry = std::variant<BoxShape, CircleShape, CapsuleShape, PolygonShape>;

struct ShapeDef {
  ShapeGeometry geometry{BoxShape{}};
  float density = 1.0f;
  float friction = 0.3f;
  float restitution = 0.0f;
  bool isSensor = false;
  std::uint64_t categoryBits = 1;
  std::uint64_t maskBits = ~std::uint64_t{0};
};

struct QueryFilter {
  std::uint64_t categoryBits = 1;
  std::uint64_t maskBits = ~std::uint64_t{0};
  bool includeSensors = true;
};

enum class BodyType { Static, Kinematic, Dynamic };

struct BodyId {
  static constexpr std::uint32_t invalidIndex = ~std::uint32_t{0};

  std::uint32_t index = invalidIndex;
  std::uint32_t generation = 0;

  [[nodiscard]] explicit constexpr operator bool() const noexcept {
    return index != invalidIndex;
  }
  friend constexpr bool operator==(BodyId, BodyId) noexcept = default;
};

struct BodyPose {
  glm::vec2 position{0.0f};
  float angleRadians = 0.0f;
};

struct BodyVelocity {
  glm::vec2 linear{0.0f};
  float angular = 0.0f;
};

struct BodyDef {
  BodyType type = BodyType::Static;
  BodyPose pose{};
  BodyVelocity velocity{};
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  float gravityScale = 1.0f;
  bool fixedRotation = false;
  std::vector<ShapeDef> shapes;
};

enum class PhysicsEventType { ContactBegin, ContactEnd, SensorBegin, SensorEnd };

struct PhysicsEvent {
  PhysicsEventType type = PhysicsEventType::ContactBegin;
  BodyId bodyA{};
  BodyId bodyB{};
};

struct RayHit {
  BodyId body{};
  glm::vec2 position{0.0f};
  glm::vec2 normal{0.0f};
  float distance = 0.0f;
};

class PhysicsWorld2D {
public:

  explicit PhysicsWorld2D(glm::vec2 gravity = {0.0f, -9.8f});
  ~PhysicsWorld2D();

  PhysicsWorld2D(const PhysicsWorld2D&) = delete;
  PhysicsWorld2D& operator=(const PhysicsWorld2D&) = delete;
  PhysicsWorld2D(PhysicsWorld2D&&) noexcept;
  PhysicsWorld2D& operator=(PhysicsWorld2D&&) noexcept;

  [[nodiscard]] BodyId createBody(const BodyDef& definition);
  void destroyBody(BodyId body) noexcept;
  [[nodiscard]] bool isValid(BodyId body) const noexcept;
  void addShape(BodyId body, const ShapeDef& shape);

  [[nodiscard]] BodyPose getPose(BodyId body) const;
  void setPose(BodyId body, BodyPose pose);
  [[nodiscard]] BodyVelocity getVelocity(BodyId body) const;
  void setVelocity(BodyId body, BodyVelocity velocity);
  void applyImpulse(BodyId body, glm::vec2 impulse, bool wake = true);
  void applyImpulse(BodyId body, glm::vec2 impulse, glm::vec2 worldPoint, bool wake = true);

  [[nodiscard]] glm::vec2 gravity() const noexcept;
  void setGravity(glm::vec2 gravity);
  // Advances exactly one caller-supplied fixed timestep; accumulation is up to the caller.
  void step(float dt, int subSteps = 4);

  [[nodiscard]] std::optional<RayHit> raycast(glm::vec2 origin, glm::vec2 direction,
                                              float maxDistance,
                                              QueryFilter filter = {}) const;
  [[nodiscard]] std::vector<RayHit> raycastAll(glm::vec2 origin, glm::vec2 direction,
                                               float maxDistance,
                                               QueryFilter filter = {}) const;
  [[nodiscard]] std::vector<BodyId> overlapCircle(glm::vec2 center, float radius,
                                                  QueryFilter filter = {}) const;
  [[nodiscard]] std::vector<BodyId> overlapBox(glm::vec2 center, glm::vec2 halfExtents,
                                               float rotationRadians = 0.0f,
                                               QueryFilter filter = {}) const;

  // Events contain only copied Wyrm IDs and remain valid until the next step.
  [[nodiscard]] std::span<const PhysicsEvent> events() const noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::physics2d
