#include "glb_fixture.hpp"

#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/animation.hpp>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef WYRM_ASSET_TEST_SCRATCH
#error "The asset test requires WYRM_ASSET_TEST_SCRATCH to point at a build scratch directory"
#endif

namespace {
#if defined(WYRM_DEFAULT_VALIDATION)
constexpr bool kEnableValidation = true;
#else
constexpr bool kEnableValidation = false;
#endif

using wyrm::assets::MaterialData;
using wyrm::assets::ModelData;
using wyrm::graphics::Device;
using wyrm::graphics::Pixel;
using wyrm::render3d::AlphaMode;
using wyrm::render3d::ImageColorSpace;
using wyrm::render3d::ImageData;
using wyrm::render3d::MeshData;
using wyrm::render3d::Renderer;
using wyrm::render3d::SceneObject;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

bool close(float a, float b, float tolerance = 1.0e-4f) { return std::abs(a - b) <= tolerance; }

bool finite(glm::vec3 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(glm::vec4 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z) && std::isfinite(value.w);
}

void setEffectsOff(wyrm::render3d::RenderSettings& settings) {
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  settings.exposureEV = 0.0f;
  settings.toneMap = wyrm::render3d::ToneMap::ACES;
}

std::uint32_t nodeIndex(const ModelData& model, std::string_view name) {
  for (std::uint32_t i = 0; i < model.nodes.size(); ++i) {
    if (model.nodes[i].name == name) return i;
  }
  throw std::runtime_error("GLB model is missing node '" + std::string(name) + "'");
}

const MaterialData& nodeMaterial(const ModelData& model, std::uint32_t node, std::size_t primitiveIndex = 0) {
  const auto& primitives = model.nodes.at(node).primitives;
  require(primitiveIndex < primitives.size(), "expected node primitive does not exist");
  const auto material = model.primitives.at(primitives[primitiveIndex].primitive).material;
  return model.materials.at(material);
}

const MeshData& nodeMesh(const ModelData& model, std::uint32_t node, std::size_t primitiveIndex = 0) {
  const auto& primitives = model.nodes.at(node).primitives;
  require(primitiveIndex < primitives.size(), "expected node primitive does not exist");
  return model.primitives.at(primitives[primitiveIndex].primitive).mesh;
}

void expectLoadError(const std::filesystem::path& path, wyrm::test::assets::FixtureKind kind,
                     std::string_view label, std::string_view expectedNode = {}) {
  wyrm::test::assets::GlbBuilder{}.write(path, kind);
  bool rejected = false;
  try {
    (void)wyrm::assets::loadGlb(path);
  } catch (const std::exception& error) {
    rejected = true;
    const std::string_view message(error.what());
    require(message.find(path.filename().string()) != std::string_view::npos,
            std::string(label) + " diagnostic must identify its input GLB");
    if (!expectedNode.empty()) {
      require(message.find(expectedNode) != std::string_view::npos,
              std::string(label) + " diagnostic must identify the source node");
    }
  }
  require(rejected, std::string(label) + " GLB must be rejected, never accepted as an empty/silent model");
}

wyrm::Scene makeScene(const std::vector<SceneObject>& objects) {
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 0},
                  .target = {0, 0, -1},
                  .verticalFovRadians = glm::radians(60.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 30.0f};
  scene.objects = objects;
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
  const auto px = static_cast<std::uint32_t>(std::clamp(std::floor(x), 0.0f, static_cast<float>(extent.width - 1)));
  const auto py = static_cast<std::uint32_t>(std::clamp(std::floor(y), 0.0f, static_cast<float>(extent.height - 1)));
  return static_cast<std::size_t>(py) * extent.width + px;
}

Pixel sampleAt(const Device& device, const wyrm::Scene& scene, glm::vec3 world) {
  return device.pixels()[pixelIndex(world, scene.camera, device.extent())];
}

const ImageData& checkImage(const ModelData& model, std::optional<std::uint32_t> index,
                            ImageColorSpace colorSpace) {
  require(index.has_value(), "glTF texture slot must reference a decoded immutable RGBA8 image");
  const auto& image = model.images.at(*index);
  require(image.width == 2 && image.height == 2, "embedded PNG/JPEG dimensions must be decoded as 2x2");
  require(image.rgba8.size() == 16, "decoded image must contain four RGBA8 pixels");
  require(image.colorSpace == colorSpace, "decoded image must use the glTF semantic color space");
  return image;
}

void assertPngJpegAndChannels(const ModelData& model) {
  const std::uint32_t node = nodeIndex(model, "mirrored-child");
  require(model.nodes.at(node).primitives.size() == 2,
          "every glTF primitive/material boundary must be retained on its source node");
  require(model.primitives.size() == 2 && model.materials.size() == 2,
          "CPU model must own independent primitive and material resources");
  const auto& pngMesh = nodeMesh(model, node, 0);
  const auto& jpegMesh = nodeMesh(model, node, 1);
  require(pngMesh.indices.size() == 6 && jpegMesh.indices.size() == 6,
          "both primitive index buffers must remain indexed triangles");

  const auto& png = nodeMaterial(model, node, 0);
  const auto& jpeg = nodeMaterial(model, node, 1);
  require(png.name == "png-tbn" && jpeg.name == "jpeg-derived-tbn",
          "GLB material names must remain available in CPU material data");
  require(close(png.baseColor.r, 0.9f) && close(png.baseColor.g, 0.8f) &&
              close(png.baseColor.b, 0.7f) && close(png.metallic, 0.8f) &&
              close(png.roughness, 0.6f) && close(png.normalScale, 0.5f) &&
              close(png.occlusionStrength, 1.0f),
          "glTF material factors and normal scale must be imported verbatim");
  require(close(jpeg.baseColor.r, 0.8f) && close(jpeg.baseColor.g, 0.9f) &&
              close(jpeg.metallic, 0.4f) && close(jpeg.roughness, 0.75f),
          "second glTF material factors must remain distinct");

  const auto pngBase = checkImage(model, png.baseColorImage, ImageColorSpace::SRGB);
  const auto pngEmissive = checkImage(model, png.emissiveImage, ImageColorSpace::SRGB);
  const auto pngOcclusion = checkImage(model, png.occlusionImage, ImageColorSpace::Linear);
  const auto pngMr = checkImage(model, png.metallicRoughnessImage, ImageColorSpace::Linear);
  const auto pngNormal = checkImage(model, png.normalImage, ImageColorSpace::Linear);
  const auto jpegBase = checkImage(model, jpeg.baseColorImage, ImageColorSpace::SRGB);
  const auto jpegEmissive = checkImage(model, jpeg.emissiveImage, ImageColorSpace::SRGB);
  const auto jpegMr = checkImage(model, jpeg.metallicRoughnessImage, ImageColorSpace::Linear);
  const auto jpegNormal = checkImage(model, jpeg.normalImage, ImageColorSpace::Linear);
  require(png.baseColorImage == png.emissiveImage && jpeg.baseColorImage == jpeg.emissiveImage,
          "same image index and color-space semantic must share one decoded image");
  require(png.metallicRoughnessImage == jpeg.metallicRoughnessImage &&
              png.normalImage == jpeg.normalImage,
          "shared linear texture semantics must reference the same decoded image");
  require(png.occlusionImage != png.baseColorImage && pngOcclusion.rgba8 == pngBase.rgba8,
          "occlusion use of an sRGB source must keep matching decoded texels in linear color space");
  require(pngBase.rgba8[0] == 255 && pngBase.rgba8[1] == 20 && pngBase.rgba8[2] == 10 &&
              pngBase.rgba8[3] == 255,
          "embedded PNG RGBA bytes must decode in original top-left-first order");
  require(pngMr.rgba8[1] == 64 && pngMr.rgba8[2] == 192,
          "metallic-roughness image must preserve glTF G=roughness and B=metallic channels");
  require(pngNormal.rgba8[0] == 218 && pngNormal.rgba8[2] == 235,
          "normal image must remain linear data without sRGB conversion");
  require(jpegMr.rgba8.size() == 16 && jpegNormal.rgba8.size() == 16 &&
              jpegBase.rgba8.size() == 16 && jpegBase.rgba8[5] > 160,
          "embedded JPEG must decode to RGBA8 while shared linear images remain intact");

  const auto& rest = model.skeleton.nodes.at(node).rest;
  const glm::vec3 localFirst = pngMesh.vertices.front().position;
  const glm::vec3 expectedWorld{0.2f - 1.25f * localFirst.x, -0.1f + 0.75f * localFirst.y,
                                -3.0f + localFirst.z};
  const glm::vec3 worldFirst = glm::vec3(rest.toMatrix() * glm::vec4(localFirst, 1.0f));
  require(glm::length(worldFirst - expectedWorld) < 1.0e-4f,
          "node translation, mirrored X scale and nonuniform Y scale must reach the model rest transform");
  require(glm::determinant(glm::mat3(rest.toMatrix())) < 0.0f,
          "node transform must preserve negative determinant for mirrored winding/TBN handling");

  for (const auto& vertex : pngMesh.vertices) {
    require(finite(vertex.position) && finite(vertex.normal) && finite(vertex.tangent),
            "glTF positions, normals and provided tangents must be finite");
  }
  const auto& supplied = pngMesh.vertices.front().tangent;
  require(close(supplied.x, 1.0f) && close(supplied.w, -1.0f),
          "provided glTF TBN tangent and handedness must be preserved");
  for (const auto& vertex : jpegMesh.vertices) {
    require(glm::length(glm::vec3(vertex.tangent)) > 0.9f &&
                std::abs(std::abs(vertex.tangent.w) - 1.0f) < 0.01f,
            "missing TANGENT attribute must receive a finite normalized tangent and handedness");
  }
}

void checkInstancedParent(const std::filesystem::path& path) {
  const ModelData model = wyrm::assets::loadGlb(path);
  const std::uint32_t first = nodeIndex(model, "first-instance");
  const std::uint32_t second = nodeIndex(model, "second-instance");
  const std::uint32_t parent = nodeIndex(model, "instance-parent");
  require(model.nodes.size() == 4 && model.sceneRoots.size() == 1,
          "selected scene must preserve its root and both parent-transformed nodes");
  require(model.nodes[first].primitives.size() == 2 && model.nodes[second].primitives.size() == 2 &&
              model.nodes[first].primitives[0].primitive == model.nodes[second].primitives[0].primitive &&
              model.nodes[first].primitives[1].primitive == model.nodes[second].primitives[1].primitive,
          "instanced nodes must share CPU primitive resources while retaining each draw reference");
  require(model.skeleton.nodes[first].parent == static_cast<std::int32_t>(parent) &&
              model.skeleton.nodes[second].parent == static_cast<std::int32_t>(parent),
          "scene node hierarchy must retain the parent relation");
  const glm::vec3 local = model.primitives[model.nodes[second].primitives[0].primitive].mesh.vertices.front().position;
  const glm::mat4 parentWorld = model.skeleton.nodes[parent].rest.toMatrix();
  const glm::mat4 expectedChild = parentWorld * model.skeleton.nodes[second].rest.toMatrix();
  const glm::vec3 world = glm::vec3(expectedChild * glm::vec4(local, 1.0f));
  const glm::vec3 expected{0.2f - 1.25f * (0.8f + local.x), -0.1f + 0.75f * local.y,
                           -3.0f + local.z};
  require(glm::length(world - expected) < 1.0e-4f,
          "child transform must accumulate through mirrored/nonuniform parent exactly once");
}

void checkUploadedBindingsAndAttachments(Renderer& renderer, const std::filesystem::path& path) {
  auto uploaded = [&] {
    const ModelData model = wyrm::assets::loadGlb(path);
    return wyrm::assets::uploadModel(renderer, model);
  }();

  const auto cable = uploaded.findNode("cable_out");
  const auto first = uploaded.findNode("first-instance");
  require(cable && first && !uploaded.findNode("missing-node"),
          "uploaded node lookup must include named meshless nodes after ModelData is destroyed");
  const glm::vec3 cablePosition =
      glm::vec3(uploaded.restNodeWorldMatrices[*cable] * glm::vec4(0, 0, 0, 1));
  require(glm::length(cablePosition - glm::vec3(-0.425f, 0.0875f, -3.0f)) < 1.0e-4f,
          "uploaded attachment rest transform must include its complete parent chain");

  require(uploaded.bindings.size() == uploaded.objects.size(),
          "shared nodes must each retain both independently bound primitive draws");
  std::size_t labelDraw = uploaded.objects.size();
  std::size_t shellDraw = uploaded.objects.size();
  for (std::size_t i = 0; i < uploaded.bindings.size(); ++i) {
    const auto& binding = uploaded.bindings[i];
    if (binding.node == *first) {
      const auto& name = uploaded.materialNames.at(binding.material);
      if (name == "png-tbn") labelDraw = i;
      if (name == "jpeg-derived-tbn") shellDraw = i;
    }
  }
  require(labelDraw < uploaded.objects.size() && shellDraw < uploaded.objects.size(),
          "material names and bindings must select both primitive draws on a shared node");

  const auto originalShellMaterial = uploaded.objects[shellDraw].material;
  wyrm::render3d::MaterialDesc replacementDesc;
  replacementDesc.baseColor = glm::vec4(0.2f, 0.8f, 0.3f, 1.0f);
  const auto replacement = renderer.createMaterial(replacementDesc);
  uploaded.objects[labelDraw].material = replacement;
  require(uploaded.objects[labelDraw].material == replacement &&
              uploaded.objects[shellDraw].material == originalShellMaterial,
          "a primitive material can be replaced without changing a sibling on the same node");
}

void checkNormalizedShortRotation(const std::filesystem::path& path) {
  const ModelData model = wyrm::assets::loadGlb(path);
  require(model.animations.size() == 1 && model.animations.front().channels.size() == 1,
          "normalized SHORT rotation fixture must import one typed animation channel");
  const auto& clip = model.animations.front();
  const auto& channel = clip.channels.front();
  require(channel.path == wyrm::render3d::AnimationPath::Rotation &&
              channel.interpolation == wyrm::render3d::AnimationInterpolation::Linear &&
              channel.keys.size() == 2 && close(clip.duration, 1.0f),
          "normalized SHORT quaternion keys must retain the rotation channel timing and interpolation");
  require(close(channel.keys[0].value.w, 1.0f, 0.002f) &&
              close(channel.keys[1].value.z, 0.7071f, 0.002f) &&
              close(channel.keys[1].value.w, 0.7071f, 0.002f),
          "normalized SHORT quaternion output must decode into glTF XYZW float components");
  const auto halfway = wyrm::render3d::sampleAnimation(model.skeleton, clip, 0.5f);
  const auto rotation = halfway.localTransforms.at(0).rotation;
  require(close(rotation.z, 0.382683f, 0.003f) && close(rotation.w, 0.92388f, 0.003f),
          "sampling the imported normalized SHORT channel must slerp to the halfway quaternion");
}

void checkHardEdge(const std::filesystem::path& path) {
  const ModelData model = wyrm::assets::loadGlb(path);
  const auto& vertices = nodeMesh(model, nodeIndex(model, "hard-edge-node"));
  require(vertices.indices.size() == 6 && vertices.vertices.size() == 6,
          "missing-normal shared hard edge must split face vertices for flat normals");
  bool foundHardEdge = false;
  for (std::size_t a = 0; a < vertices.vertices.size(); ++a) {
    for (std::size_t b = a + 1; b < vertices.vertices.size(); ++b) {
      if (glm::length(vertices.vertices[a].position - vertices.vertices[b].position) < 1.0e-5f &&
          glm::dot(vertices.vertices[a].normal, vertices.vertices[b].normal) < 0.9f) {
        foundHardEdge = true;
      }
    }
  }
  require(foundHardEdge, "missing NORMAL must preserve a hard edge instead of averaging face normals");
}

void checkMirroredUvTangents(const std::filesystem::path& path) {
  const ModelData model = wyrm::assets::loadGlb(path);
  const std::uint32_t node = nodeIndex(model, "mirrored-uv-node");
  const auto& image = checkImage(model, nodeMaterial(model, node).normalImage, ImageColorSpace::Linear);
  require(image.rgba8[0] != 128 && image.rgba8[2] > 200,
          "mirrored-UV tangent regression must use a non-neutral normal map");
  const auto& mesh = nodeMesh(model, node);
  require(mesh.indices.size() == 6 && mesh.indices[0] != mesh.indices[3] && mesh.indices[2] != mesh.indices[4],
          "vertices at opposite UV handedness must split into per-triangle tangent frames");
  const float firstHand = mesh.vertices[mesh.indices[0]].tangent.w;
  const float secondHand = mesh.vertices[mesh.indices[3]].tangent.w;
  require(std::abs(firstHand) > 0.5f && std::abs(secondHand) > 0.5f && firstHand * secondHand < 0.0f,
          "flipped UV islands sharing an edge must receive opposite tangent handedness");
}

int pixelDistance(Pixel a, Pixel b) {
  return std::abs(static_cast<int>(a.r) - static_cast<int>(b.r)) +
         std::abs(static_cast<int>(a.g) - static_cast<int>(b.g)) +
         std::abs(static_cast<int>(a.b) - static_cast<int>(b.b));
}

std::string pixelValues(Pixel pixel) {
  return " (actual RGBA " + std::to_string(pixel.r) + "," + std::to_string(pixel.g) + "," +
         std::to_string(pixel.b) + "," + std::to_string(pixel.a) + ")";
}

void requireDominant(Pixel pixel, char channel, std::string_view label) {
  const std::uint8_t main = channel == 'r' ? pixel.r : channel == 'g' ? pixel.g : pixel.b;
  const std::uint8_t otherA = channel == 'r' ? pixel.g : pixel.r;
  const std::uint8_t otherB = channel == 'b' ? pixel.g : pixel.b;
  if (!(main > 70 && main > otherA * 2 && main > otherB * 2)) {
    throw std::runtime_error(std::string(label) + pixelValues(pixel));
  }
}

void checkTextureRender(Renderer& renderer, Device& device, const ModelData& model) {
  auto uploaded = wyrm::assets::uploadModel(renderer, model);
  auto scene = makeScene(uploaded.objects);
  auto settings = renderer.settings();
  setEffectsOff(settings);
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel pngGreen = sampleAt(device, scene, {0.64f, 0.1f, -3.0f});
  const Pixel pngRed = sampleAt(device, scene, {1.18f, 0.1f, -3.0f});
  const Pixel jpegGreen = sampleAt(device, scene, {-0.78f, 0.1f, -3.0f});
  requireDominant(pngGreen, 'g', "actual GLB render must sample the PNG green UV texel");
  requireDominant(pngRed, 'r', "actual mirrored GLB render must sample the PNG red UV texel");
  requireDominant(jpegGreen, 'g', "actual GLB render must sample the embedded JPEG UV texel");
}

void checkMirroredUvTangentRender(Renderer& renderer, Device& device,
                                  const std::filesystem::path& path) {
  ModelData mappedModel = wyrm::assets::loadGlb(path);
  const std::uint32_t node = nodeIndex(mappedModel, "mirrored-uv-node");
  const auto material = mappedModel.nodes[node].primitives.front().primitive;
  const auto materialIndex = mappedModel.primitives.at(material).material;
  ModelData flatModel = mappedModel;
  flatModel.materials.at(materialIndex).normalImage.reset();

  auto mapped = wyrm::assets::uploadModel(renderer, mappedModel);
  auto flat = wyrm::assets::uploadModel(renderer, flatModel);
  auto scene = makeScene(mapped.objects);
  scene.lighting.ambientColor = glm::vec3(0.04f);
  scene.lighting.directional.direction = {-0.65f, -0.2f, -1.0f};
  scene.lighting.directional.intensity = 4.0f;
  auto settings = renderer.settings();
  setEffectsOff(settings);
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const Pixel mappedFirst = sampleAt(device, scene, {-0.3f, 0.2f, -3.0f});
  const Pixel mappedSecond = sampleAt(device, scene, {0.3f, -0.2f, -3.0f});

  scene.objects = flat.objects;
  renderer.renderFrame(scene);
  const Pixel flatFirst = sampleAt(device, scene, {-0.3f, 0.2f, -3.0f});
  const Pixel flatSecond = sampleAt(device, scene, {0.3f, -0.2f, -3.0f});
  require(pixelDistance(mappedFirst, flatFirst) > 12 || pixelDistance(mappedSecond, flatSecond) > 12,
          "mirrored UV normal map must change lit pixels vs no normal texture" +
              pixelValues(mappedFirst) + pixelValues(mappedSecond));
  require(pixelDistance(mappedFirst, mappedSecond) > 8,
          "opposite-handed mirrored UV islands must retain distinct tangent-space lighting" +
              pixelValues(mappedFirst) + pixelValues(mappedSecond));
}

void checkAlphaModes(Renderer& renderer, Device& device, const std::filesystem::path& path) {
  const ModelData model = wyrm::assets::loadGlb(path);
  const auto& opaque = nodeMaterial(model, nodeIndex(model, "opaque"));
  const auto& mask = nodeMaterial(model, nodeIndex(model, "mask"));
  const auto& blend = nodeMaterial(model, nodeIndex(model, "blend"));
  require(opaque.alphaMode == AlphaMode::Opaque && mask.alphaMode == AlphaMode::Mask &&
              blend.alphaMode == AlphaMode::Blend && close(mask.alphaCutoff, 0.5f),
          "GLB OPAQUE/MASK/BLEND alpha modes and alpha cutoff must remain typed CPU material data");

  auto uploaded = wyrm::assets::uploadModel(renderer, model);
  auto scene = makeScene(uploaded.objects);
  renderer.renderFrame(scene);
  const Pixel opaquePixel = sampleAt(device, scene, {-1.0f, 0.0f, -3.0f});
  const Pixel maskedPixel = sampleAt(device, scene, {0.0f, 0.0f, -3.0f});
  const Pixel blendedPixel = sampleAt(device, scene, {1.0f, 0.0f, -2.0f});
  requireDominant(opaquePixel, 'r', "GLB OPAQUE must render fully despite its low base-color alpha");
  require(std::max({maskedPixel.r, maskedPixel.g, maskedPixel.b}) < 12,
          "GLB MASK below alphaCutoff must discard its fragment in the real render" + pixelValues(maskedPixel));
  require(blendedPixel.r > 90 && blendedPixel.g > 90 && blendedPixel.b > blendedPixel.r + 12,
          "GLB BLEND must composite its blue surface over the opaque receiver in the real render" +
              pixelValues(blendedPixel));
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
    const auto nominal = fixtureDir / "meridian.glb";
    wyrm::test::assets::GlbBuilder{}.write(nominal, FixtureKind::Nominal);
    const ModelData model = wyrm::assets::loadGlb(nominal);
    assertPngJpegAndChannels(model);

    expectLoadError(fixtureDir / "missing-texture.glb", FixtureKind::MissingTexture, "missing texture");
    expectLoadError(fixtureDir / "required-extension.glb", FixtureKind::UnsupportedRequired,
                    "unsupported required extension");
    expectLoadError(fixtureDir / "invalid-index.glb", FixtureKind::InvalidIndex,
                    "out-of-range primitive index", "mirrored-child");
    expectLoadError(fixtureDir / "out-of-bounds.glb", FixtureKind::OutOfBounds, "accessor buffer bounds");
    expectLoadError(fixtureDir / "declared-short-buffer.glb", FixtureKind::DeclaredShortBuffer,
                    "declared-short buffer", "mirrored-child");
    expectLoadError(fixtureDir / "missing-uv.glb", FixtureKind::MissingUvBaseColor,
                    "base-color texture missing UV0", "mirrored-child");
    expectLoadError(fixtureDir / "invalid-weights.glb", FixtureKind::InvalidWeights,
                    "non-finite vertex weights");
    expectLoadError(fixtureDir / "invalid-skin.glb", FixtureKind::InvalidSkin,
                    "out-of-range skin joint");
    expectLoadError(fixtureDir / "invalid-channel.glb", FixtureKind::InvalidAnimationChannel,
                    "out-of-range animation target");
    expectLoadError(fixtureDir / "non-affine-node.glb", FixtureKind::NonAffineMatrix,
                    "non-affine local node matrix", "mirrored-child");
    const auto emptyScene = fixtureDir / "empty-scene.glb";
    wyrm::test::assets::GlbBuilder{}.write(emptyScene, FixtureKind::Empty);
    const ModelData empty = wyrm::assets::loadGlb(emptyScene);
    require(empty.nodes.empty() && empty.sceneRoots.empty() && empty.primitives.empty(),
            "valid empty selected scene must remain a legal empty CPU model");

    const auto instances = fixtureDir / "parent-instances.glb";
    const auto nestedExtension = fixtureDir / "nested-extras-extension.glb";
    const auto hardEdge = fixtureDir / "missing-normal-hard-edge.glb";
    const auto mirroredUv = fixtureDir / "mirrored-uv-seam.glb";
    const auto alphaModes = fixtureDir / "alpha-modes.glb";
    const auto shortRotation = fixtureDir / "normalized-short-rotation.glb";
    wyrm::test::assets::GlbBuilder{}.write(instances, FixtureKind::InstancedParent);
    wyrm::test::assets::GlbBuilder{}.write(nestedExtension, FixtureKind::NestedRequiredExtension);
    wyrm::test::assets::GlbBuilder{}.write(hardEdge, FixtureKind::HardEdge);
    wyrm::test::assets::GlbBuilder{}.write(mirroredUv, FixtureKind::MirroredUv);
    wyrm::test::assets::GlbBuilder{}.write(alphaModes, FixtureKind::AlphaModes);
    wyrm::test::assets::GlbBuilder{}.write(shortRotation, FixtureKind::NormalizedShortRotation);
    checkInstancedParent(instances);
    checkNormalizedShortRotation(shortRotation);
    checkHardEdge(hardEdge);
    checkMirroredUvTangents(mirroredUv);
    require(wyrm::assets::loadGlb(nestedExtension).nodes.size() == 1,
            "unknown extensionsRequired text inside root extras must not be treated as a glTF requirement");

    Device device({.extent = {192, 128}, .enableValidation = kEnableValidation});
    Renderer renderer(device);
    checkUploadedBindingsAndAttachments(renderer, instances);
    checkTextureRender(renderer, device, model);
    checkMirroredUvTangentRender(renderer, device, mirroredUv);
    checkAlphaModes(renderer, device, alphaModes);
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
