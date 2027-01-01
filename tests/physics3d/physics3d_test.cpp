#include <wyrm/physics3d.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace wyrm::physics3d;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

bool near(float value, float target, float tolerance = 0.08f) {
  return std::abs(value - target) <= tolerance;
}

BodyId addSphere(PhysicsWorld3D& world, BodyType type, glm::vec3 position,
                 std::uint8_t layer = 0, bool sensor = false) {
  BodyDef definition;
  definition.type = type;
  definition.shape = SphereShape{0.5f};
  definition.transform.position = position;
  definition.layer = layer;
  definition.isSensor = sensor;
  return world.createBody(definition);
}

bool hasEvent(const PhysicsWorld3D& world, PhysicsEventType type, BodyId first,
              BodyId second) {
  for (const auto& event : world.events()) {
    if (event.type == type &&
        ((event.bodyA == first && event.bodyB == second) ||
         (event.bodyA == second && event.bodyB == first))) {
      return true;
    }
  }
  return false;
}

float fallAndGetHeight() {
  PhysicsWorld3D world;
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.shape = BoxShape{{10.0f, 0.5f, 10.0f}};
  floor.transform.position = {0.0f, -0.5f, 0.0f};
  require(static_cast<bool>(world.createBody(floor)), "static floor creation failed");

  const BodyId ball = addSphere(world, BodyType::Dynamic, {0.0f, 3.0f, 0.0f});
  require(static_cast<bool>(ball), "dynamic sphere creation failed");
  for (int step = 0; step < 180; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto pose = world.transform(ball);
  require(pose.has_value(), "body pose unavailable");
  return pose->position.y;
}

void deterministicCollisionAndWorldLifetime() {
  const float firstRun = fallAndGetHeight();
  const float secondRun = fallAndGetHeight();
  require(near(firstRun, 0.5f), "dynamic body did not settle on the static floor");
  require(std::abs(firstRun - secondRun) < 1.0e-5f,
          "identical CPU simulations produced different results");

  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D outer(noGravity);
  {
    PhysicsWorld3D inner(noGravity);
    const BodyId body = addSphere(inner, BodyType::Dynamic, {0.0f, 0.0f, 0.0f});
    require(inner.setVelocity(body, {{2.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}),
            "setting body velocity failed");
    inner.step(0.25f);
    const auto pose = inner.transform(body);
    require(pose && pose->position.x > 0.4f, "step(dt) did not advance by supplied dt");
    require(near(inner.velocity(body).linear.x, 2.0f), "linear velocity did not round-trip");
  }
  const BodyId outerBody = addSphere(outer, BodyType::Dynamic, {1.0f, 0.0f, 0.0f});
  require(static_cast<bool>(outerBody), "outer world failed after nested world teardown");
  outer.step(0.1f);
  require(outer.transform(outerBody).has_value(),
          "outer world became invalid after inner teardown");
}

void safeRemovalAndMotion() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  const BodyId oldBody = addSphere(world, BodyType::Dynamic, {});
  require(world.applyImpulse(oldBody, {1.0f, 0.0f, 0.0f}), "impulse failed");
  world.step(0.1f);
  require(world.velocity(oldBody).linear.x > 0.0f, "impulse did not change velocity");
  require(world.destroyBody(oldBody), "body removal failed");
  require(!world.isValid(oldBody), "removed body ID remained valid");
  const BodyId newBody = addSphere(world, BodyType::Dynamic, {});
  require(static_cast<bool>(newBody), "body slot could not be reused");
  require(newBody != oldBody, "reused slot did not advance its generation");
  require(!world.setLinearVelocity(oldBody, {1.0f, 0.0f, 0.0f}),
          "stale body ID modified a reused body");

  BodyDef kinematic;
  kinematic.type = BodyType::Kinematic;
  kinematic.shape = BoxShape{};
  const BodyId moving = world.createBody(kinematic);
  BodyPose target;
  target.position = {3.0f, 1.0f, -2.0f};
  require(world.moveKinematic(moving, target, 0.25f), "kinematic target failed");
  world.step(0.25f);
  const auto moved = world.transform(moving);
  require(moved && near(moved->position.x, 3.0f) && near(moved->position.y, 1.0f),
          "kinematic body missed its target");

  PhysicsWorld3D grounded;
  BodyDef ground;
  ground.type = BodyType::Static;
  ground.shape = BoxShape{{10.0f, 0.5f, 10.0f}};
  ground.transform.position.y = -0.5f;
  require(static_cast<bool>(grounded.createBody(ground)),
          "fixed-rotation ground creation failed");

  BodyDef upright;
  upright.type = BodyType::Dynamic;
  upright.shape = CapsuleShape{0.35f, 0.65f};
  upright.transform.position.y = 1.0f;
  upright.fixedRotation = true;
  const BodyId uprightBody = grounded.createBody(upright);
  require(static_cast<bool>(uprightBody), "fixed-rotation body creation failed");
  for (int step = 0; step < 60; ++step) {
    const auto current = grounded.transform(uprightBody);
    require(current.has_value(), "fixed-rotation body pose unavailable");
    require(grounded.setLinearVelocity(uprightBody, {1.0f, 0.0f, 0.0f}),
            "fixed-rotation steering failed");
    require(grounded.applyImpulse(
                uprightBody, {0.1f, 0.0f, 0.0f},
                {current->position.x, current->position.y + 0.5f,
                 current->position.z}),
            "fixed-rotation off-center impulse failed");
    grounded.step(1.0f / 60.0f);
  }
  const auto uprightPose = grounded.transform(uprightBody);
  require(uprightPose && std::abs(uprightPose->rotation.x) < 1.0e-3f &&
              std::abs(uprightPose->rotation.y) < 1.0e-3f &&
              std::abs(uprightPose->rotation.z) < 1.0e-3f &&
              std::abs(uprightPose->rotation.w - 1.0f) < 1.0e-3f,
          "fixedRotation body tipped under steering and off-center impulses");
  require(glm::length(grounded.angularVelocity(uprightBody)) < 1.0e-3f,
          "fixedRotation body retained angular velocity");
}

void pointAndHingeJoints() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);

  BodyDef anchor;
  anchor.type = BodyType::Static;
  anchor.shape = BoxShape{{0.1f, 0.1f, 0.1f}};
  anchor.transform.position = {0.0f, 0.0f, 0.0f};
  const BodyId anchorBody = world.createBody(anchor);

  BodyDef pendulum;
  pendulum.type = BodyType::Dynamic;
  pendulum.shape = SphereShape{0.5f};
  pendulum.transform.position = {1.0f, 0.0f, 0.0f};
  pendulum.allowSleep = false;
  const BodyId pendulumBody = world.createBody(pendulum);
  const JointId point = world.createPointJoint({anchorBody, pendulumBody,
                                                 {0.5f, 0.0f, 0.0f}});
  require(anchorBody && pendulumBody && point, "point joint creation failed");
  require(world.applyImpulse(pendulumBody, {0.0f, 1.0f, 0.0f}),
          "point-jointed body impulse failed");
  for (int step = 0; step < 60; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto pendulumPose = world.transform(pendulumBody);
  require(pendulumPose &&
              near(glm::length(pendulumPose->position - glm::vec3{0.5f, 0.0f, 0.0f}),
                   0.5f, 0.04f) &&
              pendulumPose->position.y > 0.1f,
          "point joint did not retain its anchor while allowing a swing");

  PhysicsWorld3D hingeWorld(noGravity);
  BodyDef hingeBody = anchor;
  hingeBody.transform.position = {0.0f, 0.0f, 0.0f};
  const BodyId hingeAnchor = hingeWorld.createBody(hingeBody);
  BodyDef arm;
  arm.type = BodyType::Dynamic;
  arm.shape = BoxShape{{0.7f, 0.08f, 0.08f}};
  arm.transform.position = {0.9f, 0.0f, 0.0f};
  arm.allowSleep = false;
  const BodyId armBody = hingeWorld.createBody(arm);
  HingeJointDef hingeDefinition;
  hingeDefinition.bodyA = hingeAnchor;
  hingeDefinition.bodyB = armBody;
  hingeDefinition.worldAnchor = {0.0f, 0.0f, 0.0f};
  hingeDefinition.worldAxis = {0.0f, 0.0f, 1.0f};
  hingeDefinition.minAngle = -1.0f;
  hingeDefinition.maxAngle = 1.0f;
  hingeDefinition.motorEnabled = true;
  hingeDefinition.motorTargetAngle = -0.65f;
  hingeDefinition.maxMotorTorque = 20.0f;
  const JointId hinge = hingeWorld.createHingeJoint(hingeDefinition);
  require(static_cast<bool>(hinge), "hinge joint creation failed");
  for (int step = 0; step < 120; ++step) {
    hingeWorld.step(1.0f / 60.0f);
  }
  const auto closedAngle = hingeWorld.hingeAngle(hinge);
  require(closedAngle && *closedAngle < -0.45f,
          "position motor did not drive the hinge toward its target");
  require(hingeWorld.setHingeMotor(hinge, true, 0.55f, 20.0f),
          "changing hinge motor target failed");
  for (int step = 0; step < 120; ++step) {
    hingeWorld.step(1.0f / 60.0f);
  }
  const auto openedAngle = hingeWorld.hingeAngle(hinge);
  require(openedAngle && *openedAngle > 0.35f,
          "hinge motor did not reverse toward its new target");
  require(hingeWorld.destroyBody(armBody), "destroying a jointed body failed");
  require(!hingeWorld.isValid(hinge) && !hingeWorld.destroyJoint(hinge),
          "destroying a body did not invalidate its connected joint");
}

void fixedJointPreservesRelativePose() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  BodyDef parent;
  parent.type = BodyType::Static;
  parent.shape = BoxShape{{0.1f, 0.1f, 0.1f}};
  const BodyId parentBody = world.createBody(parent);

  BodyDef child;
  child.type = BodyType::Dynamic;
  child.shape = BoxShape{{0.25f, 0.25f, 0.25f}};
  child.transform.position = {1.2f, 0.0f, 0.0f};
  child.transform.rotation =
      glm::angleAxis(0.35f, glm::vec3{0.0f, 1.0f, 0.0f});
  child.allowSleep = false;
  const BodyId childBody = world.createBody(child);
  const JointId fixed = world.createFixedJoint({parentBody, childBody});
  require(parentBody && childBody && fixed, "fixed joint creation failed");
  require(world.applyImpulse(childBody, {2.0f, 1.0f, -1.0f}),
          "fixed-jointed body impulse failed");
  for (int step = 0; step < 90; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto pose = world.transform(childBody);
  require(pose && near(glm::length(pose->position - child.transform.position), 0.0f, 0.04f) &&
              near(std::abs(glm::dot(pose->rotation, child.transform.rotation)), 1.0f, 0.02f),
          "fixed joint did not preserve the bodies' relative pose");
  require(world.destroyBody(parentBody) && !world.isValid(fixed),
          "destroying a fixed-jointed body did not remove its joint");
}

void rotatedHingeFramesRespectLimitsAndMotorTargets() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  BodyDef parent;
  parent.type = BodyType::Kinematic;
  parent.shape = BoxShape{{0.2f, 0.2f, 0.2f}};
  parent.layer = 4;
  const BodyId parentBody = world.createBody(parent);
  require(static_cast<bool>(parentBody), "hinge frame parent creation failed");
  require(world.setLayerCollision(4, 5, false),
          "disabling hinge-parent contact failed");

  constexpr float pi = 3.14159265358979323846f;
  for (const float yaw : {-pi / 6.0f, pi / 2.0f, 7.0f * pi / 6.0f}) {
    const glm::quat radial = glm::angleAxis(yaw, glm::vec3{0.0f, 1.0f, 0.0f});
    BodyDef finger;
    finger.type = BodyType::Dynamic;
    finger.shape = BoxShape{{0.4f, 0.1f, 0.1f}};
    finger.transform.position = radial * glm::vec3{0.36f, -0.29f, 0.0f};
    finger.transform.rotation = radial;
    finger.layer = 5;
    finger.allowSleep = false;
    const BodyId fingerBody = world.createBody(finger);

    HingeJointDef hingeDefinition;
    hingeDefinition.bodyA = parentBody;
    hingeDefinition.bodyB = fingerBody;
    hingeDefinition.worldAnchor = finger.transform.position;
    hingeDefinition.worldAxis = radial * glm::vec3{0.0f, 0.0f, 1.0f};
    hingeDefinition.worldNormal = {0.0f, 1.0f, 0.0f};
    hingeDefinition.minAngle = -0.31f;
    hingeDefinition.maxAngle = 0.27f;
    hingeDefinition.motorEnabled = true;
    hingeDefinition.motorTargetAngle = 0.27f;
    hingeDefinition.maxMotorTorque = 20.0f;
    const JointId hinge = world.createHingeJoint(hingeDefinition);
    require(fingerBody && hinge, "rotated hinge creation failed");
    for (int step = 0; step < 90; ++step) {
      world.step(1.0f / 60.0f);
    }
    const auto opened = world.hingeAngle(hinge);
    require(opened && *opened > 0.20f && *opened <= 0.28f,
            "rotated hinge did not open to its positive limit");
    require(world.setHingeMotor(hinge, true, -0.30f, 20.0f),
            "rotated hinge reverse command failed");
    for (int step = 0; step < 90; ++step) {
      world.step(1.0f / 60.0f);
    }
    const auto closed = world.hingeAngle(hinge);
    require(closed && *closed < -0.25f && *closed >= -0.32f,
            "rotated hinge did not close to its negative limit");
    require(world.destroyBody(fingerBody), "rotated hinge body cleanup failed");
  }
}

void loadedHingeMotorOvercomesGravity() {
  PhysicsWorld3D world;
  BodyDef support;
  support.type = BodyType::Kinematic;
  support.shape = BoxShape{{0.2f, 0.2f, 0.2f}};
  const BodyId supportBody = world.createBody(support);

  BodyDef arm;
  arm.type = BodyType::Dynamic;
  arm.shape = BoxShape{{0.7f, 0.08f, 0.08f}};
  arm.transform.position = {1.0f, 0.0f, 0.0f};
  arm.allowSleep = false;
  const BodyId armBody = world.createBody(arm);

  HingeJointDef hingeDefinition;
  hingeDefinition.bodyA = supportBody;
  hingeDefinition.bodyB = armBody;
  hingeDefinition.worldAnchor = {0.0f, 0.0f, 0.0f};
  hingeDefinition.worldAxis = {0.0f, 0.0f, 1.0f};
  hingeDefinition.worldNormal = {0.0f, 1.0f, 0.0f};
  hingeDefinition.minAngle = -0.31f;
  hingeDefinition.maxAngle = 0.27f;
  hingeDefinition.motorEnabled = true;
  hingeDefinition.motorTargetAngle = 0.27f;
  hingeDefinition.maxMotorTorque = 20.0f;
  hingeDefinition.motorFrequency = 8.0f;
  const JointId hinge = world.createHingeJoint(hingeDefinition);
  require(supportBody && armBody && hinge, "gravity-loaded hinge creation failed");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto raised = world.hingeAngle(hinge);
  require(raised && *raised > 0.20f,
          "higher-frequency hinge motor did not hold its open target against gravity");
}

void layersQueriesAndSweep() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  const BodyId nearBody = addSphere(world, BodyType::Static, {0.0f, 0.0f, 3.0f}, 1);
  const BodyId farBody = addSphere(world, BodyType::Static, {0.0f, 0.0f, 6.0f}, 2);
  require(nearBody && farBody, "static ray targets failed to create");

  auto hit = world.raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 4.0f}, 10.0f);
  require(hit && hit->body == nearBody && near(hit->distance, 2.5f),
          "raycast did not return the closest hit");
  require(near(hit->normal.z, -1.0f), "raycast did not return a surface normal");
  QueryFilter onlyFar;
  onlyFar.layerMask = 1u << 2;
  hit = world.raycast({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 10.0f, onlyFar);
  require(hit && hit->body == farBody, "raycast layer mask was ignored");

  const auto overlaps = world.overlapSphere({0.0f, 0.0f, 3.0f}, 4.0f);
  require(overlaps.size() == 2, "sphere overlap did not collect both targets");
  const auto oneLayer = world.overlapSphere({0.0f, 0.0f, 3.0f}, 4.0f, onlyFar);
  require(oneLayer.size() == 1 && oneLayer.front() == farBody,
          "overlap layer mask was ignored");

  const auto sweep = world.sweep(SphereShape{0.25f}, BodyPose{},
                                 {0.0f, 0.0f, 1.0f}, 10.0f);
  require(sweep && sweep->body == nearBody && near(sweep->distance, 2.25f),
          "shape sweep did not return the closest target");
}

void sensorEventsAndLayerPairRules() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  const BodyId trigger = addSphere(world, BodyType::Static, {}, 3, true);
  const BodyId actor = addSphere(world, BodyType::Dynamic, {}, 4);
  require(trigger && actor, "sensor test bodies failed to create");
  world.step(1.0f / 60.0f);
  bool sawBegin = false;
  for (const auto& event : world.events()) {
    sawBegin = sawBegin || (event.type == PhysicsEventType::SensorBegin &&
                            event.bodyA != event.bodyB);
  }
  require(sawBegin, "sensor contact begin event was not reported");
  QueryFilter nonSensors;
  nonSensors.includeSensors = false;
  const auto nonSensorOverlaps = world.overlapSphere({}, 1.0f, nonSensors);
  require(nonSensorOverlaps.size() == 1 && nonSensorOverlaps.front() == actor,
          "query sensor filter was ignored");

  bool endedWhileStillOverlapping = false;
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
    for (const auto& event : world.events()) {
      endedWhileStillOverlapping =
          endedWhileStillOverlapping || event.type == PhysicsEventType::SensorEnd;
    }
  }
  require(!endedWhileStillOverlapping,
          "sleeping sensor contact ended while the bodies still overlapped");

  BodyPose outside;
  outside.position = {4.0f, 0.0f, 0.0f};
  require(world.setTransform(actor, outside), "setting actor transform failed");
  world.step(1.0f / 60.0f);
  bool sawEnd = false;
  for (const auto& event : world.events()) {
    sawEnd = sawEnd || event.type == PhysicsEventType::SensorEnd;
  }
  require(sawEnd, "sensor contact end event was not reported");
  require(world.setTransform(actor, BodyPose{}), "restoring actor transform failed");
  world.step(1.0f / 60.0f);
  bool sawReentry = false;
  for (const auto& event : world.events()) {
    sawReentry = sawReentry || event.type == PhysicsEventType::SensorBegin;
  }
  require(sawReentry, "sensor re-entry event was not reported");

  require(world.layerCollision(1, 7), "layer pairs should collide by default");
  require(world.setLayerCollision(1, 7, false), "layer filter configuration failed");
  require(!world.layerCollision(1, 7) && !world.layerCollision(7, 1),
          "layer-pair filtering was not symmetric");
}

float passLayerWall(bool enabled) {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  require(world.setLayerCollision(1, 2, enabled), "setting layer pair failed");
  addSphere(world, BodyType::Static, {}, 1);
  const BodyId mover = addSphere(world, BodyType::Dynamic, {-3.0f, 0.0f, 0.0f}, 2);
  require(world.setLinearVelocity(mover, {6.0f, 0.0f, 0.0f}),
          "setting layer-test velocity failed");
  for (int step = 0; step < 90; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto pose = world.transform(mover);
  require(pose.has_value(), "layer-test pose unavailable");
  return pose->position.x;
}

void layerPairsAffectContacts() {
  require(passLayerWall(false) > 2.0f,
          "disabled layer pair still generated a physical collision");
  require(passLayerWall(true) < 0.0f,
          "enabled layer pair did not generate a physical collision");
}

void layerChangesRefreshSleepingSensorPairs() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  const BodyId trigger = addSphere(world, BodyType::Static, {}, 1, true);
  const BodyId actor = addSphere(world, BodyType::Dynamic, {}, 2);
  require(trigger && actor, "layer-transition sensor bodies failed to create");

  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::SensorBegin, trigger, actor),
          "initial overlapping sensor pair did not begin");
  require(world.setLayerCollision(1, 2, false),
          "disabling an overlapping layer pair failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::SensorEnd, trigger, actor),
          "disabling an active overlapping pair did not end its sensor event");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
  }

  require(world.setLayerCollision(1, 2, true),
          "re-enabling an overlapping layer pair failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::SensorBegin, trigger, actor),
          "re-enabling a sleeping overlapping pair did not begin its sensor event");
}

void layerChangesRefreshSleepingContactPairs() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.shape = BoxShape{{5.0f, 0.5f, 5.0f}};
  floor.transform.position.y = -0.5f;
  floor.layer = 1;
  const BodyId fixedBody = world.createBody(floor);
  const BodyId actor = addSphere(world, BodyType::Dynamic, {0.0f, 0.5f, 0.0f}, 2);
  require(fixedBody && actor, "layer-transition contact bodies failed to create");

  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "initial overlapping contact pair did not begin");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
    require(!hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor) &&
                !hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
            "sleeping contact emitted an event before layer filtering changed");
  }
  require(world.setLayerCollision(1, 2, false),
          "disabling an overlapping contact layer pair failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
          "disabling an active contact pair did not end its contact event");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
  }

  require(world.setLayerCollision(1, 2, true),
          "re-enabling an overlapping contact layer pair failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "re-enabling a sleeping contact pair did not begin its contact event");
}

void movingStaticBodyEndsSleepingContact() {
  PhysicsWorld3D world;
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.shape = BoxShape{{5.0f, 0.5f, 5.0f}};
  floor.transform.position.y = -0.5f;
  const BodyId fixedBody = world.createBody(floor);
  const BodyId actor = addSphere(world, BodyType::Dynamic, {0.0f, 0.5f, 0.0f});
  require(fixedBody && actor, "static-move contact bodies failed to create");

  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "initial static-move contact did not begin");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
    require(!hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor) &&
                !hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
            "resting contact emitted an event before static-body movement");
  }

  BodyPose movedFloor;
  movedFloor.position.y = 10.0f;
  require(world.setTransform(fixedBody, movedFloor),
          "moving a static contact body failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
          "moving a static body away from a sleeping pair did not end contact");
}

void contactEventsSurviveSleepAndTrackPairLifecycle() {
  PhysicsWorld3D world;
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.shape = BoxShape{{5.0f, 0.5f, 5.0f}};
  floor.transform.position.y = -0.5f;
  const BodyId fixedBody = world.createBody(floor);
  const BodyId actor = addSphere(world, BodyType::Dynamic, {0.0f, 0.5f, 0.0f});
  require(fixedBody && actor, "sleeping-contact bodies failed to create");

  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "initial physical contact did not begin");
  for (int step = 0; step < 120; ++step) {
    world.step(1.0f / 60.0f);
    require(!hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor) &&
                !hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
            "sleeping contact emitted a spurious begin or end event");
  }

  require(world.applyImpulse(actor, {0.1f, 0.0f, 0.0f}),
          "waking sleeping contact body failed");
  world.step(1.0f / 60.0f);
  require(!hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor) &&
              !hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
          "waking an overlapping pair restarted its contact event");

  BodyPose outside;
  outside.position = {0.0f, 3.0f, 0.0f};
  require(world.setTransform(actor, outside), "separating contact body failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
          "true separation did not end the contact event");
  require(!hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "true separation restarted the contact event");

  BodyPose touching;
  touching.position = {0.0f, 0.5f, 0.0f};
  require(world.setTransform(actor, touching), "restoring contact body failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactBegin, fixedBody, actor),
          "contact re-entry did not begin a new event");
  require(world.destroyBody(actor), "destroying contacting body failed");
  world.step(1.0f / 60.0f);
  require(hasEvent(world, PhysicsEventType::ContactEnd, fixedBody, actor),
          "destroying a contacting body did not end its contact event");
}

void kinematicStaticContactsAndSensors() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  const BodyId fixedBody = addSphere(world, BodyType::Static, {});
  const BodyId staticSensor = addSphere(world, BodyType::Static, {}, 0, true);
  const BodyId mover = addSphere(world, BodyType::Kinematic, {});
  require(fixedBody && staticSensor && mover,
          "kinematic/static contact bodies failed to create");

  struct ExpectedEvents {
    BodyId target;
    PhysicsEventType begin;
    PhysicsEventType end;
  };
  const ExpectedEvents expected[] = {
      {fixedBody, PhysicsEventType::ContactBegin, PhysicsEventType::ContactEnd},
      {staticSensor, PhysicsEventType::SensorBegin, PhysicsEventType::SensorEnd},
  };
  std::vector<PhysicsEvent> observed;
  const auto collectEvents = [&] {
    observed.insert(observed.end(), world.events().begin(), world.events().end());
  };
  const auto sawPairEvent = [&](PhysicsEventType type, BodyId target) {
    for (const auto& event : observed) {
      if (event.type == type &&
          ((event.bodyA == mover && event.bodyB == target) ||
           (event.bodyA == target && event.bodyB == mover))) {
        return true;
      }
    }
    return false;
  };

  world.step(1.0f / 60.0f);
  collectEvents();
  for (const auto& test : expected) {
    require(sawPairEvent(test.begin, test.target),
            "kinematic/static contact or sensor begin was not reported");
  }

  BodyPose outside;
  outside.position.x = 3.0f;
  const auto moveAndObserve = [&](const BodyPose& target) {
    require(world.moveKinematic(mover, target, 1.0f / 60.0f),
            "moving kinematic body failed");
    world.step(1.0f / 60.0f);
    collectEvents();
    require(world.moveKinematic(mover, target, 1.0f / 60.0f),
            "stopping kinematic body at its target failed");
    world.step(1.0f / 60.0f);
    collectEvents();
  };
  observed.clear();
  moveAndObserve(outside);
  for (const auto& test : expected) {
    require(sawPairEvent(test.end, test.target),
            "kinematic/static contact or sensor end was not reported");
  }
  observed.clear();
  moveAndObserve(BodyPose{});
  for (const auto& test : expected) {
    require(sawPairEvent(test.begin, test.target),
            "kinematic/static contact or sensor re-entry was not reported");
  }
}

void invalidStepThrowsAndClearsEvents() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  addSphere(world, BodyType::Static, {}, 0, true);
  addSphere(world, BodyType::Dynamic, {});
  world.step(1.0f / 60.0f);
  require(!world.events().empty(), "invalid-step setup did not create an event");

  const float invalidDts[] = {0.0f, -1.0f,
                              std::numeric_limits<float>::infinity(),
                              std::numeric_limits<float>::quiet_NaN()};
  for (const float dt : invalidDts) {
    bool threw = false;
    try {
      world.step(dt);
    } catch (const std::invalid_argument&) {
      threw = true;
    }
    require(threw, "invalid dt did not throw std::invalid_argument");
    require(world.events().empty(), "invalid step exposed stale physics events");
  }
}

void invalidGravityIsRejected() {
  const float invalidValues[] = {std::numeric_limits<float>::quiet_NaN(),
                                 std::numeric_limits<float>::infinity(),
                                 -std::numeric_limits<float>::infinity()};
  for (const float value : invalidValues) {
    PhysicsWorld3D::Settings invalidSettings;
    invalidSettings.gravity.x = value;
    bool constructorRejected = false;
    try {
      PhysicsWorld3D invalidWorld(invalidSettings);
    } catch (const std::invalid_argument& error) {
      constructorRejected = std::string(error.what()).find("gravity") != std::string::npos;
    }
    require(constructorRejected,
            "constructor did not reject non-finite gravity with a diagnostic");

    PhysicsWorld3D world;
    bool setterRejected = false;
    try {
      world.setGravity({value, 0.0f, 0.0f});
    } catch (const std::invalid_argument& error) {
      setterRejected = std::string(error.what()).find("gravity") != std::string::npos;
    }
    require(setterRejected, "setGravity did not reject non-finite gravity");
    require(near(world.gravity().y, -9.81f, 1.0e-3f),
            "invalid setGravity changed the configured gravity");
  }
}

void updateCapacityErrorsAreReported() {
  PhysicsWorld3D::Settings constrained;
  constrained.maxBodyPairs = 1;
  constrained.maxContactConstraints = 1;
  PhysicsWorld3D world(constrained);
  for (int index = 0; index < 5; ++index) {
    require(static_cast<bool>(addSphere(world, BodyType::Dynamic, {})),
            "capacity-test body creation failed");
  }
  bool reported = false;
  try {
    world.step(1.0f / 60.0f);
  } catch (const std::runtime_error&) {
    reported = true;
  }
  require(reported, "Jolt update capacity exhaustion was silently ignored");
}

void thinCylinderCoinFallsAndRests() {
  PhysicsWorld3D world;
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.shape = BoxShape{{2.0f, 0.05f, 2.0f}};
  floor.transform.position.y = -0.05f;
  require(static_cast<bool>(world.createBody(floor)),
          "thin-cylinder floor creation failed");

  BodyDef coin;
  coin.shape = CylinderShape{0.5f, 0.01f};
  coin.transform.position.y = 1.0f;
  const BodyId coinBody = world.createBody(coin);
  require(static_cast<bool>(coinBody),
          "thin dynamic cylinder coin creation failed");
  for (int step = 0; step < 180; ++step) {
    world.step(1.0f / 60.0f);
  }
  const auto pose = world.transform(coinBody);
  require(pose && near(pose->position.y, 0.01f, 0.035f),
          "thin cylinder coin did not settle on its flat face");

  const float invalidDimensions[][2] = {
      {0.0f, 0.1f},
      {-0.5f, 0.1f},
      {0.5f, 0.0f},
      {0.5f, -0.1f},
      {std::numeric_limits<float>::quiet_NaN(), 0.1f},
      {0.5f, std::numeric_limits<float>::infinity()},
  };
  for (const auto& dimensions : invalidDimensions) {
    BodyDef invalidCoin;
    invalidCoin.shape = CylinderShape{dimensions[0], dimensions[1]};
    require(!world.createBody(invalidCoin),
            "invalid cylinder dimensions were accepted");
  }
}

void linearCastStopsFastCylinderAtThinWall() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};

  const auto runTowardWall = [&](bool enableLinearCast) {
    PhysicsWorld3D world(noGravity);
    BodyDef wall;
    wall.type = BodyType::Static;
    wall.shape = BoxShape{{0.06f, 2.0f, 2.0f}};
    wall.transform.position.x = 7.06f;
    require(static_cast<bool>(world.createBody(wall)),
            "thin-wall collision target creation failed");

    BodyDef coin;
    coin.shape = CylinderShape{0.5f, 0.1f};
    coin.transform.position.x = 6.0f;
    coin.velocity.linear.x = 180.0f;
    coin.linearDamping = 0.0f;
    coin.angularDamping = 0.0f;
    coin.allowSleep = false;
    if (enableLinearCast) {
      coin.linearCast = true;
    }
    const BodyId coinBody = world.createBody(coin);
    require(static_cast<bool>(coinBody), "fast cylinder creation failed");

    world.step(1.0f / 60.0f);
    const auto pose = world.transform(coinBody);
    require(pose.has_value(), "fast cylinder pose unavailable");
    return pose->position.x;
  };

  const float discretePosition = runTowardWall(false);
  require(discretePosition > 8.0f,
          "discrete collision behavior unexpectedly changed for a fast body");

  const float linearCastPosition = runTowardWall(true);
  require(linearCastPosition < 7.0f && linearCastPosition > 5.5f,
          "LinearCast cylinder tunneled through the 0.12-wide wall");
}

void supportedShapes() {
  PhysicsWorld3D::Settings noGravity;
  noGravity.gravity = {0.0f, 0.0f, 0.0f};
  PhysicsWorld3D world(noGravity);
  BodyDef box;
  box.type = BodyType::Static;
  box.shape = BoxShape{{1.0f, 2.0f, 3.0f}};
  require(static_cast<bool>(world.createBody(box)), "box shape creation failed");

  BodyDef capsule;
  capsule.type = BodyType::Dynamic;
  capsule.shape = CapsuleShape{0.35f, 0.65f};
  capsule.transform.position = {4.0f, 0.0f, 0.0f};
  require(static_cast<bool>(world.createBody(capsule)), "capsule shape creation failed");

  BodyDef hull;
  hull.type = BodyType::Dynamic;
  hull.shape = ConvexHullShape{{{-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
                                {0.0f, 1.0f, -1.0f}, {0.0f, 0.0f, 1.0f}}};
  hull.transform.position = {-4.0f, 0.0f, 0.0f};
  require(static_cast<bool>(world.createBody(hull)), "convex hull shape creation failed");

  BodyDef mesh;
  mesh.type = BodyType::Static;
  mesh.shape = TriangleMeshShape{{{-2.0f, 0.0f, -2.0f}, {2.0f, 0.0f, -2.0f},
                                  {2.0f, 0.0f, 2.0f}, {-2.0f, 0.0f, 2.0f}},
                                 {0, 2, 1, 0, 3, 2}};
  mesh.transform.position.y = -3.0f;
  require(static_cast<bool>(world.createBody(mesh)), "triangle mesh shape creation failed");

  BodyDef heightField;
  heightField.type = BodyType::Static;
  HeightFieldShape field;
  field.sampleCount = 9;
  field.heights.assign(81, 0.0f);
  heightField.shape = std::move(field);
  heightField.transform.position = {10.0f, 0.0f, 0.0f};
  require(static_cast<bool>(world.createBody(heightField)),
          "heightfield shape creation failed");

  BodyDef invalidMesh;
  invalidMesh.type = BodyType::Dynamic;
  invalidMesh.shape = mesh.shape;
  require(!world.createBody(invalidMesh), "dynamic triangle mesh should be rejected");

  BodyDef invalidSphereScale;
  invalidSphereScale.shape = SphereShape{0.5f};
  invalidSphereScale.transform.scale = {1.0f, 2.0f, 1.0f};
  require(!world.createBody(invalidSphereScale),
          "unsupported non-uniform sphere scale should be rejected");
  BodyPose invalidCastScale;
  invalidCastScale.scale = {1.0f, 2.0f, 1.0f};
  require(!world.sweep(SphereShape{0.5f}, invalidCastScale,
                       {0.0f, 0.0f, 1.0f}, 10.0f),
          "unsupported non-uniform sweep scale should be rejected");
}

}  // namespace

int main() {
  try {
    deterministicCollisionAndWorldLifetime();
    safeRemovalAndMotion();
    pointAndHingeJoints();
    fixedJointPreservesRelativePose();
    rotatedHingeFramesRespectLimitsAndMotorTargets();
    loadedHingeMotorOvercomesGravity();
    layersQueriesAndSweep();
    sensorEventsAndLayerPairRules();
    layerPairsAffectContacts();
    layerChangesRefreshSleepingSensorPairs();
    layerChangesRefreshSleepingContactPairs();
    movingStaticBodyEndsSleepingContact();
    contactEventsSurviveSleepAndTrackPairLifecycle();
    kinematicStaticContactsAndSensors();
    invalidStepThrowsAndClearsEvents();
    invalidGravityIsRejected();
    updateCapacityErrorsAreReported();
    thinCylinderCoinFallsAndRests();
    linearCastStopsFastCylinderAtThinWall();
    supportedShapes();
  } catch (const std::exception& error) {
    std::cerr << "Physics3D test failure: " << error.what() << '\n';
    return 1;
  }
  std::cout << "Physics3D CPU tests passed\n";
  return 0;
}
