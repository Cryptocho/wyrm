#include <wyrm/physics3d.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/Memory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Geometry/IndexedTriangle.h>
#include <Jolt/Math/Float3.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeIDPair.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/EPhysicsUpdateError.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wyrm::physics3d {
namespace {

constexpr std::uint32_t kLayerCount = 32;
constexpr JPH::ObjectLayer kDynamicObjectLayer = 1u << 5;
constexpr JPH::ObjectLayer kLayerBits = kLayerCount - 1;

std::mutex gJoltMutex;
std::once_flag gDefaultAllocatorFlag;
std::uint32_t gWorldCount{};

void acquireJolt() {
  std::lock_guard lock(gJoltMutex);
  std::call_once(gDefaultAllocatorFlag, [] { JPH::RegisterDefaultAllocator(); });
  if (gWorldCount == 0) {
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
  }
  ++gWorldCount;
}

void releaseJolt() noexcept {
  std::lock_guard lock(gJoltMutex);
  if (gWorldCount == 0 || --gWorldCount != 0) {
    return;
  }
  JPH::UnregisterTypes();
  delete JPH::Factory::sInstance;
  JPH::Factory::sInstance = nullptr;
}

struct JoltRuntimeLease {
  JoltRuntimeLease() { acquireJolt(); }
  ~JoltRuntimeLease() { releaseJolt(); }
  JoltRuntimeLease(const JoltRuntimeLease&) = delete;
  JoltRuntimeLease& operator=(const JoltRuntimeLease&) = delete;
};

bool finite(glm::vec3 v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(glm::quat q) {
  return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) &&
         std::isfinite(q.w);
}

JPH::Vec3 toJolt(glm::vec3 v) { return {v.x, v.y, v.z}; }
JPH::RVec3 toJoltPosition(glm::vec3 v) { return {v.x, v.y, v.z}; }
JPH::Quat toJolt(glm::quat q) {
  q = glm::normalize(q);
  return {q.x, q.y, q.z, q.w};
}

template <class Vector>
glm::vec3 toGlm(const Vector& v) {
  return {static_cast<float>(v.GetX()), static_cast<float>(v.GetY()),
          static_cast<float>(v.GetZ())};
}

glm::quat toGlm(JPH::QuatArg q) {
  return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
}

bool validLayer(std::uint8_t layer) { return layer < kLayerCount; }

bool validTransform(const core::Transform& transform) {
  return finite(transform.position) && finite(transform.rotation) &&
         finite(transform.scale) && glm::dot(transform.rotation, transform.rotation) >
                                       std::numeric_limits<float>::epsilon() &&
         std::abs(transform.scale.x) > std::numeric_limits<float>::epsilon() &&
         std::abs(transform.scale.y) > std::numeric_limits<float>::epsilon() &&
         std::abs(transform.scale.z) > std::numeric_limits<float>::epsilon();
}

glm::vec3 positiveScale(glm::vec3 scale) {
  return {std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)};
}

JPH::ObjectLayer objectLayer(std::uint8_t layer, BodyType type) {
  const bool moving = type != BodyType::Static;
  return static_cast<JPH::ObjectLayer>(layer | (moving ? kDynamicObjectLayer : 0));
}

std::uint64_t encodeBodyId(BodyId id) {
  return (static_cast<std::uint64_t>(id.generation) << 32) | id.index;
}

BodyId decodeBodyId(std::uint64_t value) {
  return {static_cast<std::uint32_t>(value),
          static_cast<std::uint32_t>(value >> 32)};
}

std::uint32_t queryLayer(JPH::ObjectLayer layer) {
  return static_cast<std::uint32_t>(layer & kLayerBits);
}

bool isConcave(const Shape& shape) {
  return std::holds_alternative<TriangleMeshShape>(shape) ||
         std::holds_alternative<HeightFieldShape>(shape);
}

template <class ShapeSettingsType>
JPH::Ref<JPH::Shape> createFromSettings(ShapeSettingsType& settings) {
  auto result = settings.Create();
  if (!result.IsValid()) {
    return {};
  }
  return result.Get();
}

JPH::Ref<JPH::Shape> makeShape(const Shape& shape, glm::vec3 scale,
                               float density) {
  JPH::Ref<JPH::Shape> base;
  const glm::vec3 safeScale = positiveScale(scale);

  const bool valid = std::visit(
      [&](const auto& definition) -> bool {
        using T = std::decay_t<decltype(definition)>;
        if constexpr (std::is_same_v<T, BoxShape>) {
          if (!finite(definition.halfExtents) || definition.halfExtents.x <= 0.0f ||
              definition.halfExtents.y <= 0.0f || definition.halfExtents.z <= 0.0f) {
            return false;
          }
          JPH::BoxShapeSettings settings(toJolt(definition.halfExtents), 0.0f);
          settings.mDensity = density;
          base = createFromSettings(settings);
          return true;
        } else if constexpr (std::is_same_v<T, SphereShape>) {
          if (!std::isfinite(definition.radius) || definition.radius <= 0.0f) {
            return false;
          }
          JPH::SphereShapeSettings settings(definition.radius);
          settings.mDensity = density;
          base = createFromSettings(settings);
          return true;
        } else if constexpr (std::is_same_v<T, CapsuleShape>) {
          if (!std::isfinite(definition.radius) || !std::isfinite(definition.halfHeight) ||
              definition.radius <= 0.0f || definition.halfHeight < 0.0f) {
            return false;
          }
          JPH::CapsuleShapeSettings settings(definition.halfHeight, definition.radius);
          settings.mDensity = density;
          base = createFromSettings(settings);
          return true;
        } else if constexpr (std::is_same_v<T, CylinderShape>) {
          if (!std::isfinite(definition.radius) ||
              !std::isfinite(definition.halfHeight) || definition.radius <= 0.0f ||
              definition.halfHeight <= 0.0f) {
            return false;
          }
          const float convexRadius =
              std::min({JPH::cDefaultConvexRadius, definition.radius * 0.25f,
                        definition.halfHeight * 0.25f});
          JPH::CylinderShapeSettings settings(definition.halfHeight, definition.radius,
                                              convexRadius);
          settings.mDensity = density;
          base = createFromSettings(settings);
          return true;
        } else if constexpr (std::is_same_v<T, ConvexHullShape>) {
          if (definition.points.size() < 4 ||
              definition.points.size() >
                  static_cast<std::size_t>(JPH::ConvexHullShape::cMaxPointsInHull)) {
            return false;
          }
          JPH::Array<JPH::Vec3> points;
          points.reserve(definition.points.size());
          for (const auto point : definition.points) {
            if (!finite(point)) {
              return false;
            }
            points.emplace_back(point.x, point.y, point.z);
          }
          JPH::ConvexHullShapeSettings settings(points);
          settings.mDensity = density;
          base = createFromSettings(settings);
          return true;
        } else if constexpr (std::is_same_v<T, TriangleMeshShape>) {
          if (definition.vertices.size() < 3 || definition.indices.empty() ||
              definition.indices.size() % 3 != 0) {
            return false;
          }
          JPH::VertexList vertices;
          vertices.reserve(definition.vertices.size());
          for (const auto vertex : definition.vertices) {
            if (!finite(vertex)) {
              return false;
            }
            vertices.emplace_back(vertex.x, vertex.y, vertex.z);
          }
          JPH::IndexedTriangleList triangles;
          triangles.reserve(definition.indices.size() / 3);
          for (std::size_t i = 0; i < definition.indices.size(); i += 3) {
            const auto a = definition.indices[i];
            const auto b = definition.indices[i + 1];
            const auto c = definition.indices[i + 2];
            if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
              return false;
            }
            triangles.emplace_back(a, b, c, 0);
          }
          JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
          base = createFromSettings(settings);
          return true;
        } else {
          if (definition.sampleCount < 3 ||
              definition.heights.size() !=
                  static_cast<std::size_t>(definition.sampleCount) * definition.sampleCount ||
              !finite(definition.offset) || !finite(definition.scale) ||
              definition.scale.x == 0.0f || definition.scale.y == 0.0f ||
              definition.scale.z == 0.0f) {
            return false;
          }
          for (float height : definition.heights) {
            if (!std::isfinite(height)) {
              return false;
            }
          }
          JPH::HeightFieldShapeSettings settings;
          settings.mSampleCount = definition.sampleCount;
          settings.mOffset = toJolt(definition.offset);
          settings.mScale = toJolt(definition.scale);
          settings.mHeightSamples.assign(definition.heights.begin(), definition.heights.end());
          base = createFromSettings(settings);
          return true;
        }
      },
      shape);

  if (!valid || base == nullptr) {
    return {};
  }
  if (!base->IsValidScale(toJolt(safeScale))) {
    return {};
  }
  if (safeScale.x == 1.0f && safeScale.y == 1.0f && safeScale.z == 1.0f) {
    return base;
  }
  JPH::ScaledShapeSettings scaledSettings(base.GetPtr(), toJolt(safeScale));
  return createFromSettings(scaledSettings);
}

std::optional<glm::vec3> normalizedDirection(glm::vec3 direction,
                                             float maxDistance) {
  if (!finite(direction) || !std::isfinite(maxDistance) || maxDistance <= 0.0f) {
    return std::nullopt;
  }
  const float lengthSquared = glm::dot(direction, direction);
  if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-12f) {
    return std::nullopt;
  }
  return direction / std::sqrt(lengthSquared);
}

}  // namespace

struct PhysicsWorld3D::Impl final : JPH::ContactListener {
  struct BroadPhaseLayers final : JPH::BroadPhaseLayerInterface {
    [[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(
        JPH::ObjectLayer layer) const override {
      return JPH::BroadPhaseLayer((layer & kDynamicObjectLayer) != 0 ? 1 : 0);
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(
        JPH::BroadPhaseLayer layer) const override {
      return static_cast<JPH::BroadPhaseLayer::Type>(layer) == 0 ? "Static" : "Moving";
    }
#endif
  };

  struct ObjectVsBroadPhase final : JPH::ObjectVsBroadPhaseLayerFilter {
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer object,
                                     JPH::BroadPhaseLayer broadPhase) const override {
      return (object & kDynamicObjectLayer) != 0 ||
             static_cast<JPH::BroadPhaseLayer::Type>(broadPhase) != 0;
    }
  };

  struct LayerPairFilter final : JPH::ObjectLayerPairFilter {
    explicit LayerPairFilter(const Impl& owner) : owner_(owner) {}
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer first,
                                     JPH::ObjectLayer second) const override {
      const auto firstLayer = queryLayer(first);
      const auto secondLayer = queryLayer(second);
      return (owner_.layerRows[firstLayer] & (1u << secondLayer)) != 0;
    }
    const Impl& owner_;
  };

  struct Slot {
    JPH::BodyID bodyId;
    std::uint32_t generation{1};
    bool alive{};
    BodyType type{BodyType::Dynamic};
    std::uint8_t layer{};
    glm::vec3 scale{1.0f};
    bool isSensor{};
  };

  struct JointSlot {
    JPH::Ref<JPH::Constraint> constraint;
    JPH::HingeConstraint* hinge{};
    BodyId bodyA{};
    BodyId bodyB{};
    std::uint32_t generation{1};
    bool alive{};
  };

  struct PairKey {
    BodyId first;
    BodyId second;
    friend bool operator==(const PairKey&, const PairKey&) = default;
  };

  struct PairHash {
    std::size_t operator()(const PairKey& key) const noexcept {
      const std::uint64_t first = encodeBodyId(key.first);
      const std::uint64_t second = encodeBodyId(key.second);
      return std::hash<std::uint64_t>{}(first ^ (second + 0x9e3779b97f4a7c15ull +
                                                  (first << 6) + (first >> 2)));
    }
  };

  struct SubContactKey {
    PairKey bodies;
    std::uint32_t firstSubShape{};
    std::uint32_t secondSubShape{};
    friend bool operator==(const SubContactKey&, const SubContactKey&) = default;
  };

  struct SubContactHash {
    std::size_t operator()(const SubContactKey& key) const noexcept {
      std::size_t result = PairHash{}(key.bodies);
      result ^= std::hash<std::uint32_t>{}(key.firstSubShape) + 0x9e3779b9u +
                (result << 6) + (result >> 2);
      result ^= std::hash<std::uint32_t>{}(key.secondSubShape) + 0x9e3779b9u +
                (result << 6) + (result >> 2);
      return result;
    }
  };

  struct PairState {
    std::size_t contacts{};
    bool sensor{};
    bool eventActive{};
    bool needsRecheck{};
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
  };

  struct QueryLayerFilter final : JPH::ObjectLayerFilter {
    explicit QueryLayerFilter(std::uint32_t mask) : mask_(mask) {}
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer) const override {
      return (mask_ & (1u << queryLayer(layer))) != 0;
    }
    std::uint32_t mask_;
  };

  struct QueryBroadPhaseFilter final : JPH::BroadPhaseLayerFilter {
    [[nodiscard]] bool ShouldCollide(JPH::BroadPhaseLayer) const override {
      return true;
    }
  };

  struct PairLayerFilter final : JPH::ObjectLayerFilter {
    PairLayerFilter(const Impl& owner, std::uint8_t sourceLayer)
        : owner_(owner), sourceLayer_(sourceLayer) {}
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer) const override {
      return (owner_.layerRows[sourceLayer_] & (1u << queryLayer(layer))) != 0;
    }
    const Impl& owner_;
    std::uint8_t sourceLayer_;
  };

  struct SpecificBodyFilter final : JPH::BodyFilter {
    explicit SpecificBodyFilter(JPH::BodyID target) : target_(target) {}
    [[nodiscard]] bool ShouldCollide(const JPH::BodyID& id) const override {
      return id == target_;
    }
    JPH::BodyID target_;
  };

  struct QueryBodyFilter final : JPH::BodyFilter {
    QueryBodyFilter(JPH::BodyID ignored, bool includeSensors)
        : ignored_(ignored), includeSensors_(includeSensors) {}
    [[nodiscard]] bool ShouldCollide(const JPH::BodyID& id) const override {
      return id != ignored_;
    }
    [[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override {
      return includeSensors_ || !body.IsSensor();
    }
    JPH::BodyID ignored_;
    bool includeSensors_;
  };

  // Declaration order is intentional: the physics system and all Jolt-owned
  // objects are destroyed before the shared type registry is released.
  JoltRuntimeLease runtime;
  std::array<std::uint32_t, kLayerCount> layerRows;
  BroadPhaseLayers broadPhaseLayers;
  ObjectVsBroadPhase objectVsBroadPhase;
  LayerPairFilter layerPairFilter;
  JPH::TempAllocatorImpl tempAllocator;
  JPH::JobSystemThreadPool jobSystem;
  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeSlots;
  std::vector<JointSlot> jointSlots;
  std::vector<std::uint32_t> freeJointSlots;
  std::unordered_map<std::uint32_t, BodyId> bodyIdMap;
  std::unordered_set<SubContactKey, SubContactHash> subContacts;
  std::unordered_map<PairKey, PairState, PairHash> contactPairs;
  mutable std::mutex eventMutex;
  std::vector<PhysicsEvent> pendingStepEvents;
  std::vector<PhysicsEvent> recordedEvents;
  JPH::PhysicsSystem system;
  std::uint32_t maxBodyCount{};

  Impl(const Settings& settings)
      : layerRows{},
        layerPairFilter(*this),
        tempAllocator(16 * 1024 * 1024),
        jobSystem(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 0) {
    if (!finite(settings.gravity)) {
      throw std::invalid_argument("physics3d: gravity must be finite");
    }
    layerRows.fill(UINT32_MAX);
    const std::uint32_t maxBodies = std::clamp(
        settings.maxBodies, 1u, static_cast<std::uint32_t>(JPH::PhysicsSystem::cMaxBodiesLimit));
    const std::uint32_t maxBodyPairs = std::clamp(
        settings.maxBodyPairs, 1u,
        static_cast<std::uint32_t>(JPH::PhysicsSystem::cMaxBodyPairsLimit));
    const std::uint32_t maxContacts = std::clamp(
        settings.maxContactConstraints, 1u,
        static_cast<std::uint32_t>(JPH::PhysicsSystem::cMaxContactConstraintsLimit));
    maxBodyCount = maxBodies;
    slots.reserve(maxBodies);
    system.Init(maxBodies, 0, maxBodyPairs, maxContacts, broadPhaseLayers,
                objectVsBroadPhase, layerPairFilter);
    system.SetGravity(toJolt(settings.gravity));
    system.SetContactListener(this);
  }

  [[nodiscard]] bool isValid(BodyId id) const {
    return id && id.index < slots.size() && slots[id.index].alive &&
           slots[id.index].generation == id.generation;
  }

  [[nodiscard]] bool isValid(JointId id) const {
    return id && id.index < jointSlots.size() && jointSlots[id.index].alive &&
           jointSlots[id.index].generation == id.generation;
  }

  [[nodiscard]] JPH::BodyID joltId(BodyId id) const {
    return isValid(id) ? slots[id.index].bodyId : JPH::BodyID();
  }

  [[nodiscard]] std::uint32_t allocateJointSlot() {
    if (!freeJointSlots.empty()) {
      const std::uint32_t index = freeJointSlots.back();
      freeJointSlots.pop_back();
      return index;
    }
    if (jointSlots.size() >= std::numeric_limits<std::uint32_t>::max()) {
      return JointId::invalidIndex;
    }
    jointSlots.emplace_back();
    return static_cast<std::uint32_t>(jointSlots.size() - 1);
  }

  void destroyJointAt(std::uint32_t index) {
    JointSlot& slot = jointSlots[index];
    if (!slot.alive) {
      return;
    }
    if (slot.constraint != nullptr) {
      system.RemoveConstraint(slot.constraint.GetPtr());
    }
    slot.constraint = nullptr;
    slot.hinge = nullptr;
    slot.bodyA = {};
    slot.bodyB = {};
    slot.alive = false;
    ++slot.generation;
    if (slot.generation == 0) {
      slot.generation = 1;
    }
    freeJointSlots.push_back(index);
  }

  [[nodiscard]] JointId storeJoint(BodyId bodyA, BodyId bodyB,
                                   JPH::Constraint* constraint,
                                   JPH::HingeConstraint* hinge = nullptr) {
    if (constraint == nullptr) {
      return {};
    }
    const std::uint32_t index = allocateJointSlot();
    if (index == JointId::invalidIndex) {
      return {};
    }
    JointSlot& slot = jointSlots[index];
    slot.constraint = constraint;
    slot.hinge = hinge;
    slot.bodyA = bodyA;
    slot.bodyB = bodyB;
    slot.alive = true;
    system.AddConstraint(constraint);
    return {index, slot.generation};
  }

  [[nodiscard]] BodyId lookup(const JPH::BodyID& id) const {
    const auto found = bodyIdMap.find(id.GetIndexAndSequenceNumber());
    return found == bodyIdMap.end() ? BodyId{} : found->second;
  }

  [[nodiscard]] std::uint32_t allocateSlot() {
    if (!freeSlots.empty()) {
      const std::uint32_t index = freeSlots.back();
      freeSlots.pop_back();
      return index;
    }
    if (slots.size() >= maxBodyCount ||
        slots.size() >= std::numeric_limits<std::uint32_t>::max()) {
      return BodyId::invalidIndex;
    }
    slots.emplace_back();
    return static_cast<std::uint32_t>(slots.size() - 1);
  }

  [[nodiscard]] static PairKey orderedPair(BodyId first, BodyId second) {
    return second < first ? PairKey{second, first} : PairKey{first, second};
  }

  void recordBegin(const PairKey& key, const PairState& state) {
    pendingStepEvents.push_back({state.sensor ? PhysicsEventType::SensorBegin
                                              : PhysicsEventType::ContactBegin,
                                 key.first, key.second, state.position, state.normal});
  }

  void recordEnd(const PairKey& key, const PairState& state) {
    pendingStepEvents.push_back({state.sensor ? PhysicsEventType::SensorEnd
                                              : PhysicsEventType::ContactEnd,
                                 key.first, key.second, state.position, state.normal});
  }

  void clearContactsFor(BodyId body) {
    std::lock_guard lock(eventMutex);
    for (auto it = contactPairs.begin(); it != contactPairs.end();) {
      if (it->first.first == body || it->first.second == body) {
        const PairKey key = it->first;
        const PairState state = it->second;
        if (state.eventActive) {
          recordEnd(key, state);
        }
        for (auto contact = subContacts.begin(); contact != subContacts.end();) {
          if (contact->bodies == key) {
            contact = subContacts.erase(contact);
          } else {
            ++contact;
          }
        }
        it = contactPairs.erase(it);
      } else {
        ++it;
      }
    }
  }

  void flushStepEvents() {
    std::vector<PhysicsEvent> stepEvents;
    {
      std::lock_guard lock(eventMutex);
      stepEvents.swap(pendingStepEvents);
    }
    std::sort(stepEvents.begin(), stepEvents.end(), [](const auto& lhs, const auto& rhs) {
      if (lhs.type != rhs.type) {
        return lhs.type < rhs.type;
      }
      if (lhs.bodyA != rhs.bodyA) {
        return lhs.bodyA < rhs.bodyA;
      }
      if (lhs.bodyB != rhs.bodyB) {
        return lhs.bodyB < rhs.bodyB;
      }
      if (lhs.position.x != rhs.position.x) {
        return lhs.position.x < rhs.position.x;
      }
      if (lhs.position.y != rhs.position.y) {
        return lhs.position.y < rhs.position.y;
      }
      if (lhs.position.z != rhs.position.z) {
        return lhs.position.z < rhs.position.z;
      }
      if (lhs.normal.x != rhs.normal.x) {
        return lhs.normal.x < rhs.normal.x;
      }
      if (lhs.normal.y != rhs.normal.y) {
        return lhs.normal.y < rhs.normal.y;
      }
      return lhs.normal.z < rhs.normal.z;
    });
    recordedEvents.insert(recordedEvents.end(), stepEvents.begin(), stepEvents.end());
  }

  [[nodiscard]] bool pairIsSleeping(const PairKey& pair) const {
    const auto& bodyInterface = system.GetBodyInterface();
    return !bodyInterface.IsActive(slots[pair.first.index].bodyId) &&
           !bodyInterface.IsActive(slots[pair.second.index].bodyId);
  }

  void markSleepingPairsForBody(BodyId body) {
    std::lock_guard lock(eventMutex);
    for (auto& [pair, state] : contactPairs) {
      if ((pair.first == body || pair.second == body) && pairIsSleeping(pair)) {
        state.needsRecheck = true;
      }
    }
  }

  void markAllSensorPairsForRecheck() {
    std::lock_guard lock(eventMutex);
    for (auto& [pair, state] : contactPairs) {
      (void)pair;
      if (state.sensor) {
        state.needsRecheck = true;
      }
    }
  }

  void markSleepingPairsForLayerChange(std::uint8_t first, std::uint8_t second) {
    std::lock_guard lock(eventMutex);
    for (auto& [pair, state] : contactPairs) {
      const std::uint8_t firstLayer = slots[pair.first.index].layer;
      const std::uint8_t secondLayer = slots[pair.second.index].layer;
      if (firstLayer == first || firstLayer == second ||
          secondLayer == first || secondLayer == second) {
        if (pairIsSleeping(pair)) {
          state.needsRecheck = true;
        }
      }
    }
  }

  [[nodiscard]] bool pairOverlaps(const PairKey& pair) const {
    if (!isValid(pair.first) || !isValid(pair.second)) {
      return false;
    }
    const Slot& first = slots[pair.first.index];
    const Slot& second = slots[pair.second.index];
    const Slot* source = &first;
    if (source->type == BodyType::Static && second.type != BodyType::Static) {
      source = &second;
    }
    const Slot* target = source == &first ? &second : &first;

    JPH::RefConst<JPH::Shape> shape;
    JPH::RMat44 centerOfMassTransform;
    {
      const JPH::BodyLockRead lock(system.GetBodyLockInterface(), source->bodyId);
      if (!lock.Succeeded()) {
        return false;
      }
      const JPH::Body& body = lock.GetBody();
      shape = body.GetShape();
      centerOfMassTransform = body.GetCenterOfMassTransform();
    }
    if (shape == nullptr) {
      return false;
    }

    const JPH::RVec3 baseOffset = centerOfMassTransform.GetTranslation();
    JPH::CollideShapeSettings settings;
    JPH::ClosestHitCollisionCollector<JPH::CollideShapeCollector> collector;
    QueryBroadPhaseFilter broadPhaseFilter;
    PairLayerFilter layerFilter(*this, source->layer);
    SpecificBodyFilter bodyFilter(target->bodyId);
    system.GetNarrowPhaseQuery().CollideShape(
        shape.GetPtr(), JPH::Vec3::sOne(), centerOfMassTransform, settings,
        baseOffset, collector, broadPhaseFilter, layerFilter, bodyFilter);
    return collector.HadHit();
  }

  void reconcileContactEnds() {
    std::vector<PairKey> candidates;
    {
      std::lock_guard lock(eventMutex);
      for (const auto& [pair, state] : contactPairs) {
        if (state.eventActive && state.contacts == 0) {
          candidates.push_back(pair);
        }
      }
    }

    const auto& bodyInterface = system.GetBodyInterface();
    for (const PairKey& pair : candidates) {
      bool needsRecheck = false;
      {
        std::lock_guard lock(eventMutex);
        const auto found = contactPairs.find(pair);
        if (found == contactPairs.end() || found->second.contacts != 0 ||
            !found->second.eventActive) {
          continue;
        }
        needsRecheck = found->second.needsRecheck;
      }

      if (!needsRecheck &&
          !bodyInterface.IsActive(slots[pair.first.index].bodyId) &&
          !bodyInterface.IsActive(slots[pair.second.index].bodyId)) {
        continue;
      }

      const bool overlapping = pairOverlaps(pair);
      std::lock_guard lock(eventMutex);
      const auto found = contactPairs.find(pair);
      if (found == contactPairs.end()) {
        continue;
      }
      PairState& state = found->second;
      state.needsRecheck = false;
      if (overlapping) {
        continue;
      }
      if (state.eventActive) {
        recordEnd(pair, state);
      }
      contactPairs.erase(found);
    }
  }

  JPH::ValidateResult OnContactValidate(const JPH::Body&, const JPH::Body&,
                                        JPH::RVec3Arg,
                                        const JPH::CollideShapeResult&) override {
    return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
  }

  void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2,
                      const JPH::ContactManifold& manifold,
                      JPH::ContactSettings&) override {
    const BodyId id1 = decodeBodyId(body1.GetUserData());
    const BodyId id2 = decodeBodyId(body2.GetUserData());
    if (!isValid(id1) || !isValid(id2)) {
      return;
    }

    const bool reversed = id2 < id1;
    const PairKey pair = orderedPair(id1, id2);
    const SubContactKey subContact{
        pair,
        reversed ? manifold.mSubShapeID2.GetValue() : manifold.mSubShapeID1.GetValue(),
        reversed ? manifold.mSubShapeID1.GetValue() : manifold.mSubShapeID2.GetValue()};

    std::lock_guard lock(eventMutex);
    if (!subContacts.insert(subContact).second) {
      return;
    }
    auto& state = contactPairs[pair];
    const bool begin = !state.eventActive;
    ++state.contacts;
    state.sensor = body1.IsSensor() || body2.IsSensor();
    state.eventActive = true;
    state.needsRecheck = false;
    state.normal = toGlm(manifold.mWorldSpaceNormal);
    if (reversed) {
      state.normal = -state.normal;
    }
    if (manifold.mRelativeContactPointsOn1.size() > 0) {
      state.position = toGlm(manifold.GetWorldSpaceContactPointOn1(0));
    }
    if (begin) {
      recordBegin(pair, state);
    }
  }

  void OnContactRemoved(const JPH::SubShapeIDPair& subShapePair) override {
    const BodyId id1 = lookup(subShapePair.GetBody1ID());
    const BodyId id2 = lookup(subShapePair.GetBody2ID());
    if (!id1 || !id2) {
      return;
    }
    const bool reversed = id2 < id1;
    const PairKey pair = orderedPair(id1, id2);
    const SubContactKey subContact{
        pair,
        reversed ? subShapePair.GetSubShapeID2().GetValue()
                 : subShapePair.GetSubShapeID1().GetValue(),
        reversed ? subShapePair.GetSubShapeID1().GetValue()
                 : subShapePair.GetSubShapeID2().GetValue()};

    std::lock_guard lock(eventMutex);
    if (subContacts.erase(subContact) == 0) {
      return;
    }
    const auto found = contactPairs.find(pair);
    if (found == contactPairs.end()) {
      return;
    }
    if (found->second.contacts > 0) {
      --found->second.contacts;
    }
    if (found->second.contacts == 0) {
      if (!found->second.eventActive) {
        contactPairs.erase(found);
      } else {
        found->second.needsRecheck = true;
      }
    }
  }
};

PhysicsWorld3D::PhysicsWorld3D() : PhysicsWorld3D(Settings{}) {}

PhysicsWorld3D::PhysicsWorld3D(const Settings& settings)
    : impl_(std::make_unique<Impl>(settings)) {}

PhysicsWorld3D::~PhysicsWorld3D() = default;

BodyId PhysicsWorld3D::createBody(const BodyDef& definition) {
  if (!validLayer(definition.layer) || !validTransform(definition.transform) ||
      !finite(definition.velocity.linear) || !finite(definition.velocity.angular) ||
      !std::isfinite(definition.density) || definition.density <= 0.0f ||
      !std::isfinite(definition.gravityFactor) ||
      !std::isfinite(definition.friction) ||
      !std::isfinite(definition.restitution) ||
      !std::isfinite(definition.linearDamping) ||
      !std::isfinite(definition.angularDamping)) {
    return {};
  }
  if (isConcave(definition.shape) && definition.type != BodyType::Static) {
    return {};
  }
  auto shape = makeShape(definition.shape, definition.transform.scale, definition.density);
  if (shape == nullptr) {
    return {};
  }

  const std::uint32_t index = impl_->allocateSlot();
  if (index == BodyId::invalidIndex) {
    return {};
  }
  auto& slot = impl_->slots[index];
  BodyId id{index, slot.generation};

  JPH::BodyCreationSettings bodySettings(
      shape.GetPtr(), toJoltPosition(definition.transform.position),
      toJolt(definition.transform.rotation),
      definition.type == BodyType::Static
          ? JPH::EMotionType::Static
          : (definition.type == BodyType::Kinematic ? JPH::EMotionType::Kinematic
                                                     : JPH::EMotionType::Dynamic),
      objectLayer(definition.layer, definition.type));
  bodySettings.mUserData = encodeBodyId(id);
  bodySettings.mLinearVelocity = toJolt(definition.velocity.linear);
  bodySettings.mAngularVelocity = toJolt(definition.velocity.angular);
  bodySettings.mFriction = std::max(0.0f, definition.friction);
  bodySettings.mRestitution = std::clamp(definition.restitution, 0.0f, 1.0f);
  bodySettings.mGravityFactor = definition.gravityFactor;
  bodySettings.mLinearDamping = std::max(0.0f, definition.linearDamping);
  bodySettings.mAngularDamping = std::max(0.0f, definition.angularDamping);
  bodySettings.mIsSensor = definition.isSensor;
  bodySettings.mCollideKinematicVsNonDynamic =
      definition.type == BodyType::Kinematic;
  bodySettings.mAllowSleeping = definition.allowSleep;
  if (definition.type == BodyType::Dynamic && definition.linearCast) {
    bodySettings.mMotionQuality = JPH::EMotionQuality::LinearCast;
  }
  if (definition.fixedRotation) {
    bodySettings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX |
                                JPH::EAllowedDOFs::TranslationY |
                                JPH::EAllowedDOFs::TranslationZ;
  }

  JPH::BodyInterface& bodyInterface = impl_->system.GetBodyInterface();
  JPH::Body* body = bodyInterface.CreateBody(bodySettings);
  if (body == nullptr) {
    ++slot.generation;
    if (slot.generation == 0) {
      slot.generation = 1;
    }
    impl_->freeSlots.push_back(index);
    return {};
  }

  slot.bodyId = body->GetID();
  slot.alive = true;
  slot.type = definition.type;
  slot.layer = definition.layer;
  slot.scale = definition.transform.scale;
  slot.isSensor = definition.isSensor;
  impl_->bodyIdMap.emplace(slot.bodyId.GetIndexAndSequenceNumber(), id);
  bodyInterface.AddBody(slot.bodyId,
                        definition.type == BodyType::Static ? JPH::EActivation::DontActivate
                                                            : JPH::EActivation::Activate);
  return id;
}

bool PhysicsWorld3D::destroyBody(BodyId body) {
  if (!impl_->isValid(body)) {
    return false;
  }
  for (std::uint32_t index = 0; index < impl_->jointSlots.size(); ++index) {
    const auto& joint = impl_->jointSlots[index];
    if (joint.alive && (joint.bodyA == body || joint.bodyB == body)) {
      impl_->destroyJointAt(index);
    }
  }
  auto& slot = impl_->slots[body.index];
  impl_->clearContactsFor(body);
  auto& bodyInterface = impl_->system.GetBodyInterface();
  bodyInterface.RemoveBody(slot.bodyId);
  impl_->bodyIdMap.erase(slot.bodyId.GetIndexAndSequenceNumber());
  bodyInterface.DestroyBody(slot.bodyId);
  slot.alive = false;
  ++slot.generation;
  if (slot.generation == 0) {
    slot.generation = 1;
  }
  impl_->freeSlots.push_back(body.index);
  return true;
}

bool PhysicsWorld3D::isValid(BodyId body) const { return impl_->isValid(body); }

JointId PhysicsWorld3D::createPointJoint(const PointJointDef& definition) {
  if (!impl_->isValid(definition.bodyA) || !impl_->isValid(definition.bodyB) ||
      definition.bodyA == definition.bodyB || !finite(definition.worldAnchor)) {
    return {};
  }
  const std::array<JPH::BodyID, 2> bodyIds{
      impl_->joltId(definition.bodyA), impl_->joltId(definition.bodyB)};
  JPH::BodyLockMultiWrite lock(impl_->system.GetBodyLockInterface(), bodyIds.data(),
                               static_cast<int>(bodyIds.size()));
  JPH::Body* bodyA = lock.GetBody(0);
  JPH::Body* bodyB = lock.GetBody(1);
  if (bodyA == nullptr || bodyB == nullptr) {
    return {};
  }

  JPH::PointConstraintSettings settings;
  settings.mSpace = JPH::EConstraintSpace::WorldSpace;
  settings.mPoint1 = toJoltPosition(definition.worldAnchor);
  settings.mPoint2 = toJoltPosition(definition.worldAnchor);
  JPH::Ref<JPH::Constraint> constraint(settings.Create(*bodyA, *bodyB));
  return impl_->storeJoint(definition.bodyA, definition.bodyB, constraint.GetPtr());
}

JointId PhysicsWorld3D::createFixedJoint(const FixedJointDef& definition) {
  if (!impl_->isValid(definition.bodyA) || !impl_->isValid(definition.bodyB) ||
      definition.bodyA == definition.bodyB) {
    return {};
  }
  const std::array<JPH::BodyID, 2> bodyIds{
      impl_->joltId(definition.bodyA), impl_->joltId(definition.bodyB)};
  JPH::BodyLockMultiWrite lock(impl_->system.GetBodyLockInterface(), bodyIds.data(),
                               static_cast<int>(bodyIds.size()));
  JPH::Body* bodyA = lock.GetBody(0);
  JPH::Body* bodyB = lock.GetBody(1);
  if (bodyA == nullptr || bodyB == nullptr) {
    return {};
  }

  JPH::FixedConstraintSettings settings;
  settings.mSpace = JPH::EConstraintSpace::WorldSpace;
  settings.mAutoDetectPoint = true;
  JPH::Ref<JPH::Constraint> constraint(settings.Create(*bodyA, *bodyB));
  return impl_->storeJoint(definition.bodyA, definition.bodyB, constraint.GetPtr());
}

JointId PhysicsWorld3D::createHingeJoint(const HingeJointDef& definition) {
  const float axisLengthSquared = glm::dot(definition.worldAxis, definition.worldAxis);
  const float normalLengthSquared =
      glm::dot(definition.worldNormal, definition.worldNormal);
  if (!impl_->isValid(definition.bodyA) || !impl_->isValid(definition.bodyB) ||
      definition.bodyA == definition.bodyB || !finite(definition.worldAnchor) ||
      !finite(definition.worldAxis) || !std::isfinite(axisLengthSquared) ||
      axisLengthSquared <= 1.0e-12f || !finite(definition.worldNormal) ||
      !std::isfinite(normalLengthSquared) || normalLengthSquared <= 1.0e-12f ||
      !std::isfinite(definition.minAngle) ||
      !std::isfinite(definition.maxAngle) || definition.minAngle < -3.14159265f ||
      definition.minAngle > 0.0f || definition.maxAngle < 0.0f ||
      definition.maxAngle > 3.14159265f ||
      !std::isfinite(definition.maxFrictionTorque) ||
      definition.maxFrictionTorque < 0.0f ||
      !std::isfinite(definition.motorTargetAngle) ||
      !std::isfinite(definition.maxMotorTorque) ||
      definition.maxMotorTorque < 0.0f ||
      !std::isfinite(definition.motorFrequency) || definition.motorFrequency < 0.0f ||
      !std::isfinite(definition.motorDamping) || definition.motorDamping < 0.0f) {
    return {};
  }

  const glm::vec3 axis = definition.worldAxis / std::sqrt(axisLengthSquared);
  const glm::vec3 normal =
      definition.worldNormal / std::sqrt(normalLengthSquared);
  if (std::abs(glm::dot(axis, normal)) > 1.0e-3f) {
    return {};
  }
  const std::array<JPH::BodyID, 2> bodyIds{
      impl_->joltId(definition.bodyA), impl_->joltId(definition.bodyB)};
  JPH::BodyLockMultiWrite lock(impl_->system.GetBodyLockInterface(), bodyIds.data(),
                               static_cast<int>(bodyIds.size()));
  JPH::Body* bodyA = lock.GetBody(0);
  JPH::Body* bodyB = lock.GetBody(1);
  if (bodyA == nullptr || bodyB == nullptr) {
    return {};
  }

  JPH::HingeConstraintSettings settings;
  settings.mSpace = JPH::EConstraintSpace::WorldSpace;
  settings.mPoint1 = toJoltPosition(definition.worldAnchor);
  settings.mPoint2 = toJoltPosition(definition.worldAnchor);
  settings.mHingeAxis1 = toJolt(axis);
  settings.mHingeAxis2 = toJolt(axis);
  settings.mNormalAxis1 = toJolt(normal);
  settings.mNormalAxis2 = toJolt(normal);
  settings.mLimitsMin = definition.minAngle;
  settings.mLimitsMax = definition.maxAngle;
  settings.mMaxFrictionTorque = definition.maxFrictionTorque;
  settings.mMotorSettings = JPH::MotorSettings{definition.motorFrequency,
                                               definition.motorDamping};
  settings.mMotorSettings.SetTorqueLimit(definition.maxMotorTorque);

  JPH::Ref<JPH::Constraint> constraint(settings.Create(*bodyA, *bodyB));
  if (constraint == nullptr) {
    return {};
  }
  auto* hinge = static_cast<JPH::HingeConstraint*>(constraint.GetPtr());
  if (definition.motorEnabled) {
    hinge->SetTargetAngle(definition.motorTargetAngle);
    hinge->SetMotorState(JPH::EMotorState::Position);
  }
  return impl_->storeJoint(definition.bodyA, definition.bodyB, constraint.GetPtr(), hinge);
}

bool PhysicsWorld3D::destroyJoint(JointId joint) {
  if (!impl_->isValid(joint)) {
    return false;
  }
  impl_->destroyJointAt(joint.index);
  return true;
}

bool PhysicsWorld3D::isValid(JointId joint) const { return impl_->isValid(joint); }

bool PhysicsWorld3D::setHingeMotor(JointId joint, bool enabled, float targetAngle,
                                   float maxTorque) {
  if (!impl_->isValid(joint) || impl_->jointSlots[joint.index].hinge == nullptr ||
      !std::isfinite(targetAngle) || !std::isfinite(maxTorque) || maxTorque < 0.0f) {
    return false;
  }
  JPH::HingeConstraint* hinge = impl_->jointSlots[joint.index].hinge;
  hinge->GetMotorSettings().SetTorqueLimit(maxTorque);
  hinge->SetTargetAngle(targetAngle);
  hinge->SetMotorState(enabled ? JPH::EMotorState::Position : JPH::EMotorState::Off);
  return true;
}

std::optional<float> PhysicsWorld3D::hingeAngle(JointId joint) const {
  if (!impl_->isValid(joint) || impl_->jointSlots[joint.index].hinge == nullptr) {
    return std::nullopt;
  }
  return impl_->jointSlots[joint.index].hinge->GetCurrentAngle();
}

void PhysicsWorld3D::step(float elapsedSeconds) {
  impl_->recordedEvents.clear();
  if (!std::isfinite(elapsedSeconds) || elapsedSeconds <= 0.0f) {
    throw std::invalid_argument("physics3d: step requires finite positive dt");
  }
  const JPH::EPhysicsUpdateError errors =
      impl_->system.Update(elapsedSeconds, 1, &impl_->tempAllocator, &impl_->jobSystem);
  if (errors != JPH::EPhysicsUpdateError::None) {
    throw std::runtime_error(
        "Jolt PhysicsSystem::Update exhausted body-pair/contact capacity; increase "
        "PhysicsWorld3D::Settings capacities");
  }
  impl_->reconcileContactEnds();
  impl_->flushStepEvents();
}

void PhysicsWorld3D::setGravity(glm::vec3 value) {
  if (!finite(value)) {
    throw std::invalid_argument("physics3d: gravity must be finite");
  }
  impl_->system.SetGravity(toJolt(value));
  impl_->markAllSensorPairsForRecheck();
}

glm::vec3 PhysicsWorld3D::gravity() const {
  return toGlm(impl_->system.GetGravity());
}

std::optional<BodyPose> PhysicsWorld3D::transform(BodyId body) const {
  if (!impl_->isValid(body)) {
    return std::nullopt;
  }
  const auto& slot = impl_->slots[body.index];
  JPH::RVec3 position;
  JPH::Quat rotation;
  impl_->system.GetBodyInterface().GetPositionAndRotation(slot.bodyId, position, rotation);
  BodyPose result;
  result.position = toGlm(position);
  result.rotation = toGlm(rotation);
  result.scale = slot.scale;
  return result;
}

bool PhysicsWorld3D::setTransform(BodyId body, const BodyPose& transform,
                                  bool activate) {
  if (!impl_->isValid(body) || !validTransform(transform)) {
    return false;
  }
  auto& slot = impl_->slots[body.index];
  impl_->markSleepingPairsForBody(body);
  impl_->system.GetBodyInterface().SetPositionAndRotation(
      slot.bodyId, toJoltPosition(transform.position), toJolt(transform.rotation),
      activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
  return true;
}

BodyVelocity PhysicsWorld3D::velocity(BodyId body) const {
  if (!impl_->isValid(body)) {
    return {};
  }
  const auto& bodyInterface = impl_->system.GetBodyInterface();
  const auto id = impl_->slots[body.index].bodyId;
  return {toGlm(bodyInterface.GetLinearVelocity(id)),
          toGlm(bodyInterface.GetAngularVelocity(id))};
}

bool PhysicsWorld3D::setVelocity(BodyId body, BodyVelocity value) {
  if (!impl_->isValid(body) || !finite(value.linear) || !finite(value.angular) ||
      impl_->slots[body.index].type == BodyType::Static) {
    return false;
  }
  auto& bodyInterface = impl_->system.GetBodyInterface();
  const auto id = impl_->slots[body.index].bodyId;
  bodyInterface.SetLinearVelocity(id, toJolt(value.linear));
  bodyInterface.SetAngularVelocity(id, toJolt(value.angular));
  return true;
}

glm::vec3 PhysicsWorld3D::linearVelocity(BodyId body) const {
  if (!impl_->isValid(body)) {
    return glm::vec3(0.0f);
  }
  return toGlm(impl_->system.GetBodyInterface().GetLinearVelocity(
      impl_->slots[body.index].bodyId));
}

glm::vec3 PhysicsWorld3D::angularVelocity(BodyId body) const {
  if (!impl_->isValid(body)) {
    return glm::vec3(0.0f);
  }
  return toGlm(impl_->system.GetBodyInterface().GetAngularVelocity(
      impl_->slots[body.index].bodyId));
}

bool PhysicsWorld3D::setLinearVelocity(BodyId body, glm::vec3 velocity) {
  if (!impl_->isValid(body) || !finite(velocity) ||
      impl_->slots[body.index].type == BodyType::Static) {
    return false;
  }
  impl_->system.GetBodyInterface().SetLinearVelocity(
      impl_->slots[body.index].bodyId, toJolt(velocity));
  return true;
}

bool PhysicsWorld3D::setAngularVelocity(BodyId body, glm::vec3 velocity) {
  if (!impl_->isValid(body) || !finite(velocity) ||
      impl_->slots[body.index].type == BodyType::Static) {
    return false;
  }
  impl_->system.GetBodyInterface().SetAngularVelocity(
      impl_->slots[body.index].bodyId, toJolt(velocity));
  return true;
}

bool PhysicsWorld3D::applyImpulse(BodyId body, glm::vec3 impulse) {
  if (!impl_->isValid(body) || !finite(impulse) ||
      impl_->slots[body.index].type != BodyType::Dynamic) {
    return false;
  }
  impl_->system.GetBodyInterface().AddImpulse(impl_->slots[body.index].bodyId,
                                               toJolt(impulse));
  return true;
}

bool PhysicsWorld3D::applyImpulse(BodyId body, glm::vec3 impulse,
                                  glm::vec3 worldPoint) {
  if (!impl_->isValid(body) || !finite(impulse) || !finite(worldPoint) ||
      impl_->slots[body.index].type != BodyType::Dynamic) {
    return false;
  }
  impl_->system.GetBodyInterface().AddImpulse(
      impl_->slots[body.index].bodyId, toJolt(impulse), toJoltPosition(worldPoint));
  return true;
}

bool PhysicsWorld3D::moveKinematic(BodyId body, const BodyPose& target,
                                   float elapsedSeconds) {
  if (!impl_->isValid(body) || impl_->slots[body.index].type != BodyType::Kinematic ||
      !validTransform(target) || !std::isfinite(elapsedSeconds) || elapsedSeconds <= 0.0f) {
    return false;
  }
  auto& slot = impl_->slots[body.index];
  impl_->markSleepingPairsForBody(body);
  impl_->system.GetBodyInterface().MoveKinematic(
      slot.bodyId, toJoltPosition(target.position), toJolt(target.rotation), elapsedSeconds);
  return true;
}

bool PhysicsWorld3D::setLayerCollision(std::uint8_t first, std::uint8_t second,
                                       bool enabled) {
  if (!validLayer(first) || !validLayer(second)) {
    return false;
  }
  const std::uint32_t firstBit = 1u << second;
  const std::uint32_t secondBit = 1u << first;
  if (enabled) {
    if ((impl_->layerRows[first] & firstBit) != 0) {
      return true;
    }
    impl_->layerRows[first] |= firstBit;
    impl_->layerRows[second] |= secondBit;
  } else {
    if ((impl_->layerRows[first] & firstBit) == 0) {
      return true;
    }
    impl_->layerRows[first] &= ~firstBit;
    impl_->layerRows[second] &= ~secondBit;
  }
  impl_->markSleepingPairsForLayerChange(first, second);
  // LayerPairFilter is consulted during collision detection, but changing its
  // table does not update Jolt's cached contacts or wake sleeping broad-phase
  // pairs. Invalidate affected bodies' contact caches and activate movable
  // bodies on either layer so changed overlaps are reconsidered.
  auto& bodyInterface = impl_->system.GetBodyInterface();
  for (const auto& slot : impl_->slots) {
    if (!slot.alive || (slot.layer != first && slot.layer != second)) {
      continue;
    }
    bodyInterface.InvalidateContactCache(slot.bodyId);
    if (slot.type != BodyType::Static) {
      bodyInterface.ActivateBody(slot.bodyId);
    }
  }
  return true;
}

bool PhysicsWorld3D::layerCollision(std::uint8_t first,
                                    std::uint8_t second) const {
  return validLayer(first) && validLayer(second) &&
         (impl_->layerRows[first] & (1u << second)) != 0;
}

std::optional<RayHit> PhysicsWorld3D::raycast(glm::vec3 origin,
                                              glm::vec3 direction,
                                              float maxDistance,
                                              const QueryFilter& filter) const {
  const auto unitDirection = normalizedDirection(direction, maxDistance);
  if (!unitDirection || !finite(origin)) {
    return std::nullopt;
  }
  JPH::RayCastResult result;
  const JPH::RRayCast ray(toJoltPosition(origin), toJolt(*unitDirection * maxDistance));
  const JPH::BodyID ignored = impl_->joltId(filter.ignoredBody);
  Impl::QueryBroadPhaseFilter broadPhaseFilter;
  Impl::QueryLayerFilter layerFilter(filter.layerMask);
  Impl::QueryBodyFilter bodyFilter(ignored, filter.includeSensors);
  if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, result, broadPhaseFilter, layerFilter,
                                                    bodyFilter)) {
    return std::nullopt;
  }

  const float distance = result.mFraction * maxDistance;
  const glm::vec3 position = origin + *unitDirection * distance;
  glm::vec3 normal(0.0f);
  const JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), result.mBodyID);
  if (lock.Succeeded()) {
    normal = toGlm(lock.GetBody().GetWorldSpaceSurfaceNormal(
        result.mSubShapeID2, toJoltPosition(position)));
  }
  const BodyId body = impl_->lookup(result.mBodyID);
  if (!body) {
    return std::nullopt;
  }
  return RayHit{body, position, normal, distance};
}

std::optional<RayHit> PhysicsWorld3D::sweep(const Shape& shape,
                                            const BodyPose& start,
                                            glm::vec3 direction,
                                            float maxDistance,
                                            const QueryFilter& filter) const {
  const auto unitDirection = normalizedDirection(direction, maxDistance);
  if (!unitDirection || !validTransform(start) || isConcave(shape)) {
    return std::nullopt;
  }
  auto castShape = makeShape(shape, start.scale, 1000.0f);
  if (castShape == nullptr) {
    return std::nullopt;
  }
  const JPH::RVec3 position = toJoltPosition(start.position);
  const JPH::Quat rotation = toJolt(start.rotation);
  const JPH::RMat44 worldTransform =
      JPH::RMat44::sRotationTranslation(rotation, position);
  const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
      castShape.GetPtr(), JPH::Vec3::sOne(), worldTransform,
      toJolt(*unitDirection * maxDistance));
  JPH::ShapeCastSettings settings;
  JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
  const JPH::BodyID ignored = impl_->joltId(filter.ignoredBody);
  Impl::QueryBroadPhaseFilter broadPhaseFilter;
  Impl::QueryLayerFilter layerFilter(filter.layerMask);
  Impl::QueryBodyFilter bodyFilter(ignored, filter.includeSensors);
  impl_->system.GetNarrowPhaseQuery().CastShape(
      shapeCast, settings, position, collector, broadPhaseFilter, layerFilter, bodyFilter);
  if (!collector.HadHit()) {
    return std::nullopt;
  }
  const auto& hit = collector.mHit;
  const BodyId body = impl_->lookup(hit.mBodyID2);
  if (!body) {
    return std::nullopt;
  }
  const float distance = hit.mFraction * maxDistance;
  const glm::vec3 hitPosition = toGlm(JPH::RVec3(position + hit.mContactPointOn2));
  glm::vec3 normal = -toGlm(hit.mPenetrationAxis);
  if (glm::dot(normal, normal) > 1.0e-12f) {
    normal = glm::normalize(normal);
  }
  return RayHit{body, hitPosition, normal, distance};
}

std::vector<BodyId> PhysicsWorld3D::overlapSphere(glm::vec3 center, float radius,
                                                 const QueryFilter& filter) const {
  std::vector<BodyId> result;
  if (!finite(center) || !std::isfinite(radius) || radius <= 0.0f) {
    return result;
  }
  JPH::SphereShapeSettings shapeSettings(radius);
  auto queryShape = createFromSettings(shapeSettings);
  if (queryShape == nullptr) {
    return result;
  }
  const JPH::RVec3 position = toJoltPosition(center);
  const JPH::RMat44 transform =
      JPH::RMat44::sRotationTranslation(JPH::Quat::sIdentity(), position);
  JPH::CollideShapeSettings settings;
  JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
  const JPH::BodyID ignored = impl_->joltId(filter.ignoredBody);
  Impl::QueryBroadPhaseFilter broadPhaseFilter;
  Impl::QueryLayerFilter layerFilter(filter.layerMask);
  Impl::QueryBodyFilter bodyFilter(ignored, filter.includeSensors);
  impl_->system.GetNarrowPhaseQuery().CollideShape(
      queryShape.GetPtr(), JPH::Vec3::sOne(), transform, settings, position,
      collector, broadPhaseFilter, layerFilter, bodyFilter);

  result.reserve(collector.mHits.size());
  for (const auto& hit : collector.mHits) {
    const BodyId body = impl_->lookup(hit.mBodyID2);
    if (body) {
      result.push_back(body);
    }
  }
  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

std::span<const PhysicsEvent> PhysicsWorld3D::events() const noexcept {
  return impl_->recordedEvents;
}

}  // namespace wyrm::physics3d
