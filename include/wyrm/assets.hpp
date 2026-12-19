#pragma once

#include <wyrm/core/image.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/animation.hpp>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace wyrm::assets {

inline constexpr std::uint32_t kNoIndex = std::numeric_limits<std::uint32_t>::max();

struct PrimitiveData final {
  render3d::MeshData mesh;
  std::uint32_t material = 0;
};

struct PrimitiveInstance final {
  std::uint32_t primitive = 0;
  std::uint32_t skin = kNoIndex;
};

struct ModelNode final {
  std::string name;
  std::vector<PrimitiveInstance> primitives;
};

struct MaterialData final {
  glm::vec4 baseColor{1.0f};
  float metallic = 1.0f;
  float roughness = 1.0f;
  glm::vec3 emissive{0.0f};
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  float emissiveStrength = 1.0f;
  render3d::AlphaMode alphaMode = render3d::AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  std::optional<std::uint32_t> baseColorImage;
  std::optional<std::uint32_t> metallicRoughnessImage;
  std::optional<std::uint32_t> normalImage;
  std::optional<std::uint32_t> emissiveImage;
  std::optional<std::uint32_t> occlusionImage;
  std::string name;
};

// All resources and all source nodes are retained, including nodes outside the
// selected scene. sceneRoots selects the scene used to make draw instances.
struct ModelData final {
  std::filesystem::path source;
  std::vector<core::ImageData> images;
  std::vector<MaterialData> materials;
  std::vector<PrimitiveData> primitives;
  render3d::Skeleton skeleton;
  std::vector<ModelNode> nodes;
  std::vector<std::uint32_t> sceneRoots;
  std::vector<render3d::AnimationClip> animations;
};

class AssetLoadError final : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct ObjectBinding final {
  std::uint32_t node = 0;
  std::uint32_t skin = kNoIndex;
  // Source resource indices for the corresponding UploadedModel::objects entry.
  std::uint32_t material = kNoIndex;
};

struct UploadedModel final {
  // Draws in selected-scene hierarchy order; safe to append directly to Scene.
  std::vector<render3d::SceneObject> objects;
  render3d::Skeleton skeleton;
  std::vector<render3d::AnimationClip> animations;
  std::vector<ObjectBinding> bindings;
  // Names and actor-local rest matrices use source node indices in skeleton.nodes.
  std::vector<std::string> nodeNames;
  std::vector<glm::mat4> restNodeWorldMatrices;
  // Source material names, indexed by ObjectBinding::material.
  std::vector<std::string> materialNames;

  // glTF node names need not be unique; return the first source-order match.
  [[nodiscard]] std::optional<std::uint32_t> findNode(std::string_view name) const {
    for (std::size_t i = 0; i < nodeNames.size(); ++i) {
      if (nodeNames[i] == name) return static_cast<std::uint32_t>(i);
    }
    return std::nullopt;
  }
};

// Parses a binary glTF 2.0 file into CPU-only resources; no Renderer/Device or
// global resource cache is involved.
[[nodiscard]] ModelData loadGlb(const std::filesystem::path& path);

// GPU upload helpers are implemented by wyrm::render3d when both assets and
// render3d are selected. Callers using these functions must link both targets.
// Uploads each model resource once per call, then creates one SceneObject per
// selected-scene node primitive instance.
[[nodiscard]] UploadedModel uploadModel(render3d::Renderer& renderer,
                                        const ModelData& model);

// Applies a pose to every uploaded node instance, preserving actorWorld as the
// transform of the entire model and computing mesh-local skin palettes.
void applyPose(UploadedModel& model, const render3d::SkeletonPose& pose,
               const glm::mat4& actorWorld = glm::mat4{1.0f});

void applyAnimation(UploadedModel& model, std::size_t animationIndex,
                    float playPosition, bool loop = true,
                    const glm::mat4& actorWorld = glm::mat4{1.0f});

}  // namespace wyrm::assets
