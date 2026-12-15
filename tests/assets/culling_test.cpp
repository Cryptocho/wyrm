#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
#if defined(WYRM_DEFAULT_VALIDATION)
constexpr bool kEnableValidation = true;
#else
constexpr bool kEnableValidation = false;
#endif


using wyrm::Scene;
using wyrm::core::Extent2D;
using wyrm::graphics::Pixel;
using wyrm::render3d::DebugView;
using wyrm::render3d::Material;
using wyrm::render3d::MeshData;
using wyrm::render3d::Renderer;
using wyrm::render3d::RenderSettings;
using wyrm::render3d::SceneObject;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

std::shared_ptr<MeshData> triangle(bool ccw) {
  auto mesh = std::make_shared<MeshData>();
  mesh->vertices = {{{-0.34f, -0.34f, 0.0f}, {0, 0, 1}, {0, 0}},
                    {{0.34f, -0.34f, 0.0f}, {0, 0, 1}, {1, 0}},
                    {{0.0f, 0.34f, 0.0f}, {0, 0, 1}, {0.5f, 1}}};
  mesh->indices = ccw ? std::vector<std::uint32_t>{0, 1, 2}
                      : std::vector<std::uint32_t>{0, 2, 1};
  return mesh;
}

std::shared_ptr<Material> emissiveMaterial(glm::vec3 color, bool doubleSided = false) {
  auto material = std::make_shared<Material>();
  material->baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  material->emissive = color;
  material->doubleSided = doubleSided;
  return material;
}

Scene makeCullingScene() {
  Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 20.0f};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  scene.lighting.directional.shadowMapSize = 128;

  const auto front = triangle(true);
  const auto back = triangle(false);
  const auto red = emissiveMaterial({2.0f, 0.0f, 0.0f});
  const auto green = emissiveMaterial({0.0f, 2.0f, 0.0f});
  const auto blueDoubleSided = emissiveMaterial({0.0f, 0.0f, 2.0f}, true);
  const auto yellow = emissiveMaterial({2.0f, 1.5f, 0.0f});

  // The nearer, reversed single-sided triangle must neither draw nor poison the AO depth prepass.
  scene.objects.push_back({front, red, glm::translate(glm::mat4(1.0f), {-1.1f, 0.0f, -2.0f}), "front-ccw"});
  scene.objects.push_back({back, green, glm::translate(glm::mat4(1.0f), {-1.1f, 0.0f, -1.5f}), "near-backface"});
  scene.objects.push_back({back, green, glm::translate(glm::mat4(1.0f), {-0.37f, 0.0f, -2.0f}), "single-sided-back"});
  scene.objects.push_back({back, blueDoubleSided,
                           glm::translate(glm::mat4(1.0f), {0.37f, 0.0f, -2.0f}), "double-sided-back"});
  scene.objects.push_back({front, yellow,
                           glm::translate(glm::mat4(1.0f), {1.1f, 0.0f, -2.0f}) *
                               glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f}),
                           "mirrored-ccw"});
  return scene;
}

void configure(Renderer& renderer, bool ao, DebugView debugView = DebugView::Final) {
  RenderSettings settings = renderer.settings();
  settings.ibl = false;
  settings.ao = ao;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  settings.exposureEV = 0.0f;
  settings.toneMap = wyrm::render3d::ToneMap::Linear;
  settings.debugView = debugView;
  renderer.setSettings(settings);
}

std::size_t pixelOffset(const wyrm::render3d::Camera& camera, Extent2D extent, glm::vec3 point) {
  const glm::vec4 clip = camera.projection(static_cast<float>(extent.width) / extent.height) *
                         camera.view() * glm::vec4(point, 1.0f);
  require(std::isfinite(clip.w) && clip.w > 0.0f, "culling fixture sample must project in front of the camera");
  const float x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.width);
  const float y = (1.0f - clip.y / clip.w) * 0.5f * static_cast<float>(extent.height);
  const auto px = static_cast<std::uint32_t>(std::clamp(std::floor(x), 0.0f, static_cast<float>(extent.width - 1)));
  const auto py = static_cast<std::uint32_t>(std::clamp(std::floor(y), 0.0f, static_cast<float>(extent.height - 1)));
  return static_cast<std::size_t>(py) * extent.width + px;
}

void expectLinearColor(const std::vector<glm::vec4>& pixels, std::size_t offset,
                       glm::vec3 expected, std::string_view label) {
  const glm::vec4 actual = pixels.at(offset);
  require(glm::all(glm::greaterThan(actual, glm::vec4(-0.001f))), "culling fixture radiance must be nonnegative");
  require(std::abs(actual.r - expected.r) < 0.08f &&
              std::abs(actual.g - expected.g) < 0.08f &&
              std::abs(actual.b - expected.b) < 0.08f,
          label);
}

void expectAbsent(const std::vector<glm::vec4>& pixels, std::size_t offset, std::string_view label) {
  const glm::vec4 actual = pixels.at(offset);
  require(actual.r < 0.02f && actual.g < 0.02f && actual.b < 0.02f, label);
}

void testHdrAndPrepass() {
  constexpr Extent2D extent{256, 160};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  const std::uint64_t pipelineCount = device.resourceStats().pipelines;
  const Scene scene = makeCullingScene();
  const auto sample = [&](float x, float z = -2.0f) {
    return pixelOffset(scene.camera, extent, {x, 0.0f, z});
  };
  configure(renderer, false);
  renderer.renderFrame(scene);
  require(device.resourceStats().pipelines == pipelineCount,
          "material-sidedness variants must not create pipelines during frame rendering");
  const auto withoutAo = renderer.readLinear();
  expectLinearColor(withoutAo, sample(-1.1f), {2.0f, 0.0f, 0.0f},
                   "CCW front-facing single-sided material must render while its nearer backface stays absent");
  expectAbsent(withoutAo, sample(-0.37f), "single-sided reversed winding must be culled in the color pass");
  expectLinearColor(withoutAo, sample(0.37f), {0.0f, 0.0f, 2.0f},
                   "reversed winding must remain visible for a double-sided material");
  expectLinearColor(withoutAo, sample(1.1f), {2.0f, 1.5f, 0.0f},
                   "negative-determinant instance must keep its CCW source front face visible");

  configure(renderer, true);
  renderer.renderFrame(scene);
  require(device.resourceStats().pipelines == pipelineCount,
          "AO and prepass frames must reuse the renderer's static sidedness pipelines");
  const auto withAo = renderer.readLinear();
  expectLinearColor(withAo, sample(-1.1f), {2.0f, 0.0f, 0.0f},
                   "single-sided backside must not occlude a visible CCW front face in the AO prepass");
  expectAbsent(withAo, sample(-0.37f), "single-sided reversed winding must be absent with AO enabled");
  expectLinearColor(withAo, sample(0.37f), {0.0f, 0.0f, 2.0f},
                   "double-sided backside must remain visible with AO enabled");
  expectLinearColor(withAo, sample(1.1f), {2.0f, 1.5f, 0.0f},
                   "mirrored front-facing instance must survive the AO prepass");
}

void testShadowCulling() {
  constexpr Extent2D extent{128, 128};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 20.0f};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.direction = {0.0f, 0.0f, -1.0f};
  scene.lighting.directional.intensity = 1.0f;
  scene.lighting.directional.shadowExtent = 3.0f;
  scene.lighting.directional.shadowNear = 0.1f;
  scene.lighting.directional.shadowFar = 10.0f;
  scene.lighting.directional.shadowMapSize = 256;

  auto receiver = std::make_shared<Material>();
  receiver->baseColor = glm::vec4(1.0f);
  receiver->roughness = 1.0f;
  receiver->doubleSided = false;
  auto backface = std::make_shared<Material>(*receiver);
  auto front = triangle(true);
  auto back = triangle(false);
  scene.objects.push_back({front, receiver, glm::translate(glm::mat4(1.0f), {0, 0, -2.5f}), "shadow-receiver"});
  scene.objects.push_back({back, backface, glm::translate(glm::mat4(1.0f), {0, 0, -1.5f}), "backface-blocker"});

  configure(renderer, false, DebugView::Shadow);
  renderer.renderFrame(scene);
  const auto pixels = renderer.readLinear();
  const std::size_t center = pixelOffset(scene.camera, extent, {0.0f, 0.0f, -2.5f});
  const glm::vec4 shadow = pixels.at(center);
  require(shadow.r > 0.8f && shadow.g > 0.8f && shadow.b > 0.8f,
          "single-sided backside must not write a directional shadow over a visible front face");
}

void testMirroredShadowCaster() {
  constexpr Extent2D extent{128, 128};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 20.0f};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.direction = {0.0f, 0.0f, 1.0f};
  scene.lighting.directional.shadowExtent = 3.0f;
  scene.lighting.directional.shadowNear = 0.1f;
  scene.lighting.directional.shadowFar = 10.0f;
  scene.lighting.directional.shadowMapSize = 256;

  auto receiver = emissiveMaterial({1.0f, 0.0f, 0.0f});
  auto caster = emissiveMaterial({0.0f, 0.0f, 0.0f});
  const auto front = triangle(true);
  const auto back = triangle(false);
  const glm::mat4 mirroredCaster =
      glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -3.5f}) *
      glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f});
  scene.objects.push_back({front, receiver, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.5f}),
                           "visible-shadow-receiver"});
  // This reversed, reflected primitive is hidden from the camera but front-facing from the light.
  scene.objects.push_back({back, caster, mirroredCaster, "mirrored-shadow-only-caster"});
  const std::size_t center = pixelOffset(scene.camera, extent, {0.0f, 0.0f, -2.5f});

  configure(renderer, false);
  renderer.renderFrame(scene);
  expectLinearColor(renderer.readLinear(), center, {1.0f, 0.0f, 0.0f},
                    "mirrored backface caster must remain absent from the camera color pass");

  configure(renderer, false, DebugView::Shadow);
  renderer.renderFrame(scene);
  const glm::vec4 shadow = renderer.readLinear().at(center);
  require(shadow.r < 0.35f && shadow.g < 0.35f && shadow.b < 0.35f,
          "negative-determinant single-sided front must cast through the reflected shadow pipeline");
}

void testLegacyDraw() {
  constexpr Extent2D extent{256, 160};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  const std::uint64_t pipelineCount = device.resourceStats().pipelines;
  const Scene scene = makeCullingScene();
  device.clear({0, 0, 0, 255});
  renderer.draw(scene);
  require(device.resourceStats().pipelines == pipelineCount,
          "legacy draws must reuse the renderer's static sidedness pipelines");
  const auto pixels = device.pixels();
  const auto sample = [&](float x, float z = -2.0f) {
    return pixelOffset(scene.camera, extent, {x, 0.0f, z});
  };
  const Pixel front = pixels[sample(-1.1f)];
  require(front.r > 220 && front.g < 20 && front.b < 20,
          "legacy draw must retain a CCW single-sided front and cull a nearer backface");
  const Pixel back = pixels[sample(-0.37f)];
  require(back.r < 10 && back.g < 10 && back.b < 10,
          "legacy draw must cull reversed single-sided winding");
  const Pixel twoSided = pixels[sample(0.37f)];
  const std::string twoSidedFailure =
      "legacy draw must preserve reversed double-sided geometry (pixel " +
      std::to_string(twoSided.r) + "," + std::to_string(twoSided.g) + "," +
      std::to_string(twoSided.b) + ")";
  require(twoSided.b > 220 && twoSided.r < 30 && twoSided.g < 30, twoSidedFailure);
  const Pixel mirrored = pixels[sample(1.1f)];
  const std::string mirroredFailure =
      "legacy draw must render a single-sided front under a negative-determinant transform (pixel " +
      std::to_string(mirrored.r) + "," + std::to_string(mirrored.g) + "," +
      std::to_string(mirrored.b) + ")";
  require(mirrored.r > 220 && mirrored.g > 190 && mirrored.b < 40, mirroredFailure);
}

}  // namespace

int main() {
  testHdrAndPrepass();
  testShadowCulling();
  testMirroredShadowCaster();
  testLegacyDraw();
  return 0;
}
