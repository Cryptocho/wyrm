#include <wyrm/physics2d.hpp>

#include <cmath>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using wyrm::physics2d::BoxShape;
using wyrm::physics2d::BodyDef;
using wyrm::physics2d::BodyType;
using wyrm::physics2d::CapsuleShape;
using wyrm::physics2d::CircleShape;
using wyrm::physics2d::PhysicsEventType;
using wyrm::physics2d::PhysicsWorld2D;
using wyrm::physics2d::PolygonShape;
using wyrm::physics2d::ShapeDef;

void check(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

ShapeDef circle(float radius = 0.5f) {
  ShapeDef shape;
  shape.geometry = CircleShape{radius, {0.0f, 0.0f}};
  return shape;
}

void testPoseVelocityImpulseAndRemoval() {
  PhysicsWorld2D world({0.0f, 0.0f});
  BodyDef definition;
  definition.type = BodyType::Dynamic;
  definition.pose = {{1.0f, 2.0f}, 0.25f};
  definition.shapes.push_back(circle());
  const auto body = world.createBody(definition);

  auto pose = world.getPose(body);
  check(std::abs(pose.position.x - 1.0f) < 1.0e-5f &&
            std::abs(pose.position.y - 2.0f) < 1.0e-5f &&
            std::abs(pose.angleRadians - 0.25f) < 0.002f,
        "body pose should round-trip within Box2D's deterministic-angle precision");

  world.setPose(body, {{-2.0f, 3.0f}, -0.5f});
  world.setVelocity(body, {{1.0f, 2.0f}, 0.75f});
  world.applyImpulse(body, {3.0f, 0.0f});
  pose = world.getPose(body);
  const auto velocity = world.getVelocity(body);
  check(std::abs(pose.position.x + 2.0f) < 1.0e-5f &&
            std::abs(pose.angleRadians + 0.5f) < 0.002f,
        "setting pose should teleport the body");
  check(velocity.linear.x > 1.0f && std::abs(velocity.linear.y - 2.0f) < 1.0e-4f &&
            std::abs(velocity.angular - 0.75f) < 1.0e-4f,
        "linear impulse should update dynamic-body velocity");

  world.destroyBody(body);
  check(!world.isValid(body), "destroyed body handle must become invalid");
  world.destroyBody(body);
  BodyDef replacement;
  replacement.type = BodyType::Dynamic;
  replacement.shapes.push_back(circle());
  const auto next = world.createBody(replacement);
  check(next.index == body.index && next.generation != body.generation,
        "reused body slots must advance their generation");
  world.destroyBody(body);
  check(world.isValid(next), "destroying a stale handle must not remove its replacement");

  bool rejectedStaleGet = false;
  try {
    static_cast<void>(world.getPose(body));
  } catch (const std::invalid_argument&) {
    rejectedStaleGet = true;
  }
  check(rejectedStaleGet, "querying a stale body handle should fail clearly");
}

float settledHeight() {
  PhysicsWorld2D world({0.0f, -10.0f});

  BodyDef ground;
  ground.type = BodyType::Static;
  ground.pose.position = {0.0f, -0.5f};
  ShapeDef groundShape;
  groundShape.geometry = BoxShape{{5.0f, 0.5f}, {0.0f, 0.0f}, 0.0f};
  ground.shapes.push_back(groundShape);
  static_cast<void>(world.createBody(ground));

  BodyDef falling;
  falling.type = BodyType::Dynamic;
  falling.pose.position = {0.0f, 3.0f};
  falling.shapes.push_back(circle());
  const auto body = world.createBody(falling);
  for (int i = 0; i < 240; ++i) {
    world.step(1.0f / 60.0f, 4);
  }
  return world.getPose(body).position.y;
}

void testFixedStepCollisionAndDeterminism() {
  const float first = settledHeight();
  const float second = settledHeight();
  check(std::abs(first - 0.5f) < 0.05f,
        "dynamic body should settle on a static Box2D ground shape");
  check(std::abs(first - second) < 1.0e-5f,
        "identical fixed-step worlds should produce deterministic body poses");

  PhysicsWorld2D world;
  bool rejectedInvalidStep = false;
  try {
    world.step(0.0f);
  } catch (const std::invalid_argument&) {
    rejectedInvalidStep = true;
  }
  check(rejectedInvalidStep, "step should reject a non-positive timestep");
}

void testSensorContactAndQueries() {
  PhysicsWorld2D world({0.0f, 0.0f});
  ShapeDef sensor = circle(1.0f);
  sensor.isSensor = true;
  BodyDef sensorBody;
  sensorBody.type = BodyType::Static;
  sensorBody.shapes.push_back(sensor);
  const auto sensorId = world.createBody(sensorBody);

  BodyDef visitor;
  visitor.type = BodyType::Dynamic;
  visitor.shapes.push_back(circle(0.35f));
  const auto visitorId = world.createBody(visitor);
  world.step(1.0f / 60.0f);

  bool sawSensorBegin = false;
  for (const auto& event : world.events()) {
    sawSensorBegin |= event.type == PhysicsEventType::SensorBegin &&
                      event.bodyA == sensorId && event.bodyB == visitorId;
  }
  check(sawSensorBegin, "overlapping sensor and visitor should emit a begin event");

  const auto hit = world.raycast({0.0f, 3.0f}, {0.0f, -1.0f}, 6.0f);
  check(hit.has_value() && hit->body == sensorId && hit->distance > 1.0f &&
            hit->distance < 3.0f && hit->normal.y > 0.9f,
        "raycast should return the closest hit, point normal, and distance");
  const auto nonsensorHit =
      world.raycast({0.0f, 3.0f}, {0.0f, -1.0f}, 6.0f, {.includeSensors = false});
  check(nonsensorHit.has_value() && nonsensorHit->body == visitorId,
        "query filter should allow sensor exclusion");

  const auto allHits = world.raycastAll({0.0f, 3.0f}, {0.0f, -1.0f}, 6.0f);
  check(allHits.size() >= 2 && allHits[0].distance <= allHits[1].distance,
        "raycastAll should return distance-sorted shape hits");
  const auto overlaps = world.overlapCircle({0.0f, 0.0f}, 1.25f);
  check(overlaps.size() == 2 && overlaps[0] != overlaps[1],
        "circle overlap query should report each overlapping body once");
  const auto boxOverlaps = world.overlapBox({0.0f, 0.0f}, {0.2f, 0.2f});
  check(boxOverlaps.size() == 2, "box overlap query should find sensor and visitor bodies");

  world.destroyBody(visitorId);
  world.step(1.0f / 60.0f);
  bool sawSensorEnd = false;
  for (const auto& event : world.events()) {
    sawSensorEnd |= event.type == PhysicsEventType::SensorEnd &&
                    event.bodyA == sensorId && event.bodyB == visitorId;
  }
  check(sawSensorEnd, "destroying an overlapping body should preserve its sensor-end event ID");
}

void testSupportedShapesAndContacts() {
  PhysicsWorld2D world({0.0f, -9.8f});
  BodyDef floor;
  floor.type = BodyType::Static;
  floor.pose.position = {0.0f, -1.0f};
  ShapeDef floorShape;
  floorShape.geometry = BoxShape{{4.0f, 0.5f}};
  floor.shapes.push_back(floorShape);
  const auto floorId = world.createBody(floor);

  BodyDef capsuleBody;
  capsuleBody.type = BodyType::Dynamic;
  capsuleBody.pose.position = {-1.0f, 1.5f};
  ShapeDef capsule;
  capsule.geometry = CapsuleShape{{0.0f, -0.3f}, {0.0f, 0.3f}, 0.25f};
  capsuleBody.shapes.push_back(capsule);
  const auto capsuleId = world.createBody(capsuleBody);

  BodyDef polygonBody;
  polygonBody.type = BodyType::Dynamic;
  polygonBody.pose.position = {1.0f, 1.5f};
  ShapeDef polygon;
  polygon.geometry = PolygonShape{{{-0.3f, -0.3f}, {0.3f, -0.3f}, {0.3f, 0.3f},
                                   {-0.3f, 0.3f}}};
  polygonBody.shapes.push_back(polygon);
  const auto polygonId = world.createBody(polygonBody);

  bool sawContactBegin = false;
  for (int i = 0; i < 180; ++i) {
    world.step(1.0f / 60.0f);
    for (const auto& event : world.events()) {
      if (event.type != PhysicsEventType::ContactBegin) {
        continue;
      }
      sawContactBegin |=
          (event.bodyA == floorId || event.bodyB == floorId) &&
          (event.bodyA == capsuleId || event.bodyB == capsuleId ||
           event.bodyA == polygonId || event.bodyB == polygonId);
    }
  }
  check(sawContactBegin, "dynamic capsule/polygon should emit a begin-contact event with the floor");

  world.destroyBody(capsuleId);
  world.step(1.0f / 60.0f);
  bool sawContactEnd = false;
  for (const auto& event : world.events()) {
    sawContactEnd |= event.type == PhysicsEventType::ContactEnd &&
                     ((event.bodyA == floorId && event.bodyB == capsuleId) ||
                      (event.bodyA == capsuleId && event.bodyB == floorId));
  }
  check(sawContactEnd, "removing a contacting body should emit a contact-end event");

  BodyDef newBody;
  newBody.type = BodyType::Dynamic;
  ShapeDef box;
  box.geometry = BoxShape{{0.25f, 0.25f}};
  newBody.shapes.push_back(box);
  const auto boxId = world.createBody(newBody);
  check(world.isValid(boxId), "box shape should create a valid body");
}

void testShapeValidationAndWorldSettings() {
  PhysicsWorld2D world;
  check(world.gravity().y < 0.0f, "world should expose configured gravity");
  world.setGravity({0.0f, 0.0f});
  check(world.gravity().x == 0.0f && world.gravity().y == 0.0f,
        "world gravity should be configurable");

  BodyDef invalid;
  invalid.type = BodyType::Dynamic;
  ShapeDef badPolygon;
  badPolygon.geometry = PolygonShape{{{0.0f, 0.0f}, {1.0f, 1.0f}}};
  invalid.shapes.push_back(badPolygon);
  bool rejected = false;
  try {
    static_cast<void>(world.createBody(invalid));
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  check(rejected, "invalid polygons should fail before body creation");
}

}  // namespace

int main() {
  try {
    testPoseVelocityImpulseAndRemoval();
    testFixedStepCollisionAndDeterminism();
    testSensorContactAndQueries();
    testSupportedShapesAndContacts();
    testShapeValidationAndWorldSettings();
  } catch (const std::exception& error) {
    std::cerr << "physics2d test failed: " << error.what() << '\n';
    return 1;
  }
  std::cout << "physics2d tests passed\n";
  return 0;
}
