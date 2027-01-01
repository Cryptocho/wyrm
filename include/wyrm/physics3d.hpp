#pragma once

#include <wyrm/core/transform.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace wyrm::physics3d {

enum class BodyType : std::uint8_t {
  Static,
  Kinematic,
  Dynamic,
};

struct BodyId {
  static constexpr std::uint32_t invalidIndex = ~std::uint32_t{0};

  std::uint32_t index{invalidIndex};
  std::uint32_t generation{};

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return index != invalidIndex;
  }
  friend constexpr bool operator==(BodyId, BodyId) noexcept = default;
  friend constexpr bool operator<(BodyId lhs, BodyId rhs) noexcept {
    return lhs.index < rhs.index ||
           (lhs.index == rhs.index && lhs.generation < rhs.generation);
  }
};

struct JointId {
  static constexpr std::uint32_t invalidIndex = ~std::uint32_t{0};

  std::uint32_t index{invalidIndex};
  std::uint32_t generation{};

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return index != invalidIndex;
  }
  friend constexpr bool operator==(JointId, JointId) noexcept = default;
  friend constexpr bool operator<(JointId lhs, JointId rhs) noexcept {
    return lhs.index < rhs.index ||
           (lhs.index == rhs.index && lhs.generation < rhs.generation);
  }
};

using BodyPose = core::Transform;

struct BodyVelocity {
  glm::vec3 linear{0.0f};
  glm::vec3 angular{0.0f};
};

struct BoxShape {
  glm::vec3 halfExtents{0.5f};
};

struct SphereShape {
  float radius{0.5f};
};

// Cylinders are aligned with the local Y axis; halfHeight is the cylinder
// half-height, not its full height.
struct CylinderShape {
  float radius{0.5f};
  float halfHeight{0.5f};
};

// Jolt capsules are aligned with the local Y axis; halfHeight is the cylinder
// half-height, not the overall capsule half-height.
struct CapsuleShape {
  float radius{0.5f};
  float halfHeight{0.5f};
};

struct ConvexHullShape {
  std::vector<glm::vec3> points;
};

struct TriangleMeshShape {
  std::vector<glm::vec3> vertices;
  // Three vertex indices per triangle, counter-clockwise when viewed outside.
  std::vector<std::uint32_t> indices;
};

struct HeightFieldShape {
  std::uint32_t sampleCount{};
  // Row-major heights: heights[z * sampleCount + x].
  std::vector<float> heights;
  glm::vec3 offset{0.0f};
  glm::vec3 scale{1.0f};
};

using Shape = std::variant<BoxShape, SphereShape, CylinderShape, CapsuleShape,
                           ConvexHullShape, TriangleMeshShape, HeightFieldShape>;

struct BodyDef {
  BodyType type{BodyType::Dynamic};
  Shape shape{BoxShape{}};
  BodyPose transform{};
  BodyVelocity velocity{};
  float friction{0.2f};
  float restitution{0.0f};
  float density{1.0f};
  float gravityFactor{1.0f};
  float linearDamping{0.05f};
  float angularDamping{0.05f};
  std::uint8_t layer{};
  bool isSensor{};
  bool allowSleep{true};
  // Locks all angular degrees of freedom for this body at creation.
  bool fixedRotation{};
  // For dynamic bodies, uses Jolt LinearCast continuous collision.
  bool linearCast{};
};

struct PointJointDef {
  BodyId bodyA{};
  BodyId bodyB{};
  glm::vec3 worldAnchor{0.0f};
};

struct FixedJointDef {
  BodyId bodyA{};
  BodyId bodyB{};
};

struct HingeJointDef {
  BodyId bodyA{};
  BodyId bodyB{};
  glm::vec3 worldAnchor{0.0f};
  glm::vec3 worldAxis{0.0f, 0.0f, 1.0f};
  glm::vec3 worldNormal{0.0f, 1.0f, 0.0f};
  float minAngle{-3.14159265f};
  float maxAngle{3.14159265f};
  float maxFrictionTorque{};
  bool motorEnabled{};
  float motorTargetAngle{};
  float maxMotorTorque{};
  float motorFrequency{2.0f};
  float motorDamping{1.0f};
};

struct QueryFilter {
  // Each set bit enables a collision layer (0 through 31).
  std::uint32_t layerMask{UINT32_MAX};
  BodyId ignoredBody{};
  bool includeSensors{true};
};

struct RayHit {
  BodyId body{};
  glm::vec3 position{0.0f};
  glm::vec3 normal{0.0f};
  float distance{};
};

enum class PhysicsEventType : std::uint8_t {
  ContactBegin,
  ContactEnd,
  SensorBegin,
  SensorEnd,
};

struct PhysicsEvent {
  PhysicsEventType type{PhysicsEventType::ContactBegin};
  BodyId bodyA{};
  BodyId bodyB{};
  glm::vec3 position{0.0f};
  glm::vec3 normal{0.0f};
};

class PhysicsWorld3D {
 public:
  struct Settings {
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    std::uint32_t maxBodies{1024};
    std::uint32_t maxBodyPairs{4096};
    std::uint32_t maxContactConstraints{2048};
  };

  PhysicsWorld3D();
  explicit PhysicsWorld3D(const Settings& settings);
  ~PhysicsWorld3D();

  PhysicsWorld3D(const PhysicsWorld3D&) = delete;
  PhysicsWorld3D& operator=(const PhysicsWorld3D&) = delete;
  PhysicsWorld3D(PhysicsWorld3D&&) = delete;
  PhysicsWorld3D& operator=(PhysicsWorld3D&&) = delete;

  [[nodiscard]] BodyId createBody(const BodyDef& definition);
  [[nodiscard]] bool destroyBody(BodyId body);
  [[nodiscard]] bool isValid(BodyId body) const;

  [[nodiscard]] JointId createPointJoint(const PointJointDef& definition);
  [[nodiscard]] JointId createFixedJoint(const FixedJointDef& definition);
  [[nodiscard]] JointId createHingeJoint(const HingeJointDef& definition);
  [[nodiscard]] bool destroyJoint(JointId joint);
  [[nodiscard]] bool isValid(JointId joint) const;
  [[nodiscard]] bool setHingeMotor(JointId joint, bool enabled,
                                   float targetAngle, float maxTorque);
  [[nodiscard]] std::optional<float> hingeAngle(JointId joint) const;

  // Advances the world exactly once by dt; game loops own fixed-step accumulation.
  void step(float elapsedSeconds);

  void setGravity(glm::vec3 gravity);
  [[nodiscard]] glm::vec3 gravity() const;

  [[nodiscard]] std::optional<BodyPose> transform(BodyId body) const;
  // Creation bakes transform.scale into the shape; setTransform moves/rotates it.
  [[nodiscard]] bool setTransform(BodyId body, const BodyPose& transform,
                                  bool activate = true);
  [[nodiscard]] BodyVelocity velocity(BodyId body) const;
  [[nodiscard]] bool setVelocity(BodyId body, BodyVelocity velocity);
  [[nodiscard]] glm::vec3 linearVelocity(BodyId body) const;
  [[nodiscard]] glm::vec3 angularVelocity(BodyId body) const;
  [[nodiscard]] bool setLinearVelocity(BodyId body, glm::vec3 velocity);
  [[nodiscard]] bool setAngularVelocity(BodyId body, glm::vec3 velocity);
  [[nodiscard]] bool applyImpulse(BodyId body, glm::vec3 impulse);
  [[nodiscard]] bool applyImpulse(BodyId body, glm::vec3 impulse,
                                  glm::vec3 worldPoint);
  [[nodiscard]] bool moveKinematic(BodyId body,
                                   const BodyPose& target,
                                   float elapsedSeconds);

  // Layer-pair rules are symmetric and default to allowing all pairs.
  [[nodiscard]] bool setLayerCollision(std::uint8_t first,
                                       std::uint8_t second, bool enabled);
  [[nodiscard]] bool layerCollision(std::uint8_t first,
                                    std::uint8_t second) const;

  [[nodiscard]] std::optional<RayHit> raycast(
      glm::vec3 origin, glm::vec3 direction, float maxDistance,
      const QueryFilter& filter = {}) const;
  [[nodiscard]] std::optional<RayHit> sweep(
      const Shape& shape, const BodyPose& start, glm::vec3 direction,
      float maxDistance, const QueryFilter& filter = {}) const;
  [[nodiscard]] std::vector<BodyId> overlapSphere(
      glm::vec3 center, float radius, const QueryFilter& filter = {}) const;

  // Events are copied values and remain valid until the next step.
  [[nodiscard]] std::span<const PhysicsEvent> events() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::physics3d
