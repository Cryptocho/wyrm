#include "bell_view.hpp"

#include <wyrm/render3d/primitives.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace bell {
namespace {

using namespace wyrm::render3d;
using glm::mat4;
using glm::vec2;
using glm::vec3;
using glm::vec4;
using wyrm::render2d::Color;
using wyrm::render2d::Rect;
using wyrm::ui::Align;
using wyrm::ui::Axis;
using wyrm::ui::PanelStyle;

constexpr float tau = glm::two_pi<float>();
constexpr vec3 up{0, 1, 0};
constexpr Color gold{1.0f, 0.81f, 0.40f, 1};
constexpr Color ivory{1.0f, 0.97f, 0.85f, 1};
constexpr Color jade{0.48f, 1.0f, 0.86f, 1};
constexpr Color coral{1.0f, 0.37f, 0.28f, 1};
constexpr Color ink{0.035f, 0.12f, 0.16f, 0.91f};

wyrm::render2d::Texture wash(wyrm::graphics::Device& device) {
  std::array<wyrm::graphics::Pixel, 128> strip;
  for (std::size_t i = 0; i < strip.size(); ++i) {
    const auto alpha = 0.93f * (1 - glm::smoothstep(0.14f, 0.61f, float(i) / strip.size()));
    strip[i] = {6, 32, 45, static_cast<std::uint8_t>(255 * alpha)};
  }
  return {device, {128, 1}, strip, wyrm::render2d::TextureFilter::Linear};
}

mat4 at(vec3 position, vec3 size = vec3{1}, float yaw = 0) {
  return glm::scale(glm::rotate(glm::translate(mat4{1}, position), yaw, up), size);
}

Camera playCamera(wyrm::core::Extent2D extent) {
  Camera camera;
  camera.position = {0, 19, 27};
  camera.target = {0, 0, 0};
  // Fit the near corners of the court even if the window is tall.
  const float aspect = float(extent.width) / float(extent.height);
  camera.verticalFovRadians = 2 * std::atan(0.305f * std::max(1.0f, 1.74f / aspect));
  return camera;
}

Camera portrait(float aspect) {
  Camera camera;
  const vec3 right{0.896f, 0, -0.444f};
  camera.verticalFovRadians = 2 * std::atan(0.344f * std::max(1.0f, 1.48f / aspect));
  camera.target = vec3{0, 1.05f, 7} - right * (0.636f * std::max(1.48f, aspect));
  camera.position = camera.target + vec3{1.94f, 0.53f, 3.91f};
  return camera;
}

MeshData ring(float innerRadius, std::uint32_t segments = 80) {
  MeshData mesh;
  for (std::uint32_t i = 0; i <= segments; ++i) {
    const float angle = (tau / 80) * i;
    const vec3 radial{std::sin(angle), 0, std::cos(angle)};
    for (const float r : {innerRadius, 1.0f})
      mesh.vertices.push_back({radial * r, up, {}, {1, 0, 0, -1}});
    if (i == 0) continue;
    const auto k = 2 * i;
    mesh.indices.insert(mesh.indices.end(), {k - 2, k - 1, k + 1});
    if (innerRadius > 0) mesh.indices.insert(mesh.indices.end(), {k - 2, k + 1, k});
  }
  return mesh;
}

// Bake repeats of the same stone or inlay into one draw, not one draw per tile.
void append(MeshData& batch, const MeshData& mesh, const mat4& world) {
  const auto base = static_cast<std::uint32_t>(batch.vertices.size());
  const auto normals = glm::transpose(glm::inverse(glm::mat3(world)));
  for (auto v : mesh.vertices) {
    v.position = vec3(world * vec4(v.position, 1));
    v.normal = glm::normalize(normals * v.normal);
    v.tangent = vec4(glm::normalize(glm::mat3(world) * vec3(v.tangent)), v.tangent.w);
    batch.vertices.push_back(v);
  }
  for (auto i : mesh.indices) batch.indices.push_back(base + i);
}

// A crag with broken flanks, a sloping shoulder and a small, off-centre summit.
MeshData crag() {
  MeshData mesh;
  auto point = [](int side, int tier) {
    const float a = (tau / 7) * (side % 7);
    constexpr vec3 profile[]{{0.98f, -1.0f, 0}, {0.77f, -0.32f, 0.13f},
                             {0.39f, -0.09f, 0.04f}, {0.12f, 0, -0.10f}};
    const float r = profile[tier].x;
    return vec3{profile[tier].z + r * std::sin(a), profile[tier].y + r * 0.105f * std::sin(3 * a),
                r * std::cos(a)};
  };
  auto facet = [&](vec3 a, vec3 b, vec3 c) {
    const auto normal = glm::normalize(glm::cross(b - a, c - a));
    for (auto p : {a, b, c}) {
      mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size()));
      mesh.vertices.push_back({p, normal, {}, vec4(glm::normalize(b - a), 1)});
    }
  };
  for (int s = 0; s < 7; ++s) {
    for (int t = 0; t < 3; ++t) {
      facet(point(s, t), point(s + 1, t), point(s, t + 1));
      facet(point(s + 1, t), point(s + 1, t + 1), point(s, t + 1));
    }
    facet(point(s, 3), point(s + 1, 3), {-0.1f, 0.02f, 0});
  }
  return mesh;
}

}  // namespace

View::View(wyrm::graphics::Device& device, const std::filesystem::path& dataDir,
           wyrm::render2d::Font& font)
    : device_(device), renderer_(device), camera_(playCamera(device.extent())),
      font_(font), batch_(device), wash_(wash(device)), ui_(font), chinese_(font.hasGlyph(U'中')) {
  RenderSettings settings;
  settings.exposureEV = -0.33f;
  settings.bloomThreshold = 1.35f;
  settings.bloomIntensity = 0.12f;
  settings.aoRadius = 0.48f;
  settings.volumeDensity = 0.011f;
  settings.volumeSteps = 6;
  renderer_.setSettings(settings);
  scene_.sky.zenithColor = {0.044f, 0.25f, 0.46f};
  scene_.sky.horizonColor = {0.68f, 0.92f, 0.83f};
  scene_.sky.fogColor = {0.15f, 0.38f, 0.46f};
  scene_.sky.starDensity = 0;
  scene_.lighting.ambientColor = {0.032f, 0.049f, 0.085f};
  scene_.lighting.directional = {.direction = {0.83f, -1.0f, -0.49f},
      .color = {1, 0.81f, 0.59f}, .intensity = 4.3f, .shadowExtent = 18,
      .shadowFar = 55, .shadowMapSize = 2048};
  buildCourt(dataDir / "bell");
  fixedObjects_ = scene_.objects.size();
  scene_.objects.insert(scene_.objects.end(), runner_.objects.begin(), runner_.objects.end());
  hoop_ = renderer_.createMesh(ring(0.94f));
  band_ = renderer_.createMesh(ring(0.82f));
  wake_ = renderer_.createMesh(ring(0.59f));
  disc_ = renderer_.createMesh(ring(0));
  const auto petal = primitives::sphere(1, 5, 3);
  petal_ = renderer_.createMesh(petal);
  MeshData sparks;
  for (int i = 0; i < 14; ++i) {
    const float a = tau * i / 14;
    const vec3 p{1.54f * std::sin(a), 0.46f + 0.29f * std::sin(3 * a), 1.54f * std::cos(a)};
    append(sparks, petal, at(p, {0.063f, 0.13f, 0.063f}));
  }
  sparks_ = renderer_.createMesh(sparks);
  auto glow = [&](vec3 color, float opacity) {
    return renderer_.createMaterial({.baseColor = {color * 0.22f, opacity}, .emissive = color,
                                     .alphaMode = AlphaMode::Blend});
  };
  amber_ = glow({3.2f, 1.24f, 0.09f}, 0.79f);
  mint_ = glow({0.04f, 2.8f, 1.9f}, 0.69f);
  warning_ = glow({4.0f, 0.038f, 0.012f}, 0.97f);
  crimson_ = glow({0.53f, 0.003f, 0.019f}, 0.74f);
  shadow_ = glow({0, 0.009f, 0.019f}, 0.65f);
  haze_ = glow({0.17f, 0.47f, 0.43f}, 0.13f);
  blossom_ = renderer_.createMaterial({.baseColor = {1, 0.18f, 0.16f, 1},
                                        .emissive = {0.82f, 0.11f, 0.09f}});
}

void View::buildCourt(const std::filesystem::path& directory) {
  const State start;
  auto load = [&](const char* file) {
    return wyrm::assets::uploadModel(renderer_, wyrm::assets::loadGlb(directory / file));
  };
  auto plant = [&](const auto& prop, vec3 position, float scale = 1, float angle = 0) {
    const mat4 world = at(position, vec3(scale), angle);
    for (const auto& part : prop.objects)
      scene_.objects.push_back({part.mesh, part.material, world * part.transform});
  };
  runner_ = load("runner.glb");
  bell_ = load("bell.glb").objects;
  plant(load("gateway.glb"), start.gate);
  const auto tree = load("cedar.glb");
  const auto lantern = load("lantern.glb");
  const auto block = primitives::box(vec3(1));
  const auto line = ring(0.974f);
  MeshData basalt, slate, turquoise, walkway, brass, lacquer, moss, fern, relief;
  const auto tuft = primitives::sphere(1, 6, 4);
  auto garden = [&](vec3 p, float width) {
    for (int i = 0; i < 9; ++i) {
      const float a = 2.4f * i;
      const float r = 0.14f + 0.08f * std::cos(3 * a);
      vec3 offset{std::cos(a) * width, r * 0.28f, std::sin(a) * 0.25f};
      append(i % 3 == 0 ? fern : moss, tuft, at(p + offset, {r * 1.85f, r, r * 1.5f}, a));
    }
  };
  auto mount = [&](const MeshData& mesh, vec3 color, float metallic = 0) {
    scene_.objects.push_back({renderer_.createMesh(mesh), renderer_.createMaterial(
        {.baseColor = {color, 1}, .metallic = metallic, .roughness = 0.79f - metallic * 0.4f})});
  };
  append(basalt, block, at({0, -0.78f, -2}, {24.8f, 1.28f, 24.8f}));
  append(brass, block, at({0, -0.63f, -2}, {24.96f, 0.10f, 24.96f}));
  append(lacquer, block, at({0, -1.62f, -2}, {23.8f, 0.56f, 23.8f}));
  for (int z = -13; z < 10; z += 2) {
    for (int x = -11; x < 12; x += 2) {
      auto& tile = std::abs(x) == 1 || z == -3 ? walkway :
                   (x * z + 2 * x - 3 * z) % 7 == 0 ? turquoise : slate;
      append(tile, block, at({float(x), -0.105f, float(z)}, {1.966f, 0.21f, 1.966f}));
    }
  }
  const auto curl = ring(0.964f, 61);
  for (float side : {-1, 1}) {
    // Carved cloud bands run in from the two outer corners, away from the path.
    for (float z : {6.5f, -9.7f}) {
      for (int i = 0; i < 3; ++i) {
        const vec3 center{(4.64f + 1.86f * i) * side, 0.008f, z + (i == 1 ? -0.92f : 0.0f)};
        for (float r : {0.56f, 0.81f, 1.06f})
          append(relief, curl, at(center, {r, 1, r}, side > 0 ? 0.12f : 1.37f));
        append(turquoise, block, at(center, {0.39f, 0.018f, 0.39f}, tau / 8));
        append(brass, block, at(center, {0.15f, 0.024f, 0.15f}, tau / 8));
      }
      for (float h : {1.34f, 1.56f})
        append(relief, block, at({side * 6.49f, 0, z + h}, {5.75f, 0.018f, 0.043f}));
    }
    // The low stones follow the four static boxes in the Jolt court.
    for (float z : {1.4f, -9.3f}) {
      const vec3 base{10 * side, 0, z};
      append(basalt, block, at(base + up * 0.35f, {1.31f, 0.70f, 1.31f}));
      append(walkway, block, at(base + up * 0.13f, {1.44f, 0.26f, 1.44f}));
      append(lacquer, block, at(base + up * 0.53f, {1.35f, 0.09f, 1.35f}));
      append(turquoise, block, at(base + up * 0.74f, {1.44f, 0.20f, 1.44f}));
      append(brass, block, at(base + vec3{0, 0.51f, 0.68f}, {0.18f, 0.18f, 0.05f}, tau / 8));
      garden(base + vec3{0.17f * side, 0.80f, -0.26f}, 0.36f);
      garden(base + vec3{0.04f, 0, 0.66f}, 0.54f);
    }
    // Knee-high red rails flank the entrance without hiding the runner.
    append(lacquer, block, at({8.13f * side, 0.19f, 10.17f}, {7.62f, 0.14f, 0.21f}));
    for (float x : {4.46f, 8.08f, 11.8f}) {
      const vec3 p{x * side, 0, 10.17f};
      append(lacquer, block, at(p + up * 0.21f, {0.34f, 0.73f, 0.34f}));
      append(brass, block, at(p + up * 0.58f, {0.40f, 0.10f, 0.40f}));
      garden(p - up * 0.11f, 0.55f);
    }
    for (float x : {1.89f, 11.63f})
      append(brass, block, at({side * x, 0, -2}, {0.043f, 0.016f, 24}));
    for (float z : {-13.6f, -3.9f, -2.1f, 9.6f})
      append(brass, block, at({side * 6.83f, 0, z}, {9.4f, 0.014f, 0.04f}));
    for (int i = 0; i < 5; ++i) {
      append(walkway, block, at({0, -0.18f - i * 0.20f, side * (12.42f + 0.4f * i) - 2},
                                 {6.0f + i * 0.35f, 0.35f, 0.48f}));
      append(slate, block, at({side * (12.42f + 0.4f * i), -0.18f - i * 0.20f, 1},
                               {0.48f, 0.35f, 4.0f + i * 0.35f}));
    }
    for (float z : {-10.0f, -4.0f, 6.9f}) {
      const vec3 ledge{13.0f * side, -0.65f, z};
      append(basalt, block, at(ledge, {2.7f, 1.6f, 5.3f}));
      append(turquoise, block, at(ledge + up * 0.88f, {3.0f, 0.19f, 5.55f}));
      for (float h : {0.51f, 0.97f})
        append(lacquer, block, at({14.15f * side, h, z}, {0.16f, 0.14f, 5.56f}));
      for (float end : {-2.47f, 0.0f, 2.47f}) {
        append(lacquer, block, at({14.15f * side, 0.7f, z + end}, {0.32f, 1.33f, 0.32f}));
        append(brass, block, at({14.15f * side, 1.39f, z + end}, {0.39f, 0.13f, 0.39f}));
      }
      plant(tree, {13.46f * side, 0.3f, z}, z == -10 ? 1.43f : 0.99f, side + z);
      for (float offset : {-1.27f, 1.15f}) garden({12.87f * side, 0.30f, z + offset}, 0.84f);
    }
    for (float z : {-12.3f, -6.2f, 4.7f, 9.1f}) {
      const vec3 foot{11.97f * side, 0.32f, z};
      plant(lantern, foot, 1.35f);
      scene_.lighting.pointLights.push_back({foot + up, {1, 0.36f, 0.055f}, 14, 4, 0.81f});
    }
  }
  // Brass compass roses at the junction, spawn and three resonators.
  auto seal = [&](vec3 p, float size) {
    for (float r : {size * 0.77f, size})
      append(brass, line, at(p + up * 0.013f, {r, 1, r}));
    for (int i = 0; i < 12; ++i) {
      const float a = tau * i / 12;
      const auto offset = vec3{std::sin(a), 0, std::cos(a)} * (0.88f * size);
      const float d = (i % 3 == 0 ? 0.21f : 0.085f) * size;
      append(brass, block, at(p + offset, {d, 0.034f, d}, a + tau / 8));
    }
  };
  seal({0, 0, 1}, 2.65f);
  seal(start.hero, 1.57f);
  for (const auto p : start.bells) seal(p, 1.91f);
  mount(basalt, {0.023f, 0.057f, 0.092f});
  mount(slate, {0.047f, 0.143f, 0.17f});
  mount(turquoise, {0.055f, 0.19f, 0.19f});
  mount(walkway, {0.115f, 0.219f, 0.23f});
  mount(brass, {0.88f, 0.40f, 0.068f}, 0.52f);
  mount(lacquer, {0.55f, 0.043f, 0.019f});
  mount(relief, {0.026f, 0.082f, 0.11f});
  mount(moss, {0.027f, 0.23f, 0.12f});
  mount(fern, {0.19f, 0.43f, 0.09f});

  const auto peak = crag();
  const auto cloud = primitives::sphere(1, 12, 8);
  MeshData near, far, mist;
  for (int i = 0; i < 42; ++i) {
    const float a = tau * i / 42;
    const vec3 radial{std::sin(a), 0, std::cos(a)};
    const float height = std::sin(7 * a + 1.6f) * 4 + std::sin(12 * a) * 3;
    append(far, peak, at(radial * (43 + height) + up * (6 + height), {9, 33, 7}, a * 4));
    append(near, peak, at(radial * (25 + height * 0.4f) + up * (height - 2), {5, 18, 6}, a));
    for (float r : {21, 33})
      append(mist, cloud, at(radial * r + up * (-6 + height * 0.32f), {7, 2.1f, 4}, a));
  }
  mount(far, {0.11f, 0.35f, 0.43f});
  mount(near, {0.024f, 0.12f, 0.18f});
  mount(mist, {0.62f, 0.84f, 0.91f});
  bellLight_ = scene_.lighting.pointLights.size();
  for (auto p : start.bells)
    scene_.lighting.pointLights.push_back({p + vec3{0, 1.4f, 0.96f}, {1, 0.52f, 0.11f}, 6, 3.8f});
  scene_.lighting.pointLights.push_back({start.gate + up * 1.7f, {1, 0.38f, 0.04f}, 11, 5});
  scene_.lighting.pointLights.emplace_back();  // moving fox rim light
}

void View::actors(const State& state) {
  const bool playing = state.phase == Phase::Playing;
  const auto hero = playing ? state.hero : vec3{0, 0, 7};
  const float yaw = playing ? state.facing : -0.20f;
  auto& objects = scene_.objects;
  auto& debug = scene_.debugLines;
  debug.clear();
  objects.resize(fixedObjects_ + runner_.objects.size());
  // The original GLB's clips are Run, Idle, in that order.
  const auto pose = crossFadeAnimations(runner_.skeleton, runner_.animations.at(1), clock_,
                                        runner_.animations.at(0), state.runTime,
                                        playing ? stride_ : 0.0f, true, true);
  wyrm::assets::applyPose(runner_, pose, at(hero, vec3(1), yaw));
  for (std::size_t i = 0; i < runner_.objects.size(); ++i) {
    auto& draw = objects[fixedObjects_ + i];
    draw.transform = runner_.objects[i].transform;
    draw.joints.swap(runner_.objects[i].joints);
  }
  const bool dashing = playing && state.dashTimer > 0;
  scene_.lighting.pointLights.back() = {hero + vec3{1.15f, 1.87f, -0.83f},
      dashing ? vec3{0.03f, 1, 0.82f} : vec3{1, 0.55f, 0.18f}, dashing ? 15.0f : 5.0f, 3.5f};
  const vec3 foot{hero.x, 0.035f, hero.z};
  objects.push_back({disc_, shadow_, at(foot, {0.47f, 1, 0.34f}, yaw)});

  const float pulse = 0.5f + 0.5f * std::sin(4 * clock_);
  auto halo = [&](vec3 center, float radius, const MaterialHandle& light, const MeshHandle& shape) {
    objects.push_back({shape, light, at(center + up * 0.048f, {radius, 1, radius})});
  };
  for (std::size_t i = 0; i < state.bells.size(); ++i) {
    const vec3 p = state.bells[i];
    const vec3 delta = p - hero;
    // Fade the roof while it would hide the runner, including during a jump.
    const bool behind = playing && std::abs(delta.x) < 1.75f && delta.z > -0.55f && delta.z < 5;
    for (const auto& part : bell_)
      objects.push_back({part.mesh, behind ? haze_ : part.material, at(p) * part.transform});
    const bool rung = state.rung[i];
    auto& light = scene_.lighting.pointLights[bellLight_ + i];
    light.color = rung ? vec3{0.03f, 1, 0.82f} : vec3{1, 0.52f, 0.11f};
    light.intensity = rung ? 21 + 8 * pulse : 6;
    light.glowRadius = rung ? 1.35f : 0;
    halo(p, 1.64f + (rung ? 0 : pulse * 0.15f), rung ? mint_ : amber_, rung ? band_ : hoop_);
    if (rung && !behind)
      objects.push_back({sparks_, mint_, at(p, {1, 1 + pulse, 1}, clock_)});
    if (playing && !rung)
      objects.push_back({petal_, amber_, at(p + up * (3.37f + pulse * 0.22f),
                                            {0.21f, 0.37f, 0.21f}, clock_)});
  }
  if (std::ranges::all_of(state.rung, [](bool b) { return b; })) {
    halo(state.gate, 1.84f, mint_, band_);
    halo(state.gate + up * (2.1f * glm::fract(clock_)), 1.35f, amber_, hoop_);
  }
  if (playing) {
    halo(foot, 0.83f, shadow_, wake_);
    halo(foot + up * 0.018f, 0.75f, state.hitFlash > 0 ? warning_ : mint_, band_);
    if (state.invulnerability > 0) {
      const float shield = std::clamp(state.invulnerability * 6, 0.1f, 1.0f);
      objects.push_back({sparks_, amber_, at(hero, {0.57f, shield, 0.57f}, clock_ * 4)});
      halo(hero + up * 0.16f, 0.90f + pulse * 0.08f, amber_, hoop_);
    }
    halo(state.aim, 0.38f, state.dashCooldown > 0 ? haze_ : mint_, band_);
    for (const auto& echo : state.echoes) {
      // The leading edge is half a metre ahead of the simulated wave centre.
      const float r = echo.radius + 0.48f;
      halo(echo.center + up * 0.06f, r, crimson_, r < 3.5f ? wake_ : band_);
      halo(echo.center + up * 0.13f, r, warning_, r < 2.5f ? band_ : hoop_);
      if (r > 1.2f)
        halo(echo.center + up * 0.06f, r - 0.90f, crimson_, hoop_);
    }
    if (dashing) {
      const auto trail = at(hero, vec3(1), yaw);
      for (float x : {-0.24f, 0.0f, 0.24f})
        objects.push_back({petal_, mint_, trail * at({x, 0.57f + x, -1.18f},
                                                     {0.063f, 0.074f, 1.55f - std::abs(x)})});
    }
    if (state.debug) {
      debug.addWireBox({{-12, 0, -14}, {12, 0.1f, 10}}, {0.4f, 1, 0.6f, 1});
      debug.addAxes(at(hero), 1.35f, DebugLineDepth::Overlay);
      debug.addLine(hero + up, state.aim, {1, 1, 1, 1}, DebugLineDepth::Overlay);
      for (auto p : state.bells) debug.addWireSphere(p, 2, {1, 0.65f, 0.06f, 1});
      debug.addWireSphere(state.gate, 2, {0, 1, 1, 1});
    }
  }
  // Wind carries the same scatter of petals through both camera cuts.
  for (int i = 0; i < 48; ++i) {
    const float t = clock_ + i * 1.231f;
    const float x = 28 * glm::fract(t * 0.068f) - 14;
    const float y = 5 * glm::fract(-t * 0.129f) + 0.13f;
    const float z = 21 * glm::fract(i * 0.618f) - 13;
    objects.push_back({petal_, blossom_, at({x, y, z}, {0.106f, 0.039f, 0.061f}, t * 3)});
  }
}

void View::layout(const State& state, const wyrm::core::InputState& input, float dt) {
  layoutPhase_ = state.phase;
  const auto extent = device_.extent();
  viewport_ = {float(extent.width), float(extent.height)};
  const float s = scale_ = std::min(viewport_.x / 1280, viewport_.y / 720);
  const bool playing = state.phase == Phase::Playing;
  const bool title = state.phase == Phase::Title;
  const bool won = state.phase == Phase::Won;
  const auto count = std::ranges::count(state.rung, true);
  const auto bells = std::to_string(count) + " / 3";
  const int left = static_cast<int>(std::ceil(state.remaining));
  const auto time = std::to_string(left / 60) + ":" + (left % 60 < 10 ? "0" : "") +
                    std::to_string(left % 60);

  auto text = [&](std::string_view value, float height, Color color) {
    ui_.text(value, {.size = {Axis::fit(), Axis::fit()}, .color = color,
                     .fontSize = height * s * (chinese_ ? 1.0f : 0.58f),
                     .align = Align::Center, .wrap = false});
  };
  auto slot = [&](const char* id, float w, float h) {
    ui_.panel(id, {.size = {Axis::fixed(w * s), Axis::fixed(h * s)}});
    ui_.endPanel();
  };
  PanelStyle root;
  if (playing) {
    root.padding = {24 * s, 20 * s, 24 * s, 13 * s};
    root.alignX = Align::Center;
  } else {
    root.padding.top = viewport_.y * 0.69f - 354 * s;
  }
  ui_.begin(input, viewport_, dt, root);
  if (!playing) {
    ui_.panel("menu", {.size = {Axis::fixed(viewport_.x * 0.48f), Axis::grow()},
                       .alignX = Align::Center});
    ui_.panel("mast", {.size = {Axis::grow(), Axis::fixed(322 * s)}, .alignX = Align::Center});
    if (title && chinese_) {
      slot("mark", 410, 149);
    } else {
      ui_.panel("headline", {.size = {Axis::grow(), Axis::fixed(149 * s)},
                             .alignX = Align::Center, .alignY = Align::Center});
      if (title) text("BELLRUNNER", 81, ivory);
      else if (won) text(chinese_ ? "钟鸣云开" : "VICTORY", 105, ivory);
      else text(chinese_ ? "余音未尽" : "TRY AGAIN", 97, ivory);
      ui_.endPanel();
    }
    text(title ? (chinese_ ? "B E L L R U N N E R" : "VALLEY OF CHIMES")
               : (won ? "V I C T O R Y" : "D E F E A T"), 38, gold);
    slot("gap", 1, 32);
    if (title) {
      text(chinese_ ? "碰响三口钟，奔向朱红山门" : "Ring 3 bells. Reach the gate.", 32, ivory);
      text(chinese_ ? "跳过红色回声，守住三颗心" : "Jump the red shockwaves!", 27, jade);
    } else {
      text((chinese_ ? "鸣钟   " : "BELLS  ") + bells + "      " + time, 34, ivory);
      if (won) text(chinese_ ? "山门已开，风送归途" : "The way home is open.", 27, jade);
      else if (state.health == 0) text(chinese_ ? "被回声追上了" : "Caught in the echoes", 27, coral);
      else text(chinese_ ? "时间到了" : "Time ran out", 27, coral);
    }
    ui_.endPanel();
    wyrm::ui::ButtonStyle button;
    button.size = {Axis::fixed(302 * s), Axis::fixed(64 * s)};
    button.background = gold;
    button.hoverBackground = ivory;
    button.pressedBackground = {1, 0.56f, 0.23f, 1};
    button.textColor = ink;
    button.fontSize = (chinese_ ? 34 : 19) * s;
    const auto label = title ? (chinese_ ? "启程    ENTER" : "PLAY  ENTER")
                             : (chinese_ ? "再来    ENTER" : "RETRY ENTER");
    const float width = font_.measureText(label, button.fontSize / font_.lineHeight()).x;
    const float inset = std::max(0.0f, (302 * s - width) / 2 - 2);
    button.padding = {inset, 0, inset, 0};
    ui_.button("play", label, button);
    slot("breath", 1, 36);
    text(chinese_ ? "WASD 移动     空格 跳跃     左键 冲刺"
                  : "WASD: move  Space: jump  Click: dash", 23, ivory);
    ui_.endPanel();
  } else {
    PanelStyle strip;
    strip.size.height = Axis::fixed(53 * s);
    strip.direction = wyrm::ui::Direction::Row;
    strip.alignX = strip.alignY = Align::Center;
    strip.background = ink;
    strip.gap = 13 * s;
    strip.padding = {20 * s, 0, 20 * s, 0};
    ui_.panel("hud", {.size = {Axis::grow(), Axis::fit()}, .direction = wyrm::ui::Direction::Row});
    ui_.panel("runner", strip);
    slot("health", 94, 28);
    text(chinese_ ? "冲刺" : "DASH", 28, jade);
    slot("dash", 95, 10);
    ui_.endPanel();
    ui_.panel("sky", {.size = {Axis::grow(), Axis::fit()}});
    ui_.endPanel();
    ui_.panel("progress", strip);
    text(chinese_ ? "鸣钟  BELLS" : "BELLS", 25, gold);
    text(bells, 34, gold);
    text(time, 36, left < 11 ? coral : ivory);
    ui_.endPanel();
    ui_.endPanel();
    ui_.panel("court", {.size = {Axis::grow(), Axis::grow()}});
    ui_.endPanel();
    strip.size.height = Axis::fixed(38 * s);
    ui_.panel("controls", strip);
    text(count == 3 ? (chinese_ ? "冲向红门" : "Reach the gate!")
                    : (chinese_ ? "跳过回声，碰响三钟" : "Dodge echoes. Ring 3 bells."), 24, gold);
    text(chinese_ ? "WASD 移动    空格 跳跃    左键 冲刺    Tab 锁定    R 重来"
                  : "WASD move  Space jump  Click dash  Tab lock  R retry", 22, ivory);
    text(state.debug ? "G: ON" : (chinese_ ? "G 线框" : "G wire"), 22, jade);
    ui_.endPanel();
  }
  ui_.finish();
}

namespace {

// Tapered brush strokes at display resolution rather than scaling a 24px atlas glyph.
void wordmark(wyrm::render2d::SpriteBatch& batch, Rect r) {
  struct Stroke { float x, y, u, v, start, end; };
  constexpr Stroke strokes[]{
      // 钟
      {22,5, 1,39, 14,1}, {14,22, 41,16, 7,11}, {9,40, 37,34, 6,10},
      {1,59, 41,51, 7,10}, {24,37, 20,89, 11,12}, {16,90, 41,70, 10,2},
      {45,28, 47,65, 11,8}, {44,30, 92,23, 7,10}, {90,20, 86,60, 12,8},
      {43,61, 90,54, 7,9}, {69,3, 65,100, 14,7},
      // 鸣
      {111,29, 112,73, 10,8}, {111,31, 136,26, 7,9}, {134,23, 132,69, 10,9},
      {110,67, 135,64, 8,8}, {171,0, 156,18, 13,3}, {148,19, 147,60, 10,11},
      {147,21, 192,15, 7,10}, {190,13, 184,46, 11,9}, {187,44, 173,37, 9,1},
      {158,28, 173,38, 8,4}, {143,59, 201,54, 8,10}, {198,51, 191,91, 12,7},
      {191,88, 184,97, 9,9}, {187,95, 167,85, 9,1}, {135,79, 181,73, 6,10},
      // 谷
      {246,6, 217,30, 13,1}, {275,3, 304,25, 5,13}, {263,22, 209,66, 14,1},
      {259,24, 297,53, 7,13}, {293,52, 319,58, 13,1}, {235,59, 238,98, 12,8},
      {234,61, 286,56, 7,9}, {284,54, 280,96, 12,9}, {235,93, 285,89, 8,9}};
  const float unit = r.width / 320;
  for (int layer : {1, 0}) {
    const Color color = layer ? Color{0.59f, 0.23f, 0.06f, 1} : ivory;
    const vec2 base{r.x, r.y + unit * (5 + 4 * layer)};
    for (const auto& stroke : strokes) {
      const vec2 a = base + vec2(stroke.x, stroke.y) * unit;
      const vec2 b = base + vec2(stroke.u, stroke.v) * unit;
      const vec2 n = glm::normalize(vec2(a.y - b.y, b.x - a.x)) * (unit * 0.5f);
      const auto l = n * stroke.start;
      const auto h = n * stroke.end;
      batch.drawTriangle(a - l, a + l, b + h, color);
      batch.drawTriangle(a - l, b + h, b - h, color);
    }
  }
}

}  // namespace

void View::overlay(const State& state) {
  const float s = scale_;
  const Rect screen{0, 0, viewport_.x, viewport_.y};
  batch_.begin();
  if (state.phase == Phase::Playing) {
    if (state.hitFlash > 0) batch_.drawRect(screen, {1, 0.06f, 0, state.hitFlash * 0.38f});
    ui_.render(batch_);
    const auto hearts = ui_.bounds("health").rect;
    for (int i = 0; i < 3; ++i) {
      const vec2 center{hearts.x + (14 + 33 * i) * s, hearts.y + hearts.height * 0.5f};
      const Color fill = i < state.health ? coral : Color{0.29f, 0.38f, 0.40f, 1};
      for (float side : {-1, 1})
        batch_.drawCircle(center + vec2{5.4f * side, -3} * s, 6.4f * s, fill, 12);
      batch_.drawTriangle(center + vec2{-11, -1} * s, center + vec2{11, -1} * s,
                          center + vec2{0, 11} * s, fill);
    }
    auto dash = ui_.bounds("dash").rect;
    batch_.drawRect(dash, {0.11f, 0.27f, 0.29f, 1});
    dash.width *= std::clamp(1 - state.dashCooldown / 1.15f, 0.0f, 1.0f);
    if (dash.width > 0) batch_.drawRect(dash, jade);
  } else {
    batch_.draw(wash_, screen);
    if (state.phase == Phase::Title && chinese_) wordmark(batch_, ui_.bounds("mark").rect);
    ui_.render(batch_);
    auto b = ui_.bounds("play").rect;
    const float t = 5 * s;
    batch_.drawRectOutline({b.x - t, b.y - t, b.width + 2*t, b.height + 2*t}, gold, s);
    for (float x : {b.x - t, b.x + b.width + t}) {
      const vec2 p{x, b.y + b.height * 0.5f};
      for (float side : {-1, 1})
        batch_.drawTriangle(p + vec2{0, t * 2}, p - vec2{0, t * 2}, p + vec2{side * t * 2, 0}, gold);
    }
  }
  batch_.flush();
}

void View::update(const State& state, const wyrm::core::InputState& input, float dt) {
  clock_ += dt;
  camera_ = playCamera(device_.extent());
  stride_ = std::clamp(stride_ + (state.speed > 0.15f ? 10 : -10) * dt, 0.0f, 1.0f);
  clicked_ = false;
  if (state.phase != Phase::Playing) {
    layout(state, input, dt);
    clicked_ = ui_.clicked("play");
  }
}

void View::draw(const State& state) {
  const auto size = device_.extent();
  if (size.empty()) return;
  const bool playing = state.phase == Phase::Playing;
  if (playing || layoutPhase_ != state.phase || viewport_ != vec2(size.width, size.height))
    layout(state, {}, 0);
  camera_ = playCamera(size);
  scene_.camera = playing ? camera_ : portrait(viewport_.x / viewport_.y);
  scene_.sky.fogDensity = playing ? 0.003f : 0.025f;
  actors(state);
  renderer_.renderFrame(scene_);
  overlay(state);
}

}  // namespace bell
