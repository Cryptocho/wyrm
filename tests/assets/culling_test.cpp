#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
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
using wyrm::graphics::Device;
using wyrm::graphics::Pixel;
using wyrm::render3d::MaterialDesc;
using wyrm::render3d::MeshData;
using wyrm::render3d::Renderer;
using wyrm::render3d::SceneObject;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

MeshData triangle(bool ccw) {
  MeshData mesh;
  mesh.vertices = {{{-0.34f, -0.34f, 0.0f}, {0, 0, 1}, {0, 0}},
                   {{0.34f, -0.34f, 0.0f}, {0, 0, 1}, {1, 0}},
                   {{0.0f, 0.34f, 0.0f}, {0, 0, 1}, {0.5f, 1}}};
  mesh.indices = ccw ? std::vector<std::uint32_t>{0, 1, 2}
                     : std::vector<std::uint32_t>{0, 2, 1};
  return mesh;
}

MeshData receiverQuad() {
  MeshData mesh;
  mesh.vertices = {{{-3, -3, 0}, {0, 0, 1}, {0, 0}},
                   {{3, -3, 0}, {0, 0, 1}, {1, 0}},
                   {{3, 3, 0}, {0, 0, 1}, {1, 1}},
                   {{-3, 3, 0}, {0, 0, 1}, {0, 1}}};
  mesh.indices = {0, 1, 2, 0, 2, 3};
  return mesh;
}

MaterialDesc emissive(glm::vec3 color, bool doubleSided = false) {
  MaterialDesc material;
  material.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  material.emissive = color;
  material.doubleSided = doubleSided;
  return material;
}

void configure(Renderer& renderer, bool ao) {
  auto settings = renderer.settings();
  settings.ibl = false;
  settings.ao = ao;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  settings.exposureEV = 0.0f;
  settings.toneMap = wyrm::render3d::ToneMap::ACES;
  renderer.setSettings(settings);
}

std::size_t pixelOffset(const wyrm::render3d::Camera& camera, Extent2D extent, glm::vec3 point) {
  const glm::vec4 clip = camera.projection(static_cast<float>(extent.width) / extent.height) *
                         camera.view() * glm::vec4(point, 1.0f);
  require(std::isfinite(clip.w) && clip.w > 0.0f, "sample point must project in front of the camera");
  const float x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.width);
  const float y = (1.0f - clip.y / clip.w) * 0.5f * static_cast<float>(extent.height);
  const auto px = static_cast<std::uint32_t>(std::clamp(std::floor(x), 0.0f, static_cast<float>(extent.width - 1)));
  const auto py = static_cast<std::uint32_t>(std::clamp(std::floor(y), 0.0f, static_cast<float>(extent.height - 1)));
  return static_cast<std::size_t>(py) * extent.width + px;
}

Pixel sample(const Device& device, const wyrm::render3d::Camera& camera, glm::vec3 point) {
  return device.pixels()[pixelOffset(camera, device.extent(), point)];
}

std::string pixelValues(Pixel p) {
  return " (actual RGBA " + std::to_string(p.r) + "," + std::to_string(p.g) + "," +
         std::to_string(p.b) + "," + std::to_string(p.a) + ")";
}

std::uint8_t brightness(Pixel p) { return std::max({p.r, p.g, p.b}); }

void requireDominant(Pixel p, char channel, std::string_view label) {
  const std::uint8_t main = channel == 'r' ? p.r : channel == 'g' ? p.g : p.b;
  const std::uint8_t otherA = channel == 'r' ? p.g : p.r;
  const std::uint8_t otherB = channel == 'b' ? p.g : p.b;
  if (!(main > 100 && main > otherA * 2 && main > otherB * 2)) {
    throw std::runtime_error(std::string(label) + pixelValues(p));
  }
}

Scene makeFaceScene(Renderer& renderer) {
  Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 20.0f};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;

  const auto front = renderer.createMesh(triangle(true));
  const auto back = renderer.createMesh(triangle(false));
  const auto red = renderer.createMaterial(emissive({2.0f, 0.0f, 0.0f}));
  const auto green = renderer.createMaterial(emissive({0.0f, 2.0f, 0.0f}));
  const auto blueTwoSided = renderer.createMaterial(emissive({0.0f, 0.0f, 2.0f}, true));
  const auto yellow = renderer.createMaterial(emissive({2.0f, 1.5f, 0.0f}));

  scene.objects.push_back({front, red, glm::translate(glm::mat4(1.0f), {-1.1f, 0.0f, -2.0f}), "front-face"});
  scene.objects.push_back({back, green, glm::translate(glm::mat4(1.0f), {-1.1f, 0.0f, -1.5f}), "near-backface"});
  scene.objects.push_back({back, green, glm::translate(glm::mat4(1.0f), {-0.37f, 0.0f, -2.0f}), "single-sided-back"});
  scene.objects.push_back({back, blueTwoSided, glm::translate(glm::mat4(1.0f), {0.37f, 0.0f, -2.0f}), "two-sided-back"});
  scene.objects.push_back({front, yellow,
                           glm::translate(glm::mat4(1.0f), {1.1f, 0.0f, -2.0f}) *
                               glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f}),
                           "mirrored-front"});
  return scene;
}

void testFacesMirrorsAndViewCulling() {
  constexpr Extent2D extent{256, 160};
  Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  Scene scene = makeFaceScene(renderer);
  const auto checkVisibleResults = [&] {
    const Pixel front = sample(device, scene.camera, {-1.1f, 0.0f, -2.0f});
    const Pixel singleSidedBack = sample(device, scene.camera, {-0.37f, 0.0f, -2.0f});
    const Pixel twoSidedBack = sample(device, scene.camera, {0.37f, 0.0f, -2.0f});
    const Pixel mirrored = sample(device, scene.camera, {1.1f, 0.0f, -2.0f});
    requireDominant(front, 'r', "front-facing primitive must render while the nearer backface is culled");
    require(brightness(singleSidedBack) < 8, "single-sided reversed winding must be absent from the color pass");
    requireDominant(twoSidedBack, 'b', "double-sided material must render its reversed winding");
    require(mirrored.r > 100 && mirrored.g > 70 && mirrored.b < 20,
            "negative-determinant instance must preserve its front face and emissive color");
  };

  configure(renderer, false);
  renderer.renderFrame(scene);
  checkVisibleResults();

  configure(renderer, true);
  renderer.renderFrame(scene);
  const auto aoView = device.pixels();
  const std::vector<Pixel> withAo(aoView.begin(), aoView.end());
  checkVisibleResults();

  const auto offscreen = renderer.createMesh(triangle(true));
  const auto offscreenMaterial = renderer.createMaterial(emissive({0.0f, 0.0f, 4.0f}));
  scene.objects.push_back({offscreen, offscreenMaterial,
                           glm::translate(glm::mat4(1.0f), {40.0f, 0.0f, -2.0f}), "outside-view"});
  renderer.renderFrame(scene);
  const auto withOffscreen = device.pixels();
  require(std::equal(withAo.begin(), withAo.end(), withOffscreen.begin(), withOffscreen.end()),
          "adding an object outside the camera frustum must not change rendered pixels");
}

Scene makeShadowScene(const wyrm::render3d::MeshHandle& receiver,
                      const wyrm::render3d::MaterialHandle& receiverMaterial) {
  Scene scene;
  scene.camera = {.position = {0, 0, 5},
                  .target = {0, 0, 0},
                  .verticalFovRadians = glm::radians(48.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 20.0f};
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.direction = {0.6f, 0.0f, -1.0f};
  scene.lighting.directional.intensity = 4.0f;
  scene.lighting.directional.shadowExtent = 5.0f;
  scene.lighting.directional.shadowNear = 0.1f;
  scene.lighting.directional.shadowFar = 10.0f;
  scene.lighting.directional.shadowMapSize = 512;
  scene.objects.push_back({receiver, receiverMaterial, glm::mat4(1.0f), "shadow-receiver"});
  return scene;
}

void testBackfaceAndMirroredShadowCasters() {
  constexpr Extent2D extent{192, 160};
  Device device({.extent = extent, .enableValidation = kEnableValidation});
  Renderer renderer(device);
  auto settings = renderer.settings();
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  settings.exposureEV = 0.0f;
  settings.toneMap = wyrm::render3d::ToneMap::ACES;
  renderer.setSettings(settings);

  const auto receiver = renderer.createMesh(receiverQuad());
  MaterialDesc receiverDesc;
  receiverDesc.baseColor = glm::vec4(1.0f);
  receiverDesc.roughness = 1.0f;
  receiverDesc.doubleSided = false;
  const auto receiverMaterial = renderer.createMaterial(receiverDesc);
  const auto front = renderer.createMesh(triangle(true));
  const auto back = renderer.createMesh(triangle(false));
  MaterialDesc casterDesc;
  casterDesc.baseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  casterDesc.doubleSided = false;
  const auto caster = renderer.createMaterial(casterDesc);
  const std::size_t target = pixelOffset({.position = {0, 0, 5}, .target = {0, 0, 0}}, extent,
                                         {-0.2f, 0.0f, 0.0f});

  Scene scene = makeShadowScene(receiver, receiverMaterial);
  renderer.renderFrame(scene);
  const Pixel unoccluded = device.pixels()[target];
  require(brightness(unoccluded) > 90,
          "directional light must visibly illuminate the receiver before occlusion" + pixelValues(unoccluded));

  scene.objects.push_back({back, caster,
                           glm::translate(glm::mat4(1.0f), {-0.8f, 0.0f, 1.0f}), "backface-blocker"});
  renderer.renderFrame(scene);
  const Pixel backface = device.pixels()[target];
  require(std::abs(static_cast<int>(brightness(backface)) - static_cast<int>(brightness(unoccluded))) < 18,
          "a one-sided backface must not write a shadow onto the visible receiver" +
              pixelValues(unoccluded) + pixelValues(backface));

  scene.objects.pop_back();
  scene.objects.push_back({front, caster,
                           glm::translate(glm::mat4(1.0f), {-0.8f, 0.0f, 1.0f}) *
                               glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f}),
                           "mirrored-authored-front-shadow-caster"});
  renderer.renderFrame(scene);
  const Pixel mirroredShadow = device.pixels()[target];
  require(brightness(mirroredShadow) + 24 < brightness(unoccluded),
          "mirrored authored front face must cast a visible shadow onto the receiver" +
              pixelValues(unoccluded) + pixelValues(mirroredShadow));
}

}  // namespace

int main() {
  testFacesMirrorsAndViewCulling();
  testBackfaceAndMirroredShadowCasters();
  return 0;
}
