#include <wyrm/render3d.hpp>

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace wyrm::render3d;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

bool near(float actual, float expected, float tolerance = 1.0e-4f) {
  return std::abs(actual - expected) <= tolerance;
}

bool finite(glm::vec2 value) {
  return std::isfinite(value.x) && std::isfinite(value.y);
}

template <typename Function>
void requireInvalidArgument(Function&& function, std::string_view message) {
  bool rejected = false;
  try {
    function();
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, message);
}

void testCenterAndClipVisibility() {
  Camera camera{.position = {0, 0, 0}, .target = {0, 0, -1},
                .verticalFovRadians = glm::half_pi<float>(), .nearPlane = 0.5f, .farPlane = 20.0f};
  constexpr wyrm::core::Extent2D viewport{640, 480};

  const ProjectedPoint center = camera.worldToScreen({0, 0, -2}, viewport);
  require(center.visible && near(center.pixelPosition.x, 320.0f) &&
              near(center.pixelPosition.y, 240.0f) && near(center.forwardDepth, 2.0f),
          "a centered in-range point must map to the viewport center");

  require(camera.worldToScreen({0, 0, -0.5f}, viewport).visible,
          "the near clip plane must be included");
  require(camera.worldToScreen({0, 0, -20.0f}, viewport).visible,
          "the far clip plane must be included");
  require(!camera.worldToScreen({0, 0, -0.25f}, viewport).visible,
          "points before the near clip plane must not be visible");
  require(!camera.worldToScreen({0, 0, -20.1f}, viewport).visible,
          "points beyond the far clip plane must not be visible");

  Camera longRange{.position = {0, 0, 0}, .target = {0, 0, -1},
                   .nearPlane = 0.5f, .farPlane = 32000.0f};
  require(longRange.worldToScreen({0, 0, -32000.0f}, viewport).visible,
          "the 32000-unit far plane must be included");
  require(!longRange.worldToScreen({0, 0, -32004.0f}, viewport).visible,
          "a point four units beyond a long far plane must be rejected");

  const ProjectedPoint offscreen = camera.worldToScreen({10, 0, -5}, viewport);
  require(!offscreen.visible && offscreen.pixelPosition.x > static_cast<float>(viewport.width),
          "points outside the viewport must retain their off-screen projection");
}

void testOffAxisRolledCameraRoundTrip() {
  Camera camera{.position = {3.0f, -2.0f, 5.0f},
                .target = {-1.0f, 1.0f, -3.0f},
                .verticalFovRadians = glm::radians(63.0f),
                .nearPlane = 0.2f,
                .farPlane = 80.0f};
  const glm::vec3 forward = glm::normalize(camera.target - camera.position);
  const glm::vec3 referenceUp{0.0f, 1.0f, 0.0f};
  const glm::vec3 right = glm::normalize(glm::cross(forward, referenceUp));
  const glm::vec3 unrolledUp = glm::cross(right, forward);
  constexpr float roll = 0.57f;
  camera.up = unrolledUp * std::cos(roll) + right * std::sin(roll);
  constexpr wyrm::core::Extent2D viewport{997, 431};

  const glm::vec3 point = camera.position + forward * 13.0f + right * 2.5f + camera.up * 1.3f;
  const ProjectedPoint projected = camera.worldToScreen(point, viewport);
  require(projected.visible && projected.pixelPosition.x > static_cast<float>(viewport.width) * 0.5f &&
              projected.pixelPosition.y < static_cast<float>(viewport.height) * 0.5f,
          "an off-axis point must respect camera roll and the arbitrary viewport aspect");
  require(near(projected.forwardDepth, glm::dot(point - camera.position, forward), 2.0e-4f),
          "forwardDepth must be signed distance along the camera look direction");

  const wyrm::core::Ray projectedRay = camera.screenPointToRay(projected.pixelPosition, viewport);
  const glm::vec3 towardPoint = glm::normalize(point - camera.position);
  require(glm::dot(projectedRay.direction, towardPoint) > 0.99999f,
          "worldToScreen and screenPointToRay must round-trip for a rolled camera");

  const glm::vec2 sourcePixel{viewport.width * 0.23f, viewport.height * 0.71f};
  const wyrm::core::Ray sourceRay = camera.screenPointToRay(sourcePixel, viewport);
  const ProjectedPoint roundTrip = camera.worldToScreen(sourceRay.origin + sourceRay.direction * 20.0f,
                                                         viewport);
  require(roundTrip.visible && near(roundTrip.pixelPosition.x, sourcePixel.x, 2.0e-3f) &&
              near(roundTrip.pixelPosition.y, sourcePixel.y, 2.0e-3f),
          "arbitrary viewport-local pixels must round-trip through a world ray");
}

void testBackwardAndCameraPlaneBearings() {
  Camera camera{.position = {0, 0, 0}, .target = {0, 0, -1},
                .verticalFovRadians = glm::half_pi<float>()};
  constexpr wyrm::core::Extent2D viewport{800, 500};

  const ProjectedPoint behind = camera.worldToScreen({2, 1, 3}, viewport);
  require(!behind.visible && near(behind.forwardDepth, -3.0f) && finite(behind.pixelPosition) &&
              behind.pixelPosition.x > 400.0f && behind.pixelPosition.y < 250.0f,
          "a backward point must keep signed depth and its camera-space right/above bearing");

  const ProjectedPoint plane = camera.worldToScreen({1, 0, 0}, viewport);
  require(!plane.visible && near(plane.forwardDepth, 0.0f) && finite(plane.pixelPosition) &&
              plane.pixelPosition.x > static_cast<float>(viewport.width),
          "a camera-plane point must retain a finite off-screen bearing");

  const ProjectedPoint cameraPosition = camera.worldToScreen(camera.position, viewport);
  require(!cameraPosition.visible && near(cameraPosition.forwardDepth, 0.0f) &&
              finite(cameraPosition.pixelPosition),
          "the camera position must produce a finite non-visible projection");
}

void testInvalidInputs() {
  Camera camera{.position = {0, 0, 0}, .target = {0, 0, -1}};
  requireInvalidArgument([&] { (void)camera.worldToScreen({0, 0, -1}, {0, 10}); },
                         "an empty viewport must be rejected");
  requireInvalidArgument(
      [&] { (void)camera.worldToScreen({std::numeric_limits<float>::infinity(), 0, -1}, {10, 10}); },
      "a non-finite world position must be rejected");

  camera.verticalFovRadians = 0.0f;
  requireInvalidArgument([&] { (void)camera.worldToScreen({0, 0, -1}, {10, 10}); },
                         "invalid camera projection parameters must be rejected");
}

}  // namespace

int main() {
  try {
    testCenterAndClipVisibility();
    testOffAxisRolledCameraRoundTrip();
    testBackwardAndCameraPlaneBearings();
    testInvalidInputs();
    std::cout << "Camera projection checks passed\n";
  } catch (const std::exception& exception) {
    std::cerr << "Camera projection check failed: " << exception.what() << '\n';
    return 1;
  }
  return 0;
}
