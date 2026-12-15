#include <wyrm/physics2d.hpp>

#include <box2d/box2d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wyrm::physics2d {
namespace {

b2Vec2 toB2(glm::vec2 value) {
  return {value.x, value.y};
}

b2Pos toB2Pos(glm::vec2 value) {
  return {value.x, value.y};
}

glm::vec2 fromB2(b2Vec2 value) {
  return {value.x, value.y};
}

glm::vec2 fromB2Pos(b2Pos value) {
  return {static_cast<float>(value.x), static_cast<float>(value.y)};
}

bool finite(glm::vec2 value) {
  return std::isfinite(value.x) && std::isfinite(value.y);
}

void requireFinite(glm::vec2 value, const char* parameter) {
  if (!finite(value)) {
    throw std::invalid_argument(std::string("physics2d: ") + parameter + " must be finite");
  }
}

void requireFinite(float value, const char* parameter) {
  if (!std::isfinite(value)) {
    throw std::invalid_argument(std::string("physics2d: ") + parameter + " must be finite");
  }
}

struct PreparedShape {
  b2Polygon polygon{};
};

PreparedShape validateShape(const ShapeDef& shape) {
  if (!std::isfinite(shape.density) || shape.density < 0.0f ||
      !std::isfinite(shape.friction) || shape.friction < 0.0f ||
      !std::isfinite(shape.restitution) || shape.restitution < 0.0f ||
      shape.restitution > 1.0f) {
    throw std::invalid_argument(
        "physics2d: shape density/friction must be non-negative and restitution in [0, 1]");
  }

  return std::visit(
      [](const auto& geometry) -> PreparedShape {
        using T = std::decay_t<decltype(geometry)>;
        if constexpr (std::is_same_v<T, BoxShape>) {
          requireFinite(geometry.halfExtents, "box halfExtents");
          requireFinite(geometry.center, "box center");
          requireFinite(geometry.rotationRadians, "box rotation");
          if (geometry.halfExtents.x <= 0.0f || geometry.halfExtents.y <= 0.0f) {
            throw std::invalid_argument("physics2d: box halfExtents must be positive");
          }
          return {b2MakeOffsetBox(geometry.halfExtents.x, geometry.halfExtents.y,
                                  toB2(geometry.center), b2MakeRot(geometry.rotationRadians))};
        } else if constexpr (std::is_same_v<T, CircleShape>) {
          requireFinite(geometry.radius, "circle radius");
          requireFinite(geometry.center, "circle center");
          if (geometry.radius <= 0.0f) {
            throw std::invalid_argument("physics2d: circle radius must be positive");
          }
          return {};
        } else if constexpr (std::is_same_v<T, CapsuleShape>) {
          requireFinite(geometry.pointA, "capsule pointA");
          requireFinite(geometry.pointB, "capsule pointB");
          requireFinite(geometry.radius, "capsule radius");
          if (geometry.radius <= 0.0f) {
            throw std::invalid_argument("physics2d: capsule radius must be positive");
          }
          return {};
        } else {
          requireFinite(geometry.radius, "polygon radius");
          if (geometry.radius < 0.0f || geometry.vertices.size() < 3 ||
              geometry.vertices.size() > B2_MAX_POLYGON_VERTICES) {
            throw std::invalid_argument(
                "physics2d: polygon needs 3 to Box2D's maximum number of vertices");
          }
          std::array<b2Vec2, B2_MAX_POLYGON_VERTICES> points{};
          for (std::size_t i = 0; i < geometry.vertices.size(); ++i) {
            requireFinite(geometry.vertices[i], "polygon vertex");
            points[i] = toB2(geometry.vertices[i]);
          }
          const auto hull =
              b2ComputeHull(points.data(), static_cast<int>(geometry.vertices.size()));
          if (hull.count < 3) {
            throw std::invalid_argument(
                "physics2d: polygon vertices must form a non-degenerate convex hull");
          }
          return {b2MakePolygon(&hull, geometry.radius)};
        }
      },
      shape.geometry);
}

std::uint64_t bodyIdKey(BodyId id) {
  return (static_cast<std::uint64_t>(id.index) << 32) | id.generation;
}

}  // namespace

struct PhysicsWorld2D::Impl {
  struct Slot {
    b2BodyId native = b2_nullBodyId;
    std::uint32_t generation = 1;
    bool live = false;
  };

  struct QueryContext {
    const Impl* impl = nullptr;
    QueryFilter filter{};
    std::vector<RayHit> hits;
    float maxDistance = 0.0f;
  };

  struct OverlapContext {
    const Impl* impl = nullptr;
    QueryFilter filter{};
    std::vector<BodyId> bodies;
    std::unordered_set<std::uint64_t> seen;
  };

  explicit Impl(glm::vec2 gravityValue) : gravityValue(gravityValue) {
    auto definition = b2DefaultWorldDef();
    definition.gravity = toB2(gravityValue);
    world = b2CreateWorld(&definition);
    if (B2_IS_NULL(world)) {
      throw std::runtime_error("physics2d: Box2D failed to create a world");
    }
  }

  ~Impl() {
    if (B2_IS_NON_NULL(world) && b2World_IsValid(world)) {
      b2DestroyWorld(world);
    }
  }

  [[nodiscard]] bool isValid(BodyId id) const noexcept {
    return static_cast<std::size_t>(id.index) < slots.size() && slots[id.index].live &&
           slots[id.index].generation == id.generation &&
           b2Body_IsValid(slots[id.index].native);
  }

  Slot& requireBody(BodyId id) {
    if (!isValid(id)) {
      throw std::invalid_argument("physics2d: invalid or stale BodyId");
    }
    return slots[id.index];
  }

  const Slot& requireBody(BodyId id) const {
    if (!isValid(id)) {
      throw std::invalid_argument("physics2d: invalid or stale BodyId");
    }
    return slots[id.index];
  }

  BodyId acquireSlot(b2BodyId native) {
    std::uint32_t index = 0;
    if (freeSlots.empty()) {
      index = static_cast<std::uint32_t>(slots.size());
      slots.emplace_back();
    } else {
      index = freeSlots.back();
      freeSlots.pop_back();
    }
    auto& slot = slots[index];
    slot.native = native;
    slot.live = true;
    return {index, slot.generation};
  }

  void releaseSlot(std::uint32_t index) noexcept {
    auto& slot = slots[index];
    slot.live = false;
    slot.native = b2_nullBodyId;
    ++slot.generation;
    if (slot.generation == 0) {
      ++slot.generation;
    }
    freeSlots.push_back(index);
  }

  void createShape(BodyId owner, b2BodyId nativeBody, const ShapeDef& definition,
                   const PreparedShape& prepared) {
    auto shapeDefinition = b2DefaultShapeDef();
    shapeDefinition.density = definition.density;
    shapeDefinition.material.friction = definition.friction;
    shapeDefinition.material.restitution = definition.restitution;
    shapeDefinition.isSensor = definition.isSensor;
    shapeDefinition.enableContactEvents = true;
    shapeDefinition.enableSensorEvents = true;
    shapeDefinition.filter = b2DefaultFilter();
    shapeDefinition.filter.categoryBits = definition.categoryBits;
    shapeDefinition.filter.maskBits = definition.maskBits;

    const auto shapeId = std::visit(
        [&](const auto& geometry) -> b2ShapeId {
          using T = std::decay_t<decltype(geometry)>;
          if constexpr (std::is_same_v<T, BoxShape>) {
            return b2CreatePolygonShape(nativeBody, &shapeDefinition, &prepared.polygon);
          } else if constexpr (std::is_same_v<T, CircleShape>) {
            const b2Circle circle{toB2(geometry.center), geometry.radius};
            return b2CreateCircleShape(nativeBody, &shapeDefinition, &circle);
          } else if constexpr (std::is_same_v<T, CapsuleShape>) {
            const float dx = geometry.pointB.x - geometry.pointA.x;
            const float dy = geometry.pointB.y - geometry.pointA.y;
            if (dx * dx + dy * dy <= 1.0e-12f) {
              const b2Circle circle{toB2(geometry.pointA), geometry.radius};
              return b2CreateCircleShape(nativeBody, &shapeDefinition, &circle);
            }
            const b2Capsule capsule{toB2(geometry.pointA), toB2(geometry.pointB),
                                    geometry.radius};
            return b2CreateCapsuleShape(nativeBody, &shapeDefinition, &capsule);
          } else {
            return b2CreatePolygonShape(nativeBody, &shapeDefinition, &prepared.polygon);
          }
        },
        definition.geometry);
    if (B2_IS_NULL(shapeId)) {
      throw std::invalid_argument("physics2d: Box2D rejected the supplied shape");
    }
    shapeOwners[b2StoreShapeId(shapeId)] = owner;
  }

  [[nodiscard]] std::optional<BodyId> ownerOf(b2ShapeId shape) const {
    const auto found = shapeOwners.find(b2StoreShapeId(shape));
    if (found == shapeOwners.end()) {
      return std::nullopt;
    }
    return found->second;
  }

  static float rayCallback(b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction,
                           void* userContext) {
    auto& context = *static_cast<QueryContext*>(userContext);
    if (!context.filter.includeSensors && b2Shape_IsSensor(shape)) {
      return -1.0f;
    }
    const auto owner = context.impl->ownerOf(shape);
    if (!owner) {
      return -1.0f;
    }
    context.hits.push_back(
        {*owner, fromB2Pos(point), fromB2(normal), fraction * context.maxDistance});
    return 1.0f;
  }

  static bool overlapCallback(b2ShapeId shape, void* userContext) {
    auto& context = *static_cast<OverlapContext*>(userContext);
    if (!context.filter.includeSensors && b2Shape_IsSensor(shape)) {
      return true;
    }
    const auto owner = context.impl->ownerOf(shape);
    if (owner && context.seen.insert(bodyIdKey(*owner)).second) {
      context.bodies.push_back(*owner);
    }
    return true;
  }

  void appendEvent(PhysicsEventType type, b2ShapeId shapeA, b2ShapeId shapeB) {
    const auto bodyA = ownerOf(shapeA);
    const auto bodyB = ownerOf(shapeB);
    if (bodyA && bodyB) {
      frameEvents.push_back({type, *bodyA, *bodyB});
    }
  }

  void gatherEvents() {
    const auto contacts = b2World_GetContactEvents(world);
    for (int i = 0; i < contacts.beginCount; ++i) {
      appendEvent(PhysicsEventType::ContactBegin, contacts.beginEvents[i].shapeIdA,
                  contacts.beginEvents[i].shapeIdB);
    }
    for (int i = 0; i < contacts.endCount; ++i) {
      appendEvent(PhysicsEventType::ContactEnd, contacts.endEvents[i].shapeIdA,
                  contacts.endEvents[i].shapeIdB);
    }

    const auto sensors = b2World_GetSensorEvents(world);
    for (int i = 0; i < sensors.beginCount; ++i) {
      appendEvent(PhysicsEventType::SensorBegin, sensors.beginEvents[i].sensorShapeId,
                  sensors.beginEvents[i].visitorShapeId);
    }
    for (int i = 0; i < sensors.endCount; ++i) {
      appendEvent(PhysicsEventType::SensorEnd, sensors.endEvents[i].sensorShapeId,
                  sensors.endEvents[i].visitorShapeId);
    }

    for (auto it = shapeOwners.begin(); it != shapeOwners.end();) {
      const auto shape = b2LoadShapeId(it->first);
      if (!b2Shape_IsValid(shape)) {
        it = shapeOwners.erase(it);
      } else {
        ++it;
      }
    }
  }

  b2WorldId world = b2_nullWorldId;
  glm::vec2 gravityValue{0.0f, -9.8f};
  std::vector<Slot> slots;
  std::vector<std::uint32_t> freeSlots;
  std::unordered_map<std::uint64_t, BodyId> shapeOwners;
  std::vector<PhysicsEvent> frameEvents;
};

PhysicsWorld2D::PhysicsWorld2D(glm::vec2 gravity) {
  requireFinite(gravity, "gravity");
  impl_ = std::make_unique<Impl>(gravity);
}

PhysicsWorld2D::~PhysicsWorld2D() = default;
PhysicsWorld2D::PhysicsWorld2D(PhysicsWorld2D&&) noexcept = default;
PhysicsWorld2D& PhysicsWorld2D::operator=(PhysicsWorld2D&&) noexcept = default;

BodyId PhysicsWorld2D::createBody(const BodyDef& definition) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(definition.pose.position, "body position");
  requireFinite(definition.pose.angleRadians, "body angle");
  requireFinite(definition.velocity.linear, "body velocity");
  requireFinite(definition.velocity.angular, "body angular velocity");
  requireFinite(definition.linearDamping, "linear damping");
  requireFinite(definition.angularDamping, "angular damping");
  requireFinite(definition.gravityScale, "gravity scale");
  if (definition.linearDamping < 0.0f || definition.angularDamping < 0.0f) {
    throw std::invalid_argument("physics2d: damping must be non-negative");
  }
  std::vector<PreparedShape> prepared;
  prepared.reserve(definition.shapes.size());
  for (const auto& shape : definition.shapes) {
    prepared.push_back(validateShape(shape));
  }

  auto bodyDefinition = b2DefaultBodyDef();
  switch (definition.type) {
    case BodyType::Static:
      bodyDefinition.type = b2_staticBody;
      break;
    case BodyType::Kinematic:
      bodyDefinition.type = b2_kinematicBody;
      break;
    case BodyType::Dynamic:
      bodyDefinition.type = b2_dynamicBody;
      break;
    default:
      throw std::invalid_argument("physics2d: invalid body type");
  }
  bodyDefinition.position = toB2Pos(definition.pose.position);
  bodyDefinition.rotation = b2MakeRot(definition.pose.angleRadians);
  bodyDefinition.linearVelocity = toB2(definition.velocity.linear);
  bodyDefinition.angularVelocity = definition.velocity.angular;
  bodyDefinition.linearDamping = definition.linearDamping;
  bodyDefinition.angularDamping = definition.angularDamping;
  bodyDefinition.gravityScale = definition.gravityScale;
  bodyDefinition.motionLocks.angularZ = definition.fixedRotation;
  const auto nativeBody = b2CreateBody(impl_->world, &bodyDefinition);
  if (B2_IS_NULL(nativeBody)) {
    throw std::runtime_error("physics2d: Box2D failed to create a body");
  }

  const BodyId id = impl_->acquireSlot(nativeBody);
  try {
    for (std::size_t i = 0; i < definition.shapes.size(); ++i) {
      impl_->createShape(id, nativeBody, definition.shapes[i], prepared[i]);
    }
  } catch (...) {
    int count = b2Body_GetShapeCount(nativeBody);
    std::vector<b2ShapeId> shapes(static_cast<std::size_t>(std::max(count, 0)));
    if (count > 0) {
      count = b2Body_GetShapes(nativeBody, shapes.data(), count);
      for (int i = 0; i < count; ++i) {
        impl_->shapeOwners.erase(b2StoreShapeId(shapes[static_cast<std::size_t>(i)]));
      }
    }
    b2DestroyBody(nativeBody);
    impl_->releaseSlot(id.index);
    throw;
  }
  return id;
}

void PhysicsWorld2D::destroyBody(BodyId body) noexcept {
  if (!impl_ || !impl_->isValid(body)) {
    return;
  }
  const auto nativeBody = impl_->slots[body.index].native;
  b2DestroyBody(nativeBody);
  impl_->releaseSlot(body.index);
}

bool PhysicsWorld2D::isValid(BodyId body) const noexcept {
  return impl_ && impl_->isValid(body);
}

void PhysicsWorld2D::addShape(BodyId body, const ShapeDef& shape) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  auto& slot = impl_->requireBody(body);
  const auto prepared = validateShape(shape);
  impl_->createShape(body, slot.native, shape, prepared);
}

BodyPose PhysicsWorld2D::getPose(BodyId body) const {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  const auto& slot = impl_->requireBody(body);
  const auto transform = b2Body_GetTransform(slot.native);
  return {fromB2Pos(transform.p), b2Atan2(transform.q.s, transform.q.c)};
}

void PhysicsWorld2D::setPose(BodyId body, BodyPose pose) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(pose.position, "body position");
  requireFinite(pose.angleRadians, "body angle");
  const auto& slot = impl_->requireBody(body);
  b2Body_SetTransform(slot.native, toB2Pos(pose.position), b2MakeRot(pose.angleRadians));
}

BodyVelocity PhysicsWorld2D::getVelocity(BodyId body) const {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  const auto& slot = impl_->requireBody(body);
  return {fromB2(b2Body_GetLinearVelocity(slot.native)),
          b2Body_GetAngularVelocity(slot.native)};
}

void PhysicsWorld2D::setVelocity(BodyId body, BodyVelocity velocity) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(velocity.linear, "body velocity");
  requireFinite(velocity.angular, "body angular velocity");
  const auto& slot = impl_->requireBody(body);
  b2Body_SetLinearVelocity(slot.native, toB2(velocity.linear));
  b2Body_SetAngularVelocity(slot.native, velocity.angular);
}

void PhysicsWorld2D::applyImpulse(BodyId body, glm::vec2 impulse, bool wake) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(impulse, "impulse");
  const auto& slot = impl_->requireBody(body);
  b2Body_ApplyLinearImpulseToCenter(slot.native, toB2(impulse), wake);
}

void PhysicsWorld2D::applyImpulse(BodyId body, glm::vec2 impulse, glm::vec2 worldPoint,
                                  bool wake) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(impulse, "impulse");
  requireFinite(worldPoint, "impulse point");
  const auto& slot = impl_->requireBody(body);
  b2Body_ApplyLinearImpulse(slot.native, toB2(impulse), toB2Pos(worldPoint), wake);
}

glm::vec2 PhysicsWorld2D::gravity() const noexcept {
  return impl_ ? impl_->gravityValue : glm::vec2{0.0f};
}

void PhysicsWorld2D::setGravity(glm::vec2 gravityValue) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(gravityValue, "gravity");
  impl_->gravityValue = gravityValue;
  b2World_SetGravity(impl_->world, toB2(gravityValue));
}

void PhysicsWorld2D::step(float dt, int subSteps) {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(dt, "step dt");
  if (dt <= 0.0f || subSteps <= 0) {
    throw std::invalid_argument("physics2d: step requires positive dt and subSteps");
  }
  impl_->frameEvents.clear();
  b2World_Step(impl_->world, dt, subSteps);
  impl_->gatherEvents();
}

std::vector<RayHit> PhysicsWorld2D::raycastAll(
    glm::vec2 origin, glm::vec2 direction, float maxDistance, QueryFilter filter) const {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(origin, "ray origin");
  requireFinite(direction, "ray direction");
  requireFinite(maxDistance, "ray maxDistance");
  if (maxDistance < 0.0f) {
    throw std::invalid_argument("physics2d: ray maxDistance must be non-negative");
  }
  const float directionLength = std::hypot(direction.x, direction.y);
  if (directionLength <= 1.0e-6f || maxDistance == 0.0f) {
    return {};
  }
  direction /= directionLength;

  Impl::QueryContext context;
  context.impl = impl_.get();
  context.filter = filter;
  context.maxDistance = maxDistance;
  auto queryFilter = b2DefaultQueryFilter();
  queryFilter.categoryBits = filter.categoryBits;
  queryFilter.maskBits = filter.maskBits;
  const auto translation = toB2(direction * maxDistance);
  b2World_CastRay(impl_->world, toB2Pos(origin), translation, queryFilter,
                  &Impl::rayCallback, &context);
  std::sort(context.hits.begin(), context.hits.end(),
            [](const RayHit& left, const RayHit& right) {
              if (left.distance != right.distance) {
                return left.distance < right.distance;
              }
              if (left.body.index != right.body.index) {
                return left.body.index < right.body.index;
              }
              return left.body.generation < right.body.generation;
            });
  return context.hits;
}

std::optional<RayHit> PhysicsWorld2D::raycast(glm::vec2 origin,
                                                              glm::vec2 direction,
                                                              float maxDistance,
                                                              QueryFilter filter) const {
  auto hits = raycastAll(origin, direction, maxDistance, filter);
  if (hits.empty()) {
    return std::nullopt;
  }
  return hits.front();
}

std::vector<BodyId> PhysicsWorld2D::overlapCircle(glm::vec2 center,
                                                                  float radius,
                                                                  QueryFilter filter) const {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(center, "overlap center");
  requireFinite(radius, "overlap radius");
  if (radius <= 0.0f) {
    throw std::invalid_argument("physics2d: overlap radius must be positive");
  }
  Impl::OverlapContext context;
  context.impl = impl_.get();
  context.filter = filter;
  auto queryFilter = b2DefaultQueryFilter();
  queryFilter.categoryBits = filter.categoryBits;
  queryFilter.maskBits = filter.maskBits;
  const b2Vec2 centerPoint{0.0f, 0.0f};
  const auto proxy = b2MakeProxy(&centerPoint, 1, radius);
  b2World_OverlapShape(impl_->world, toB2Pos(center), &proxy, queryFilter,
                       &Impl::overlapCallback, &context);
  std::sort(context.bodies.begin(), context.bodies.end(),
            [](BodyId left, BodyId right) {
              return left.index == right.index ? left.generation < right.generation
                                               : left.index < right.index;
            });
  return context.bodies;
}

std::vector<BodyId> PhysicsWorld2D::overlapBox(
    glm::vec2 center, glm::vec2 halfExtents, float rotationRadians, QueryFilter filter) const {
  if (!impl_) {
    throw std::logic_error("physics2d: operation on a moved-from world");
  }
  requireFinite(center, "overlap center");
  requireFinite(halfExtents, "overlap halfExtents");
  requireFinite(rotationRadians, "overlap rotation");
  if (halfExtents.x <= 0.0f || halfExtents.y <= 0.0f) {
    throw std::invalid_argument("physics2d: overlap halfExtents must be positive");
  }

  const float cosine = std::cos(rotationRadians);
  const float sine = std::sin(rotationRadians);
  const std::array<glm::vec2, 4> localCorners{{
      {-halfExtents.x, -halfExtents.y},
      {halfExtents.x, -halfExtents.y},
      {halfExtents.x, halfExtents.y},
      {-halfExtents.x, halfExtents.y},
  }};
  std::array<b2Vec2, 4> points{};
  for (std::size_t i = 0; i < localCorners.size(); ++i) {
    const auto point = localCorners[i];
    points[i] = {cosine * point.x - sine * point.y, sine * point.x + cosine * point.y};
  }

  Impl::OverlapContext context;
  context.impl = impl_.get();
  context.filter = filter;
  auto queryFilter = b2DefaultQueryFilter();
  queryFilter.categoryBits = filter.categoryBits;
  queryFilter.maskBits = filter.maskBits;
  const auto proxy = b2MakeProxy(points.data(), static_cast<int>(points.size()), 0.0f);
  b2World_OverlapShape(impl_->world, toB2Pos(center), &proxy, queryFilter,
                       &Impl::overlapCallback, &context);
  std::sort(context.bodies.begin(), context.bodies.end(),
            [](BodyId left, BodyId right) {
              return left.index == right.index ? left.generation < right.generation
                                               : left.index < right.index;
            });
  return context.bodies;
}

std::span<const PhysicsEvent> PhysicsWorld2D::events() const noexcept {
  if (!impl_) {
    return {};
  }
  return impl_->frameEvents;
}

}  // namespace wyrm::physics2d
