#pragma once

#include <wyrm/render3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace wyrm::examples {

struct CameraPose final {
  glm::vec3 position{};
  glm::vec3 target{};
  glm::vec3 up{0, 1, 0};
  float fovDeg = 34;
  float nearPlane = .1f;
  float farPlane = 100;
};

struct CameraKeyframe final {
  std::uint32_t frame = 0;
  CameraPose pose;
};

inline constexpr std::uint32_t kCameraPathFrameCount = 480;
inline constexpr std::uint32_t kCameraPathFps = 60;
inline constexpr std::uint32_t kDefaultRenderWidth = 1280;
inline constexpr std::uint32_t kDefaultRenderHeight = 720;

inline CameraPose cameraAt(std::string_view name, std::uint32_t frame = 0) {
  if (name == "hero") return {{3, 4.55f, 11}, {0, 2.64f, 0}, {0, 1, 0}, 34, .1f, 100};
  if (name == "detail") return {{5.f, 4.8f, 3.f}, {0, 3.4f, 0}, {0, 1, 0}, 22, .1f, 100};
  if (name == "ground") return {{6.5f, 1.75f, 6.f}, {0, 1.f, -2.8f}, {0, 1, 0}, 44, .1f, 100};
  if (name == "reverse") return {{6, 5, -9}, {0, 3.3f, 0}, {0, 1, 0}, 38, .1f, 100};
  if (name != "path") throw std::invalid_argument("unknown camera: " + std::string(name));
  if (frame >= kCameraPathFrameCount)
    throw std::invalid_argument("--frame must be in [0, 479] for the camera path");

  static const std::array<CameraKeyframe, 6> keys{{
      {0, {{3, 4.55f, 11}, {0, 2.64f, 0}, {0, 1, 0}, 34, .1f, 100}},
      {120, {{1.6f, 4.25f, 6.5f}, {0, 3.4f, 0}, {0, 1, 0}, 31, .1f, 100}},
      {240, {{0, 4.2f, 4.9f}, {0, 3.4f, 0}, {0, 1, 0}, 30, .1f, 100}},
      {360, {{-2.65f, 4.1f, 2.25f}, {0, 3.3f, 0}, {0, 1, 0}, 32, .1f, 100}},
      {410, {{-3.1f, 4.2f, .2f}, {0, 3.2478058762f, 0}, {0, 1, 0}, 33.4954879256f, .1f, 100}},
      {479, {{-6.2f, 4.5f, -1.5f}, {0, 3.2f, 0}, {0, 1, 0}, 35, .1f, 100}},
  }};
  const auto upper = std::upper_bound(keys.begin(), keys.end(), frame,
      [](std::uint32_t value, const CameraKeyframe& key) { return value < key.frame; });
  if (upper == keys.begin()) return upper->pose;
  if (upper == keys.end()) return keys.back().pose;
  const auto segment = static_cast<std::size_t>(upper - keys.begin() - 1);
  const auto& a = keys[segment];
  const auto& b = keys[segment + 1];
  const float span = float(b.frame - a.frame);
  const float t = float(frame - a.frame) / span;
  const float t2 = t * t;
  const float t3 = t2 * t;
  const float h00 = 2 * t3 - 3 * t2 + 1;
  const float h10 = t3 - 2 * t2 + t;
  const float h01 = -2 * t3 + 3 * t2;
  const float h11 = t3 - t2;
  const auto vectorTangent = [&](std::size_t index, auto component) {
    if (index == 0 || index + 1 == keys.size()) return glm::vec3(0);
    const auto& before = keys[index - 1];
    const auto& after = keys[index + 1];
    return (component(after.pose) - component(before.pose)) *
           (span / float(after.frame - before.frame));
  };
  const auto scalarTangent = [&](std::size_t index, auto component) {
    if (index == 0 || index + 1 == keys.size()) return 0.f;
    const auto& before = keys[index - 1];
    const auto& after = keys[index + 1];
    return (component(after.pose) - component(before.pose)) *
           (span / float(after.frame - before.frame));
  };
  const auto hermite = [&](float p0, float p1, float m0, float m1) {
    return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
  };
  const auto hermite3 = [&](glm::vec3 p0, glm::vec3 p1, glm::vec3 m0, glm::vec3 m1) {
    return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
  };
  CameraPose result;
  result.position = hermite3(a.pose.position, b.pose.position,
      vectorTangent(segment, [](const CameraPose& pose) { return pose.position; }),
      vectorTangent(segment + 1, [](const CameraPose& pose) { return pose.position; }));
  result.target = hermite3(a.pose.target, b.pose.target,
      vectorTangent(segment, [](const CameraPose& pose) { return pose.target; }),
      vectorTangent(segment + 1, [](const CameraPose& pose) { return pose.target; }));
  result.up = glm::normalize(glm::mix(a.pose.up, b.pose.up, t));
  result.fovDeg = hermite(a.pose.fovDeg, b.pose.fovDeg,
      scalarTangent(segment, [](const CameraPose& pose) { return pose.fovDeg; }),
      scalarTangent(segment + 1, [](const CameraPose& pose) { return pose.fovDeg; }));
  result.nearPlane = glm::mix(a.pose.nearPlane, b.pose.nearPlane, t);
  result.farPlane = glm::mix(a.pose.farPlane, b.pose.farPlane, t);
  return result;
}

inline void applyCamera(wyrm::Scene& scene, const CameraPose& pose) {
  scene.camera.position = pose.position;
  scene.camera.target = pose.target;
  scene.camera.up = pose.up;
  scene.camera.verticalFovRadians = glm::radians(pose.fovDeg);
  scene.camera.nearPlane = pose.nearPlane;
  scene.camera.farPlane = pose.farPlane;
}

}  // namespace wyrm::examples
