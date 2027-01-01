#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/primitives.hpp>

#ifdef WYRM_TEST_HAS_RENDER2D
#include <wyrm/render2d.hpp>
#endif

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace wyrm;
using namespace wyrm::render3d;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

MeshData quad(float halfWidth = 0.7f, float halfHeight = 0.7f) {
  MeshData mesh;
  mesh.vertices = {{{-halfWidth, -halfHeight, 0.0f}, {0, 0, 1}, {0, 0}},
                   {{halfWidth, -halfHeight, 0.0f}, {0, 0, 1}, {1, 0}},
                   {{halfWidth, halfHeight, 0.0f}, {0, 0, 1}, {1, 1}},
                   {{-halfWidth, halfHeight, 0.0f}, {0, 0, 1}, {0, 1}}};
  mesh.indices = {0, 1, 2, 0, 2, 3};
  return mesh;
}

MeshData horizontalPlane(float halfExtent) {
  MeshData mesh;
  mesh.vertices = {{{-halfExtent, 0.0f, -halfExtent}, {0, 1, 0}, {0, 0}},
                   {{-halfExtent, 0.0f, halfExtent}, {0, 1, 0}, {0, 1}},
                   {{halfExtent, 0.0f, halfExtent}, {0, 1, 0}, {1, 1}},
                   {{halfExtent, 0.0f, -halfExtent}, {0, 1, 0}, {1, 0}}};
  mesh.indices = {0, 1, 2, 0, 2, 3};
  return mesh;
}

MaterialDesc emissive(glm::vec3 color) {
  MaterialDesc material;
  material.baseColor = {0.0f, 0.0f, 0.0f, 1.0f};
  material.emissive = color;
  return material;
}

void setSimpleOutput(Renderer& renderer, ToneMap toneMap = ToneMap::Linear) {
  RenderSettings settings = renderer.settings();
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  settings.exposureEV = 0.0f;
  settings.toneMap = toneMap;
  renderer.setSettings(settings);
}

Scene blackScene() {
  Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1},
                  .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0.0f;
  scene.sky.starDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  return scene;
}

graphics::Pixel pixelAt(const graphics::Device& device, std::uint32_t x, std::uint32_t y) {
  const auto extent = device.extent();
  const auto pixels = device.pixels();
  require(x < extent.width && y < extent.height, "pixel sample must remain inside the current device extent");
  return pixels[static_cast<std::size_t>(y) * extent.width + x];
}

std::array<std::uint32_t, 2> projectedPixel(const Camera& camera, core::Extent2D extent, glm::vec3 point) {
  const glm::mat4 viewProjection =
      camera.projection(static_cast<float>(extent.width) / static_cast<float>(extent.height)) * camera.view();
  const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
  const glm::vec2 ndc = glm::vec2(clip) / clip.w;
  const auto x = static_cast<std::uint32_t>(std::clamp(
      (ndc.x * 0.5f + 0.5f) * static_cast<float>(extent.width), 0.0f,
      static_cast<float>(extent.width - 1)));
  const auto y = static_cast<std::uint32_t>(std::clamp(
      (0.5f + ndc.y * 0.5f) * static_cast<float>(extent.height), 0.0f,
      static_cast<float>(extent.height - 1)));
  return {x, y};
}

void testPublicCameraAndBuiltins() {
  const Camera camera{.position = {0, 0, 0}, .target = {0, 0, -1},
                      .verticalFovRadians = glm::half_pi<float>()};
  const glm::vec4 center = camera.projection(1.0f) * camera.view() * glm::vec4(0, 0, -2, 1);
  require(std::abs(center.x / center.w) < 1.0e-5f && std::abs(center.y / center.w) < 1.0e-5f,
          "camera projection must center the look direction");
  const core::Ray ray = camera.screenPointToRay({32.0f, 32.0f}, {64, 64});
  require(glm::length(ray.direction - glm::vec3(0, 0, -1)) < 1.0e-4f,
          "screenPointToRay must map the viewport center onto the camera look direction");

  const std::array<MeshData, 4> builtins{{primitives::box({1, 2, 3}), primitives::sphere(1.0f),
                                          primitives::plane({2, 2}), primitives::cylinder(0.5f, 1.5f)}};
  for (const MeshData& mesh : builtins) {
    require(!mesh.vertices.empty() && !mesh.indices.empty() && mesh.indices.size() % 3 == 0,
            "built-in primitives must provide indexed triangles");
    for (const Vertex& vertex : mesh.vertices) {
      require(std::isfinite(vertex.position.x) && std::isfinite(vertex.normal.x) &&
                  std::isfinite(vertex.texCoord.x) && std::isfinite(vertex.tangent.x),
              "built-in primitive attributes must be finite");
      require(std::abs(glm::length(vertex.normal) - 1.0f) < 0.02f,
              "built-in primitive normals must be unit length");
    }
  }
}

void testDepthAlphaAndLights(bool validation) {
  constexpr core::Extent2D extent{96, 72};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer);
  const MeshHandle surface = renderer.createMesh(quad());

  // Opaque depth must be independent of submission order.
  auto red = emissive({1.0f, 0.0f, 0.0f});
  auto green = emissive({0.0f, 1.0f, 0.0f});
  const MaterialHandle redMat = renderer.createMaterial(red);
  const MaterialHandle greenMat = renderer.createMaterial(green);
  Scene depth = blackScene();
  const SceneObject nearRed{surface, redMat, glm::translate(glm::mat4(1), {0, 0, -2})};
  const SceneObject farGreen{surface, greenMat, glm::translate(glm::mat4(1), {0, 0, -4})};
  depth.objects = {nearRed, farGreen};
  renderer.renderFrame(depth);
  const graphics::Pixel nearFirst = pixelAt(device, extent.width / 2, extent.height / 2);
  std::reverse(depth.objects.begin(), depth.objects.end());
  renderer.renderFrame(depth);
  const graphics::Pixel farFirst = pixelAt(device, extent.width / 2, extent.height / 2);
  require(nearFirst.r > 220 && nearFirst.g < 25 && farFirst.r > 220 && farFirst.g < 25,
          "opaque depth testing must keep the near surface visible in either object order");

  // A fully transparent MASK texel discards the near fragment; OPAQUE behind it remains visible.
  ImageData transparentPixel{.width = 1, .height = 1, .rgba8 = {255, 255, 255, 0},
                             .colorSpace = ImageColorSpace::SRGB};
  const TextureHandle alphaTexture = renderer.createTexture(transparentPixel,
      TextureOptions{.minFilter = TextureFilter::Nearest,
                     .magFilter = TextureFilter::Nearest,
                     .mipFilter = TextureFilter::Nearest,
                     .addressMode = TextureAddressMode::ClampToEdge,
                     .generateMipmaps = false});
  MaterialDesc maskDesc = emissive({1.0f, 0.0f, 0.0f});
  maskDesc.alphaMode = AlphaMode::Mask;
  maskDesc.alphaCutoff = 0.5f;
  maskDesc.baseColorTexture = alphaTexture;
  const MaterialHandle maskMat = renderer.createMaterial(maskDesc);
  Scene masked = blackScene();
  masked.objects = {{surface, greenMat, glm::translate(glm::mat4(1), {0, 0, -3})},
                    {surface, maskMat, glm::translate(glm::mat4(1), {0, 0, -2})}};
  RenderSettings maskSettings = renderer.settings();
  maskSettings.ao = true;
  renderer.setSettings(maskSettings);
  renderer.renderFrame(masked);
  const graphics::Pixel afterMask = pixelAt(device, extent.width / 2, extent.height / 2);
  require(afterMask.g > 220 && afterMask.r < 25,
          "MASK alpha discard must preserve opaque geometry through prepass and shadow texture sampling");
  setSimpleOutput(renderer);

  // BLEND contributes the front half-alpha blue surface over an opaque red receiver.
  MaterialDesc blendDesc = emissive({0.0f, 0.0f, 1.0f});
  blendDesc.baseColor.a = 0.5f;
  blendDesc.alphaMode = AlphaMode::Blend;
  const MaterialHandle blendMat = renderer.createMaterial(blendDesc);
  Scene blended = blackScene();
  blended.objects = {{surface, redMat, glm::translate(glm::mat4(1), {0, 0, -3})},
                     {surface, blendMat, glm::translate(glm::mat4(1), {0, 0, -2})}};
  renderer.renderFrame(blended);
  const graphics::Pixel blendPixel = pixelAt(device, extent.width / 2, extent.height / 2);
  require(blendPixel.r > 100 && blendPixel.b > 100 && blendPixel.g < 30,
          "BLEND must composite a distance-sorted translucent surface over opaque geometry");

  // Eight colocated point sources must contribute more than the first four.
  MaterialDesc diffuse;
  diffuse.baseColor = {0.9f, 0.9f, 0.9f, 1.0f};
  diffuse.roughness = 0.9f;
  const MaterialHandle diffuseMat = renderer.createMaterial(diffuse);
  Scene lit = blackScene();
  lit.objects = {{surface, diffuseMat, glm::translate(glm::mat4(1), {0, 0, -2})}};
  for (int index = 0; index < 8; ++index) {
    lit.lighting.pointLights.push_back({{0, 0, -1}, {1.0f, 0.65f, 0.3f}, 0.35f, 8.0f, 0.0f});
  }
  lit.lighting.pointLights.resize(4);
  renderer.renderFrame(lit);
  const graphics::Pixel fourLights = pixelAt(device, extent.width / 2, extent.height / 2);
  lit.lighting.pointLights.resize(8, {{0, 0, -1}, {1.0f, 0.65f, 0.3f}, 0.35f, 8.0f, 0.0f});
  renderer.renderFrame(lit);
  const graphics::Pixel eightLights = pixelAt(device, extent.width / 2, extent.height / 2);
  require(eightLights.r > fourLights.r + 4,
          "point lights beyond the first four must affect visible PBR pixels");

  for (PointLight& light : lit.lighting.pointLights) light.intensity = 0.08f;
  renderer.renderFrame(lit);
  const graphics::Pixel eightDimLights = pixelAt(device, extent.width / 2, extent.height / 2);
  lit.lighting.pointLights.resize(64, {{0, 0, -1}, {1.0f, 0.65f, 0.3f}, 0.08f, 8.0f, 0.0f});
  renderer.renderFrame(lit);
  const graphics::Pixel sixtyFourLights = pixelAt(device, extent.width / 2, extent.height / 2);
  require(sixtyFourLights.r > eightDimLights.r + 20,
          "all 64 supported point lights must contribute to visible PBR pixels");
}

void testDirectionalLightWithIblEnabled(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer);
  RenderSettings settings = renderer.settings();
  settings.ibl = true;
  renderer.setSettings(settings);

  MaterialDesc matte;
  matte.baseColor = {0.8f, 0.8f, 0.8f, 1.0f};
  matte.roughness = 0.8f;
  const MeshHandle mesh = renderer.createMesh(quad());
  const MaterialHandle material = renderer.createMaterial(matte);
  Scene scene = blackScene();
  scene.sky.zenithColor = glm::vec3(0.0f);
  scene.sky.horizonColor = glm::vec3(0.0f);
  scene.sky.starColor = glm::vec3(0.0f);
  scene.sky.fogColor = glm::vec3(0.0f);
  scene.sky.fogDensity = 0.0f;
  scene.lighting.directional.direction = {0.0f, 0.0f, -1.0f};
  scene.lighting.directional.color = glm::vec3(1.0f);
  scene.lighting.directional.intensity = 4.0f;
  scene.lighting.directional.shadowMapSize = 64;
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f})});

  renderer.renderFrame(scene);
  const graphics::Pixel bright = pixelAt(device, extent.width / 2, extent.height / 2);
  scene.lighting.directional.intensity = 0.0f;
  renderer.renderFrame(scene);
  const graphics::Pixel dim = pixelAt(device, extent.width / 2, extent.height / 2);
  scene.lighting.directional.intensity = 4.0f;
  renderer.renderFrame(scene);
  const graphics::Pixel restored = pixelAt(device, extent.width / 2, extent.height / 2);
  require(bright.r > dim.r + 20 && std::abs(static_cast<int>(bright.r) - restored.r) < 12,
          "directional intensity changes must respond with IBL enabled and return consistently");

  scene.lighting.directional.intensity = 0.0f;
  scene.sky.enabled = true;
  scene.sky.zenithColor = glm::vec3(0.12f);
  scene.sky.horizonColor = glm::vec3(0.12f);
  settings.ambientFillIntensity = 1.0f;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const graphics::Pixel baseIbl = pixelAt(device, extent.width / 2, extent.height / 2);
  settings.ambientFillIntensity = 2.0f;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const graphics::Pixel boostedIbl = pixelAt(device, extent.width / 2, extent.height / 2);
  require(boostedIbl.r > baseIbl.r + 8 && boostedIbl.g > baseIbl.g + 8 &&
              boostedIbl.b > baseIbl.b + 8,
          "ambient fill intensity must scale indirect IBL radiance as well");
  settings.ambientFillIntensity = 1.0f;
  renderer.setSettings(settings);

  ImageData panorama{.width = 16, .height = 8,
      .rgba8 = std::vector<std::uint8_t>(16U * 8U * 4U, 255),
      .colorSpace = ImageColorSpace::SRGB};
  for (std::size_t pixel = 0; pixel < 16U * 8U; ++pixel) {
    panorama.rgba8[pixel * 4U] = 8;
    panorama.rgba8[pixel * 4U + 1U] = 20;
    panorama.rgba8[pixel * 4U + 2U] = 55;
  }
  for (std::uint32_t y = 3; y <= 4; ++y) {
    for (std::uint32_t x = 7; x <= 8; ++x) {
      const std::size_t offset = (static_cast<std::size_t>(y) * panorama.width + x) * 4U;
      panorama.rgba8[offset] = 255;
      panorama.rgba8[offset + 1U] = 190;
      panorama.rgba8[offset + 2U] = 64;
    }
  }
  const TextureHandle environment = renderer.createTexture(panorama);
  TextureOptions noMips;
  noMips.generateMipmaps = false;
  const TextureHandle unfilteredEnvironment = renderer.createTexture(panorama, noMips);
  ImageData enlargedPanorama{.width = panorama.width * 4U, .height = panorama.height * 4U,
      .rgba8 = std::vector<std::uint8_t>(panorama.rgba8.size() * 16U, 255),
      .colorSpace = panorama.colorSpace};
  for (std::uint32_t y = 0; y < enlargedPanorama.height; ++y) {
    for (std::uint32_t x = 0; x < enlargedPanorama.width; ++x) {
      const std::size_t source = (static_cast<std::size_t>(y / 4U) * panorama.width + x / 4U) * 4U;
      const std::size_t destination =
          (static_cast<std::size_t>(y) * enlargedPanorama.width + x) * 4U;
      std::copy_n(panorama.rgba8.begin() + static_cast<std::ptrdiff_t>(source), 4,
                  enlargedPanorama.rgba8.begin() + static_cast<std::ptrdiff_t>(destination));
    }
  }
  const TextureHandle enlargedEnvironment = renderer.createTexture(enlargedPanorama);
  MaterialDesc mirrorDesc;
  mirrorDesc.baseColor = glm::vec4(1.0f);
  mirrorDesc.metallic = 1.0f;
  mirrorDesc.roughness = 0.045f;
  const MeshHandle mirrorMesh = renderer.createMesh(quad());
  const MaterialHandle mirror = renderer.createMaterial(mirrorDesc);
  Scene reflection = blackScene();
  reflection.sky.zenithColor = glm::vec3(0.0f);
  reflection.sky.horizonColor = glm::vec3(0.0f);
  reflection.sky.equirectangularTexture = environment;
  reflection.sky.showEquirectangularBackground = false;
  reflection.objects.push_back(
      {mirrorMesh, mirror, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f})});
  renderer.renderFrame(reflection);
  const graphics::Pixel sharpReflection = pixelAt(device, extent.width / 2, extent.height / 2);
  mirrorDesc.roughness = 1.0f;
  const MaterialHandle roughMirror = renderer.createMaterial(mirrorDesc);
  reflection.objects[0].material = roughMirror;
  reflection.sky.equirectangularTexture = unfilteredEnvironment;
  renderer.renderFrame(reflection);
  const graphics::Pixel noMipReflection = pixelAt(device, extent.width / 2, extent.height / 2);
  reflection.sky.equirectangularTexture = environment;
  renderer.renderFrame(reflection);
  const graphics::Pixel mipReflection = pixelAt(device, extent.width / 2, extent.height / 2);
  require(sharpReflection.r > sharpReflection.g + 24 && sharpReflection.g > sharpReflection.b + 24 &&
              noMipReflection.r > mipReflection.r + 24,
          "authored radiance must tint metal reflections and mips must blur at fixed roughness");

  mirrorDesc.roughness = 0.5f;
  reflection.objects[0].material = renderer.createMaterial(mirrorDesc);
  renderer.renderFrame(reflection);
  const graphics::Pixel baseResolutionReflection = pixelAt(device, extent.width / 2, extent.height / 2);
  reflection.sky.equirectangularTexture = enlargedEnvironment;
  renderer.renderFrame(reflection);
  const graphics::Pixel enlargedResolutionReflection = pixelAt(device, extent.width / 2, extent.height / 2);
  require(std::abs(static_cast<int>(baseResolutionReflection.r) -
                   static_cast<int>(enlargedResolutionReflection.r)) <= 4 &&
              std::abs(static_cast<int>(baseResolutionReflection.g) -
                       static_cast<int>(enlargedResolutionReflection.g)) <= 4 &&
              std::abs(static_cast<int>(baseResolutionReflection.b) -
                       static_cast<int>(enlargedResolutionReflection.b)) <= 4,
          "equivalent angular radiance must retain the same roughness blur at different resolutions");
}

void testEnvironmentValidationWithoutIbl(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer);

  const auto requireRejected = [&](const auto& configure, std::string_view message) {
    Scene invalid = blackScene();
    configure(invalid);
    bool rejected = false;
    try {
      renderer.renderFrame(invalid);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    require(rejected, message);
  };
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinity = std::numeric_limits<float>::infinity();
  requireRejected([=](Scene& scene) { scene.lighting.directional.intensity = -1.0f; },
                  "negative directional intensity must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.lighting.directional.intensity = nan; },
                  "non-finite directional intensity must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.lighting.directional.color.x = infinity; },
                  "non-finite directional color must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.zenithColor.x = nan; },
                  "non-finite sky color must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.horizonColor.y = infinity; },
                  "non-finite horizon color must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.starColor.z = nan; },
                  "non-finite star color must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.fogColor.z = infinity; },
                  "non-finite fog color must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.fogDensity = nan; },
                  "non-finite fog density must be rejected without IBL");
  requireRejected([=](Scene& scene) { scene.sky.starDensity = infinity; },
                  "non-finite star density must be rejected without IBL");
  requireRejected([](Scene& scene) {
    scene.sky.equirectangularRotation = glm::mat3(0.0f);
  }, "singular equirectangular rotations must be rejected");
  requireRejected([](Scene& scene) {
    scene.sky.equirectangularTint.x = -1.0f;
  }, "negative equirectangular radiance multipliers must be rejected");

  Scene defaults;
  renderer.renderFrame(defaults);
}

void testEquirectangularSky(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);

  const auto setTexel = [](ImageData& image, std::uint32_t x, std::uint32_t y,
                           std::array<std::uint8_t, 3> rgb) {
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4U;
    image.rgba8[offset] = rgb[0];
    image.rgba8[offset + 1U] = rgb[1];
    image.rgba8[offset + 2U] = rgb[2];
    image.rgba8[offset + 3U] = 255;
  };
  ImageData panorama{.width = 5, .height = 3,
      .rgba8 = std::vector<std::uint8_t>(5U * 3U * 4U, 0),
      .colorSpace = ImageColorSpace::Linear};
  for (std::size_t pixel = 0; pixel < 15; ++pixel) panorama.rgba8[pixel * 4U + 3U] = 255;
  setTexel(panorama, 2, 1, {128, 64, 32});
  setTexel(panorama, 3, 1, {32, 192, 64});
  const TextureOptions nearest{.minFilter = TextureFilter::Nearest,
      .magFilter = TextureFilter::Nearest, .mipFilter = TextureFilter::Nearest,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = false};
  const TextureHandle texture = renderer.createTexture(panorama, nearest);

  Scene sky = blackScene();
  sky.camera.target = {0, 0, 1};
  sky.sky.enabled = true;
  sky.sky.zenithColor = glm::vec3(0.0f);
  sky.sky.horizonColor = glm::vec3(0.0f);
  sky.sky.starColor = glm::vec3(0.0f);
  sky.sky.starDensity = 0.0f;
  sky.sky.equirectangularTexture = texture;
  sky.sky.equirectangularTint = {0.5f, 1.0f, 0.5f};
  renderer.renderFrame(sky);
  const graphics::Pixel positiveZ = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(positiveZ.r > 120 && positiveZ.r < 155 && positiveZ.g > 120 && positiveZ.g < 155 &&
              positiveZ.b > 55 && positiveZ.b < 90,
          "identity equirectangular sky must map +Z to the middle column and apply linear tint");

  sky.camera.target = {1, 0, 0};
  sky.sky.equirectangularTint = glm::vec3(1.0f);
  renderer.renderFrame(sky);
  const graphics::Pixel positiveX = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(positiveX.g > 200 && positiveX.r < 105 && positiveX.b > 120,
          "identity equirectangular sky must map +X to u=0.75");

  sky.camera.target = {0, 0, 1};
  sky.sky.equirectangularRotation = glm::mat3(
      glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
  renderer.renderFrame(sky);
  const graphics::Pixel rotated = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(std::abs(static_cast<int>(rotated.r) - positiveX.r) <= 2 &&
              std::abs(static_cast<int>(rotated.g) - positiveX.g) <= 2 &&
              std::abs(static_cast<int>(rotated.b) - positiveX.b) <= 2,
          "equirectangular rotation must map world +Z to the texture's +X direction");

  sky.sky.equirectangularRotation = glm::mat3(1.0f);
  RenderSettings rotatedSettings = renderer.settings();
  rotatedSettings.iblRotationRadians = glm::half_pi<float>();
  renderer.setSettings(rotatedSettings);
  renderer.renderFrame(sky);
  const graphics::Pixel yawedEnvironment = pixelAt(device, extent.width / 2U, extent.height / 2U);
  rotatedSettings.iblRotationRadians = 0.0f;
  renderer.setSettings(rotatedSettings);
  sky.sky.equirectangularRotation = glm::mat3(
      glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
  renderer.renderFrame(sky);
  const graphics::Pixel matrixRotatedEnvironment = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(std::abs(static_cast<int>(yawedEnvironment.r) - matrixRotatedEnvironment.r) <= 2 &&
              std::abs(static_cast<int>(yawedEnvironment.g) - matrixRotatedEnvironment.g) <= 2 &&
              std::abs(static_cast<int>(yawedEnvironment.b) - matrixRotatedEnvironment.b) <= 2,
          "IBL yaw and sky-map rotation must compose consistently for the visible environment");

  ImageData seamImage{.width = 5, .height = 3,
      .rgba8 = std::vector<std::uint8_t>(5U * 3U * 4U, 0),
      .colorSpace = ImageColorSpace::Linear};
  for (std::size_t pixel = 0; pixel < 15; ++pixel) seamImage.rgba8[pixel * 4U + 3U] = 255;
  setTexel(seamImage, 0, 1, {255, 0, 0});
  setTexel(seamImage, 4, 1, {0, 0, 255});
  for (std::uint32_t x = 0; x < 5; ++x) {
    setTexel(seamImage, x, 0, {0, 255, 0});
    setTexel(seamImage, x, 2, {255, 0, 255});
  }
  const TextureOptions linearClamp{.minFilter = TextureFilter::Linear,
      .magFilter = TextureFilter::Linear, .mipFilter = TextureFilter::Linear,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = false};
  sky.camera.target = {0, 0, -1};
  sky.sky.equirectangularRotation = glm::mat3(1.0f);
  sky.sky.equirectangularTint = glm::vec3(1.0f);
  sky.sky.equirectangularTexture = renderer.createTexture(seamImage, linearClamp);
  renderer.renderFrame(sky);
  const graphics::Pixel seam = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(seam.r > 160 && seam.b > 160 && seam.g < 20,
          "equirectangular longitude sampling must repeat across the panorama seam");

  sky.camera.target = {0, 1, 0};
  sky.camera.up = {0, 0, 1};
  renderer.renderFrame(sky);
  const graphics::Pixel pole = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(pole.g > 220 && pole.r < 30 && pole.b < 30,
          "equirectangular latitude sampling must clamp to the top pole");

  ImageData mipSeam{.width = 256, .height = 64,
      .rgba8 = std::vector<std::uint8_t>(256U * 64U * 4U, 0),
      .colorSpace = ImageColorSpace::Linear};
  for (std::size_t pixel = 0; pixel < 256U * 64U; ++pixel) mipSeam.rgba8[pixel * 4U + 3U] = 255;
  for (std::uint32_t y = 0; y < mipSeam.height; ++y) {
    for (std::uint32_t x = 0; x < mipSeam.width; ++x) {
      if (x < 8 || x >= mipSeam.width - 8U) setTexel(mipSeam, x, y, {255, 255, 255});
    }
  }
  sky.camera.target = {0.02f, 0, -1};
  sky.camera.up = {0, 1, 0};
  sky.sky.equirectangularTexture = renderer.createTexture(mipSeam);
  renderer.renderFrame(sky);
  const graphics::Pixel seamBefore = pixelAt(device, 30, extent.height / 2U);
  const graphics::Pixel seamAfter = pixelAt(device, 31, extent.height / 2U);
  require(seamBefore.r > 230 && seamAfter.r > 230,
          "mipmapped equirectangular skies must retain detail where a quad crosses the longitude seam");

  sky.camera.target = {0, 0, 1};
  sky.sky.zenithColor = glm::vec3(0.3f);
  sky.sky.horizonColor = glm::vec3(0.3f);
  sky.sky.starDensity = 0.0f;
  sky.sky.showEquirectangularBackground = false;
  renderer.renderFrame(sky);
  const graphics::Pixel proceduralWithEnvironment =
      pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(proceduralWithEnvironment.r > 120 && proceduralWithEnvironment.g > 120 &&
              proceduralWithEnvironment.b > 120,
          "an authored environment may remain available to IBL without drawing it as the sky");

  sky.sky.enabled = false;
  renderer.renderFrame(sky);
  const graphics::Pixel disabled = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(disabled.r < 3 && disabled.g < 3 && disabled.b < 3,
          "disabling the sky must preserve the existing clear-background behavior");

  sky.sky.enabled = true;
  sky.sky.equirectangularTexture.reset();
  sky.camera.up = {0, 1, 0};
  sky.camera.target = {0, 0, 1};
  sky.sky.zenithColor = glm::vec3(0.3f);
  sky.sky.horizonColor = glm::vec3(0.3f);
  sky.sky.starDensity = 0.0f;
  sky.camera.target = {0, 0, 1};
  renderer.renderFrame(sky);
  const graphics::Pixel procedural = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(procedural.r > 120 && procedural.g > 120 && procedural.b > 120,
          "an empty equirectangular texture must retain the procedural sky default");
}

float srgbEncode(float linear) {
  return linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

float srgbDecode(std::uint8_t encoded) {
  const float value = static_cast<float>(encoded) / 255.0f;
  return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

void testUnlitMaterials(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);
  const MeshHandle mesh = renderer.createMesh(quad());
  const ImageData image{.width = 1, .height = 1, .rgba8 = {128, 192, 64, 255},
                        .colorSpace = ImageColorSpace::SRGB};
  const TextureHandle texture = renderer.createTexture(image);
  MaterialDesc unlitDesc;
  unlitDesc.baseColor = {0.5f, 0.75f, 0.8f, 1.0f};
  unlitDesc.baseColorTexture = texture;
  unlitDesc.emissive = {12.0f, 8.0f, 4.0f};
  unlitDesc.emissiveStrength = 2.0f;
  unlitDesc.unlit = true;
  const MaterialHandle unlit = renderer.createMaterial(unlitDesc);
  Scene scene = blackScene();
  scene.sky.fogDensity = 0.4f;
  scene.objects.push_back({mesh, unlit, glm::translate(glm::mat4(1.0f), {0, 0, -2})});

  renderer.renderFrame(scene);
  const graphics::Pixel baseline = pixelAt(device, extent.width / 2U, extent.height / 2U);
  const std::array<float, 3> expectedLinear{
      0.5f * srgbDecode(128), 0.75f * srgbDecode(192), 0.8f * srgbDecode(64)};
  const std::array<std::uint8_t, 3> expected{
      static_cast<std::uint8_t>(std::lround(srgbEncode(expectedLinear[0]) * 255.0f)),
      static_cast<std::uint8_t>(std::lround(srgbEncode(expectedLinear[1]) * 255.0f)),
      static_cast<std::uint8_t>(std::lround(srgbEncode(expectedLinear[2]) * 255.0f))};
  require(std::abs(static_cast<int>(baseline.r) - expected[0]) <= 3 &&
              std::abs(static_cast<int>(baseline.g) - expected[1]) <= 3 &&
              std::abs(static_cast<int>(baseline.b) - expected[2]) <= 3,
          "unlit output must be baseColor times the sRGB-decoded texture with emissive ignored");

  RenderSettings effects = renderer.settings();
  effects.ao = true;
  effects.volume = true;
  effects.volumeStart = 0.0f;
  effects.volumeDensity = 1.0f;
  effects.fog = true;
  effects.pointGlow = true;
  scene.lighting.ambientColor = glm::vec3(5.0f);
  scene.lighting.directional.intensity = 50.0f;
  scene.lighting.pointLights.push_back({{0, 0, -2}, {1, 0.4f, 0.2f}, 100.0f, 8.0f, 2.0f});
  renderer.renderFrame(scene, effects);
  const graphics::Pixel unaffected = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(std::abs(static_cast<int>(unaffected.r) - baseline.r) <= 1 &&
              std::abs(static_cast<int>(unaffected.g) - baseline.g) <= 1 &&
              std::abs(static_cast<int>(unaffected.b) - baseline.b) <= 1,
          "unlit output must ignore ambient, direct, glow, AO, fog, volume, and emissive response");

  MaterialDesc litDesc;
  litDesc.baseColor = {0.7f, 0.7f, 0.7f, 1.0f};
  litDesc.roughness = 0.8f;
  const MaterialHandle lit = renderer.createMaterial(litDesc);

  Scene litControl = blackScene();
  litControl.lighting.directional.direction = {0, 0, 1};
  litControl.lighting.directional.intensity = 1.0f;
  litControl.lighting.directional.shadowMapSize = 64;
  SceneObject litReceiver{mesh, lit, glm::translate(glm::mat4(1.0f), {0, 0, -2})};
  litReceiver.castShadow = false;
  litControl.objects.push_back(litReceiver);
  RenderSettings noVolume = renderer.settings();
  renderer.renderFrame(litControl, noVolume);
  const graphics::Pixel litWithoutVolume = pixelAt(device, extent.width / 2U, extent.height / 2U);
  RenderSettings volumeOnly = noVolume;
  volumeOnly.volume = true;
  volumeOnly.volumeStart = 0.0f;
  volumeOnly.volumeDensity = 1.0f;
  renderer.renderFrame(litControl, volumeOnly);
  const graphics::Pixel litWithVolume = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(litWithVolume.b > litWithoutVolume.b + 20,
          "the lit control surface must visibly receive volume scattering before testing the unlit bypass");

  Scene coplanar = scene;
  SceneObject coincidentLit{mesh, lit, glm::translate(glm::mat4(1.0f), {0, 0, -2})};
  coincidentLit.castShadow = false;
  coplanar.objects.insert(coplanar.objects.begin(), coincidentLit);
  coplanar.objects.back().castShadow = false;
  renderer.renderFrame(coplanar, effects);
  const graphics::Pixel coplanarUnlit = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(std::abs(static_cast<int>(coplanarUnlit.r) - baseline.r) <= 1 &&
              std::abs(static_cast<int>(coplanarUnlit.g) - baseline.g) <= 1 &&
              std::abs(static_cast<int>(coplanarUnlit.b) - baseline.b) <= 1,
          "the volume pass must follow the visible unlit winner for coplanar depth ties");
  require(renderer.settings().ao == false && renderer.settings().volume == false &&
              renderer.settings().fog == false,
          "per-render unlit checks must not mutate stored RenderSettings");

  const ImageData transparent{.width = 1, .height = 1, .rgba8 = {255, 255, 255, 0},
                              .colorSpace = ImageColorSpace::SRGB};
  MaterialDesc maskDesc;
  maskDesc.baseColor = {0.0f, 0.0f, 1.0f, 1.0f};
  maskDesc.baseColorTexture = renderer.createTexture(transparent);
  maskDesc.alphaMode = AlphaMode::Mask;
  maskDesc.unlit = true;
  const MaterialHandle mask = renderer.createMaterial(maskDesc);
  MaterialDesc greenDesc;
  greenDesc.baseColor = {0.0f, 1.0f, 0.0f, 1.0f};
  greenDesc.unlit = true;
  const MaterialHandle green = renderer.createMaterial(greenDesc);
  Scene masked = blackScene();
  masked.objects = {{mesh, green, glm::translate(glm::mat4(1.0f), {0, 0, -3})},
                    {mesh, mask, glm::translate(glm::mat4(1.0f), {0, 0, -2})}};
  renderer.renderFrame(masked);
  const graphics::Pixel afterMask = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(afterMask.g > 180 && afterMask.b < 40,
          "unlit Mask materials must preserve alpha-cutout behavior");

  MaterialDesc redDesc;
  redDesc.baseColor = {1.0f, 0.0f, 0.0f, 1.0f};
  redDesc.unlit = true;
  MaterialDesc blueBlendDesc;
  blueBlendDesc.baseColor = {0.0f, 0.0f, 1.0f, 0.5f};
  blueBlendDesc.alphaMode = AlphaMode::Blend;
  blueBlendDesc.unlit = true;
  const MaterialHandle red = renderer.createMaterial(redDesc);
  const MaterialHandle blueBlend = renderer.createMaterial(blueBlendDesc);
  Scene blended = blackScene();
  blended.objects = {{mesh, red, glm::translate(glm::mat4(1.0f), {0, 0, -3})},
                     {mesh, blueBlend, glm::translate(glm::mat4(1.0f), {0, 0, -2})}};
  renderer.renderFrame(blended);
  const graphics::Pixel blendPixel = pixelAt(device, extent.width / 2U, extent.height / 2U);
  require(blendPixel.r > 170 && blendPixel.b > 170 && blendPixel.g < 30,
          "unlit Blend materials must retain alpha compositing");
}

void testRenderTargets(bool validation) {
  constexpr core::Extent2D mainExtent{80, 64};
  graphics::Device device({.extent = mainExtent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);
  const MeshHandle mesh = renderer.createMesh(quad());

  MaterialDesc visibleDesc;
  visibleDesc.baseColor = {0.2f, 0.1f, 0.05f, 1.0f};
  visibleDesc.unlit = true;
  const MaterialHandle visibleMaterial = renderer.createMaterial(visibleDesc);
  Scene visible = blackScene();
  visible.objects.push_back({mesh, visibleMaterial, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  renderer.renderFrame(visible);
  const std::vector<graphics::Pixel> mainBefore(device.pixels().begin(), device.pixels().end());

  const TextureHandle leftTarget = renderer.createRenderTarget({24, 18});
  const TextureHandle rightTarget = renderer.createRenderTarget({17, 27});
  MaterialDesc leftScreenDesc;
  leftScreenDesc.baseColorTexture = leftTarget;
  leftScreenDesc.unlit = true;
  const MaterialHandle leftScreen = renderer.createMaterial(leftScreenDesc);
  MaterialDesc rightScreenDesc;
  rightScreenDesc.baseColorTexture = rightTarget;
  rightScreenDesc.unlit = true;
  const MaterialHandle rightScreen = renderer.createMaterial(rightScreenDesc);

  const auto sourceMaterial = [&](glm::vec4 color) {
    MaterialDesc desc;
    desc.baseColor = color;
    desc.unlit = true;
    return renderer.createMaterial(desc);
  };
  Scene leftView = blackScene();
  leftView.objects.push_back({mesh, sourceMaterial({0.25f, 0.02f, 0.02f, 1.0f}),
                              glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  Scene rightView = blackScene();
  rightView.objects.push_back({mesh, sourceMaterial({0.02f, 0.25f, 0.04f, 1.0f}),
                               glm::translate(glm::mat4(1.0f), {0, 0, -2})});

  renderer.renderToTexture(leftView, leftTarget);
  const auto visiblePixelsUnchanged = [&] {
    const std::span<const graphics::Pixel> current = device.pixels();
    return std::equal(current.begin(), current.end(), mainBefore.begin());
  };
  require(visiblePixelsUnchanged(),
          "offscreen rendering must preserve the Device color target");
  RenderSettings antialiased = renderer.settings();
  antialiased.aa = true;
  renderer.renderToTexture(rightView, rightTarget, antialiased);
  require(visiblePixelsUnchanged(),
          "multiple offscreen targets must not overwrite the visible color target");
  require(device.extent().width == mainExtent.width && device.extent().height == mainExtent.height,
          "offscreen target extents must not resize the main Device framebuffer");
  {
    Renderer secondary(device);
    setSimpleOutput(secondary, ToneMap::Linear);
    const TextureHandle secondaryTarget = secondary.createRenderTarget({13, 11});
    secondary.renderToTexture(leftView, secondaryTarget);
    require(visiblePixelsUnchanged(),
            "offscreen retirement slots must remain safe across Renderers sharing one Device");
  }
#ifdef WYRM_TEST_HAS_RENDER2D
  render2d::SpriteBatch sprites(device);
  const std::array<graphics::Pixel, 1> overlayPixels{{{20, 220, 30, 255}}};
  render2d::Texture overlay(device, {1, 1}, overlayPixels);
  sprites.begin();
  sprites.draw(overlay, {4.0f, 4.0f, 12.0f, 12.0f});
  sprites.flush();
  const graphics::Pixel composited = pixelAt(device, 8, 8);
  const graphics::Pixel preservedCenter = pixelAt(device, mainExtent.width / 2U, mainExtent.height / 2U);
  const graphics::Pixel expectedCenter = mainBefore[static_cast<std::size_t>(mainExtent.height / 2U) *
      mainExtent.width + mainExtent.width / 2U];
  require(composited.g > 180 && composited.r < 60 && composited.b < 60 &&
              std::abs(static_cast<int>(preservedCenter.r) - expectedCenter.r) <= 1,
          "2D composition after offscreen submits must remain on the current visible Device frame");
#endif

  const MeshHandle screenMesh = renderer.createMesh(quad(0.42f, 0.42f));
  Scene monitors = blackScene();
  monitors.objects = {
      {screenMesh, leftScreen, glm::translate(glm::mat4(1.0f), {-0.85f, 0, -2})},
      {screenMesh, rightScreen, glm::translate(glm::mat4(1.0f), {0.85f, 0, -2})}};
  renderer.renderFrame(monitors);
  const auto leftPixel = projectedPixel(monitors.camera, mainExtent, {-0.85f, 0, -2});
  const auto rightPixel = projectedPixel(monitors.camera, mainExtent, {0.85f, 0, -2});
  const graphics::Pixel firstLeft = pixelAt(device, leftPixel[0], leftPixel[1]);
  const graphics::Pixel firstRight = pixelAt(device, rightPixel[0], rightPixel[1]);
  require(firstLeft.r > 120 && firstLeft.g < 60 && firstRight.g > 120 && firstRight.r < 70,
          "different-size render targets must feed two textured surfaces in the next visible frame");

  const RenderSettings stored = renderer.settings();
  leftView.objects[0].material = sourceMaterial({0.08f, 0.18f, 0.02f, 1.0f});
  RenderSettings brighter = stored;
  brighter.exposureEV = 1.0f;
  renderer.renderToTexture(leftView, leftTarget, brighter);
  renderer.renderFrame(monitors);
  const graphics::Pixel refreshedLeft = pixelAt(device, leftPixel[0], leftPixel[1]);
  const graphics::Pixel stableRight = pixelAt(device, rightPixel[0], rightPixel[1]);
  require(refreshedLeft.g > firstLeft.g + 25 && std::abs(static_cast<int>(stableRight.g) - firstRight.g) <= 2,
          "re-rendering a stable target must refresh its existing material without changing other targets");
  require(renderer.settings().exposureEV == stored.exposureEV,
          "renderToTexture per-call settings must not mutate Renderer settings");

  const auto requireRejected = [&](const auto& operation, std::string_view message) {
    bool rejected = false;
    try {
      operation();
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    require(rejected, message);
  };
  requireRejected([&] { renderer.renderToTexture(leftView, {}); },
                  "renderToTexture must reject a null target");
  const TextureHandle ordinaryTexture = renderer.createTexture(
      ImageData{.width = 1, .height = 1, .rgba8 = {255, 255, 255, 255}});
  requireRejected([&] { renderer.renderToTexture(leftView, ordinaryTexture); },
                  "renderToTexture must reject sample-only textures as outputs");
  requireRejected([&] { (void)renderer.createRenderTarget({0, 12}); },
                  "render targets must reject empty extents");
  requireRejected([&] { renderer.updateTexture(leftTarget, {}); },
                  "render targets must reject CPU texture updates");

  MaterialDesc ignoredFeedbackDesc;
  ignoredFeedbackDesc.baseColor = {0.4f, 0.1f, 0.02f, 1.0f};
  ignoredFeedbackDesc.unlit = true;
  ignoredFeedbackDesc.metallicRoughnessTexture = leftTarget;
  ignoredFeedbackDesc.normalTexture = leftTarget;
  ignoredFeedbackDesc.emissiveTexture = leftTarget;
  ignoredFeedbackDesc.occlusionTexture = leftTarget;
  const MaterialHandle ignoredFeedback = renderer.createMaterial(ignoredFeedbackDesc);
  Scene ignoredFeedbackScene = blackScene();
  ignoredFeedbackScene.objects.push_back(
      {mesh, ignoredFeedback, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  renderer.renderToTexture(ignoredFeedbackScene, leftTarget);
  RenderSettings iblEnabled = renderer.settings();
  iblEnabled.ibl = true;
  Scene hiddenEnvironment = blackScene();
  hiddenEnvironment.sky.equirectangularTexture = leftTarget;
  renderer.renderToTexture(hiddenEnvironment, leftTarget, iblEnabled);
  ignoredFeedbackScene.sky.equirectangularTexture = leftTarget;
  renderer.renderToTexture(ignoredFeedbackScene, leftTarget, iblEnabled);

  const TextureHandle hiddenTarget = renderer.createRenderTarget({9, 7});
  MaterialDesc hiddenMonitorDesc;
  hiddenMonitorDesc.baseColorTexture = hiddenTarget;
  hiddenMonitorDesc.unlit = true;
  const MaterialHandle hiddenMonitor = renderer.createMaterial(hiddenMonitorDesc);
  Scene hiddenMonitorScene = blackScene();
  SceneObject hiddenObject{mesh, hiddenMonitor, glm::translate(glm::mat4(1.0f), {100, 0, -2})};
  hiddenObject.castShadow = false;
  hiddenMonitorScene.objects.push_back(hiddenObject);
  renderer.renderToTexture(hiddenMonitorScene, hiddenTarget);

  MaterialDesc litFeedbackDesc;
  litFeedbackDesc.normalTexture = leftTarget;
  const MaterialHandle litFeedback = renderer.createMaterial(litFeedbackDesc);
  Scene litFeedbackScene = blackScene();
  litFeedbackScene.objects.push_back(
      {mesh, litFeedback, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  requireRejected([&] { renderer.renderToTexture(litFeedbackScene, leftTarget); },
                  "lit material texture feedback must still be rejected");
  Scene litEnvironmentFeedback = blackScene();
  litEnvironmentFeedback.sky.equirectangularTexture = leftTarget;
  litEnvironmentFeedback.objects.push_back(
      {mesh, renderer.createMaterial(MaterialDesc{}),
       glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  requireRejected([&] { renderer.renderToTexture(litEnvironmentFeedback, leftTarget, iblEnabled); },
                  "visible lit objects must reject authored-environment feedback");

  const TextureHandle shadowMaskTarget = renderer.createRenderTarget({9, 7});
  MaterialDesc shadowMaskDesc;
  shadowMaskDesc.baseColorTexture = shadowMaskTarget;
  shadowMaskDesc.alphaMode = AlphaMode::Mask;
  const MaterialHandle shadowMask = renderer.createMaterial(shadowMaskDesc);
  Scene shadowMaskScene = blackScene();
  shadowMaskScene.objects.push_back(
      {mesh, shadowMask, glm::translate(glm::mat4(1.0f), {100, 0, -2})});
  requireRejected([&] { renderer.renderToTexture(shadowMaskScene, shadowMaskTarget); },
                  "off-camera masked shadow casters must still reject output feedback");

  MaterialDesc feedbackDesc;
  feedbackDesc.baseColorTexture = leftTarget;
  feedbackDesc.unlit = true;
  const MaterialHandle feedbackMaterial = renderer.createMaterial(feedbackDesc);
  Scene feedback = blackScene();
  feedback.objects.push_back({mesh, feedbackMaterial, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  requireRejected([&] { renderer.renderToTexture(feedback, leftTarget); },
                  "renderToTexture must reject material read/write feedback");
  Scene skyFeedback = blackScene();
  skyFeedback.sky.enabled = true;
  skyFeedback.sky.equirectangularTexture = leftTarget;
  requireRejected([&] { renderer.renderToTexture(skyFeedback, leftTarget); },
                  "renderToTexture must reject sky read/write feedback");
  RenderSettings invalid = stored;
  invalid.exposureEV = 17.0f;
  requireRejected([&] { renderer.renderToTexture(leftView, leftTarget, invalid); },
                  "renderToTexture must reject invalid per-call settings");

  TextureHandle temporaryTarget = renderer.createRenderTarget({11, 7});
  renderer.renderToTexture(leftView, temporaryTarget);
  temporaryTarget.reset();
  const Scene empty = blackScene();
  for (int frame = 0; frame < 3; ++frame) renderer.renderFrame(empty);
}

void testOffscreenFxaaColorSpace(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 1});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);

  const MeshHandle line = renderer.createMesh(quad(1.8f, 0.05f));
  MaterialDesc lineDesc;
  lineDesc.baseColor = {0.01f, 0.01f, 0.01f, 1.0f};
  lineDesc.unlit = true;
  const MaterialHandle lineMaterial = renderer.createMaterial(lineDesc);
  Scene lineScene = blackScene();
  lineScene.objects.push_back({line, lineMaterial, glm::translate(glm::mat4(1.0f), {0, 0, -2})});

  RenderSettings antialiased = renderer.settings();
  antialiased.aa = true;
  renderer.renderFrame(lineScene, antialiased);
  const std::vector<graphics::Pixel> direct(device.pixels().begin(), device.pixels().end());

  const TextureHandle target = renderer.createRenderTarget(extent);
  renderer.renderToTexture(lineScene, target, antialiased);
  MaterialDesc screenDesc;
  screenDesc.baseColorTexture = target;
  screenDesc.unlit = true;
  const MaterialHandle screen = renderer.createMaterial(screenDesc);
  const MeshHandle screenMesh = renderer.createMesh(quad(2.0f, 2.0f));
  Scene monitor = blackScene();
  monitor.objects.push_back({screenMesh, screen, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  RenderSettings noAa = renderer.settings();
  noAa.aa = false;
  renderer.renderFrame(monitor, noAa);
  const std::span<const graphics::Pixel> displayed = device.pixels();

  bool sawAntialiasedMidtone = false;
  for (std::uint32_t y = 28; y < 36; ++y) {
    for (std::uint32_t x = 16; x < 48; ++x) {
      const graphics::Pixel expected = direct[static_cast<std::size_t>(y) * extent.width + x];
      const graphics::Pixel actual = displayed[static_cast<std::size_t>(y) * extent.width + x];
      sawAntialiasedMidtone |= expected.r > 0 && expected.r < 24;
      require(std::abs(static_cast<int>(actual.r) - expected.r) <= 1 &&
                  std::abs(static_cast<int>(actual.g) - expected.g) <= 1 &&
                  std::abs(static_cast<int>(actual.b) - expected.b) <= 1,
              "offscreen FXAA must process the same encoded-color contrast as the visible output");
    }
  }
  require(sawAntialiasedMidtone,
          "the low-radiance thin line must exercise FXAA's encoded-domain contrast threshold");
}

void testDynamicTexturesAndInstanceOverrides(bool validation) {
  constexpr core::Extent2D extent{96, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);

  MeshData texturedQuad = quad();
  for (Vertex& vertex : texturedQuad.vertices) vertex.texCoord = {-0.25f, 0.4f};
  const MeshHandle textureMesh = renderer.createMesh(texturedQuad);
  const ImageData singlePixel{.width = 1, .height = 1, .rgba8 = {255, 0, 0, 255}};
  const TextureHandle singleLevelTexture = renderer.createTexture(singlePixel);
  MaterialDesc singleLevelDesc;
  singleLevelDesc.baseColorTexture = singleLevelTexture;
  const MaterialHandle singleLevelMaterial = renderer.createMaterial(singleLevelDesc);
  const std::array<std::uint8_t, 4> singleGreen{0, 255, 0, 255};
  renderer.updateTexture(singleLevelTexture, singleGreen);
  Scene singleLevel = blackScene();
  singleLevel.lighting.ambientColor = glm::vec3(1.0f);
  singleLevel.objects.push_back(
      {textureMesh, singleLevelMaterial, glm::translate(glm::mat4(1), {0, 0, -2})});
  renderer.renderFrame(singleLevel);
  const graphics::Pixel singleLevelPixel = pixelAt(device, extent.width / 2, extent.height / 2);
  require(singleLevelPixel.g > 220 && singleLevelPixel.r < 35,
          "single-level texture updates must upload pixels in place before the next draw");

  const ImageData image{.width = 2, .height = 2,
      .rgba8 = {255, 0, 0, 255, 0, 0, 255, 255,
                0, 255, 0, 255, 255, 255, 0, 255},
      .colorSpace = ImageColorSpace::Linear};
  const TextureOptions sampling{.minFilter = TextureFilter::Nearest,
      .magFilter = TextureFilter::Nearest, .mipFilter = TextureFilter::Nearest,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = false};
  const TextureHandle texture = renderer.createTexture(image, sampling);
  MaterialDesc texturedDesc;
  texturedDesc.baseColorTexture = texture;
  const MaterialHandle texturedMaterial = renderer.createMaterial(texturedDesc);
  Scene textured = blackScene();
  textured.lighting.ambientColor = glm::vec3(1.0f);
  textured.objects.push_back({textureMesh, texturedMaterial, glm::translate(glm::mat4(1), {0, 0, -2})});

  renderer.renderFrame(textured);
  graphics::Pixel sampled = pixelAt(device, extent.width / 2, extent.height / 2);
  require(sampled.r > 220 && sampled.g < 35 && sampled.b < 35,
          "a texture's nearest/clamp sampler options must select its edge texel");

  const std::array<std::uint8_t, 16> greenPixels{
      0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
  const std::array<std::uint8_t, 16> bluePixels{
      0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
  const std::array<std::array<std::uint8_t, 16>, 6> repeatedUpdates{
      greenPixels, bluePixels, greenPixels, bluePixels, greenPixels, bluePixels};
  for (const auto& pixels : repeatedUpdates) {
    renderer.updateTexture(texture, pixels);
    renderer.renderFrame(textured);
  }
  sampled = pixelAt(device, extent.width / 2, extent.height / 2);
  require(sampled.b > 220 && sampled.r < 35 && sampled.g < 35,
          "texture updates must affect the next draw and remain valid across in-flight frames");

  bool rejectedShortUpdate = false;
  try {
    const std::array<std::uint8_t, 4> shortPixels{255, 0, 0, 255};
    renderer.updateTexture(texture, shortPixels);
  } catch (const std::invalid_argument&) {
    rejectedShortUpdate = true;
  }
  require(rejectedShortUpdate, "texture updates must reject buffers with the wrong dimensions");

  const auto solidPixels = [](core::Extent2D size, std::array<std::uint8_t, 4> color) {
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size.width) * size.height * 4U);
    for (std::size_t offset = 0; offset < pixels.size(); offset += 4U) {
      std::copy(color.begin(), color.end(), pixels.data() + offset);
    }
    return pixels;
  };
  MeshData minifiedMeshData = quad(0.2f, 0.2f);
  for (Vertex& vertex : minifiedMeshData.vertices) {
    vertex.texCoord = {vertex.position.x < 0.0f ? 0.0f : 8.0f,
                       vertex.position.y < 0.0f ? 0.0f : 8.0f};
  }
  const MeshHandle minifiedMesh = renderer.createMesh(minifiedMeshData);
  constexpr core::Extent2D mipExtent{64, 64};
  const ImageData mipImage{.width = mipExtent.width, .height = mipExtent.height,
      .rgba8 = solidPixels(mipExtent, {255, 0, 255, 255}), .colorSpace = ImageColorSpace::Linear};
  const TextureHandle mipTexture = renderer.createTexture(mipImage);
  MaterialDesc mipDesc;
  mipDesc.baseColorTexture = mipTexture;
  const MaterialHandle mipMaterialA = renderer.createMaterial(mipDesc);
  const MaterialHandle mipMaterialB = renderer.createMaterial(mipDesc);
  Scene minified = blackScene();
  minified.lighting.ambientColor = glm::vec3(1.0f);
  minified.objects = {
      {minifiedMesh, mipMaterialA, glm::translate(glm::mat4(1.0f), {-0.35f, 0.0f, -2.0f})},
      {minifiedMesh, mipMaterialB, glm::translate(glm::mat4(1.0f), {0.35f, 0.0f, -2.0f})}};
  renderer.renderFrame(minified);
  const std::array<std::array<std::uint8_t, 4>, 6> mipUpdates{{
      {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
      {255, 255, 0, 255}, {255, 255, 255, 255}, {0, 255, 255, 255}}};
  for (const auto color : mipUpdates) {
    const std::vector<std::uint8_t> pixels = solidPixels(mipExtent, color);
    renderer.updateTexture(mipTexture, pixels);
    renderer.renderFrame(minified);
  }
  const auto leftMipSample = projectedPixel(minified.camera, extent, {-0.35f, 0.0f, -2.0f});
  const auto rightMipSample = projectedPixel(minified.camera, extent, {0.35f, 0.0f, -2.0f});
  const graphics::Pixel leftMip = pixelAt(device, leftMipSample[0], leftMipSample[1]);
  const graphics::Pixel rightMip = pixelAt(device, rightMipSample[0], rightMipSample[1]);
  require(leftMip.g > 220 && leftMip.b > 220 && leftMip.r < 35 &&
              rightMip.g > 220 && rightMip.b > 220 && rightMip.r < 35,
          "minified draws sharing a texture must see refreshed mip levels after in-flight updates");

  const MeshHandle emitterMesh = renderer.createMesh(quad(0.4f, 0.5f));
  const MaterialHandle sharedEmitter = renderer.createMaterial(emissive({0.2f, 0.2f, 0.2f}));
  Scene emitters = blackScene();
  SceneObject redEmitter{emitterMesh, sharedEmitter,
                         glm::translate(glm::mat4(1.0f), {-0.6f, 0.0f, -2.0f})};
  redEmitter.emissiveMultiplier = {3.0f, 0.0f, 0.0f};
  SceneObject greenEmitter{emitterMesh, sharedEmitter,
                           glm::translate(glm::mat4(1.0f), {0.6f, 0.0f, -2.0f})};
  greenEmitter.emissiveMultiplier = {0.0f, 3.0f, 0.0f};
  emitters.objects = {redEmitter, greenEmitter};
  renderer.renderFrame(emitters);
  const auto redPixel = projectedPixel(emitters.camera, extent, {-0.6f, 0.0f, -2.0f});
  const auto greenPixel = projectedPixel(emitters.camera, extent, {0.6f, 0.0f, -2.0f});
  const graphics::Pixel red = pixelAt(device, redPixel[0], redPixel[1]);
  const graphics::Pixel green = pixelAt(device, greenPixel[0], greenPixel[1]);
  require(red.r > red.g * 2 && green.g > green.r * 2,
          "instances sharing a material must apply independent emissive multipliers");
}

void testIndependentTextureFilters(bool validation) {
  constexpr core::Extent2D extent{96, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);

  const auto stripeImage = [](std::uint32_t size, const auto& colorAtX) {
    ImageData image{.width = size, .height = size, .colorSpace = ImageColorSpace::Linear};
    image.rgba8.resize(static_cast<std::size_t>(size) * size * 4U);
    for (std::uint32_t y = 0; y < size; ++y) {
      for (std::uint32_t x = 0; x < size; ++x) {
        const std::array<std::uint8_t, 4> color = colorAtX(x);
        const std::size_t offset = (static_cast<std::size_t>(y) * size + x) * 4U;
        std::copy(color.begin(), color.end(), image.rgba8.data() + offset);
      }
    }
    return image;
  };
  const TextureOptions filters{.minFilter = TextureFilter::Linear,
      .magFilter = TextureFilter::Nearest, .mipFilter = TextureFilter::Linear,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = true};
  const ImageData splitImage = stripeImage(32, [](std::uint32_t x) {
    return x < 16U ? std::array<std::uint8_t, 4>{255, 0, 0, 255}
                   : std::array<std::uint8_t, 4>{0, 0, 255, 255};
  });
  const TextureHandle splitTexture = renderer.createTexture(splitImage, filters);
  MaterialDesc splitDesc;
  splitDesc.baseColorTexture = splitTexture;
  const MaterialHandle splitMaterial = renderer.createMaterial(splitDesc);
  const MeshHandle magnifiedMesh = renderer.createMesh(quad(1.2f, 1.2f));
  const MeshHandle minifiedMesh = renderer.createMesh(quad(0.15f, 0.15f));
  Scene scales = blackScene();
  scales.lighting.ambientColor = glm::vec3(1.0f);
  scales.objects = {
      {magnifiedMesh, splitMaterial, glm::translate(glm::mat4(1.0f), {-0.6f, 0.0f, -2.0f})},
      {minifiedMesh, splitMaterial, glm::translate(glm::mat4(1.0f), {1.4f, 0.0f, -2.0f})}};
  renderer.renderFrame(scales);
  const auto magnifiedPoint = projectedPixel(scales.camera, extent, {-0.6f, 0.0f, -2.0f});
  const auto minifiedPoint = projectedPixel(scales.camera, extent, {1.4f, 0.0f, -2.0f});
  const graphics::Pixel magnified = pixelAt(device, magnifiedPoint[0], magnifiedPoint[1]);
  const graphics::Pixel minified = pixelAt(device, minifiedPoint[0], minifiedPoint[1]);
  require((magnified.r > 220 && magnified.b < 35) || (magnified.b > 220 && magnified.r < 35),
          "magnification must use the independent nearest magnification filter");
  require(minified.r > 70 && minified.b > 70 &&
              std::abs(static_cast<int>(minified.r) - static_cast<int>(minified.b)) < 100,
          "minification must use the independent linear minification filter and generated mip chain");

  const ImageData mipImage = stripeImage(8, [](std::uint32_t x) {
    constexpr std::array<bool, 8> redColumn{false, false, true, true, true, true, false, false};
    return redColumn[x] ? std::array<std::uint8_t, 4>{255, 0, 0, 255}
                        : std::array<std::uint8_t, 4>{0, 0, 255, 255};
  });
  const TextureOptions nearestMip{.minFilter = TextureFilter::Linear,
      .magFilter = TextureFilter::Nearest, .mipFilter = TextureFilter::Nearest,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = true};
  const TextureOptions linearMip{.minFilter = TextureFilter::Linear,
      .magFilter = TextureFilter::Nearest, .mipFilter = TextureFilter::Linear,
      .addressMode = TextureAddressMode::ClampToEdge, .generateMipmaps = true};
  MaterialDesc nearestMipDesc;
  nearestMipDesc.baseColorTexture = renderer.createTexture(mipImage, nearestMip);
  MaterialDesc linearMipDesc;
  linearMipDesc.baseColorTexture = renderer.createTexture(mipImage, linearMip);
  const MaterialHandle nearestMipMaterial = renderer.createMaterial(nearestMipDesc);
  const MaterialHandle linearMipMaterial = renderer.createMaterial(linearMipDesc);
  const MeshHandle mipSelectionMesh = renderer.createMesh(quad(0.1f, 0.1f));
  Scene mipSelection = blackScene();
  mipSelection.lighting.ambientColor = glm::vec3(1.0f);
  mipSelection.objects = {
      {mipSelectionMesh, nearestMipMaterial, glm::translate(glm::mat4(1.0f), {-0.34375f, 0.0f, -2.0f})},
      {mipSelectionMesh, linearMipMaterial, glm::translate(glm::mat4(1.0f), {0.34375f, 0.0f, -2.0f})}};
  renderer.renderFrame(mipSelection);
  const auto nearestMipPoint = projectedPixel(mipSelection.camera, extent, {-0.34375f, 0.0f, -2.0f});
  const auto linearMipPoint = projectedPixel(mipSelection.camera, extent, {0.34375f, 0.0f, -2.0f});
  const graphics::Pixel nearestMipPixel = pixelAt(device, nearestMipPoint[0], nearestMipPoint[1]);
  const graphics::Pixel linearMipPixel = pixelAt(device, linearMipPoint[0], linearMipPoint[1]);
  require(nearestMipPixel.r > 200 && nearestMipPixel.b < 50 &&
              linearMipPixel.r + 8 < nearestMipPixel.r &&
              linearMipPixel.b > nearestMipPixel.b + 40,
          "linear mip filtering must blend adjacent mip levels while nearest selects one level");
}

void testTransparentViewDepthAndZeroScale(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer);

  const MeshHandle surface = renderer.createMesh(quad(4.0f, 1.5f));
  MaterialDesc zeroScaleDesc = emissive({0.0f, 8.0f, 0.0f});
  const MaterialHandle zeroScaleMat = renderer.createMaterial(zeroScaleDesc);
  MaterialDesc nearDesc = emissive({1.0f, 0.0f, 0.0f});
  nearDesc.baseColor.a = 0.5f;
  nearDesc.alphaMode = AlphaMode::Blend;
  const MaterialHandle nearMat = renderer.createMaterial(nearDesc);
  MaterialDesc farDesc = emissive({0.0f, 0.0f, 1.0f});
  farDesc.baseColor.a = 0.5f;
  farDesc.alphaMode = AlphaMode::Blend;
  const MaterialHandle farMat = renderer.createMaterial(farDesc);

  Scene scene = blackScene();
  const glm::vec3 nearCenter{3.0f, 0.0f, -4.0f};
  const glm::vec3 farCenter{0.0f, 0.0f, -4.5f};
  require(glm::length(nearCenter) > glm::length(farCenter) &&
              std::abs(nearCenter.z) < std::abs(farCenter.z),
          "transparent fixture must separate radial distance from view depth");
  const glm::mat4 collapsed = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f}) *
                              glm::scale(glm::mat4(1.0f), glm::vec3(0.0f));
  scene.objects = {{surface, zeroScaleMat, collapsed},
                   {surface, nearMat, glm::translate(glm::mat4(1.0f), nearCenter)},
                   {surface, farMat, glm::translate(glm::mat4(1.0f), farCenter)}};
  renderer.renderFrame(scene);
  const graphics::Pixel center = pixelAt(device, extent.width / 2, extent.height / 2);
  require(center.r > center.b + 20 && center.r > 150 && center.g < 10,
          "view-depth sorting must put the nearer translucent quad on top of the farther one");
}

void testSkinnedHandednessLighting(bool validation) {
  constexpr core::Extent2D extent{96, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer);

  MeshData source = quad();
  for (Vertex& vertex : source.vertices) {
    vertex.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    vertex.joints = glm::uvec4(0);
    vertex.weights = {1.0f, 0.0f, 0.0f, 0.0f};
  }
  const MeshHandle mesh = renderer.createMesh(source);
  MaterialDesc litDesc;
  litDesc.baseColor = {0.8f, 0.75f, 0.65f, 1.0f};
  litDesc.roughness = 0.8f;
  litDesc.doubleSided = false;
  const MaterialHandle material = renderer.createMaterial(litDesc);
  const glm::mat4 reflection = glm::scale(glm::mat4(1.0f), {-1.0f, 1.0f, 1.0f});
  const glm::mat4 translated = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -2.0f});
  auto lightScene = [] {
    Scene scene = blackScene();
    scene.lighting.directional.direction = {0.0f, 0.0f, -1.0f};
    scene.lighting.directional.color = glm::vec3(1.0f);
    scene.lighting.directional.intensity = 4.0f;
    scene.lighting.directional.shadowCascades = 1;
    return scene;
  };
  auto requireLitCenter = [&device, extent](std::string_view message) {
    const graphics::Pixel center = pixelAt(device, extent.width / 2, extent.height / 2);
    require(center.r > 25 && center.g > 20 && center.b > 15, message);
  };

  Scene baseline = lightScene();
  baseline.objects.push_back({mesh, material, translated});
  renderer.renderFrame(baseline);
  const graphics::Pixel baselinePixel = pixelAt(device, extent.width / 2, extent.height / 2);
  require(baselinePixel.r > 25 && baselinePixel.g > 20 && baselinePixel.b > 15,
          "a non-emissive surface must receive directional PBR lighting");

  Scene mirroredModel = lightScene();
  mirroredModel.objects.push_back({mesh, material, translated * reflection});
  renderer.renderFrame(mirroredModel);
  requireLitCenter("a non-skinned mirrored model must preserve correctly oriented lighting");

  // The negative actor and palette transforms cancel. Their effective
  // handedness, rather than either transform in isolation, must orient normals
  // and the single-sided raster pipeline.
  Scene canceled = lightScene();
  SceneObject canceledObject{mesh, material, translated * reflection};
  canceledObject.joints = {reflection};
  canceled.objects.push_back(std::move(canceledObject));
  renderer.renderFrame(canceled);
  requireLitCenter("a mirrored skinned transform canceled by its model must remain lit");

  // A negative bone alone changes the effective orientation and must remain
  // visible with correctly oriented lighting normals.
  Scene reflectedBone = lightScene();
  SceneObject reflectedObject{mesh, material, translated};
  reflectedObject.joints = {reflection};
  reflectedBone.objects.push_back(std::move(reflectedObject));
  renderer.renderFrame(reflectedBone);
  requireLitCenter("a reflected skin palette must orient lit normals and winding");

  Scene backSide = lightScene();
  backSide.camera.position = {0.0f, 0.0f, -4.0f};
  backSide.camera.target = {0.0f, 0.0f, 0.0f};
  backSide.lighting.ambientColor = glm::vec3(0.5f);
  SceneObject backFacingObject{mesh, material, translated};
  backFacingObject.joints = {glm::mat4(1.0f)};
  backSide.objects.push_back(std::move(backFacingObject));
  renderer.renderFrame(backSide);
  const graphics::Pixel rejectedBackFace = pixelAt(device, extent.width / 2, extent.height / 2);
  require(rejectedBackFace.r < 5 && rejectedBackFace.g < 5 && rejectedBackFace.b < 5,
          "no-cull skinned draws must still reject the back side of single-sided materials");

  // Joint zero is singular and unused; joint one is the sole positive-weight
  // influence. Effective handedness must follow the influencing joint, not
  // joints.front().
  MeshData sparseInfluence = source;
  for (Vertex& vertex : sparseInfluence.vertices) {
    vertex.joints = glm::uvec4(0, 1, 1, 1);
    vertex.weights = {0.0f, 1.0f, 0.0f, 0.0f};
  }
  const MeshHandle sparseMesh = renderer.createMesh(sparseInfluence);
  Scene singularUnusedFirst = lightScene();
  SceneObject sparseObject{sparseMesh, material, translated};
  sparseObject.joints = {glm::mat4(0.0f), reflection};
  singularUnusedFirst.objects.push_back(std::move(sparseObject));
  renderer.renderFrame(singularUnusedFirst);
  requireLitCenter("a singular unused first joint must not hide a valid reflected influence");

  MeshData noInfluence = source;
  for (Vertex& vertex : noInfluence.vertices) vertex.weights = glm::vec4(0.0f);
  const MeshHandle noInfluenceMesh = renderer.createMesh(noInfluence);
  Scene zeroWeights = lightScene();
  SceneObject zeroWeightObject{noInfluenceMesh, material, translated * reflection};
  zeroWeightObject.joints = {reflection};
  zeroWeights.objects.push_back(std::move(zeroWeightObject));
  renderer.renderFrame(zeroWeights);
  requireLitCenter("zero-weight skinning must fall back to model handedness, not the first palette entry");

  // Two triangles with opposite effective signs share one draw. The draw must
  // avoid a single global cull orientation, while single-sided shading keeps
  // the front side of each transformed piece lit.
  MeshData mixed = quad(0.25f, 0.35f);
  for (Vertex& vertex : mixed.vertices) {
    vertex.position.x -= 0.45f;
    vertex.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    vertex.joints = glm::uvec4(0);
    vertex.weights = {1.0f, 0.0f, 0.0f, 0.0f};
  }
  MeshData right = quad(0.25f, 0.35f);
  for (Vertex& vertex : right.vertices) {
    vertex.position.x += 0.45f;
    vertex.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    vertex.joints = glm::uvec4(1);
    vertex.weights = {1.0f, 0.0f, 0.0f, 0.0f};
  }
  mixed.vertices.insert(mixed.vertices.end(), right.vertices.begin(), right.vertices.end());
  for (const std::uint32_t index : right.indices) mixed.indices.push_back(index + 4U);
  const MeshHandle mixedMesh = renderer.createMesh(mixed);
  const glm::mat4 reflectRight =
      glm::translate(glm::mat4(1.0f), {0.9f, 0.0f, 0.0f}) * reflection;
  Scene mixedScene = lightScene();
  SceneObject mixedObject{mixedMesh, material, translated};
  mixedObject.joints = {glm::mat4(1.0f), reflectRight};
  mixedScene.objects.push_back(std::move(mixedObject));
  renderer.renderFrame(mixedScene);
  const auto leftPixel = projectedPixel(mixedScene.camera, extent, {-0.45f, 0.0f, -2.0f});
  const auto rightPixel = projectedPixel(mixedScene.camera, extent, {0.45f, 0.0f, -2.0f});
  const graphics::Pixel leftLit = pixelAt(device, leftPixel[0], leftPixel[1]);
  const graphics::Pixel rightLit = pixelAt(device, rightPixel[0], rightPixel[1]);
  require(leftLit.r > 25 && rightLit.r > 25,
          "mixed-sign skin influences must keep both single-sided regions visible and lit");

  // A +Y normal-map sample specifically exercises the bitangent sign from a
  // reflected bone. Enable AO so the matching prepass vertex/fragment path is
  // also exercised; direct light remains independent of occlusion.
  const TextureHandle normalTexture = renderer.createTexture(
      ImageData{.width = 1, .height = 1, .rgba8 = {128, 230, 200, 255},
                .colorSpace = ImageColorSpace::Linear});
  MaterialDesc normalDesc = litDesc;
  normalDesc.normalTexture = normalTexture;
  const MaterialHandle normalMaterial = renderer.createMaterial(normalDesc);
  RenderSettings aoSettings = renderer.settings();
  aoSettings.ao = true;
  renderer.setSettings(aoSettings);
  Scene normalMapped = lightScene();
  normalMapped.lighting.directional.direction = {0.0f, -0.8f, -0.6f};
  SceneObject mappedObject{mesh, normalMaterial, translated};
  mappedObject.joints = {reflection};
  normalMapped.objects.push_back(std::move(mappedObject));
  renderer.renderFrame(normalMapped);
  requireLitCenter("normal-map bitangents must include reflected skin handedness in scene and prepass");
}

void testCullingShadowsAndDebugLines(bool validation) {
  constexpr core::Extent2D extent{128, 96};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::ACES);
  const MeshHandle surface = renderer.createMesh(quad());
  MaterialDesc matteDesc;
  matteDesc.baseColor = {0.9f, 0.9f, 0.9f, 1.0f};
  matteDesc.roughness = 1.0f;
  const MaterialHandle matte = renderer.createMaterial(matteDesc);

  // The caster lies beyond the camera frustum; its directional shadow lands on a visible receiver.
  Scene shadowScene = blackScene();
  shadowScene.camera.verticalFovRadians = glm::half_pi<float>();
  shadowScene.lighting.ambientColor = glm::vec3(0.02f);
  shadowScene.lighting.directional.direction = {-1.0f, 0.0f, -1.0f};
  shadowScene.lighting.directional.color = glm::vec3(1.0f);
  shadowScene.lighting.directional.intensity = 4.0f;
  shadowScene.lighting.directional.shadowExtent = 12.0f;
  shadowScene.lighting.directional.shadowMapSize = 256;
  shadowScene.lighting.directional.shadowCascades = 2;
  const MeshHandle receiver = renderer.createMesh(quad(7.0f, 2.0f));
  const MaterialHandle receiverMat = renderer.createMaterial(matteDesc);
  const MaterialHandle casterMat = renderer.createMaterial(emissive({0.0f, 0.0f, 0.0f}));
  shadowScene.objects = {{receiver, receiverMat, glm::translate(glm::mat4(1), {0, 0, -4})},
                         {surface, casterMat,
                          glm::translate(glm::mat4(1), {6.0f, 0.0f, -2.0f})}};
  renderer.renderFrame(shadowScene);
  const graphics::Pixel withOffscreenCaster = pixelAt(device, 112, 48);
  shadowScene.objects.back().castShadow = false;
  renderer.renderFrame(shadowScene);
  const graphics::Pixel withoutShadowFlag = pixelAt(device, 112, 48);
  require(withoutShadowFlag.r > withOffscreenCaster.r + 10,
          "SceneObject::castShadow must suppress only the instance's shadow contribution");
  shadowScene.objects.pop_back();
  renderer.renderFrame(shadowScene);
  const graphics::Pixel withoutCaster = pixelAt(device, 112, 48);
  require(withoutCaster.r > withOffscreenCaster.r + 10,
          "offscreen geometry must remain a shadow caster for visible receiver pixels");
  require(std::abs(static_cast<int>(withoutShadowFlag.r) - withoutCaster.r) < 4,
          "disabling castShadow must match removing the offscreen caster");

  // Main-pass clipping must not leak an offscreen emissive primitive onto the image.
  Scene clipped = blackScene();
  const MaterialHandle bright = renderer.createMaterial(emissive({8.0f, 0.0f, 0.0f}));
  clipped.objects = {{surface, bright, glm::translate(glm::mat4(1), {80.0f, 0.0f, -2.0f})}};
  renderer.renderFrame(clipped);
  const graphics::Pixel outside = pixelAt(device, extent.width / 2, extent.height / 2);
  require(outside.r < 5 && outside.g < 5 && outside.b < 5,
          "frustum-culled offscreen geometry must not affect visible pixels");

  Scene debug = blackScene();
  debug.debugLines.addLine({-1.1f, 0.0f, -2.0f}, {1.1f, 0.0f, -2.0f}, {0.0f, 1.0f, 0.0f, 1.0f});
  renderer.renderFrame(debug);
  const auto pixels = device.pixels();
  const bool greenLineVisible = std::ranges::any_of(pixels, [](const graphics::Pixel& pixel) {
    return pixel.g > 180 && pixel.g > pixel.r * 2 && pixel.g > pixel.b * 2;
  });
  require(greenLineVisible, "DebugDraw3D line geometry must produce visible output pixels");
}

void testOffscreenRoofShadowWithCascades(bool validation) {
  constexpr core::Extent2D extent{96, 96};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::ACES);

  const MeshHandle plane = renderer.createMesh(horizontalPlane(3.0f));
  const MeshHandle roof = renderer.createMesh(horizontalPlane(1.8f));
  MaterialDesc groundDesc;
  groundDesc.baseColor = {0.85f, 0.85f, 0.85f, 1.0f};
  groundDesc.roughness = 1.0f;
  const MaterialHandle groundMat = renderer.createMaterial(groundDesc);
  const MaterialHandle roofMat = renderer.createMaterial(groundDesc);

  Scene scene = blackScene();
  scene.camera.verticalFovRadians = glm::radians(45.0f);
  scene.camera.nearPlane = 0.1f;
  scene.camera.farPlane = 20.0f;
  scene.lighting.ambientColor = glm::vec3(0.025f);
  scene.lighting.directional.direction = {0.0f, -1.0f, 0.0f};
  scene.lighting.directional.color = glm::vec3(1.0f);
  scene.lighting.directional.intensity = 5.0f;
  scene.lighting.directional.shadowExtent = 10.0f;
  scene.lighting.directional.shadowNear = 0.1f;
  scene.lighting.directional.shadowFar = 20.0f;
  scene.lighting.directional.shadowMapSize = 256;
  scene.lighting.directional.shadowCascades = 2;
  const glm::vec3 groundPoint{0.0f, -1.0f, -4.0f};
  const glm::vec3 roofCenter{0.0f, 5.0f, -4.0f};
  const glm::vec4 roofClip =
      scene.camera.projection(1.0f) * scene.camera.view() * glm::vec4(roofCenter, 1.0f);
  require(std::abs(roofClip.y / roofClip.w) > 1.0f,
          "horizontal roof fixture must lie outside the camera frustum");

  scene.objects = {{plane, groundMat, glm::translate(glm::mat4(1.0f), {0.0f, -1.0f, -4.0f})},
                   {roof, roofMat, glm::translate(glm::mat4(1.0f), roofCenter)}};
  const auto sample = projectedPixel(scene.camera, extent, groundPoint);
  renderer.renderFrame(scene);
  const graphics::Pixel shadowed = pixelAt(device, sample[0], sample[1]);
  scene.objects.pop_back();
  renderer.renderFrame(scene);
  const graphics::Pixel lit = pixelAt(device, sample[0], sample[1]);
  if (lit.r <= shadowed.r + 15) {
    throw std::runtime_error(
        "off-frustum roof shadow comparison failed: lit RGB(" + std::to_string(lit.r) + "," +
        std::to_string(lit.g) + "," + std::to_string(lit.b) + "), shadowed RGB(" +
        std::to_string(shadowed.r) + "," + std::to_string(shadowed.g) + "," +
        std::to_string(shadowed.b) + ")");
  }
}

void testPerFrameSettings(bool validation) {
  constexpr core::Extent2D extent{64, 64};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);
  const MeshHandle mesh = renderer.createMesh(quad());
  const MaterialHandle material = renderer.createMaterial(emissive({0.18f, 0.18f, 0.18f}));
  Scene scene = blackScene();
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1), {0, 0, -2})});

  const RenderSettings stored = renderer.settings();
  RenderSettings brighter = stored;
  brighter.exposureEV = 2.0f;
  renderer.renderFrame(scene, stored);
  const graphics::Pixel baseline = pixelAt(device, extent.width / 2, extent.height / 2);
  renderer.renderFrame(scene, brighter);
  const graphics::Pixel exposed = pixelAt(device, extent.width / 2, extent.height / 2);
  renderer.renderFrame(scene);
  const graphics::Pixel returnedToBaseline = pixelAt(device, extent.width / 2, extent.height / 2);
  require(exposed.r > baseline.r + 20 && std::abs(returnedToBaseline.r - baseline.r) <= 1,
          "renderFrame settings must apply to one frame and alternate without leaking");
  require(renderer.settings().exposureEV == stored.exposureEV,
          "renderFrame settings must not replace the settings used by default frames");

  scene.lighting.directional.intensity = -1.0f;
  bool renderRejected = false;
  try {
    renderer.renderFrame(scene, brighter);
  } catch (const std::invalid_argument&) {
    renderRejected = true;
  }
  scene.lighting.directional.intensity = 0.0f;
  require(renderRejected, "renderFrame must reject an invalid scene when using per-frame settings");

  RenderSettings invalid = brighter;
  invalid.exposureEV = 17.0f;
  bool rejected = false;
  try {
    renderer.renderFrame(scene, invalid);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "renderFrame must reject invalid per-frame settings");
  renderer.renderFrame(scene);
  const graphics::Pixel afterRejected = pixelAt(device, extent.width / 2, extent.height / 2);
  require(renderer.settings().exposureEV == stored.exposureEV &&
              std::abs(afterRejected.r - baseline.r) <= 1,
          "rejected per-frame settings must leave stored settings and default rendering unchanged");

  RenderSettings invalidFill = stored;
  invalidFill.ambientFillIntensity = -0.1f;
  RenderSettings invalidToon = stored;
  invalidToon.toonSteps = 1U;
  const auto isRejected = [&](const RenderSettings& invalidSettings) {
    try {
      renderer.renderFrame(scene, invalidSettings);
    } catch (const std::invalid_argument&) {
      return true;
    }
    return false;
  };
  require(isRejected(invalidFill) && isRejected(invalidToon),
          "renderFrame must reject negative ambient fill and toon band counts below two");
}

void testToneMappingAndPointHalo(bool validation) {
  constexpr core::Extent2D extent{96, 48};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::ACES);
  const MeshHandle surface = renderer.createMesh(quad(0.55f, 0.7f));
  const MaterialHandle dim = renderer.createMaterial(emissive({0.18f, 0.18f, 0.18f}));
  const MaterialHandle hot = renderer.createMaterial(emissive({4.0f, 4.0f, 4.0f}));
  Scene patches = blackScene();
  patches.objects = {{surface, dim, glm::translate(glm::mat4(1), {-1.0f, 0.0f, -2.0f})},
                     {surface, hot, glm::translate(glm::mat4(1), {1.0f, 0.0f, -2.0f})}};
  renderer.renderFrame(patches);
  const graphics::Pixel mid = pixelAt(device, 36, 24);
  const graphics::Pixel bright = pixelAt(device, 60, 24);
  require(bright.r > mid.r + 60 && bright.r > 220,
          "ACES tone mapping must preserve visible distinctions while compressing HDR emissive values");
  RenderSettings exposed = renderer.settings();
  exposed.exposureEV = 1.0f;
  renderer.setSettings(exposed);
  renderer.renderFrame(patches);
  const graphics::Pixel exposedMid = pixelAt(device, 36, 24);
  require(exposedMid.r > mid.r + 10,
          "one stop of exposure must visibly raise scene radiance before tone mapping");

  setSimpleOutput(renderer, ToneMap::ACES);
  auto glowSettings = renderer.settings();
  glowSettings.pointGlow = true;
  renderer.setSettings(glowSettings);
  Scene halo = blackScene();
  halo.sky.enabled = true;
  halo.sky.zenithColor = glm::vec3(0.0f);
  halo.sky.horizonColor = glm::vec3(0.0f);
  halo.sky.fogColor = glm::vec3(0.0f);
  halo.sky.starDensity = 0.0f;
  halo.sky.fogDensity = 0.0f;
  halo.lighting.pointLights.push_back({{0, 0, -4}, {1.0f, 0.35f, 0.08f}, 50.0f, 0.25f, 0.0f});
  renderer.renderFrame(halo);
  const graphics::Pixel noHalo = pixelAt(device, extent.width / 2, extent.height / 2);
  halo.lighting.pointLights[0].glowRadius = 0.6f;
  renderer.renderFrame(halo);
  const graphics::Pixel withHalo = pixelAt(device, extent.width / 2, extent.height / 2);
  require(withHalo.r > noHalo.r + 10 && withHalo.r > withHalo.b + 10,
          "enabling pointGlow must produce a warm world-space halo on the HDR background");
}

void testAmbientFillToonAndBrightPassBloom(bool validation) {
  constexpr core::Extent2D extent{128, 128};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::Linear);

  const MeshHandle surface = renderer.createMesh(quad(0.12f, 0.12f));
  MaterialDesc matteDesc;
  matteDesc.baseColor = {0.8f, 0.4f, 0.2f, 1.0f};
  matteDesc.roughness = 1.0f;
  const MaterialHandle matte = renderer.createMaterial(matteDesc);

  Scene ambient = blackScene();
  ambient.lighting.ambientColor = {0.24f, 0.12f, 0.06f};
  SceneObject ambientObject{surface, matte,
                            glm::translate(glm::mat4(1), {0, 0, -2})};
  ambientObject.castShadow = false;
  ambient.objects.push_back(ambientObject);
  RenderSettings settings = renderer.settings();
  settings.ambientFillIntensity = 0.0f;
  renderer.setSettings(settings);
  renderer.renderFrame(ambient);
  const graphics::Pixel noFill =
      pixelAt(device, extent.width / 2, extent.height / 2);
  settings.ambientFillIntensity = 2.0f;
  renderer.setSettings(settings);
  renderer.renderFrame(ambient);
  const graphics::Pixel coloredFill =
      pixelAt(device, extent.width / 2, extent.height / 2);
  require(coloredFill.r > noFill.r + 20 && coloredFill.g > noFill.g + 10 &&
              coloredFill.b > noFill.b + 5 && coloredFill.r > coloredFill.g &&
              coloredFill.g > coloredFill.b,
          "ambient fill gain must brighten shadowed faces while preserving the "
          "scene tint and albedo saturation");

  Scene toon = blackScene();
  toon.lighting.ambientColor = glm::vec3(0.0f);
  toon.lighting.directional.color = glm::vec3(1.0f);
  toon.lighting.directional.intensity = 1.5f;
  toon.objects.push_back(ambientObject);
  settings.ambientFillIntensity = 0.0f;
  settings.toonShading = false;
  renderer.setSettings(settings);
  const auto renderAtLightAngle = [&](float nDotL) {
    toon.lighting.directional.direction = {-std::sqrt(1.0f - nDotL * nDotL),
                                           0.0f, -nDotL};
    renderer.renderFrame(toon);
    return pixelAt(device, extent.width / 2, extent.height / 2).r;
  };
  const int smoothLow = renderAtLightAngle(0.45f);
  const int smoothHigh = renderAtLightAngle(0.55f);
  settings.toonShading = true;
  settings.toonSteps = 4;
  renderer.setSettings(settings);
  const int toonLow = renderAtLightAngle(0.45f);
  const int toonHigh = renderAtLightAngle(0.55f);
  require(std::abs(toonHigh - toonLow) > std::abs(smoothHigh - smoothLow) + 8,
          "toon shading must visibly quantize direct diffuse response while "
          "leaving the opt-out smooth");

  const MaterialHandle dim =
      renderer.createMaterial(emissive({0.4f, 0.4f, 0.4f}));
  const MaterialHandle hot =
      renderer.createMaterial(emissive({4.0f, 4.0f, 4.0f}));
  Scene highlights = blackScene();
  const glm::vec3 highlightPosition{0.65f, 0.0f, -2.0f};
  const auto highlightCenter =
      projectedPixel(highlights.camera, extent, highlightPosition);
  const std::uint32_t sampleOffset = 9U;
  settings.toonShading = false;
  settings.bloom = false;
  settings.bloomThreshold = 1.6f;
  settings.bloomSoftKnee = 0.0f;
  settings.bloomIntensity = 1.0f;
  highlights.objects = {
      {surface, dim, glm::translate(glm::mat4(1), highlightPosition)}};
  renderer.setSettings(settings);
  renderer.renderFrame(highlights);
  const graphics::Pixel dimWithoutBloom =
      pixelAt(device, highlightCenter[0] + sampleOffset, highlightCenter[1]);
  settings.bloom = true;
  renderer.setSettings(settings);
  renderer.renderFrame(highlights);
  const graphics::Pixel dimWithBloom =
      pixelAt(device, highlightCenter[0] + sampleOffset, highlightCenter[1]);
  require(std::abs(static_cast<int>(dimWithBloom.r) - dimWithoutBloom.r) <= 1,
          "bright-pass bloom must suppress sub-threshold colors");

  highlights.objects = {
      {surface, hot, glm::translate(glm::mat4(1), highlightPosition)}};
  settings.bloom = false;
  renderer.setSettings(settings);
  renderer.renderFrame(highlights);
  const graphics::Pixel hotWithoutBloom =
      pixelAt(device, highlightCenter[0] + sampleOffset, highlightCenter[1]);
  settings.bloom = true;
  renderer.setSettings(settings);
  renderer.renderFrame(highlights);
  const graphics::Pixel hotWithBloom =
      pixelAt(device, highlightCenter[0] + sampleOffset, highlightCenter[1]);
  const graphics::Pixel farFromHighlight = pixelAt(device, 8, 8);
  require(hotWithBloom.r > hotWithoutBloom.r + 4 &&
              hotWithBloom.r > farFromHighlight.r + 4,
          "bright-pass bloom must visibly localize around scene highlights");

  settings.bloomThreshold = 10.0f;
  renderer.setSettings(settings);
  renderer.renderFrame(highlights);
  const graphics::Pixel thresholdedGlow =
      pixelAt(device, highlightCenter[0] + sampleOffset, highlightCenter[1]);
  require(hotWithBloom.r > thresholdedGlow.r + 4,
          "raising the bright-pass threshold must remove bloom from scene "
          "highlights");
}

#ifdef WYRM_TEST_HAS_RENDER2D
void testRealHudAfterToneMap() {
  constexpr core::Extent2D extent{21, 17};
  graphics::Device device({.extent = extent});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::ACES);
  render2d::SpriteBatch sprites(device);
  const std::array<graphics::Pixel, 1> rgba{{{240, 100, 20, 128}}};
  render2d::Texture texture(device, {1, 1}, rgba);
  Scene scene = blackScene();

  const auto renderAtExposure = [&](float ev) {
    RenderSettings settings = renderer.settings();
    settings.exposureEV = ev;
    renderer.setSettings(settings);
    renderer.renderFrame(scene);
    sprites.begin();
    sprites.draw(texture, {1.0f, 1.0f, 19.0f, 15.0f});
    sprites.flush();
    return pixelAt(device, 10, 8);
  };
  const graphics::Pixel lowExposure = renderAtExposure(-3.0f);
  const graphics::Pixel highExposure = renderAtExposure(3.0f);
  const auto close = [](std::uint8_t actual, int expected) {
    return std::abs(static_cast<int>(actual) - expected) <= 2;
  };
  require(close(lowExposure.r, 120) && close(lowExposure.g, 50) && close(lowExposure.b, 10) && lowExposure.a == 255,
          "real HUD sprites must composite premultiplied color over the opaque display target");
  require(std::abs(static_cast<int>(lowExposure.r) - static_cast<int>(highExposure.r)) <= 1 &&
              std::abs(static_cast<int>(lowExposure.g) - static_cast<int>(highExposure.g)) <= 1 &&
              std::abs(static_cast<int>(lowExposure.b) - static_cast<int>(highExposure.b)) <= 1 &&
              lowExposure.a == highExposure.a,
          "post-tone-map HUD pixels must remain invariant under scene exposure changes");

  RenderSettings glowingSettings = renderer.settings();
  glowingSettings.bloom = true;
  glowingSettings.bloomIntensity = 1.0f;
  renderer.setSettings(glowingSettings);
  const MeshHandle hotMesh = renderer.createMesh(quad(2.0f, 2.0f));
  const MaterialHandle hotMaterial =
      renderer.createMaterial(emissive({4.0f, 4.0f, 4.0f}));
  Scene glowingScene = blackScene();
  glowingScene.objects.push_back(
      {hotMesh, hotMaterial,
       glm::translate(glm::mat4(1), {0.0f, 0.0f, -2.0f})});
  renderer.renderFrame(glowingScene);
  const std::array<graphics::Pixel, 1> opaqueRgba{{{240, 100, 20, 255}}};
  render2d::Texture opaqueTexture(device, {1, 1}, opaqueRgba);
  sprites.begin();
  sprites.draw(opaqueTexture, {1.0f, 1.0f, 19.0f, 15.0f});
  sprites.flush();
  const graphics::Pixel overBloom = pixelAt(device, 10, 8);
  require(std::abs(static_cast<int>(overBloom.r) - 240) <= 1 &&
              std::abs(static_cast<int>(overBloom.g) - 100) <= 1 &&
              std::abs(static_cast<int>(overBloom.b) - 20) <= 1,
          "HUD sprites must render after the scene bright-pass bloom and "
          "remain crisp");
}
#endif

void testFrameSlotsResizeAndRelease(bool validation) {
  constexpr core::Extent2D initialExtent{65, 49};
  constexpr core::Extent2D resizedExtent{39, 57};
  graphics::Device device({.extent = initialExtent, .enableValidation = validation, .framesInFlight = 2});
  std::weak_ptr<Mesh> meshLifetime;
  std::weak_ptr<Material> materialLifetime;
  std::weak_ptr<Texture> textureLifetime;
  {
    Renderer renderer(device);
    setSimpleOutput(renderer);
    Scene empty = blackScene();
    {
      const MeshHandle mesh = renderer.createMesh(quad());
      const ImageData image{.width = 1, .height = 1, .rgba8 = {255, 80, 20, 255},
                            .colorSpace = ImageColorSpace::SRGB};
      const TextureHandle texture = renderer.createTexture(image);
      MaterialDesc desc;
      desc.baseColorTexture = texture;
      const MaterialHandle material = renderer.createMaterial(desc);
      meshLifetime = mesh;
      materialLifetime = material;
      textureLifetime = texture;

      Scene scene = blackScene();
      scene.lighting.ambientColor = glm::vec3(1.0f);
      scene.objects = {{mesh, material, glm::translate(glm::mat4(1), {0, 0, -2})}};
      const auto isTextureColor = [](const graphics::Pixel& pixel) {
        return pixel.r > 150 && pixel.g > 35 && pixel.b > 5 &&
               pixel.r > pixel.g * 2 && pixel.g > pixel.b;
      };
      for (int frame = 0; frame < 4; ++frame) renderer.renderFrame(scene);
      const graphics::Pixel initialCenter = pixelAt(device, initialExtent.width / 2, initialExtent.height / 2);
      require(isTextureColor(initialCenter),
              "initial frame slot must show the uploaded material texture under ambient light");

      device.resize(resizedExtent);
      for (int frame = 0; frame < 4; ++frame) renderer.renderFrame(scene);
      const auto resizedPixels = device.pixels();
      require(resizedPixels.size() == static_cast<std::size_t>(resizedExtent.width) * resizedExtent.height,
              "resizing between in-flight frames must expose the new target extent");
      const graphics::Pixel resizedCenter =
          resizedPixels[28U * resizedExtent.width + 19U];
      require(isTextureColor(resizedCenter) && resizedCenter.r > initialCenter.r - 8,
              "slot reuse after resize must preserve the actual textured pixel color");

      scene.objects.clear();
    }
    for (int frame = 0; frame < 8; ++frame) renderer.renderFrame(empty);
    require(meshLifetime.expired() && materialLifetime.expired() && textureLifetime.expired(),
            "scene handles must retire after empty frames cycle every slot while the renderer is alive");
  }

  // Repeated real GPU allocation/destruction under --validation catches stale descriptor or buffer lifetimes.
  {
    Renderer renderer(device);
    setSimpleOutput(renderer);
    for (int iteration = 0; iteration < 12; ++iteration) {
      const MeshHandle mesh = renderer.createMesh(quad(0.2f, 0.2f));
      const ImageData image{.width = 1, .height = 1, .rgba8 = {180, 90, 30, 255},
                            .colorSpace = ImageColorSpace::SRGB};
      const TextureHandle texture = renderer.createTexture(image);
      MaterialDesc desc;
      desc.baseColor = {0.8f, 0.8f, 0.8f, 1.0f};
      desc.baseColorTexture = texture;
      const MaterialHandle material = renderer.createMaterial(desc);
      Scene scene = blackScene();
      scene.objects = {{mesh, material, glm::translate(glm::mat4(1), {0, 0, -2})}};
      renderer.renderFrame(scene);
      scene.objects.clear();
      for (int drain = 0; drain < 3; ++drain) renderer.renderFrame(scene);
    }
  }
}

void run(const char* outputPath, bool validation) {
  testPublicCameraAndBuiltins();
  testDepthAlphaAndLights(validation);
  testDirectionalLightWithIblEnabled(validation);
  testEnvironmentValidationWithoutIbl(validation);
  testEquirectangularSky(validation);
  testUnlitMaterials(validation);
  testRenderTargets(validation);
  testOffscreenFxaaColorSpace(validation);
  testDynamicTexturesAndInstanceOverrides(validation);
  testIndependentTextureFilters(validation);
  testTransparentViewDepthAndZeroScale(validation);
  testSkinnedHandednessLighting(validation);
  testCullingShadowsAndDebugLines(validation);
  testOffscreenRoofShadowWithCascades(validation);
  testPerFrameSettings(validation);
  testToneMappingAndPointHalo(validation);
  testAmbientFillToonAndBrightPassBloom(validation);
#ifdef WYRM_TEST_HAS_RENDER2D
  testRealHudAfterToneMap();
#endif
  testFrameSlotsResizeAndRelease(validation);

  graphics::Device device({.extent = {64, 64}, .enableValidation = validation});
  Renderer renderer(device);
  setSimpleOutput(renderer, ToneMap::ACES);
  const MeshHandle mesh = renderer.createMesh(primitives::sphere(0.8f));
  const MaterialHandle material = renderer.createMaterial(emissive({0.08f, 0.5f, 1.2f}));
  Scene scene = blackScene();
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1), {0, 0, -2})});
  renderer.renderFrame(scene);
  device.savePng(outputPath);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2 && !(argc == 3 && std::string_view(argv[2]) == "--validation")) {
      throw std::invalid_argument("usage: wyrm_render3d_test <output.png> [--validation]");
    }
    run(argv[1], argc == 3);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Render3D: " << error.what() << '\n';
    return 1;
  }
}
