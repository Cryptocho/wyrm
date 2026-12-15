#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/animation.hpp>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using wyrm::assets::ModelData;
using wyrm::graphics::Device;
using wyrm::graphics::Pixel;
using wyrm::render3d::AnimationClip;
using wyrm::render3d::MeshData;
using wyrm::render3d::Renderer;
using wyrm::render3d::SceneObject;
using wyrm::render3d::SkeletonPose;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

std::size_t animationIndex(const ModelData& model, std::string_view name) {
  for (std::size_t i = 0; i < model.animations.size(); ++i) {
    if (model.animations[i].name == name) return i;
  }
  throw std::runtime_error("runner GLB does not contain the expected '" + std::string(name) + "' clip");
}

void requireAnimationMotion(const ModelData& model, const AnimationClip& clip) {
  require(clip.duration > 0.0f && !clip.channels.empty(), "runner animation must contain timed node channels");
  const SkeletonPose start = wyrm::render3d::sampleAnimation(model.skeleton, clip, 0.0f, true);
  const SkeletonPose later = wyrm::render3d::sampleAnimation(model.skeleton, clip, clip.duration * 0.37f, true);
  require(start.nodeWorldMatrices.size() == later.nodeWorldMatrices.size() && !start.nodeWorldMatrices.empty(),
          "sampled runner poses must propagate the complete node hierarchy");
  float maximumChange = 0.0f;
  for (std::size_t i = 0; i < start.nodeWorldMatrices.size(); ++i) {
    for (int column = 0; column < 4; ++column) {
      for (int row = 0; row < 4; ++row) {
        maximumChange = std::max(maximumChange,
                                 std::abs(start.nodeWorldMatrices[i][column][row] -
                                          later.nodeWorldMatrices[i][column][row]));
      }
    }
  }
  require(maximumChange > 1.0e-3f, "sampling runner at distinct times must move an animated node");
}

struct Bounds final {
  glm::vec3 minimum{std::numeric_limits<float>::max()};
  glm::vec3 maximum{std::numeric_limits<float>::lowest()};
};

Bounds modelBounds(const ModelData& model) {
  const AnimationClip restClip{};
  const SkeletonPose rest = wyrm::render3d::sampleAnimation(model.skeleton, restClip, 0.0f);
  Bounds bounds;
  for (std::size_t node = 0; node < model.nodes.size(); ++node) {
    for (const auto& instance : model.nodes[node].primitives) {
      const auto& mesh = model.primitives.at(instance.primitive).mesh;
      for (const auto& vertex : mesh.vertices) {
        const glm::vec3 position = glm::vec3(rest.nodeWorldMatrices.at(node) * glm::vec4(vertex.position, 1.0f));
        bounds.minimum = glm::min(bounds.minimum, position);
        bounds.maximum = glm::max(bounds.maximum, position);
      }
    }
  }
  require(glm::all(glm::lessThan(bounds.minimum, bounds.maximum)), "runner GLB must contain nonempty 3D geometry");
  return bounds;
}

glm::mat4 actorWorld(const Bounds& bounds) {
  const glm::vec3 size = bounds.maximum - bounds.minimum;
  require(size.y > 0.01f, "runner GLB must have a vertical character extent");
  const float scale = 1.7f / size.y;
  const glm::vec3 center{(bounds.minimum.x + bounds.maximum.x) * 0.5f,
                         bounds.minimum.y,
                         (bounds.minimum.z + bounds.maximum.z) * 0.5f};
  return glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -3.0f}) *
         glm::scale(glm::mat4(1.0f), glm::vec3(scale)) *
         glm::translate(glm::mat4(1.0f), -center);
}

MeshData groundPlane() {
  MeshData mesh;
  mesh.vertices = {{{-12, 0, -12}, {0, 1, 0}, {0, 0}},
                   {{-12, 0, 12}, {0, 1, 0}, {0, 1}},
                   {{12, 0, 12}, {0, 1, 0}, {1, 1}},
                   {{12, 0, -12}, {0, 1, 0}, {1, 0}}};
  mesh.indices = {0, 1, 2, 0, 2, 3};
  return mesh;
}

std::vector<Pixel> copyPixels(const Device& device) {
  const auto pixels = device.pixels();
  return {pixels.begin(), pixels.end()};
}

std::optional<std::size_t> projectPixel(const wyrm::render3d::Camera& camera,
                                        wyrm::core::Extent2D extent, glm::vec3 point) {
  const glm::vec4 clip = camera.projection(static_cast<float>(extent.width) / extent.height) *
                         camera.view() * glm::vec4(point, 1.0f);
  if (!(clip.w > 0.0f && std::isfinite(clip.w))) return std::nullopt;
  const float x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.width);
  const float y = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.height);
  if (!(x >= 0.0f && x < extent.width && y >= 0.0f && y < extent.height)) return std::nullopt;
  return static_cast<std::size_t>(y) * extent.width + static_cast<std::size_t>(x);
}

float luminance(Pixel pixel) {
  return 0.2126f * pixel.r + 0.7152f * pixel.g + 0.0722f * pixel.b;
}

std::vector<float> receiverShadowSignature(const std::vector<Pixel>& reference,
                                          const std::vector<Pixel>& frame,
                                          const wyrm::render3d::Camera& camera,
                                          wyrm::core::Extent2D extent) {
  std::vector<float> signature;
  for (int zi = -12; zi <= 12; ++zi) {
    const float z = -3.0f + static_cast<float>(zi) * 0.12f;
    for (int xi = -14; xi <= 14; ++xi) {
      const float x = static_cast<float>(xi) * 0.12f;
      // Avoid the actor's projected contact region; only evaluate pixels on the receiver around it.
      if (std::abs(x) < 0.78f && std::abs(z + 3.0f) < 0.78f) continue;
      const auto offset = projectPixel(camera, extent, {x, 0.0f, z});
      if (!offset) continue;
      signature.push_back(std::max(0.0f, luminance(reference.at(*offset)) - luminance(frame.at(*offset))));
    }
  }
  return signature;
}

void validateCpuModel(const ModelData& model, std::size_t run, std::size_t idle) {
  require(!model.skeleton.skins.empty(), "runner GLB must contain a glTF skin");
  requireAnimationMotion(model, model.animations.at(run));
  const auto& idleClip = model.animations.at(idle);
  require(idleClip.duration > 0.0f && !idleClip.channels.empty(),
          "runner Idle clip must retain its timed node channels");

  bool foundSkinnedPrimitive = false;
  bool foundWeightedVertex = false;
  for (const auto& node : model.nodes) {
    for (const auto& instance : node.primitives) {
      if (instance.skin == wyrm::assets::kNoIndex) continue;
      foundSkinnedPrimitive = true;
      const auto& skin = model.skeleton.skins.at(instance.skin);
      require(!skin.joints.empty(), "runner primitive skin must reference joints");
      const auto& mesh = model.primitives.at(instance.primitive).mesh;
      for (const auto& vertex : mesh.vertices) {
        float sum = 0.0f;
        for (int i = 0; i < 4; ++i) {
          const float weight = vertex.weights[i];
          require(std::isfinite(weight) && weight >= 0.0f, "runner vertex weights must be finite and nonnegative");
          if (weight > 1.0e-6f) {
            require(vertex.joints[i] < skin.joints.size(), "runner vertex joint index must fit its skin palette");
            foundWeightedVertex = true;
          }
          sum += weight;
        }
        if (sum > 1.0e-6f) require(std::abs(sum - 1.0f) < 0.02f, "runner skin weights must be normalized");
      }
    }
  }
  require(foundSkinnedPrimitive && foundWeightedVertex,
          "runner GLB must import weighted vertex attributes on a skinned primitive");
}

float matrixDistance(const glm::mat4& a, const glm::mat4& b) {
  float maximum = 0.0f;
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      maximum = std::max(maximum, std::abs(a[column][row] - b[column][row]));
    }
  }
  return maximum;
}

struct SkinnedNode final {
  std::uint32_t node = 0;
  std::uint32_t skin = wyrm::assets::kNoIndex;
};

SkinnedNode findOneSidedSkinnedNode(const ModelData& model) {
  for (std::uint32_t nodeIndex = 0; nodeIndex < model.nodes.size(); ++nodeIndex) {
    for (const auto& instance : model.nodes[nodeIndex].primitives) {
      if (instance.skin == wyrm::assets::kNoIndex) continue;
      const auto& primitive = model.primitives.at(instance.primitive);
      if (!model.materials.at(primitive.material).doubleSided) {
        return {nodeIndex, instance.skin};
      }
    }
  }
  throw std::runtime_error("runner GLB must provide a one-sided skinned draw for mirrored-palette coverage");
}

ModelData mirroredMeshInstance(const ModelData& model, const SkinnedNode& source,
                               std::uint32_t& mirroredNodeIndex) {
  ModelData mirrored = model;
  auto meshNode = model.nodes.at(source.node);
  meshNode.name = "mirrored-skin-instance";
  auto meshRest = model.skeleton.nodes.at(source.node);
  meshRest.parent = -1;
  const float scaleX = std::abs(meshRest.rest.scale.x);
  meshRest.rest.scale.x = scaleX > 1.0e-5f ? -scaleX : -1.0f;

  mirroredNodeIndex = static_cast<std::uint32_t>(mirrored.nodes.size());
  mirrored.nodes.push_back(std::move(meshNode));
  mirrored.skeleton.nodes.push_back(meshRest);
  mirrored.sceneRoots = {mirroredNodeIndex};
  return mirrored;
}

void checkMirroredPaletteCancellation(const ModelData& model, const ModelData& mirrored,
                                     const SkinnedNode& source, std::uint32_t mirroredNodeIndex) {
  const AnimationClip restClip{};
  const SkeletonPose originalPose = wyrm::render3d::sampleAnimation(model.skeleton, restClip, 0.0f);
  const SkeletonPose mirroredPose = wyrm::render3d::sampleAnimation(mirrored.skeleton, restClip, 0.0f);
  const auto& skin = model.skeleton.skins.at(source.skin);
  for (const std::uint32_t joint : skin.joints) {
    require(matrixDistance(originalPose.nodeWorldMatrices.at(joint),
                           mirroredPose.nodeWorldMatrices.at(joint)) < 1.0e-5f,
            "mirroring the mesh node must leave actor joint world matrices unchanged");
  }

  const auto originalPalette =
      wyrm::render3d::jointPalette(model.skeleton, originalPose, source.skin, source.node);
  const auto mirroredPalette =
      wyrm::render3d::jointPalette(mirrored.skeleton, mirroredPose, source.skin, mirroredNodeIndex);
  require(originalPalette.size() == mirroredPalette.size() && !originalPalette.empty(),
          "mirrored and original mesh instances must retain matching skin palettes");
  require(glm::determinant(glm::mat3(mirroredPose.nodeWorldMatrices.at(mirroredNodeIndex))) < 0.0f,
          "mirrored mesh node must have negative world determinant");
  for (std::size_t joint = 0; joint < originalPalette.size(); ++joint) {
    const glm::mat4 originalMeshLocalJoint =
        originalPose.nodeWorldMatrices.at(source.node) * originalPalette[joint];
    const glm::mat4 mirroredMeshLocalJoint =
        mirroredPose.nodeWorldMatrices.at(mirroredNodeIndex) * mirroredPalette[joint];
    require(matrixDistance(originalMeshLocalJoint, mirroredMeshLocalJoint) < 2.0e-4f,
            "inverse mesh-node transform in the palette must cancel the mirrored mesh transform");
  }
}

struct ScreenRect final {
  std::uint32_t left = 0;
  std::uint32_t top = 0;
  std::uint32_t right = 0;
  std::uint32_t bottom = 0;
};

ScreenRect projectedBounds(const Bounds& bounds, const glm::mat4& world,
                           const wyrm::render3d::Camera& camera, wyrm::core::Extent2D extent) {
  float minimumX = static_cast<float>(extent.width);
  float minimumY = static_cast<float>(extent.height);
  float maximumX = 0.0f;
  float maximumY = 0.0f;
  bool found = false;
  const glm::mat4 viewProjection =
      camera.projection(static_cast<float>(extent.width) / extent.height) * camera.view();
  for (int corner = 0; corner < 8; ++corner) {
    const glm::vec3 local{
        (corner & 1) ? bounds.maximum.x : bounds.minimum.x,
        (corner & 2) ? bounds.maximum.y : bounds.minimum.y,
        (corner & 4) ? bounds.maximum.z : bounds.minimum.z};
    const glm::vec4 clip = viewProjection * world * glm::vec4(local, 1.0f);
    if (!(clip.w > 0.0f && std::isfinite(clip.w))) continue;
    const float x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.width);
    const float y = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(extent.height);
    minimumX = std::min(minimumX, x);
    maximumX = std::max(maximumX, x);
    minimumY = std::min(minimumY, y);
    maximumY = std::max(maximumY, y);
    found = true;
  }
  require(found, "mirrored runner bounds must project in front of the camera");
  const auto clampX = [&](float value) {
    return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(extent.width - 1)));
  };
  const auto clampY = [&](float value) {
    return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(extent.height - 1)));
  };
  return {clampX(std::floor(minimumX)), clampY(std::floor(minimumY)),
          clampX(std::ceil(maximumX)), clampY(std::ceil(maximumY))};
}

int pixelDistance(Pixel a, Pixel b) {
  return std::abs(static_cast<int>(a.r) - static_cast<int>(b.r)) +
         std::abs(static_cast<int>(a.g) - static_cast<int>(b.g)) +
         std::abs(static_cast<int>(a.b) - static_cast<int>(b.b));
}

bool oneSidedGeometryVisible(const std::vector<Pixel>& frame, const std::vector<Pixel>& receiverOnly,
                             ScreenRect rect, wyrm::core::Extent2D extent) {
  const std::uint32_t bodyBottom = rect.top + (rect.bottom - rect.top) * 4u / 5u;
  for (std::uint32_t y = rect.top; y <= bodyBottom; ++y) {
    for (std::uint32_t x = rect.left; x <= rect.right; ++x) {
      const std::size_t pixel = static_cast<std::size_t>(y) * extent.width + x;
      if (pixelDistance(frame.at(pixel), receiverOnly.at(pixel)) > 18) return true;
    }
  }
  return false;
}

std::vector<Pixel> renderPose(Renderer& renderer, Device& device,
                              wyrm::assets::UploadedModel& uploaded,
                              std::size_t clip, float time, const glm::mat4& world,
                              const SceneObject& ground, wyrm::Scene& scene) {
  wyrm::assets::applyAnimation(uploaded, clip, time, true, world);
  scene.objects.clear();
  scene.objects.push_back(ground);
  scene.objects.insert(scene.objects.end(), uploaded.objects.begin(), uploaded.objects.end());
  renderer.renderFrame(scene);
  return copyPixels(device);
}

void run(const std::filesystem::path& modelPath, bool validation) {
  const ModelData model = wyrm::assets::loadGlb(modelPath);
  const std::size_t runClip = animationIndex(model, "Run");
  const std::size_t idleClip = animationIndex(model, "Idle");
  validateCpuModel(model, runClip, idleClip);
  const Bounds bounds = modelBounds(model);
  const glm::mat4 world = actorWorld(bounds);
  const SkinnedNode skinnedNode = findOneSidedSkinnedNode(model);
  std::uint32_t mirroredNodeIndex = 0;
  const ModelData mirroredModel = mirroredMeshInstance(model, skinnedNode, mirroredNodeIndex);
  checkMirroredPaletteCancellation(model, mirroredModel, skinnedNode, mirroredNodeIndex);

  constexpr wyrm::core::Extent2D extent{320, 240};
  Device device({.extent = extent, .enableValidation = validation});
  Renderer renderer(device);
  auto uploaded = wyrm::assets::uploadModel(renderer, model);
  require(!uploaded.objects.empty() && uploaded.objects.size() == uploaded.bindings.size(),
          "uploadModel must retain each runner draw with its matching node/skin binding");
  bool hasSkinnedObjects = false;
  for (const auto& binding : uploaded.bindings) {
    if (binding.skin != wyrm::assets::kNoIndex) hasSkinnedObjects = true;
  }
  require(hasSkinnedObjects, "uploaded runner must retain skin bindings for its draws");

  auto groundMesh = renderer.createMesh(groundPlane());
  wyrm::render3d::MaterialDesc groundDesc;
  groundDesc.baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
  groundDesc.metallic = 0.0f;
  groundDesc.roughness = 1.0f;
  auto groundMaterial = renderer.createMaterial(groundDesc);
  const SceneObject ground{groundMesh, groundMaterial, glm::mat4(1.0f), "animation-shadow-receiver"};

  wyrm::Scene scene;
  scene.camera = {.position = {3.5f, 3.0f, 1.5f},
                  .target = {0.0f, 0.8f, -3.0f},
                  .verticalFovRadians = glm::radians(52.0f),
                  .nearPlane = 0.1f,
                  .farPlane = 30.0f};
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.025f);
  scene.lighting.directional.direction = {-0.65f, -1.0f, -0.4f};
  scene.lighting.directional.color = glm::vec3(1.0f);
  scene.lighting.directional.intensity = 4.0f;
  scene.lighting.directional.shadowExtent = 5.0f;
  scene.lighting.directional.shadowNear = 0.1f;
  scene.lighting.directional.shadowFar = 20.0f;
  scene.lighting.directional.shadowMapSize = 1024;
  scene.lighting.directional.shadowCascades = 1;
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

  scene.objects = {ground};
  renderer.renderFrame(scene);
  const std::vector<Pixel> receiverOnly = copyPixels(device);

  const auto& clip = model.animations.at(runClip);
  const std::vector<Pixel> first = renderPose(renderer, device, uploaded, runClip, 0.0f, world,
                                               ground, scene);
  for (std::size_t i = 0; i < uploaded.bindings.size(); ++i) {
    if (uploaded.bindings[i].skin == wyrm::assets::kNoIndex) continue;
    require(!uploaded.objects[i].joints.empty(), "animated runner draw must carry a GPU joint palette");
    for (const auto& matrix : uploaded.objects[i].joints) {
      for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
          require(std::isfinite(matrix[column][row]), "runner GPU skin palette must contain finite matrices");
        }
      }
    }
  }
  const std::vector<float> firstShadow = receiverShadowSignature(receiverOnly, first, scene.camera, extent);
  const std::vector<Pixel> second = renderPose(renderer, device, uploaded, runClip, clip.duration * 0.37f,
                                                world, ground, scene);
  const std::vector<float> secondShadow = receiverShadowSignature(receiverOnly, second, scene.camera, extent);
  require(first.size() == second.size(), "runner frames must preserve the render target extent");

  bool visibleMotion = false;
  for (std::size_t i = 0; i < first.size(); ++i) {
    const int delta = std::abs(static_cast<int>(first[i].r) - static_cast<int>(second[i].r)) +
                      std::abs(static_cast<int>(first[i].g) - static_cast<int>(second[i].g)) +
                      std::abs(static_cast<int>(first[i].b) - static_cast<int>(second[i].b));
    if (delta > 18) {
      visibleMotion = true;
      break;
    }
  }
  require(visibleMotion, "runner model must produce visible motion at two Run sample times");

  bool shadowed = false;
  bool dynamicShadowMoved = false;
  for (std::size_t i = 0; i < firstShadow.size(); ++i) {
    if (firstShadow[i] > 12.0f || secondShadow[i] > 12.0f) shadowed = true;
    if (std::abs(firstShadow[i] - secondShadow[i]) > 12.0f) dynamicShadowMoved = true;
  }
  require(shadowed, "animated runner must cast a real directional shadow onto its receiver");
  require(dynamicShadowMoved,
          "runner animation at distinct times must move its shadow across the receiver pixels");

  auto mirroredUploaded = wyrm::assets::uploadModel(renderer, mirroredModel);
  const std::vector<Pixel> mirroredFrame = renderPose(renderer, device, mirroredUploaded, runClip, 0.0f,
                                                       world, ground, scene);
  const ScreenRect actorRect = projectedBounds(bounds, world, scene.camera, extent);
  require(oneSidedGeometryVisible(mirroredFrame, receiverOnly, actorRect, extent),
          "one-sided runner geometry must remain visible when its mesh node is mirrored");

  const auto idlePose = wyrm::render3d::sampleAnimation(model.skeleton, model.animations.at(idleClip),
                                                        model.animations.at(idleClip).duration * 0.31f, true);
  wyrm::assets::applyPose(uploaded, idlePose, world);
  scene.objects.clear();
  scene.objects.push_back(ground);
  scene.objects.insert(scene.objects.end(), uploaded.objects.begin(), uploaded.objects.end());
  renderer.renderFrame(scene);
  require(!device.pixels().empty(), "uploaded runner resources must remain usable across subsequent frames");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    require(argc == 2 || argc == 3, "usage: animation_glb_test <runner.glb> [--validation]");
    bool validation = argc == 3 && std::string_view(argv[2]) == "--validation";
#if defined(WYRM_DEFAULT_VALIDATION)
    validation = true;
#endif
    if (argc == 3) require(std::string_view(argv[2]) == "--validation", "unknown animation test option");
    run(std::filesystem::path(argv[1]), validation);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Runner GLB animation test: " << error.what() << '\n';
    return 1;
  }
}
