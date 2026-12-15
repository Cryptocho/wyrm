#include "resources.hpp"

#include "graphics/device_access.hpp"
#include "graphics/image.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::render3d::detail {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

bool finite(const glm::vec2& value) {
  return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(const glm::vec3& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(const glm::vec4& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z) && std::isfinite(value.w);
}

bool finite(const glm::mat4& value) {
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      if (!std::isfinite(value[column][row])) return false;
    }
  }
  return true;
}

void checkColorSpace(ImageColorSpace colorSpace) {
  if (colorSpace != ImageColorSpace::Linear && colorSpace != ImageColorSpace::SRGB) {
    throw std::invalid_argument("render3d texture color space must be Linear or SRGB");
  }
}

void checkOwnedContext(lvk::IContext& context, graphics::Device& device) {
  if (&graphics::context(device) != &context) {
    throw std::invalid_argument("render3d resource upload context does not belong to its Device");
  }
}

void checkTexture(const TextureHandle& texture, const graphics::Device& device,
                  const char* field) {
  if (!texture) return;
  if (texture->device != &device) {
    throw std::invalid_argument(std::string("render3d material texture belongs to another Device: ") + field);
  }
  if (!texture->texture.valid()) {
    throw std::invalid_argument(std::string("render3d material references an invalid texture: ") + field);
  }
}

void validateMaterial(const MaterialDesc& desc) {
  if (!finite(desc.baseColor) || !finite(desc.emissive) ||
      !std::isfinite(desc.metallic) || !std::isfinite(desc.roughness) ||
      !std::isfinite(desc.normalScale) || !std::isfinite(desc.occlusionStrength) ||
      !std::isfinite(desc.emissiveStrength) || !std::isfinite(desc.alphaCutoff)) {
    throw std::invalid_argument("render3d material factors must be finite");
  }
  if (desc.metallic < 0.0f || desc.metallic > 1.0f ||
      desc.roughness < 0.0f || desc.roughness > 1.0f ||
      desc.occlusionStrength < 0.0f || desc.occlusionStrength > 1.0f ||
      desc.emissiveStrength < 0.0f || desc.alphaCutoff < 0.0f || desc.alphaCutoff > 1.0f) {
    throw std::invalid_argument("render3d metallic, roughness, occlusion, emission or alpha factors are out of range");
  }
  if (desc.alphaMode != AlphaMode::Opaque && desc.alphaMode != AlphaMode::Mask &&
      desc.alphaMode != AlphaMode::Blend) {
    throw std::invalid_argument("render3d material has an unknown alpha mode");
  }
}

core::Sphere localBounds(const std::vector<Vertex>& vertices) {
  glm::dvec3 minimum(std::numeric_limits<double>::max());
  glm::dvec3 maximum(std::numeric_limits<double>::lowest());
  for (const Vertex& vertex : vertices) {
    if (!finite(vertex.position) || !finite(vertex.normal) || !finite(vertex.texCoord) ||
        !finite(vertex.tangent) || !finite(vertex.weights)) {
      throw std::invalid_argument("renderable mesh vertex attributes must be finite");
    }
    for (int influence = 0; influence < 4; ++influence) {
      if (vertex.weights[influence] < 0.0f) {
        throw std::invalid_argument("renderable mesh joint weights must be non-negative");
      }
    }
    const glm::dvec3 position(vertex.position);
    minimum = glm::min(minimum, position);
    maximum = glm::max(maximum, position);
  }
  const glm::dvec3 center = (minimum + maximum) * 0.5;
  double radiusSquared = 0.0;
  for (const Vertex& vertex : vertices) {
    const glm::dvec3 difference = glm::dvec3(vertex.position) - center;
    radiusSquared = std::max(radiusSquared, glm::dot(difference, difference));
  }
  const double radius = std::sqrt(radiusSquared);
  if (!std::isfinite(radius) || radius > std::numeric_limits<float>::max() ||
      glm::any(glm::greaterThan(glm::abs(center), glm::dvec3(std::numeric_limits<float>::max())))) {
    throw std::invalid_argument("renderable mesh bounds exceed float range");
  }
  return {glm::vec3(center), static_cast<float>(radius)};
}

std::uint32_t maximumJointIndex(const std::vector<Vertex>& vertices) {
  std::uint32_t result = 0;
  for (const Vertex& vertex : vertices) {
    result = std::max(result, std::max(std::max(vertex.joints.x, vertex.joints.y),
                                       std::max(vertex.joints.z, vertex.joints.w)));
  }
  return result;
}

struct Plane final {
  glm::vec3 normal{};
  float distance = 0.0f;
};

std::array<Plane, 6> frustumPlanes(const glm::mat4& matrix) {
  if (!finite(matrix)) throw std::invalid_argument("render3d view-projection matrix must be finite");
  const glm::vec4 row0(matrix[0][0], matrix[1][0], matrix[2][0], matrix[3][0]);
  const glm::vec4 row1(matrix[0][1], matrix[1][1], matrix[2][1], matrix[3][1]);
  const glm::vec4 row2(matrix[0][2], matrix[1][2], matrix[2][2], matrix[3][2]);
  const glm::vec4 row3(matrix[0][3], matrix[1][3], matrix[2][3], matrix[3][3]);
  const std::array<glm::vec4, 6> equations{
      row3 + row0, row3 - row0, row3 + row1, row3 - row1, row2, row3 - row2};
  std::array<Plane, 6> result{};
  for (std::size_t index = 0; index < equations.size(); ++index) {
    const glm::vec3 normal(equations[index]);
    const float length = glm::length(normal);
    if (!finite(normal) || !std::isfinite(equations[index].w) || !std::isfinite(length) || length < 1e-8f) {
      throw std::invalid_argument("render3d view-projection matrix has a degenerate frustum plane");
    }
    const float distance = equations[index].w / length;
    if (!std::isfinite(distance)) {
      throw std::invalid_argument("render3d view-projection matrix has a non-finite frustum plane");
    }
    result[index] = {normal / length, distance};
  }
  return result;
}

bool sphereVisible(const core::Sphere& sphere, const std::array<Plane, 6>& planes) {
  for (const Plane& plane : planes) {
    if (glm::dot(plane.normal, sphere.center) + plane.distance < -sphere.radius) return false;
  }
  return true;
}

core::Sphere transformedBounds(const core::Sphere& bounds, const glm::mat4& transform) {
  const glm::vec4 transformedCenter = transform * glm::vec4(bounds.center, 1.0f);
  if (!finite(transformedCenter) || std::abs(transformedCenter.w) < 1e-8f) {
    throw std::invalid_argument("scene object transform produces an invalid mesh bound");
  }
  const glm::vec3 center = glm::vec3(transformedCenter) / transformedCenter.w;
  const glm::vec3 x(transform[0]);
  const glm::vec3 y(transform[1]);
  const glm::vec3 z(transform[2]);
  const float xLength = glm::length(x);
  const float yLength = glm::length(y);
  const float zLength = glm::length(z);
  float scale = std::max(xLength, std::max(yLength, zLength));
  const bool orthogonal =
      std::abs(glm::dot(x, y)) <= 1e-5f * std::max(xLength * yLength, 1e-8f) &&
      std::abs(glm::dot(x, z)) <= 1e-5f * std::max(xLength * zLength, 1e-8f) &&
      std::abs(glm::dot(y, z)) <= 1e-5f * std::max(yLength * zLength, 1e-8f);
  if (!orthogonal) {
    const double sum = static_cast<double>(glm::dot(x, x)) + glm::dot(y, y) + glm::dot(z, z);
    scale = static_cast<float>(std::sqrt(sum));
  }
  scale *= 1.00001f;
  const float radius = bounds.radius * scale;
  if (!finite(center) || !std::isfinite(scale) || !std::isfinite(radius)) {
    throw std::invalid_argument("scene object transform produces a non-finite mesh bound");
  }
  return {center, radius};
}

bool pipelineOrder(const DrawItem& lhs, const DrawItem& rhs) {
  if (lhs.alphaMode != rhs.alphaMode) return lhs.alphaMode < rhs.alphaMode;
  const bool lhsDoubleSided = lhs.material->desc.doubleSided;
  const bool rhsDoubleSided = rhs.material->desc.doubleSided;
  if (lhsDoubleSided != rhsDoubleSided) return lhsDoubleSided < rhsDoubleSided;
  return lhs.mirrored < rhs.mirrored;
}

}  // namespace

MeshHandle createMesh(lvk::IContext& context, graphics::Device& device, const MeshData& data) {
  checkOwnedContext(context, device);
  if (data.vertices.empty() || data.indices.empty() || data.indices.size() % 3U != 0U) {
    throw std::invalid_argument("renderable mesh requires vertices and a non-empty triangle index list");
  }
  if (data.vertices.size() > std::numeric_limits<std::uint32_t>::max() ||
      data.indices.size() > std::numeric_limits<std::uint32_t>::max()) {
    throw std::invalid_argument("renderable mesh exceeds 32-bit vertex or index limits");
  }
  if (data.vertices.size() > std::numeric_limits<std::size_t>::max() / sizeof(Vertex) ||
      data.indices.size() > std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t)) {
    throw std::invalid_argument("renderable mesh upload size overflows size_t");
  }
  for (std::uint32_t index : data.indices) {
    if (index >= data.vertices.size()) {
      throw std::invalid_argument("renderable mesh index references a missing vertex");
    }
  }

  auto mesh = std::make_shared<Mesh>();
  mesh->device = &device;
  mesh->bounds = localBounds(data.vertices);
  mesh->maximumJointIndex = maximumJointIndex(data.vertices);
  mesh->indexCount = static_cast<std::uint32_t>(data.indices.size());

  lvk::Result result;
  mesh->vertexBuffer = context.createBuffer({
      .usage = lvk::BufferUsageBits_Vertex,
      .storage = lvk::StorageType_Device,
      .size = data.vertices.size() * sizeof(Vertex),
      .data = data.vertices.data(),
      .debugName = "wyrm-render3d-mesh-vertices"}, "wyrm-render3d-mesh-vertices", &result);
  requireResult(result, "LVK create mesh vertex buffer");
  if (!mesh->vertexBuffer.valid()) {
    throw std::runtime_error("LVK returned an invalid mesh vertex buffer");
  }
  mesh->indexBuffer = context.createBuffer({
      .usage = lvk::BufferUsageBits_Index,
      .storage = lvk::StorageType_Device,
      .size = data.indices.size() * sizeof(std::uint32_t),
      .data = data.indices.data(),
      .debugName = "wyrm-render3d-mesh-indices"}, "wyrm-render3d-mesh-indices", &result);
  requireResult(result, "LVK create mesh index buffer");
  if (!mesh->indexBuffer.valid()) {
    throw std::runtime_error("LVK returned an invalid mesh index buffer");
  }
  return mesh;
}

TextureHandle createTexture(lvk::IContext& context, graphics::Device& device, const ImageData& data) {
  checkOwnedContext(context, device);
  checkColorSpace(data.colorSpace);
  graphics::checkTransferExtent({data.width, data.height});
  const std::uint64_t pixelCount = static_cast<std::uint64_t>(data.width) * data.height;
  if (pixelCount > std::numeric_limits<std::uint64_t>::max() / 4U) {
    throw std::invalid_argument("render3d texture dimensions overflow RGBA8 storage");
  }
  const std::uint64_t pixelBytes = pixelCount * 4U;
  if (pixelBytes > std::numeric_limits<std::size_t>::max() ||
      data.rgba8.size() != static_cast<std::size_t>(pixelBytes)) {
    throw std::invalid_argument("render3d texture must contain exactly width*height RGBA8 bytes");
  }

  const lvk::Format format = data.colorSpace == ImageColorSpace::SRGB
                                 ? lvk::Format_RGBA_SRGB8
                                 : lvk::Format_RGBA_UN8;
  const std::uint32_t mipLevels = lvk::calcNumMipLevels(data.width, data.height);
  lvk::Result result;
  auto texture = context.createTexture({
      .type = lvk::TextureType_2D,
      .format = format,
      .dimensions = {data.width, data.height, 1},
      .usage = lvk::TextureUsageBits_Sampled,
      .numMipLevels = mipLevels,
      .data = data.rgba8.data(),
      .dataNumMipLevels = 1,
      .generateMipmaps = mipLevels > 1,
      .debugName = "wyrm-render3d-texture"}, "wyrm-render3d-texture", &result);
  requireResult(result, "LVK create render3d texture");
  if (!texture.valid() || context.getFormat(texture) != format) {
    throw std::runtime_error("LVK created an invalid or incompatible render3d texture");
  }

  auto uploaded = std::make_shared<Texture>();
  uploaded->device = &device;
  uploaded->texture = std::move(texture);
  uploaded->extent = {data.width, data.height};
  uploaded->colorSpace = data.colorSpace;
  return uploaded;
}

TextureHandle createTexture(lvk::IContext& context, graphics::Device& device,
                            const std::filesystem::path& path, ImageColorSpace colorSpace) {
  if (path.empty()) throw std::invalid_argument("render3d texture path must not be empty");
  checkOwnedContext(context, device);
  checkColorSpace(colorSpace);
  graphics::detail::RgbaImage decoded = graphics::detail::loadRgbaImage(path);
  ImageData image;
  image.width = decoded.width;
  image.height = decoded.height;
  image.rgba8 = std::move(decoded.pixels);
  image.colorSpace = colorSpace;
  return createTexture(context, device, image);
}

MaterialHandle createMaterial(graphics::Device& device, const MaterialDesc& desc) {
  validateMaterial(desc);
  checkTexture(desc.baseColorTexture, device, "baseColorTexture");
  checkTexture(desc.metallicRoughnessTexture, device, "metallicRoughnessTexture");
  checkTexture(desc.normalTexture, device, "normalTexture");
  checkTexture(desc.emissiveTexture, device, "emissiveTexture");
  checkTexture(desc.occlusionTexture, device, "occlusionTexture");
  auto material = std::make_shared<Material>();
  material->device = &device;
  material->desc = desc;
  const auto handle = [](const TextureHandle& texture) -> lvk::TextureHandle {
    if (!texture) return {};
    return texture->texture;
  };
  const auto id = [&handle](const TextureHandle& texture) {
    const lvk::TextureHandle value = handle(texture);
    return texture ? value.index() : gpu::kNoTexture;
  };
  material->textures = {handle(desc.baseColorTexture), handle(desc.metallicRoughnessTexture),
                        handle(desc.normalTexture), handle(desc.emissiveTexture),
                        handle(desc.occlusionTexture)};
  material->packed.baseColor = desc.baseColor;
  material->packed.materialFactors = glm::vec4(desc.metallic, desc.roughness,
                                                desc.normalScale, desc.occlusionStrength);
  material->packed.emissive = glm::vec4(desc.emissive * desc.emissiveStrength, desc.alphaCutoff);
  material->packed.textureIds = glm::uvec4(id(desc.baseColorTexture), id(desc.metallicRoughnessTexture),
                                            id(desc.normalTexture), id(desc.emissiveTexture));
  material->packed.extraTextureIds = glm::uvec4(id(desc.occlusionTexture), 0U, 0U,
                                                 static_cast<std::uint32_t>(desc.alphaMode));
  return material;
}

const Mesh& meshResource(const MeshHandle& mesh) {
  if (!mesh) throw std::invalid_argument("renderable scene object has no mesh");
  if (mesh->device == nullptr || !mesh->vertexBuffer.valid() || !mesh->indexBuffer.valid()) {
    throw std::invalid_argument("renderable mesh handle contains invalid GPU resources");
  }
  return *mesh;
}

const Material& materialResource(const MaterialHandle& material) {
  if (!material || material->device == nullptr) {
    throw std::invalid_argument("renderable scene object has no valid material");
  }
  return *material;
}

void prepareDraws(const Scene& scene, const graphics::Device& device,
                  const glm::mat4& viewProjection, PreparedDraws& prepared) {
  if (scene.objects.size() > std::numeric_limits<std::uint32_t>::max() ||
      scene.objects.size() > std::numeric_limits<std::size_t>::max() / sizeof(gpu::ObjectData)) {
    throw std::invalid_argument("scene has too many renderable objects for the object buffer");
  }
  if (!finite(scene.camera.position) || !finite(scene.camera.target)) {
    throw std::invalid_argument("render3d camera position and target must be finite");
  }
  const glm::dvec3 cameraPosition(scene.camera.position);
  const glm::dvec3 forward = glm::dvec3(scene.camera.target) - cameraPosition;
  const double forwardLength = glm::length(forward);
  if (!std::isfinite(forwardLength) || forwardLength < 1e-8) {
    throw std::invalid_argument("render3d camera view direction must be finite and non-zero");
  }
  const glm::dvec3 viewForward = forward / forwardLength;
  const std::array<Plane, 6> planes = frustumPlanes(viewProjection);
  prepared.objectData.clear();
  prepared.jointMatrices.clear();
  prepared.all.clear();
  prepared.visible.clear();
  prepared.objectData.reserve(scene.objects.size());
  prepared.all.reserve(scene.objects.size());
  prepared.visible.reserve(scene.objects.size());

  for (std::size_t index = 0; index < scene.objects.size(); ++index) {
    const SceneObject& object = scene.objects[index];
    if (!object.mesh || !object.material) {
      throw std::invalid_argument("every renderable scene object requires mesh and material handles");
    }
    const Mesh& mesh = meshResource(object.mesh);
    const Material& material = materialResource(object.material);
    if (mesh.device != &device || material.device != &device) {
      throw std::invalid_argument("renderable scene handles must belong to the Renderer Device");
    }
    if (!finite(object.transform)) {
      throw std::invalid_argument("scene object transform must be finite and invertible");
    }
    if (std::abs(object.transform[0][3]) > 1e-6f ||
        std::abs(object.transform[1][3]) > 1e-6f ||
        std::abs(object.transform[2][3]) > 1e-6f ||
        std::abs(object.transform[3][3] - 1.0f) > 1e-6f) {
      throw std::invalid_argument("scene object transform must be affine");
    }
    const bool collapsed = object.transform[0][0] == 0.0f &&
                           object.transform[0][1] == 0.0f &&
                           object.transform[0][2] == 0.0f &&
                           object.transform[1][0] == 0.0f &&
                           object.transform[1][1] == 0.0f &&
                           object.transform[1][2] == 0.0f &&
                           object.transform[2][0] == 0.0f &&
                           object.transform[2][1] == 0.0f &&
                           object.transform[2][2] == 0.0f;
    // GLTF uses an all-zero scale to hide a non-skinned node. Keep the
    // SceneObject's resource bindings untouched, but emit no GPU draw record.
    if (object.joints.empty() && collapsed) continue;
    const float determinant = glm::determinant(object.transform);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) {
      throw std::invalid_argument("scene object transform must be finite and invertible");
    }
    if (object.joints.size() > std::numeric_limits<std::uint32_t>::max() ||
        prepared.jointMatrices.size() > std::numeric_limits<std::uint32_t>::max() - object.joints.size()) {
      throw std::invalid_argument("scene joint palette exceeds 32-bit shader indexing");
    }
    if (!object.joints.empty() &&
        mesh.maximumJointIndex >= object.joints.size()) {
      throw std::invalid_argument("mesh vertex joint index lies outside its SceneObject palette");
    }

    const std::uint32_t paletteOffset = static_cast<std::uint32_t>(prepared.jointMatrices.size());
    const std::uint32_t paletteCount = static_cast<std::uint32_t>(object.joints.size());
    for (const glm::mat4& joint : object.joints) {
      if (!finite(joint)) throw std::invalid_argument("scene object joint matrices must be finite");
      prepared.jointMatrices.push_back(joint);
    }

    const std::uint32_t objectIndex = static_cast<std::uint32_t>(prepared.objectData.size());
    gpu::ObjectData objectGpu = material.packed;
    objectGpu.model = object.transform;
    objectGpu.normalMatrix = glm::transpose(glm::inverse(object.transform));
    if (!finite(objectGpu.normalMatrix)) {
      throw std::invalid_argument("scene object normal matrix is non-finite");
    }
    objectGpu.extraTextureIds.y = paletteOffset;
    objectGpu.extraTextureIds.z = paletteCount;
    prepared.objectData.push_back(objectGpu);

    const core::Sphere worldBounds = transformedBounds(mesh.bounds, object.transform);
    float effectiveDeterminant = determinant;
    if (!object.joints.empty()) {
      // Inverse(meshNodeWorld) in the palette cancels mesh-node handedness.
      // The first palette entry represents the common skin handedness while
      // preserving an independently mirrored actorWorld transform.
      const glm::mat4 effectiveTransform = object.transform * object.joints.front();
      if (!finite(effectiveTransform)) {
        throw std::invalid_argument("scene object effective skinned transform must be finite");
      }
      effectiveDeterminant = glm::determinant(effectiveTransform);
      if (!std::isfinite(effectiveDeterminant)) {
        throw std::invalid_argument("scene object effective skinned transform determinant must be finite");
      }
    }
    DrawItem draw{object.mesh, object.material, objectIndex,
                  effectiveDeterminant < 0.0f, material.desc.alphaMode, 0.0};
    const glm::dvec3 centerFromCamera = glm::dvec3(worldBounds.center) - cameraPosition;
    draw.cameraDepth = glm::dot(centerFromCamera, viewForward);
    if (!std::isfinite(draw.cameraDepth)) {
      throw std::invalid_argument("scene object transparent sort distance is non-finite");
    }
    if (material.desc.alphaMode != AlphaMode::Blend) prepared.all.push_back(draw);
    // A skinned pose can extend beyond the bind-pose sphere. Until animated
    // bounds are available, keep skinned instances rather than falsely culling them.
    if (!object.joints.empty() || sphereVisible(worldBounds, planes)) {
      prepared.visible.push_back(std::move(draw));
    }
  }

  const auto pipelineThenIndex = [](const DrawItem& lhs, const DrawItem& rhs) {
    if (pipelineOrder(lhs, rhs)) return true;
    if (pipelineOrder(rhs, lhs)) return false;
    return lhs.objectIndex < rhs.objectIndex;
  };
  std::sort(prepared.all.begin(), prepared.all.end(), pipelineThenIndex);
  const auto blendStart = std::partition(prepared.visible.begin(), prepared.visible.end(),
                                        [](const DrawItem& draw) {
                                          return draw.alphaMode != AlphaMode::Blend;
                                        });
  std::sort(prepared.visible.begin(), blendStart, pipelineThenIndex);
  std::sort(blendStart, prepared.visible.end(), [](const DrawItem& lhs, const DrawItem& rhs) {
    if (lhs.cameraDepth != rhs.cameraDepth) {
      return lhs.cameraDepth > rhs.cameraDepth;
    }
    return lhs.objectIndex < rhs.objectIndex;
  });
}

}  // namespace wyrm::render3d::detail
