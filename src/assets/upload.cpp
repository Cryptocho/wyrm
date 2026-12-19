#include <wyrm/assets.hpp>

#include <wyrm/render3d/animation.hpp>

#include <cstdint>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::assets {
namespace {

[[noreturn]] void fail(const std::filesystem::path& path, std::string_view stage,
                       std::string message, std::string_view node = {}) {
  std::ostringstream out;
  out << path.generic_string() << ": " << stage;
  if (!node.empty()) out << " (node " << node << ')';
  out << ": " << message;
  throw AssetLoadError(out.str());
}

}  // namespace

UploadedModel uploadModel(render3d::Renderer& renderer, const ModelData& model) {
  if (model.nodes.size() != model.skeleton.nodes.size()) {
    fail(model.source, "upload", "node data and skeleton hierarchy have different lengths");
  }
  std::vector<render3d::TextureHandle> textures;
  textures.reserve(model.images.size());
  for (const auto& image : model.images) {
    textures.push_back(renderer.createTexture(image));
  }

  std::vector<render3d::MaterialHandle> materials;
  materials.reserve(model.materials.size());
  const auto textureFor = [&](std::optional<std::uint32_t> imageIndex,
                              std::string_view stage) -> render3d::TextureHandle {
    if (!imageIndex) return {};
    if (*imageIndex >= textures.size()) {
      fail(model.source, "upload", std::string(stage) + " image index is out of range");
    }
    return textures[*imageIndex];
  };
  for (const auto& material : model.materials) {
    render3d::MaterialDesc desc;
    desc.baseColor = material.baseColor;
    desc.metallic = material.metallic;
    desc.roughness = material.roughness;
    desc.emissive = material.emissive;
    desc.normalScale = material.normalScale;
    desc.occlusionStrength = material.occlusionStrength;
    desc.emissiveStrength = material.emissiveStrength;
    desc.alphaMode = material.alphaMode;
    desc.alphaCutoff = material.alphaCutoff;
    desc.doubleSided = material.doubleSided;
    desc.baseColorTexture = textureFor(material.baseColorImage, "base-color");
    desc.metallicRoughnessTexture = textureFor(material.metallicRoughnessImage, "metallic-roughness");
    desc.normalTexture = textureFor(material.normalImage, "normal");
    desc.emissiveTexture = textureFor(material.emissiveImage, "emissive");
    desc.occlusionTexture = textureFor(material.occlusionImage, "occlusion");
    materials.push_back(renderer.createMaterial(desc));
  }

  std::vector<render3d::MeshHandle> meshes;
  meshes.reserve(model.primitives.size());
  for (const auto& primitive : model.primitives) {
    meshes.push_back(renderer.createMesh(primitive.mesh));
  }

  UploadedModel uploaded;
  uploaded.skeleton = model.skeleton;
  uploaded.animations = model.animations;
  uploaded.nodeNames.reserve(model.nodes.size());
  for (const auto& node : model.nodes) uploaded.nodeNames.push_back(node.name);
  uploaded.materialNames.reserve(model.materials.size());
  for (const auto& material : model.materials) uploaded.materialNames.push_back(material.name);
  render3d::AnimationClip rest;
  auto restPose = render3d::sampleAnimation(uploaded.skeleton, rest, 0.0f, false);
  std::vector<std::vector<std::uint32_t>> children(uploaded.skeleton.nodes.size());
  for (std::size_t node = 0; node < uploaded.skeleton.nodes.size(); ++node) {
    const auto parent = uploaded.skeleton.nodes[node].parent;
    if (parent < -1 || (parent >= 0 &&
        static_cast<std::size_t>(parent) >= uploaded.skeleton.nodes.size())) {
      fail(model.source, "upload", "skeleton parent index is out of range", model.nodes[node].name);
    }
    if (parent >= 0) children[static_cast<std::size_t>(parent)].push_back(static_cast<std::uint32_t>(node));
  }

  std::vector<std::uint8_t> state(model.nodes.size(), 0u);
  const auto appendNode = [&](const auto& self, std::size_t node) -> void {
    if (node >= model.nodes.size()) fail(model.source, "upload", "scene root index is out of range");
    if (state[node] != 0u) {
      fail(model.source, "upload", "scene node appears more than once or hierarchy contains a cycle",
           model.nodes[node].name);
    }
    state[node] = 1u;
    for (const auto& instance : model.nodes[node].primitives) {
      if (instance.primitive >= meshes.size()) {
        fail(model.source, "upload", "node primitive index is out of range", model.nodes[node].name);
      }
      const auto& primitive = model.primitives[instance.primitive];
      if (primitive.material >= materials.size()) {
        fail(model.source, "upload", "primitive material index is out of range", model.nodes[node].name);
      }
      render3d::SceneObject object;
      object.mesh = meshes[instance.primitive];
      object.material = materials[primitive.material];
      object.transform = restPose.nodeWorldMatrices[node];
      object.name = model.nodes[node].name;
      ObjectBinding binding;
      binding.node = static_cast<std::uint32_t>(node);
      binding.skin = instance.skin;
      binding.material = primitive.material;
      if (binding.skin != kNoIndex) {
        object.joints = render3d::jointPalette(uploaded.skeleton, restPose, binding.skin, binding.node);
      }
      uploaded.objects.push_back(std::move(object));
      uploaded.bindings.push_back(binding);
    }
    for (const auto child : children[node]) self(self, child);
    state[node] = 2u;
  };
  for (const auto root : model.sceneRoots) {
    if (root >= model.nodes.size()) fail(model.source, "upload", "scene root index is out of range");
    if (uploaded.skeleton.nodes[root].parent >= 0) {
      fail(model.source, "upload", "scene root node has a parent", model.nodes[root].name);
    }
    appendNode(appendNode, root);
  }
  uploaded.restNodeWorldMatrices = std::move(restPose.nodeWorldMatrices);
  return uploaded;
}

void applyPose(UploadedModel& model, const render3d::SkeletonPose& pose,
               const glm::mat4& actorWorld) {
  if (model.objects.size() != model.bindings.size()) {
    throw std::invalid_argument("uploaded model object bindings do not match its objects");
  }
  if (pose.nodeWorldMatrices.size() != model.skeleton.nodes.size() ||
      pose.localTransforms.size() != model.skeleton.nodes.size()) {
    throw std::invalid_argument("animation pose does not match uploaded model hierarchy");
  }
  for (std::size_t i = 0; i < model.objects.size(); ++i) {
    const auto& binding = model.bindings[i];
    model.objects[i].transform = render3d::meshWorldMatrix(pose, binding.node, actorWorld);
    if (binding.skin == kNoIndex) {
      model.objects[i].joints.clear();
    } else {
      model.objects[i].joints = render3d::jointPalette(model.skeleton, pose,
                                                       binding.skin, binding.node);
    }
  }
}

void applyAnimation(UploadedModel& model, std::size_t animationIndex,
                    float playPosition, bool loop, const glm::mat4& actorWorld) {
  if (animationIndex >= model.animations.size()) {
    throw std::out_of_range("animation index is outside uploaded model clips");
  }
  const auto pose = render3d::sampleAnimation(model.skeleton, model.animations[animationIndex],
                                               playPosition, loop);
  applyPose(model, pose, actorWorld);
}

}  // namespace wyrm::assets
