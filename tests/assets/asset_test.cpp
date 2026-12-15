#include "glb_fixture.hpp"

#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#ifndef WYRM_ASSET_TEST_SCRATCH
#error "The asset test requires WYRM_ASSET_TEST_SCRATCH to point at build/AssetTest"
#endif

namespace {

using wyrm::assets::Asset;
using wyrm::assets::AssetLoadError;
using wyrm::assets::AssetStats;
using wyrm::graphics::Pixel;
using wyrm::render3d::CacheStats;
using wyrm::render3d::DebugView;
using wyrm::render3d::ImageColorSpace;
using wyrm::render3d::ImageData;
using wyrm::render3d::Material;
using wyrm::render3d::MeshData;
using wyrm::render3d::RenderSettings;
using wyrm::render3d::Renderer;
using wyrm::render3d::TextureSource;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

bool close(float a, float b, float tolerance = 1.0e-4f) { return std::abs(a - b) <= tolerance; }

bool finite(glm::vec3 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(glm::vec4 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
}

void setEffectsOff(RenderSettings& settings) {
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
}

void expectLoadError(const std::filesystem::path& path, wyrm::test::assets::FixtureKind kind,
                     std::string_view label, std::string_view expectedNode = {}) {
  wyrm::test::assets::GlbBuilder builder;
  builder.write(path, kind);
  bool rejected = false;
  try {
    (void)wyrm::assets::loadGlb(path);
  } catch (const AssetLoadError& error) {
    rejected = true;
    require(std::string_view(error.what()).find(path.filename().string()) != std::string_view::npos,
            std::string(label) + " diagnostic must identify its input GLB");
    if (!expectedNode.empty()) {
      require(std::string_view(error.what()).find(expectedNode) != std::string_view::npos,
              std::string(label) + " diagnostic must identify the source node");
    }
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(label) + " must use AssetLoadError: " + error.what());
  }
  require(rejected, std::string(label) + " GLB must be rejected, never accepted as an empty/silent model");
}

wyrm::Scene makeScene(const Asset& asset) {
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 30.0f};
  scene.objects = asset.objects;
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.shadowMapSize = 64;
  scene.lighting.directional.intensity = 0.0f;
  return scene;
}

std::size_t pixelIndex(glm::vec3 world, const wyrm::render3d::Camera& camera, wyrm::core::Extent2D extent) {
  const glm::mat4 viewProjection = camera.projection(static_cast<float>(extent.width) / extent.height) * camera.view();
  const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
  const float x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.width);
  const float y = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.height);
  const auto px = static_cast<std::uint32_t>(std::clamp(x, 0.0f, static_cast<float>(extent.width - 1)));
  const auto py = static_cast<std::uint32_t>(std::clamp(y, 0.0f, static_cast<float>(extent.height - 1)));
  return static_cast<std::size_t>(py) * extent.width + px;
}

Pixel sampleAt(const wyrm::graphics::Device& device, const wyrm::Scene& scene, glm::vec3 world) {
  const auto pixels = device.pixels();
  return pixels[pixelIndex(world, scene.camera, device.extent())];
}

std::shared_ptr<const ImageData> checkImage(const TextureSource& source, std::uint32_t index,
                                            ImageColorSpace colorSpace) {
  const auto* imageValue = std::get_if<std::shared_ptr<const ImageData>>(&source);
  require(imageValue != nullptr, "glTF image slot must hold decoded immutable RGBA8 pixels");
  const auto& image = *imageValue;
  require(image != nullptr, "glTF image slot must contain decoded immutable RGBA8 pixels");
  require(image->width == 2 && image->height == 2, "embedded PNG/JPEG dimensions must be decoded as 2x2");
  require(image->rgba8.size() == 16, "decoded image must contain four RGBA8 pixels");
  require(image->imported.index == index, "decoded image identity must preserve the glTF image index");
  require(image->imported.byteSize != 0, "decoded image identity must retain its imported source size");
  require(image->colorSpace == colorSpace, "decoded image must use the glTF semantic color space");
  return image;
}

void checkStats(const AssetStats& stats) {
  require(stats.nodeCount == 1, "fixture must report its named scene node");
  require(stats.primitiveCount == 2, "fixture must preserve two primitive/material boundaries");
  require(stats.vertexCount == 8 && stats.triangleCount == 4, "mesh statistics must count imported indexed geometry");
  require(stats.materialCount == 2 && stats.imageCount == 5,
          "fixture must report semantic image variants for its embedded PNG/JPEG textures");
}

void assertPngJpegAndChannels(const Asset& asset) {
  checkStats(asset.stats);
  require(asset.objects.size() == 2, "every nonempty glTF primitive must become a scene object");
  const auto& png = asset.objects[0];
  const auto& jpeg = asset.objects[1];
  require(png.name == "mirrored-child" && jpeg.name == "mirrored-child",
          "each primitive must retain its source node name");
  require(png.mesh && jpeg.mesh && png.mesh != jpeg.mesh, "each primitive must preserve independent mesh handles");
  require(png.material && jpeg.material && png.material != jpeg.material,
          "each primitive must preserve independent material handles");
  require(png.mesh->indices.size() == 6 && jpeg.mesh->indices.size() == 6,
          "both primitive index buffers must remain indexed triangles");

  const auto& pngMaterial = *png.material;
  const auto& jpegMaterial = *jpeg.material;
  require(close(pngMaterial.baseColor.r, 0.9f) && close(pngMaterial.baseColor.g, 0.8f) &&
              close(pngMaterial.baseColor.b, 0.7f) && close(pngMaterial.metallic, 0.8f) &&
              close(pngMaterial.roughness, 0.6f) && close(pngMaterial.normalScale, 0.5f),
          "glTF material factors and normal scale must be imported verbatim");
  require(close(jpegMaterial.baseColor.r, 0.8f) && close(jpegMaterial.baseColor.g, 0.9f) &&
              close(jpegMaterial.metallic, 0.4f) && close(jpegMaterial.roughness, 0.75f),
          "second glTF material factors must remain distinct");

  const auto pngBaseColor = checkImage(pngMaterial.baseColorTexture, 0, ImageColorSpace::SRGB);
  const auto pngEmissive = checkImage(pngMaterial.emissiveTexture, 0, ImageColorSpace::SRGB);
  const auto pngOcclusion = checkImage(pngMaterial.occlusionTexture, 0, ImageColorSpace::Linear);
  const auto pngMetallicRoughness =
      checkImage(pngMaterial.metallicRoughnessTexture, 1, ImageColorSpace::Linear);
  const auto pngNormal = checkImage(pngMaterial.normalTexture, 2, ImageColorSpace::Linear);
  const auto jpegBaseColor = checkImage(jpegMaterial.baseColorTexture, 3, ImageColorSpace::SRGB);
  const auto jpegEmissive = checkImage(jpegMaterial.emissiveTexture, 3, ImageColorSpace::SRGB);
  const auto jpegMetallicRoughness =
      checkImage(jpegMaterial.metallicRoughnessTexture, 1, ImageColorSpace::Linear);
  const auto jpegNormal = checkImage(jpegMaterial.normalTexture, 2, ImageColorSpace::Linear);
  require(pngMetallicRoughness == jpegMetallicRoughness && pngNormal == jpegNormal,
          "same embedded image and linear semantic must share one immutable decoded handle across primitives");
  require(pngBaseColor == pngEmissive && jpegBaseColor == jpegEmissive,
          "same image index and semantic color space must share decoded immutable pixels");
  require(pngOcclusion != pngBaseColor && pngOcclusion->imported == pngBaseColor->imported &&
              pngOcclusion->rgba8 == pngBaseColor->rgba8,
          "the same source image must retain separate decoded handles for sRGB and linear use");
  require(pngBaseColor->rgba8[0] == 255 && pngBaseColor->rgba8[1] == 20 &&
              pngBaseColor->rgba8[2] == 10 && pngBaseColor->rgba8[3] == 255,
          "embedded PNG RGBA bytes must decode in the original top-left-first order");
  require(pngMetallicRoughness->rgba8[1] == 64 && pngMetallicRoughness->rgba8[2] == 192,
          "metallic-roughness image must preserve glTF G=roughness and B=metallic channels");
  require(pngNormal->rgba8[0] == 218 && pngNormal->rgba8[2] == 235,
          "normal image must be decoded as linear data without sRGB conversion");
  require(jpegBaseColor->rgba8.size() == 16 && jpegBaseColor->rgba8[5] > 160,
          "embedded JPEG must be decoded to RGBA8 with its color texels intact");

  const glm::vec3 localFirst = png.mesh->vertices.front().position;
  const glm::vec3 expectedWorld{0.2f - 1.25f * localFirst.x, -0.1f + 0.75f * localFirst.y, -3.0f + localFirst.z};
  const glm::vec3 worldFirst = glm::vec3(png.transform * glm::vec4(localFirst, 1.0f));
  require(glm::length(worldFirst - expectedWorld) < 1.0e-4f,
          "node translation, mirrored X scale and nonuniform Y scale must reach the object transform");
  require(glm::determinant(glm::mat3(png.transform)) < 0.0f,
          "node transform must preserve negative determinant for mirrored winding/TBN handling");

  for (const auto& vertex : png.mesh->vertices) {
    require(finite(vertex.position) && finite(vertex.normal) && finite(vertex.tangent),
            "glTF positions, normals and provided tangents must be finite");
  }
  const auto& suppliedTangent = png.mesh->vertices.front().tangent;
  require(close(suppliedTangent.x, 1.0f) && close(suppliedTangent.w, -1.0f),
          "provided glTF TBN tangent and handedness must be preserved");
  for (const auto& vertex : jpeg.mesh->vertices) {
    require(glm::length(glm::vec3(vertex.tangent)) > 0.9f && std::abs(std::abs(vertex.tangent.w) - 1.0f) < 0.01f,
            "missing glTF TANGENT attribute must receive a finite normalized tangent and handedness");
  }
}

void checkDefaultMaterial(const std::filesystem::path& defaultsPath, const std::filesystem::path& flagsPath) {
  const wyrm::render3d::Material handAuthoredDefault{};
  require(handAuthoredDefault.doubleSided,
          "hand-authored C++ Material must default to two-sided");
  const Asset defaults = wyrm::assets::loadGlb(defaultsPath);
  require(defaults.objects.size() == 2 && defaults.stats.materialCount == 2,
          "missing primitive material and explicit empty glTF material must both import");
  const auto& absent = *defaults.objects[0].material;
  const auto& explicitDefault = *defaults.objects[1].material;
  for (const auto* material : {&absent, &explicitDefault}) {
    require(close(material->baseColor.r, 1) && close(material->baseColor.g, 1) &&
                close(material->baseColor.b, 1) && close(material->baseColor.a, 1) &&
                close(material->metallic, 1) && close(material->roughness, 1),
            "glTF omitted material and explicit {} material must use glTF's white/metallic/roughness defaults");
    require(!material->doubleSided, "glTF material default must be single-sided even when C++ defaults are two-sided");
  }
  const Asset flags = wyrm::assets::loadGlb(flagsPath);
  require(flags.objects.size() == 2 && !flags.objects[0].material->doubleSided &&
              flags.objects[1].material->doubleSided,
          "glTF omitted doubleSided=false and explicit true must survive import as metadata flags");
}

void checkInstancedParent(const std::filesystem::path& path) {
  const Asset asset = wyrm::assets::loadGlb(path);
  require(asset.stats.nodeCount == 3 && asset.stats.primitiveCount == 4 && asset.stats.triangleCount == 8 &&
              asset.objects.size() == 4,
          "two parent-transformed instances must count each primitive and triangle draw");
  require(asset.objects[0].name == "first-instance" && asset.objects[2].name == "second-instance" &&
              asset.objects[0].mesh == asset.objects[2].mesh &&
              asset.objects[1].mesh == asset.objects[3].mesh &&
              asset.objects[0].material == asset.objects[2].material,
          "instanced nodes must retain child names and share primitive mesh/material handles");
  const glm::vec3 local = asset.objects[2].mesh->vertices.front().position;
  const glm::vec3 world = glm::vec3(asset.objects[2].transform * glm::vec4(local, 1.0f));
  const glm::vec3 expected{0.2f - 1.25f * (0.8f + local.x), -0.1f + 0.75f * local.y, -3.0f + local.z};
  require(glm::length(world - expected) < 1.0e-4f,
          "instanced child transform must accumulate through the mirrored/nonuniform parent exactly once");
}

void checkHardEdge(const std::filesystem::path& path) {
  const Asset asset = wyrm::assets::loadGlb(path);
  require(asset.objects.size() == 1 && asset.stats.triangleCount == 2,
          "hard-edge fixture must remain a two-triangle indexed primitive");
  const auto& vertices = asset.objects[0].mesh->vertices;
  require(vertices.size() == 6, "missing-normal shared hard edge must split face vertices for flat normals");
  bool foundHardEdge = false;
  for (std::size_t a = 0; a < vertices.size(); ++a) {
    for (std::size_t b = a + 1; b < vertices.size(); ++b) {
      if (glm::length(vertices[a].position - vertices[b].position) < 1.0e-5f &&
          glm::dot(vertices[a].normal, vertices[b].normal) < 0.9f) {
        foundHardEdge = true;
      }
    }
  }
  require(foundHardEdge, "missing NORMAL must preserve a hard edge instead of averaging adjacent face normals");
}

void checkMirroredUvTangents(const std::filesystem::path& path, Asset& asset) {
  asset = wyrm::assets::loadGlb(path);
  require(asset.objects.size() == 1 && asset.stats.triangleCount == 2,
          "mirrored-UV fixture must import as one two-triangle primitive");
  const auto& object = asset.objects[0];
  const auto normalImage = checkImage(object.material->normalTexture, 0, ImageColorSpace::Linear);
  require(normalImage->rgba8[0] != 128 && normalImage->rgba8[2] > 200,
          "the mirrored-UV TBN regression must use a non-neutral normal map");
  const auto& indices = object.mesh->indices;
  const auto& vertices = object.mesh->vertices;
  require(indices.size() == 6 && indices[0] != indices[3] && indices[2] != indices[4],
          "shared vertices at opposite UV handedness must split into per-triangle tangent frames");
  const float firstHand = vertices[indices[0]].tangent.w;
  const float secondHand = vertices[indices[3]].tangent.w;
  require(std::abs(firstHand) > 0.5f && std::abs(secondHand) > 0.5f && firstHand * secondHand < 0.0f,
          "flipped UV islands sharing an edge must receive opposite tangent handedness");
}

std::string pixelValues(Pixel pixel) {
  return " (actual RGBA " + std::to_string(pixel.r) + "," + std::to_string(pixel.g) + "," +
         std::to_string(pixel.b) + "," + std::to_string(pixel.a) + ")";
}

void requirePixelContrast(Pixel actual, std::string_view dominant, std::string_view description) {
  const auto maximum = std::max({actual.r, actual.g, actual.b});
  require(maximum > 80, std::string(description) + " must be visible in the actual rendered image" + pixelValues(actual));
  if (dominant == "red")
    require(actual.r > actual.g * 2 && actual.r > actual.b * 2,
            std::string(description) + " should sample the red UV region" + pixelValues(actual));
  else if (dominant == "green")
    require(actual.g > actual.r * 2 && actual.g > actual.b * 2,
            std::string(description) + " should sample the green UV region" + pixelValues(actual));
}

void checkRenderedAsset(Renderer& renderer, wyrm::graphics::Device& device, const wyrm::Scene& scene) {
  auto settings = renderer.settings();
  setEffectsOff(settings);
  settings.debugView = DebugView::Albedo;
  settings.toneMap = wyrm::render3d::ToneMap::ACES;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel uvGreen = sampleAt(device, scene, {0.64f, 0.18f, -3.0f});
  const Pixel uvRed = sampleAt(device, scene, {1.18f, 0.18f, -3.0f});
  const Pixel jpegGreen = sampleAt(device, scene, {-0.78f, 0.18f, -3.0f});
  requirePixelContrast(uvGreen, "green", "mirrored PNG UV upper-left sample");
  requirePixelContrast(uvRed, "red", "mirrored PNG UV upper-right sample");
  requirePixelContrast(jpegGreen, "green", "embedded JPEG UV sample");

  settings.debugView = DebugView::Normal;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel suppliedTbn = sampleAt(device, scene, {0.64f, 0.18f, -3.0f});
  const Pixel missingTbn = sampleAt(device, scene, {-0.78f, 0.18f, -3.0f});
  require(suppliedTbn.b > 150 && suppliedTbn.r + 35 < suppliedTbn.b,
          "mirrored authored TBN handedness must yield a negative world tangent component in the actual render" +
              pixelValues(suppliedTbn));
  require(missingTbn.b > 150 && missingTbn.r + 35 < missingTbn.b,
          "missing glTF tangents must generate a valid derivative TBN basis and mirrored normal in the actual render" +
              pixelValues(missingTbn));

  settings.debugView = DebugView::Metallic;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel metallicPng = sampleAt(device, scene, {0.64f, 0.18f, -3.0f});
  const Pixel metallicJpeg = sampleAt(device, scene, {-0.78f, 0.18f, -3.0f});
  require(metallicPng.r > metallicJpeg.r + 10,
          "rendered metallic debug view must sample glTF B channel and per-material metallic factor");
  settings.debugView = DebugView::Roughness;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel roughnessPng = sampleAt(device, scene, {0.64f, 0.18f, -3.0f});
  const Pixel roughnessJpeg = sampleAt(device, scene, {-0.78f, 0.18f, -3.0f});
  require(roughnessJpeg.r > roughnessPng.r + 10,
          "rendered roughness debug view must sample glTF G channel and per-material roughness factor");
  const auto linear = renderer.readLinear();
  require(!linear.empty() && std::all_of(linear.begin(), linear.end(), [](const glm::vec4& pixel) {
            return finite(pixel);
          }),
          "rendered glTF fixture must produce finite scene-linear pixels");
}

std::shared_ptr<MeshData> rollbackMesh() {
  auto mesh = std::make_shared<MeshData>();
  mesh->vertices = {{{-0.2f, -0.2f, 0.0f}, {0, 0, 1}, {0, 0}},
                    {{0.2f, -0.2f, 0.0f}, {0, 0, 1}, {1, 0}},
                    {{0.0f, 0.2f, 0.0f}, {0, 0, 1}, {0.5f, 1}}};
  mesh->indices = {0, 1, 2};
  return mesh;
}

void checkPrepareRollback(Renderer& renderer, wyrm::graphics::Device& device,
                          const wyrm::Scene& stableScene) {
  renderer.prepareScene(stableScene);
  renderer.renderFrame(stableScene);
  const auto stableView = device.pixels();
  const std::vector<Pixel> stablePixels(stableView.begin(), stableView.end());
  const auto baseline = renderer.cacheStats();

  const auto expectRollback = [&](const std::shared_ptr<Material>& rejectedMaterial,
                                  std::string_view description) {
    wyrm::Scene candidate;
    candidate.objects.push_back({rollbackMesh(), std::make_shared<Material>(), glm::mat4(1.0f), "new-valid"});
    candidate.objects.push_back({rollbackMesh(), rejectedMaterial, glm::mat4(1.0f), "new-invalid"});
    bool rejected = false;
    try {
      renderer.prepareScene(candidate);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    require(rejected, description);
    const auto afterFailure = renderer.cacheStats();
    require(afterFailure.cachedMeshes == baseline.cachedMeshes &&
                afterFailure.cachedMaterials == baseline.cachedMaterials &&
                afterFailure.cachedImages == baseline.cachedImages,
            "failed scene preparation must leave no new cache entries");

    renderer.prepareScene(stableScene);
    renderer.renderFrame(stableScene);
    const auto actualPixels = device.pixels();
    require(std::equal(stablePixels.begin(), stablePixels.end(), actualPixels.begin(), actualPixels.end()),
            "valid scene must remain reusable after failed preparation");
  };

  auto invalidMaterial = std::make_shared<Material>();
  invalidMaterial->baseColor.r = std::numeric_limits<float>::quiet_NaN();
  expectRollback(invalidMaterial, "prepareScene must reject non-finite material factors");

  auto invalidImage = std::make_shared<ImageData>();
  invalidImage->width = 1;
  invalidImage->height = 1;
  auto invalidTextureMaterial = std::make_shared<Material>();
  invalidTextureMaterial->baseColorTexture = std::shared_ptr<const ImageData>(invalidImage);
  expectRollback(invalidTextureMaterial, "prepareScene must reject malformed decoded texture data");
}

void run() {
  const std::filesystem::path scratch(WYRM_ASSET_TEST_SCRATCH);
  std::filesystem::create_directories(scratch);
  const auto runId = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto fixtureDir = scratch / ("fixtures-" + std::to_string(runId));
  std::filesystem::create_directories(fixtureDir);
  const auto cleanup = [&] {
    std::error_code ignored;
    std::filesystem::remove_all(fixtureDir, ignored);
  };
  try {
    using wyrm::test::assets::FixtureKind;
    const auto livePath = fixtureDir / "meridian.glb";
    const auto badTexture = fixtureDir / "missing-texture.glb";
    const auto badExtension = fixtureDir / "required-extension.glb";
    const auto badIndex = fixtureDir / "invalid-index.glb";
    const auto badBounds = fixtureDir / "out-of-bounds.glb";
    const auto declaredShortBuffer = fixtureDir / "declared-short-buffer.glb";
    const auto missingUvBaseColor = fixtureDir / "missing-uv-base-color.glb";
    const auto nonAffine = fixtureDir / "non-affine-node.glb";
    const auto defaultsPath = fixtureDir / "default-material.glb";
    const auto flagsPath = fixtureDir / "double-sided-flags.glb";
    const auto instancesPath = fixtureDir / "parent-instances.glb";
    const auto nestedExtension = fixtureDir / "nested-extras-extension.glb";
    const auto hardEdgePath = fixtureDir / "missing-normal-hard-edge.glb";
    const auto mirroredUvPath = fixtureDir / "mirrored-uv-seam.glb";
    const auto empty = fixtureDir / "empty-scene.glb";
    wyrm::test::assets::GlbBuilder{}.write(livePath, FixtureKind::Nominal);
    Asset loaded = wyrm::assets::loadGlb(livePath);
    assertPngJpegAndChannels(loaded);

    expectLoadError(badTexture, FixtureKind::MissingTexture, "missing embedded/external texture");
    expectLoadError(badExtension, FixtureKind::UnsupportedRequired, "unsupported required extension");
    expectLoadError(badIndex, FixtureKind::InvalidIndex, "out-of-range primitive index", "mirrored-child");
    expectLoadError(badBounds, FixtureKind::OutOfBounds, "accessor buffer bounds");
    expectLoadError(declaredShortBuffer, FixtureKind::DeclaredShortBuffer, "declared-short buffer", "mirrored-child");
    expectLoadError(missingUvBaseColor, FixtureKind::MissingUvBaseColor, "base-color texture missing UV0", "mirrored-child");
    expectLoadError(nonAffine, FixtureKind::NonAffineMatrix, "non-affine local node matrix", "mirrored-child");
    expectLoadError(empty, FixtureKind::Empty, "empty scene/model");

    wyrm::test::assets::GlbBuilder{}.write(defaultsPath, FixtureKind::DefaultMaterial);
    wyrm::test::assets::GlbBuilder{}.write(flagsPath, FixtureKind::DoubleSided);
    wyrm::test::assets::GlbBuilder{}.write(instancesPath, FixtureKind::InstancedParent);
    wyrm::test::assets::GlbBuilder{}.write(nestedExtension, FixtureKind::NestedRequiredExtension);
    wyrm::test::assets::GlbBuilder{}.write(hardEdgePath, FixtureKind::HardEdge);
    wyrm::test::assets::GlbBuilder{}.write(mirroredUvPath, FixtureKind::MirroredUv);
    checkDefaultMaterial(defaultsPath, flagsPath);
    checkInstancedParent(instancesPath);
    checkHardEdge(hardEdgePath);
    const Asset nestedExtras = wyrm::assets::loadGlb(nestedExtension);
    require(nestedExtras.objects.size() == 2,
            "unknown extensionsRequired text inside root extras must not be treated as a glTF requirement");
    Asset mirroredUvAsset;
    checkMirroredUvTangents(mirroredUvPath, mirroredUvAsset);

    wyrm::graphics::Device device({.extent = {192, 128},
#if defined(WYRM_DEFAULT_VALIDATION)
                                   .enableValidation = true
#else
                                   .enableValidation = false
#endif
    });
    Renderer renderer(device);
    auto scene = makeScene(loaded);
    renderer.prepareScene(scene);
    const auto prepared = renderer.cacheStats();
    require(prepared.cachedMeshes == 2 && prepared.cachedMaterials == 2 && prepared.cachedImages == 5,
            "one imported scene must deduplicate embedded images without merging sRGB and linear uses");
    checkRenderedAsset(renderer, device, scene);
    checkPrepareRollback(renderer, device, scene);

    renderer.setSettings(RenderSettings{});
    renderer.renderFrame(scene);
    const auto versionBeforeReload = loaded.objects[0].material->imported;
    const auto meshVersionBeforeReload = loaded.objects[0].mesh->imported;
    const auto imageVersionBeforeReload =
        checkImage(loaded.objects[0].material->baseColorTexture, 0, ImageColorSpace::SRGB)->imported;
    wyrm::test::assets::GlbBuilder{}.write(livePath, FixtureKind::AlternateVersion);
    Asset replacement = wyrm::assets::loadGlb(livePath);
    require(replacement.objects[0].material->imported != versionBeforeReload,
            "rewriting GLB bytes must produce a distinct imported identity without mutating the prior Asset");
    require(replacement.objects[0].mesh->imported != meshVersionBeforeReload &&
                checkImage(replacement.objects[0].material->baseColorTexture, 0, ImageColorSpace::SRGB)->imported !=
                    imageVersionBeforeReload,
            "rewriting GLB bytes must version imported meshes and images as well as materials");
    auto replacementScene = makeScene(replacement);
    renderer.prepareScene(replacementScene);
    renderer.renderFrame(replacementScene);
    const auto twoVersions = renderer.cacheStats();
    require(twoVersions.cachedMeshes == 4 && twoVersions.cachedMaterials == 4 && twoVersions.cachedImages == 10,
            "old and replacement imported versions must coexist while both scene handles are retained");

    constexpr std::uint64_t reloads = 20;
    const auto stableUploads = twoVersions.meshUploads + twoVersions.materialUploads + twoVersions.imageUploads;
    for (std::uint64_t i = 0; i < reloads; ++i) {
      Asset repeatedVersion = wyrm::assets::loadGlb(livePath);
      require(repeatedVersion.objects.front().mesh->imported == replacement.objects.front().mesh->imported &&
                  repeatedVersion.objects.front().material->imported ==
                      replacement.objects.front().material->imported &&
                  checkImage(repeatedVersion.objects.front().material->baseColorTexture, 0,
                             ImageColorSpace::SRGB)->imported ==
                      checkImage(replacement.objects.front().material->baseColorTexture, 0,
                                 ImageColorSpace::SRGB)->imported,
              "reloading unchanged GLB bytes must reproduce stable mesh, material, and image identities");
      auto reloadScene = makeScene(repeatedVersion);
      const auto& candidate = (i % 2 == 0) ? scene : reloadScene;
      renderer.prepareScene(candidate);
      renderer.renderFrame(candidate);
      const CacheStats current = renderer.cacheStats();
      require(current.cachedMeshes == 4 && current.cachedMaterials == 4 && current.cachedImages == 10,
              "alternating retained GLB versions must not grow GPU cache entries across reloads");
      require(current.meshUploads + current.materialUploads + current.imageUploads == stableUploads,
              "reusing a stable imported version must hit uploaded GPU resources rather than re-upload");
    }
    const auto beforeRelease = renderer.cacheStats();
    scene.objects.clear();
    loaded = Asset{};
    renderer.prepareScene(replacementScene);
    renderer.renderFrame(replacementScene);
    renderer.collectGarbage();
    const auto afterRelease = renderer.cacheStats();
    require(afterRelease.cachedMeshes == 2 && afterRelease.cachedMaterials == 2 && afterRelease.cachedImages == 5,
            "collectGarbage must retire the unreferenced prior version while preserving the current model");
    require(afterRelease.meshUploads == beforeRelease.meshUploads &&
                afterRelease.materialUploads == beforeRelease.materialUploads &&
                afterRelease.imageUploads == beforeRelease.imageUploads,
            "garbage collection must reclaim old GPU resources without uploading the active version again");
    auto seamScene = makeScene(mirroredUvAsset);
    renderer.prepareScene(seamScene);
    auto seamSettings = renderer.settings();
    setEffectsOff(seamSettings);
    seamSettings.debugView = DebugView::Normal;
    renderer.setSettings(seamSettings);
    renderer.renderFrame(seamScene);
    const Pixel seamFirst = sampleAt(device, seamScene, {-0.3f, -0.2f, -3.0f});
    const Pixel seamSecond = sampleAt(device, seamScene, {0.3f, 0.2f, -3.0f});
    require(seamFirst.b > 150 && seamFirst.r + 35 < seamFirst.b,
            "non-neutral normal map on the first mirrored-UV island must produce its negative world tangent" +
                pixelValues(seamFirst));
    require(seamSecond.b > 150 && seamSecond.g > seamFirst.g + 20,
            "the opposite-handed UV island must render its distinct tangent-space normal across the shared edge" +
                pixelValues(seamSecond));

    cleanup();
  } catch (...) {
    cleanup();
    throw;
  }
}

}  // namespace

int main() {
  try {
    run();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Asset test: " << error.what() << '\n';
    return 1;
  }
}
