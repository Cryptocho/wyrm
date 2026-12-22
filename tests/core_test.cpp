#include <wyrm/core/extent.hpp>
#include <wyrm/core/fixed_step_clock.hpp>
#include <wyrm/core/geometry.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/core/transform.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void expect(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

bool near(float lhs, float rhs, float epsilon = 1.0e-5f) {
  return std::abs(lhs - rhs) <= epsilon;
}

bool near(const glm::vec3& lhs, const glm::vec3& rhs, float epsilon = 1.0e-5f) {
  return near(lhs.x, rhs.x, epsilon) && near(lhs.y, rhs.y, epsilon) && near(lhs.z, rhs.z, epsilon);
}

bool near(const glm::vec2& lhs, const glm::vec2& rhs, float epsilon = 1.0e-5f) {
  return near(lhs.x, rhs.x, epsilon) && near(lhs.y, rhs.y, epsilon);
}

void testTransform() {
  using namespace wyrm::core;

  const Transform identity;
  expect(near(identity.forward(), {0.0f, 0.0f, -1.0f}) && near(identity.right(), {1.0f, 0.0f, 0.0f}) &&
             near(identity.up(), {0.0f, 1.0f, 0.0f}),
         "identity transform basis vectors were incorrect");

  Transform parent;
  parent.position = {1.0f, 2.0f, 3.0f};
  parent.rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3{0.0f, 0.0f, 1.0f});
  parent.scale = {2.0f, 2.0f, 2.0f};
  const auto rotated = parent.toMatrix() * glm::vec4{1.0f, 0.0f, 0.0f, 1.0f};
  expect(near(glm::vec3{rotated}, {1.0f, 4.0f, 3.0f}), "transform matrix order was not translate-rotate-scale");

  Transform local;
  local.position = {1.0f, 0.0f, 0.0f};
  local.scale = {0.5f, 3.0f, 1.0f};
  const Transform combined = Transform::compose(parent, local);
  expect(near(combined.position, {1.0f, 4.0f, 3.0f}) && near(combined.scale, {1.0f, 6.0f, 2.0f}),
         "transform composition did not apply parent rotation/scale");
}

void testGeometry() {
  using namespace wyrm::core;

  const Ray down{{0.0f, 2.0f, 0.0f}, {0.0f, -2.0f, 0.0f}};
  const auto planeHit = rayIntersectPlane(down, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
  expect(planeHit && near(*planeHit, 1.0f), "ray-plane intersection distance was incorrect");
  expect(!rayIntersectPlane({{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
                            {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}),
         "parallel ray intersected a plane");
  expect(!rayIntersectPlane({{0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
                            {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}),
         "ray hit a plane behind its origin");

  const Aabb box{{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
  const auto boxHit = rayIntersectAabb({{-3.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}}, box);
  expect(boxHit && near(*boxHit, 1.0f), "ray-AABB intersection failed for parallel slab axes");
  const auto insideBoxHit = rayIntersectAabb({{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}, box);
  expect(insideBoxHit && near(*insideBoxHit, 1.0f), "ray-AABB intersection failed for an inside origin");
  const auto boundaryBoxHit = rayIntersectAabb({{1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}}, box);
  expect(boundaryBoxHit && near(*boundaryBoxHit, 0.0f), "ray-AABB intersection failed for a boundary origin");
  expect(!rayIntersectAabb({{-2.0f, 2.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}, box),
         "parallel ray outside an AABB slab intersected");
  expect(!rayIntersectAabb({{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}}, box),
         "zero-direction ray intersected an AABB");

  const auto sphereHit = rayIntersectSphere({{0.0f, 0.0f, -3.0f}, {0.0f, 0.0f, 2.0f}}, {{}, 1.0f});
  const auto insideSphereHit = rayIntersectSphere({{}, {1.0f, 0.0f, 0.0f}}, {{}, 1.0f});
  expect(sphereHit && near(*sphereHit, 1.0f) && insideSphereHit && near(*insideSphereHit, 1.0f),
         "ray-sphere intersection failed for exterior or interior origin");
  expect(!rayIntersectSphere({{0.0f, 0.0f, -3.0f}, {0.0f, 1.0f, 0.0f}}, {{}, 1.0f}),
         "missed ray intersected a sphere");

  expect(aabbIntersects(box, {{1.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 1.0f}}),
         "touching AABBs did not intersect");
  expect(!aabbIntersects(box, {{2.0f, 2.0f, 2.0f}, {3.0f, 3.0f, 3.0f}}),
         "separated AABBs intersected");
  expect(!aabbIntersects({{1.0f, 0.0f, 0.0f}, {-1.0f, 1.0f, 1.0f}}, box),
         "invalid AABB intersected");
  expect(circleIntersects({{0.0f, 0.0f}, 1.0f}, {{2.0f, 0.0f}, 1.0f}),
         "touching circles did not intersect");
  expect(!circleIntersects({{0.0f, 0.0f}, 1.0f}, {{3.0f, 0.0f}, 1.0f}) &&
             !circleIntersects({{0.0f, 0.0f}, -1.0f}, {{0.0f, 0.0f}, 1.0f}),
         "separated or invalid circles intersected");

  const Rect2D rect{10.0f, 20.0f, 30.0f, 40.0f};
  expect(pointInRect({10.0f, 20.0f}, rect) && pointInRect({39.0f, 59.0f}, rect) &&
             !pointInRect({40.0f, 60.0f}, rect) && !pointInRect({9.0f, 20.0f}, rect),
         "screen-space rectangle containment did not use top-left half-open bounds");
}

void testInputState() {
  using namespace wyrm::core;

  InputState input;
  input.setKey(Key::A, true);
  input.beginStep();
  expect(input.keyDown(Key::A) && input.keyPressed(Key::A) && !input.keyReleased(Key::A),
         "key down edge was not exposed on the next step");
  input.beginStep();
  expect(input.keyDown(Key::A) && !input.keyPressed(Key::A) && !input.keyReleased(Key::A),
         "held key state or edge consumption was incorrect");

  input.setKey(Key::B, true);
  input.setKey(Key::B, false);
  input.setMouseButton(MouseButton::Left, true);
  input.setMouseButton(MouseButton::Left, false);
  input.setMousePosition({12.0f, 34.0f});
  input.addMouseDelta({2.0f, 3.0f});
  input.addMouseDelta({-0.5f, 1.0f});
  input.addScroll({1.0f, 2.0f});
  input.addScroll({0.0f, -0.5f});
  input.pushText(U'你');
  input.pushText(std::string_view{"!"});
  input.beginStep();

  expect(!input.keyDown(Key::B) && input.keyPressed(Key::B) && input.keyReleased(Key::B),
         "key press and release between steps were lost");
  expect(!input.mouseDown(MouseButton::Left) && input.mousePressed(MouseButton::Left) &&
             input.mouseReleased(MouseButton::Left),
         "mouse tap between steps was lost");
  expect(near(input.mousePosition(), {12.0f, 34.0f}) && near(input.mouseDelta(), {1.5f, 4.0f}) &&
             near(input.scrollDelta(), {1.0f, 1.5f}),
         "mouse position or accumulated transient input was incorrect");
  expect(input.textInput() == std::string{"\xe4\xbd\xa0!"}, "UTF-8 text input was not preserved");

  InputState pointerEvents;
  pointerEvents.setMousePosition({10.0f, 20.0f});
  pointerEvents.setMouseButton(MouseButton::Left, true);
  pointerEvents.setMousePosition({80.0f, 90.0f});
  pointerEvents.setMouseButton(MouseButton::Left, false);
  pointerEvents.setMousePosition({40.0f, 50.0f});
  pointerEvents.beginStep();
  expect(near(pointerEvents.mousePressPosition(MouseButton::Left), {10.0f, 20.0f}) &&
             near(pointerEvents.mouseReleasePosition(MouseButton::Left), {80.0f, 90.0f}) &&
             near(pointerEvents.mousePosition(), {40.0f, 50.0f}),
         "mouse edge positions did not preserve press/release locations independently from the final pointer position");
  pointerEvents.beginStep();
  expect(!pointerEvents.mousePressed(MouseButton::Left) &&
             !pointerEvents.mouseReleased(MouseButton::Left) &&
             near(pointerEvents.mousePressPosition(MouseButton::Left), {}) &&
             near(pointerEvents.mouseReleasePosition(MouseButton::Left), {}),
         "mouse edge positions repeated after their edges were consumed");

  input.beginStep();
  expect(!input.keyPressed(Key::B) && !input.keyReleased(Key::B) && !input.mousePressed(MouseButton::Left) &&
             !input.mouseReleased(MouseButton::Left) && near(input.mouseDelta(), {}) && near(input.scrollDelta(), {}) &&
             input.textInput().empty(),
         "edge, delta, or text input repeated on a catch-up step");
  expect(input.keyDown(Key::A), "held key did not persist across catch-up steps");

  input.setMouseButton(MouseButton::Right, true);
  input.setKey(Key::A, false);
  input.reset();
  expect(!input.keyDown(Key::A) && !input.keyPressed(Key::A) && !input.mouseDown(MouseButton::Right) &&
             near(input.mousePosition(), {}) && near(input.mouseDelta(), {}) && input.textInput().empty(),
         "input reset did not clear held and pending state");
  input.beginStep();
  expect(!input.keyReleased(Key::A) && !input.mousePressed(MouseButton::Right),
         "input reset left stale edge events");
  expect(!input.keyDown(static_cast<Key>(Key::Count)) &&
             !input.mouseDown(static_cast<MouseButton>(MouseButton::Count)),
         "invalid input enum values were accepted");

  InputState chords;
  chords.setKey(Key::LeftControl, true);
  chords.setKey(Key::V, true);
  chords.setKey(Key::LeftControl, false);
  chords.setKey(Key::V, false);
  chords.setKey(Key::RightShift, true);
  chords.setKey(Key::LeftAlt, true);
  chords.setKey(Key::RightSuper, true);
  chords.setKey(Key::V, true);
  chords.setKey(Key::RightShift, false);
  chords.setKey(Key::LeftAlt, false);
  chords.setKey(Key::RightSuper, false);
  chords.setKey(Key::V, false);
  chords.setKey(Key::V, true, Modifier::Control | Modifier::Alt);
  chords.setKey(Key::V, false, Modifier::None);
  chords.beginStep();
  expect(chords.keyPressed(Key::V) &&
             chords.keyPressed(Key::V, Modifier::Control) &&
             chords.keyPressed(Key::V, Modifier::Shift | Modifier::Alt | Modifier::Super) &&
             chords.keyPressed(Key::V, Modifier::Control | Modifier::Alt) &&
             !chords.keyPressed(Key::V, Modifier::None) &&
             !chords.keyPressed(Key::V, Modifier::Alt),
         "key presses did not preserve exact modifier combinations across same-step taps");
  chords.beginStep();
  expect(!chords.keyPressed(Key::V, Modifier::Control) &&
             !chords.keyPressed(Key::V, Modifier::Shift | Modifier::Alt | Modifier::Super),
         "modifier-aware key presses repeated on the next step");

  InputState releasedControl;
  releasedControl.setKey(Key::LeftControl, true);
  releasedControl.setKey(Key::LeftControl, false);
  releasedControl.setKey(Key::V, true);
  releasedControl.beginStep();
  expect(releasedControl.keyPressed(Key::V, Modifier::None) &&
             !releasedControl.keyPressed(Key::V, Modifier::Control),
         "releasing Ctrl before V incorrectly registered Ctrl+V");

  InputState cancelled;
  cancelled.setKey(Key::A, true);
  cancelled.setMouseButton(MouseButton::Left, true);
  cancelled.beginStep();
  cancelled.addMouseDelta({4.0f, 2.0f});
  cancelled.pushText("stale");
  cancelled.cancel();
  cancelled.setKey(Key::B, true);
  cancelled.setMouseButton(MouseButton::Right, true);
  cancelled.addMouseDelta({1.0f, 3.0f});
  cancelled.pushText("new");
  cancelled.beginStep();
  expect(cancelled.cancelled() && !cancelled.keyDown(Key::A) && !cancelled.keyPressed(Key::A) &&
             !cancelled.keyReleased(Key::A) && !cancelled.mouseDown(MouseButton::Left) &&
             !cancelled.mousePressed(MouseButton::Left) && cancelled.keyDown(Key::B) &&
             cancelled.keyPressed(Key::B) && cancelled.mouseDown(MouseButton::Right) &&
             near(cancelled.mouseDelta(), {1.0f, 3.0f}) && cancelled.textInput() == "new",
         "cancellation did not clear prior held input while preserving subsequent input");
  cancelled.beginStep();
  expect(!cancelled.cancelled() && cancelled.keyDown(Key::B),
         "cancellation was not delivered for exactly one simulation step");
  cancelled.cancel();
  cancelled.reset();
  cancelled.beginStep();
  expect(!cancelled.cancelled(), "reset did not clear a queued cancellation");

  InputState composition;
  composition.setPreedit(U"A你B", 2);
  expect(composition.preeditText().empty() && !composition.preeditChanged(),
         "scripted preedit changed before the next simulation step");
  composition.beginStep();
  expect(composition.preeditText() == "A\xe4\xbd\xa0" "B" && composition.preeditCaret() == 4 &&
             composition.preeditChanged(),
         "preedit text or codepoint-to-UTF-8 caret conversion was incorrect");
  composition.beginStep();
  expect(composition.preeditText() == "A\xe4\xbd\xa0" "B" && composition.preeditCaret() == 4 &&
             !composition.preeditChanged(),
         "preedit composition did not persist independently of its changed pulse");
  composition.setPreedit({}, 0);
  composition.beginStep();
  expect(composition.preeditText().empty() && composition.preeditCaret() == 0 &&
             composition.preeditChanged(),
         "empty preedit update did not clear the composition");
  composition.setPreedit(U"候補", 2);
  composition.beginStep();
  composition.cancel();
  composition.beginStep();
  expect(composition.cancelled() && composition.preeditText().empty() &&
             composition.preeditCaret() == 0 && composition.preeditChanged(),
         "input cancellation did not clear preedit composition");
}

}  // namespace

int main() {
  using namespace std::chrono_literals;

  try {
    const wyrm::core::Extent2D extent{64, 64};
    if (extent.empty()) {
      throw std::runtime_error("nonzero extent reported empty");
    }

    wyrm::core::FixedStepClock clock{10ms};
    const auto first = clock.advance();
    const auto second = clock.advance();
    if (first.frameIndex != 1 || first.delta != 10ms || first.elapsed != 10ms || second.frameIndex != 2 ||
        second.delta != 10ms || second.elapsed != 20ms || clock.frameIndex() != 2) {
      throw std::runtime_error("fixed-step clock did not advance deterministically");
    }

    clock.reset();
    const auto afterReset = clock.advance();
    if (afterReset.frameIndex != 1 || afterReset.elapsed != 10ms) {
      throw std::runtime_error("fixed-step clock reset failed");
    }

    bool rejectedZeroStep = false;
    try {
      wyrm::core::FixedStepClock invalid{0ns};
      static_cast<void>(invalid);
    } catch (const std::invalid_argument&) {
      rejectedZeroStep = true;
    }
    if (!rejectedZeroStep) {
      throw std::runtime_error("fixed-step clock accepted a zero duration");
    }

    testTransform();
    testGeometry();
    testInputState();

    std::cout << "Core deterministic clock, transform, geometry, and input checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Core test failed: " << error.what() << '\n';
    return 1;
  }
}
