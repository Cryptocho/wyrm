#include <wyrm/render3d.hpp>
#include <wyrm/metrics/recorder.hpp>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"

#include <lvk/LVK.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <chrono>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wyrm::render3d {
namespace {

struct alignas(16) FrameGpu final {
  glm::mat4 viewProjection{1.0f};
  glm::mat4 lightViewProjection{1.0f};
  glm::vec4 cameraPosition{};
  glm::vec4 ambientColor{};
  glm::vec4 directionalDirectionIntensity{};
  glm::vec4 directionalColor{};
  std::array<glm::vec4, 4> pointPositionRange{};
  std::array<glm::vec4, 4> pointColorIntensity{};
  glm::vec4 pointGlowRadius{};
  std::uint32_t pointLightCount = 0;
  std::uint32_t shadowTexture = 0;
  std::uint32_t linearSampler = 0;
  std::uint32_t shadowMapSize = 1;
  glm::vec4 environmentZenith{};
  glm::vec4 environmentHorizon{};
  glm::vec4 environmentFogDensity{};
  glm::vec4 skyRightTanHalfFov{};
  glm::vec4 skyUpAspect{};
  glm::vec4 skyForwardFogDensity{};
  glm::vec4 skyZenithStarDensity{};
  glm::vec4 skyHorizonStarScale{};
  glm::vec4 skyStarColor{};
  glm::vec4 skyFogColor{};
};

struct alignas(16) ObjectGpu final {
  glm::mat4 model{1.0f};
  glm::mat4 normalMatrix{1.0f};
  glm::vec4 baseColor{1.0f};
  glm::vec4 materialFactors{};
  glm::vec4 emissive{};
  glm::uvec4 textureIds{std::numeric_limits<std::uint32_t>::max()};
};

struct alignas(16) ScenePushConstants final {
  std::uint64_t frameAddress = 0;
  std::uint64_t objectAddress = 0;
};

struct SkyPushConstants final {
  std::uint64_t frameAddress = 0;
};

static_assert(sizeof(FrameGpu) == 512);
static_assert(sizeof(ObjectGpu) == 192);
static_assert(sizeof(ScenePushConstants) == 16);
static_assert(sizeof(SkyPushConstants) == 8);


constexpr std::uint32_t kNoTexture = std::numeric_limits<std::uint32_t>::max();

// LVK negates viewport height; undo that because projection already corrects Vulkan Y.
lvk::Viewport viewport(core::Extent2D extent) {
  const auto height = static_cast<float>(extent.height);
  return {0.0f, height, static_cast<float>(extent.width), -height, 0.0f, 1.0f};
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

lvk::Holder<lvk::ShaderModuleHandle> createShader(lvk::IContext& context,
                                                   const std::filesystem::path& path,
                                                   lvk::ShaderStage stage,
                                                   const char* debugName) {
  const std::vector<std::uint32_t> code = graphics::loadShaderSpirv(path);
  lvk::Result result;
  auto shader = context.createShaderModule(
      lvk::ShaderModuleDesc(code.data(), code.size() * sizeof(std::uint32_t), stage, debugName), &result);
  requireResult(result, "LVK create shader module");
  if (!shader.valid()) {
    throw std::runtime_error(std::string("LVK returned an invalid shader module: ") + debugName);
  }
  return shader;
}

bool finiteVec3(const glm::vec3& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

float safeAspect(const core::Extent2D& extent) {
  if (extent.width == 0 || extent.height == 0) {
    throw std::invalid_argument("Render3D requires a non-zero Device extent");
  }
  return static_cast<float>(extent.width) / static_cast<float>(extent.height);
}

glm::vec3 safeNormalize(const glm::vec3& value, const char* name) {
  const float lengthSquared = glm::dot(value, value);
  if (!finiteVec3(value) || !std::isfinite(lengthSquared) || lengthSquared < 1e-8f) {
    throw std::invalid_argument(std::string(name) + " must be a finite non-zero vector");
  }
  return value / std::sqrt(lengthSquared);
}

std::uint32_t checkedTextureSize(std::uint32_t size) {
  if (size < 16 || size > 8192) {
    throw std::invalid_argument("directional shadow map size must be between 16 and 8192");
  }
  return size;
}

}  // namespace

glm::mat4 Camera::view() const {
  const glm::vec3 forward = safeNormalize(target - position, "camera target-position");
  const glm::vec3 normalizedUp = safeNormalize(up, "camera up");
  if (glm::length(glm::cross(forward, normalizedUp)) < 1e-5f) {
    throw std::invalid_argument("camera up must not be parallel to its view direction");
  }
  return glm::lookAtRH(position, target, normalizedUp);
}

glm::mat4 Camera::projection(float aspectRatio) const {
  if (!std::isfinite(aspectRatio) || aspectRatio <= 0.0f || !std::isfinite(verticalFovRadians) ||
      verticalFovRadians <= 0.0f || verticalFovRadians >= glm::pi<float>() || !std::isfinite(nearPlane) ||
      !std::isfinite(farPlane) || nearPlane <= 0.0f || farPlane <= nearPlane) {
    throw std::invalid_argument("camera projection requires a valid aspect, FOV and near/far range");
  }
  glm::mat4 result = glm::perspectiveRH_ZO(verticalFovRadians, aspectRatio, nearPlane, farPlane);
  result[1][1] *= -1.0f;
  return result;
}

struct Renderer::Impl final {
  struct MeshGpu final {
    std::shared_ptr<const MeshData> source;
    lvk::Holder<lvk::BufferHandle> vertices;
    lvk::Holder<lvk::BufferHandle> indices;
    std::uint32_t indexCount = 0;
  };

  struct MaterialGpu final {
    std::shared_ptr<const Material> source;
    std::uint32_t baseColorTexture = kNoTexture;
    std::uint32_t metallicRoughnessTexture = kNoTexture;
    std::uint32_t normalTexture = kNoTexture;
    std::uint32_t emissiveTexture = kNoTexture;
  };

  explicit Impl(graphics::Device& renderDevice)
      : device(renderDevice), context(graphics::context(renderDevice)) {
    sceneVertex = createShader(context, WYRM_RENDER3D_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-vertex");
    sceneFragment = createShader(context, WYRM_RENDER3D_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-fragment");
    shadowVertex = createShader(context, WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-shadow-vertex");
    skyVertex = createShader(context, WYRM_RENDER3D_SKY_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-sky-vertex");
    skyFragment = createShader(context, WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-sky-fragment");

    lvk::Result result;
    linearSampler = context.createSampler({
        .minFilter = lvk::SamplerFilter_Linear,
        .magFilter = lvk::SamplerFilter_Linear,
        .mipMap = lvk::SamplerMip_Linear,
        .wrapU = lvk::SamplerWrap_Repeat,
        .wrapV = lvk::SamplerWrap_Repeat,
        .wrapW = lvk::SamplerWrap_Repeat,
        .maxAnisotropic = 4,
        .debugName = "wyrm-render3d-linear-repeat"}, &result);
    requireResult(result, "LVK create linear sampler");
    if (!linearSampler.valid()) {
      throw std::runtime_error("LVK returned an invalid linear sampler");
    }

    lvk::RenderPipelineDesc sceneDesc;
    sceneDesc.smVert = sceneVertex;
    sceneDesc.smFrag = sceneFragment;
    sceneDesc.color[0].format = graphics::kDeviceColorFormat;
    sceneDesc.depthFormat = graphics::kDeviceDepthFormat;
    sceneDesc.cullMode = lvk::CullMode_None;
    sceneDesc.debugName = "wyrm-render3d-pbr";
    configureVertexInput(sceneDesc.vertexInput);
    scenePipeline = context.createRenderPipeline(sceneDesc, &result);
    requireResult(result, "LVK create scene pipeline");
    if (!scenePipeline.valid()) {
      throw std::runtime_error("LVK returned an invalid scene pipeline");
    }

    lvk::RenderPipelineDesc shadowDesc;
    shadowDesc.smVert = shadowVertex;
    shadowDesc.depthFormat = lvk::Format_Z_F32;
    shadowDesc.cullMode = lvk::CullMode_None;
    shadowDesc.debugName = "wyrm-render3d-directional-shadow";
    shadowDesc.vertexInput.inputBindings[0] = sceneDesc.vertexInput.inputBindings[0];
    shadowDesc.vertexInput.attributes[0] = sceneDesc.vertexInput.attributes[0];
    shadowPipeline = context.createRenderPipeline(shadowDesc, &result);
    requireResult(result, "LVK create shadow pipeline");
    if (!shadowPipeline.valid()) {
      throw std::runtime_error("LVK returned an invalid shadow pipeline");
    }

    lvk::RenderPipelineDesc skyDesc;
    skyDesc.smVert = skyVertex;
    skyDesc.smFrag = skyFragment;
    skyDesc.color[0].format = graphics::kDeviceColorFormat;
    skyDesc.cullMode = lvk::CullMode_None;
    skyDesc.debugName = "wyrm-render3d-procedural-sky";
    skyPipeline = context.createRenderPipeline(skyDesc, &result);
    requireResult(result, "LVK create sky pipeline");
    if (!skyPipeline.valid()) {
      throw std::runtime_error("LVK returned an invalid sky pipeline");
    }

    frameBuffer = createStorageBuffer(sizeof(FrameGpu), "wyrm-render3d-frame-data");
  }

  static void configureVertexInput(lvk::VertexInput& input) {
    input.inputBindings[0].stride = sizeof(Vertex);
    input.attributes[0] = {.location = 0, .binding = 0, .format = lvk::VertexFormat_Float3,
                           .offset = offsetof(Vertex, position)};
    input.attributes[1] = {.location = 1, .binding = 0, .format = lvk::VertexFormat_Float3,
                           .offset = offsetof(Vertex, normal)};
    input.attributes[2] = {.location = 2, .binding = 0, .format = lvk::VertexFormat_Float2,
                           .offset = offsetof(Vertex, texCoord)};
  }

  lvk::Holder<lvk::BufferHandle> createStorageBuffer(std::size_t size, const char* debugName) {
    lvk::Result result;
    auto buffer = context.createBuffer({
        .usage = lvk::BufferUsageBits_Storage,
        .storage = lvk::StorageType_HostVisible,
        .size = size,
        .debugName = debugName}, debugName, &result);
    requireResult(result, "LVK create storage buffer");
    if (!buffer.valid()) {
      throw std::runtime_error(std::string("LVK returned an invalid buffer: ") + debugName);
    }
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->trackAllocation(std::string("render3d-storage-buffer:") + debugName, size);
    }
    return buffer;
  }

  void ensureObjectBuffer(std::size_t objectCount) {
    const std::size_t required = std::max<std::size_t>(1, objectCount) * sizeof(ObjectGpu);
    if (required <= objectBufferCapacity) {
      return;
    }
    std::size_t capacity = sizeof(ObjectGpu);
    while (capacity < required) {
      capacity *= 2;
    }
    objectBuffer = createStorageBuffer(capacity, "wyrm-render3d-object-data");
    objectBufferCapacity = capacity;
  }

  std::uint32_t textureIndex(const std::filesystem::path& path, bool srgb) {
    if (path.empty()) {
      return kNoTexture;
    }
    std::error_code pathError;
    const std::filesystem::path resolvedPath = std::filesystem::canonical(path, pathError);
    if (pathError) {
      throw std::runtime_error("cannot resolve render3d texture '" + path.string() + "': " + pathError.message());
    }
    const std::string filename = resolvedPath.string();
    const std::string key = filename + (srgb ? "#srgb" : "#linear");
    if (const auto found = textureCache.find(key); found != textureCache.end()) {
      return found->second.index();
    }

    int width = 0;
    int height = 0;
    int sourceChannels = 0;
    if (!stbi_info(filename.c_str(), &width, &height, &sourceChannels)) {
      throw std::runtime_error("cannot inspect render3d texture '" + filename + "': " + stbi_failure_reason());
    }
    if (width <= 0 || height <= 0) {
      throw std::runtime_error("render3d texture has invalid dimensions: " + filename);
    }
    graphics::checkTransferExtent({static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)});

    int decodedWidth = 0;
    int decodedHeight = 0;
    stbi_uc* pixels = stbi_load(filename.c_str(), &decodedWidth, &decodedHeight, &sourceChannels, STBI_rgb_alpha);
    if (!pixels) {
      throw std::runtime_error("cannot load render3d texture '" + filename + "': " + stbi_failure_reason());
    }
    const auto releasePixels = std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(pixels, stbi_image_free);
    if (decodedWidth != width || decodedHeight != height) {
      throw std::runtime_error("render3d texture dimensions changed while loading: " + filename);
    }

    const auto texWidth = static_cast<std::uint32_t>(width);
    const auto texHeight = static_cast<std::uint32_t>(height);
    const std::uint32_t mipLevels = lvk::calcNumMipLevels(texWidth, texHeight);
    lvk::Result result;
    auto texture = context.createTexture({
        .type = lvk::TextureType_2D,
        .format = srgb ? lvk::Format_RGBA_SRGB8 : lvk::Format_RGBA_UN8,
        .dimensions = {texWidth, texHeight, 1},
        .usage = lvk::TextureUsageBits_Sampled,
        .numMipLevels = mipLevels,
        .data = pixels,
        .dataNumMipLevels = 1,
        .generateMipmaps = mipLevels > 1,
        .debugName = filename.c_str()}, filename.c_str(), &result);
    requireResult(result, "LVK create material texture");
    if (!texture.valid()) {
      throw std::runtime_error("LVK returned an invalid texture for: " + filename);
    }
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      std::uint64_t estimatedBytes = 0;
      std::uint32_t mipWidth = texWidth;
      std::uint32_t mipHeight = texHeight;
      for (std::uint32_t level = 0; level < mipLevels; ++level) {
        estimatedBytes += static_cast<std::uint64_t>(mipWidth) * mipHeight * 4;
        mipWidth = std::max(1u, mipWidth / 2);
        mipHeight = std::max(1u, mipHeight / 2);
      }
      recorder->trackAllocation(std::string("render3d-texture:") + key, estimatedBytes);
    }
    const std::uint32_t index = texture.index();
    textureCache.emplace(key, std::move(texture));
    return index;
  }

  MeshGpu& meshFor(const std::shared_ptr<const MeshData>& mesh) {
    const auto found = meshes.find(mesh.get());
    if (found != meshes.end()) {
      return found->second;
    }
    if (!mesh || mesh->vertices.empty() || mesh->indices.empty() || mesh->indices.size() % 3 != 0) {
      throw std::invalid_argument("renderable mesh must have vertices and a non-empty triangle index list");
    }
    if (mesh->indices.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::invalid_argument("renderable mesh has too many indices");
    }
    for (std::uint32_t index : mesh->indices) {
      if (index >= mesh->vertices.size()) {
        throw std::invalid_argument("renderable mesh index references a missing vertex");
      }
    }

    lvk::Result result;
    auto vertices = context.createBuffer({
        .usage = lvk::BufferUsageBits_Vertex,
        .storage = lvk::StorageType_Device,
        .size = mesh->vertices.size() * sizeof(Vertex),
        .data = mesh->vertices.data(),
        .debugName = "wyrm-render3d-mesh-vertices"}, "wyrm-render3d-mesh-vertices", &result);
    requireResult(result, "LVK create mesh vertex buffer");
    if (!vertices.valid()) {
      throw std::runtime_error("LVK returned an invalid mesh vertex buffer");
    }
    auto indices = context.createBuffer({
        .usage = lvk::BufferUsageBits_Index,
        .storage = lvk::StorageType_Device,
        .size = mesh->indices.size() * sizeof(std::uint32_t),
        .data = mesh->indices.data(),
        .debugName = "wyrm-render3d-mesh-indices"}, "wyrm-render3d-mesh-indices", &result);
    requireResult(result, "LVK create mesh index buffer");
    if (!indices.valid()) {
      throw std::runtime_error("LVK returned an invalid mesh index buffer");
    }
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      const std::string key = "render3d-mesh:" +
          std::to_string(reinterpret_cast<std::uintptr_t>(mesh.get()));
      recorder->trackAllocation(key + ":vertices", mesh->vertices.size() * sizeof(Vertex));
      recorder->trackAllocation(key + ":indices", mesh->indices.size() * sizeof(std::uint32_t));
    }
    MeshGpu gpu{mesh, std::move(vertices), std::move(indices), static_cast<std::uint32_t>(mesh->indices.size())};
    return meshes.emplace(mesh.get(), std::move(gpu)).first->second;
  }

  MaterialGpu& materialFor(const std::shared_ptr<const Material>& material) {
    if (!material) {
      throw std::invalid_argument("renderable mesh has no material");
    }
    const auto found = materials.find(material.get());
    if (found != materials.end()) {
      return found->second;
    }
    if (!std::isfinite(material->metallic) || !std::isfinite(material->roughness) ||
        !finiteVec3(material->emissive) || !std::isfinite(material->baseColor.r) ||
        !std::isfinite(material->baseColor.g) || !std::isfinite(material->baseColor.b) ||
        !std::isfinite(material->baseColor.a)) {
      throw std::invalid_argument("material factors must be finite");
    }
    MaterialGpu gpu;
    gpu.source = material;
    gpu.baseColorTexture = textureIndex(material->baseColorTexture, true);
    gpu.metallicRoughnessTexture = textureIndex(material->metallicRoughnessTexture, false);
    gpu.normalTexture = textureIndex(material->normalTexture, false);
    gpu.emissiveTexture = textureIndex(material->emissiveTexture, true);
    return materials.emplace(material.get(), std::move(gpu)).first->second;
  }

  glm::mat4 lightViewProjection(const Scene& scene) const {
    const DirectionalLight& light = scene.lighting.directional;
    const glm::vec3 direction = safeNormalize(light.direction, "directional light direction");
    if (!finiteVec3(scene.camera.target) || !std::isfinite(light.shadowExtent) || light.shadowExtent <= 0.0f ||
        !std::isfinite(light.shadowNear) || !std::isfinite(light.shadowFar) || light.shadowNear <= 0.0f ||
        light.shadowFar <= light.shadowNear) {
      throw std::invalid_argument("directional shadow camera has invalid bounds");
    }
    glm::vec3 up(0.0f, 1.0f, 0.0f);
    if (std::abs(glm::dot(direction, up)) > 0.98f) {
      up = glm::vec3(0.0f, 0.0f, 1.0f);
    }
    const glm::vec3 center = scene.camera.target;
    const glm::vec3 lightPosition = center - direction * ((light.shadowNear + light.shadowFar) * 0.5f);
    const glm::mat4 view = glm::lookAtRH(lightPosition, center, up);
    glm::mat4 projection = glm::orthoRH_ZO(-light.shadowExtent, light.shadowExtent,
                                            -light.shadowExtent, light.shadowExtent,
                                            light.shadowNear, light.shadowFar);
    projection[1][1] *= -1.0f;
    return projection * view;
  }

  void prepareFrame(const Scene& scene, float aspect) {
    if (scene.lighting.pointLightCount > scene.lighting.pointLights.size()) {
      throw std::invalid_argument("Render3D supports at most four point lights per scene");
    }
    const DirectionalLight& directional = scene.lighting.directional;
    const glm::vec3 direction = safeNormalize(directional.direction, "directional light direction");
    const std::uint32_t shadowSize = checkedTextureSize(directional.shadowMapSize);
    ensureShadowTexture(shadowSize);

    FrameGpu frame;
    frame.viewProjection = scene.camera.projection(aspect) * scene.camera.view();
    frame.lightViewProjection = lightViewProjection(scene);
    frame.cameraPosition = glm::vec4(scene.camera.position, 1.0f);
    frame.ambientColor = glm::vec4(scene.lighting.ambientColor, 1.0f);
    frame.directionalDirectionIntensity = glm::vec4(direction, directional.intensity);
    frame.directionalColor = glm::vec4(directional.color, 1.0f);
    frame.pointLightCount = scene.lighting.pointLightCount;
    frame.shadowTexture = shadowTexture.index();
    frame.linearSampler = linearSampler.index();
    frame.shadowMapSize = shadowSize;
    frame.environmentZenith = glm::vec4(scene.sky.zenithColor, 1.0f);
    frame.environmentHorizon = glm::vec4(scene.sky.horizonColor, 1.0f);
    frame.environmentFogDensity = glm::vec4(scene.sky.fogColor, std::max(scene.sky.fogDensity, 0.0f));

    const glm::vec3 forward = safeNormalize(scene.camera.target - scene.camera.position, "camera target-position");
    const glm::vec3 up = safeNormalize(scene.camera.up, "camera up");
    const glm::vec3 right = safeNormalize(glm::cross(forward, up), "camera right vector");
    const glm::vec3 correctedUp = safeNormalize(glm::cross(right, forward), "camera corrected up vector");
    const float tanHalfFov = std::tan(scene.camera.verticalFovRadians * 0.5f);
    frame.skyRightTanHalfFov = glm::vec4(right, tanHalfFov);
    frame.skyUpAspect = glm::vec4(correctedUp, aspect);
    frame.skyForwardFogDensity = glm::vec4(forward, std::max(scene.sky.fogDensity, 0.0f));
    frame.skyZenithStarDensity = glm::vec4(scene.sky.zenithColor, std::clamp(scene.sky.starDensity, 0.0f, 1.0f));
    frame.skyHorizonStarScale = glm::vec4(scene.sky.horizonColor, 1.0f);
    frame.skyStarColor = glm::vec4(scene.sky.starColor, 1.0f);
    frame.skyFogColor = glm::vec4(scene.sky.fogColor, 1.0f);

    for (std::uint32_t i = 0; i < scene.lighting.pointLightCount; ++i) {
      const PointLight& light = scene.lighting.pointLights[i];
      if (!finiteVec3(light.position) || !finiteVec3(light.color) || !std::isfinite(light.intensity) ||
          !std::isfinite(light.range) || light.range <= 0.0f || !std::isfinite(light.glowRadius) ||
          light.glowRadius < 0.0f) {
        throw std::invalid_argument("point light values must be finite, with positive range and non-negative glow radius");
      }
      frame.pointPositionRange[i] = glm::vec4(light.position, light.range);
      frame.pointColorIntensity[i] = glm::vec4(light.color, light.intensity);
      frame.pointGlowRadius[i] = light.glowRadius;
    }
    requireResult(context.upload(frameBuffer, &frame, sizeof(frame)), "LVK upload frame data");
  }

  void ensureShadowTexture(std::uint32_t size) {
    if (shadowTexture.valid() && shadowTextureSize == size) {
      return;
    }
    lvk::Result result;
    shadowTexture = context.createTexture({
        .type = lvk::TextureType_2D,
        .format = lvk::Format_Z_F32,
        .dimensions = {size, size, 1},
        .usage = static_cast<lvk::TextureUsageFlags>(lvk::TextureUsageBits_Sampled | lvk::TextureUsageBits_Attachment),
        .debugName = "wyrm-render3d-directional-shadow-map"}, "wyrm-render3d-directional-shadow-map", &result);
    requireResult(result, "LVK create directional shadow map");
    if (!shadowTexture.valid()) {
      throw std::runtime_error("LVK returned an invalid directional shadow map");
    }
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      const std::uint64_t shadowBytes = static_cast<std::uint64_t>(size) * size * sizeof(float);
      recorder->trackAllocation("render3d-shadow-map", shadowBytes);
    }
    shadowTextureSize = size;
  }

  void prepareObjects(const Scene& scene) {
    ensureObjectBuffer(scene.objects.size());
    std::vector<ObjectGpu> objects;
    objects.reserve(scene.objects.size());
    for (const SceneObject& object : scene.objects) {
      meshFor(object.mesh);
      const MaterialGpu& material = materialFor(object.material);
      const float determinant = glm::determinant(object.transform);
      if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) {
        throw std::invalid_argument("scene object transform must be finite and invertible");
      }
      ObjectGpu gpu;
      gpu.model = object.transform;
      gpu.normalMatrix = glm::transpose(glm::inverse(object.transform));
      gpu.baseColor = material.source->baseColor;
      gpu.materialFactors = glm::vec4(material.source->metallic, material.source->roughness, 0.0f, 0.0f);
      gpu.emissive = glm::vec4(material.source->emissive, 1.0f);
      gpu.textureIds = glm::uvec4(material.baseColorTexture,
                                  material.metallicRoughnessTexture,
                                  material.normalTexture,
                                  material.emissiveTexture);
      objects.push_back(gpu);
    }
    if (!objects.empty()) {
      requireResult(context.upload(objectBuffer, objects.data(), objects.size() * sizeof(ObjectGpu)), "LVK upload object data");
    }
  }

  void drawMeshes(lvk::ICommandBuffer& commands, const Scene& scene) {
    const std::uint64_t frameAddress = context.gpuAddress(frameBuffer);
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
      const MeshGpu& mesh = meshes.at(scene.objects[i].mesh.get());
      const std::uint64_t objectAddress = context.gpuAddress(objectBuffer, i * sizeof(ObjectGpu));
      commands.cmdBindVertexBuffer(0, mesh.vertices);
      commands.cmdBindIndexBuffer(mesh.indices, lvk::IndexFormat_UI32);
      commands.cmdPushConstants(ScenePushConstants{frameAddress, objectAddress});
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->recordDraw(mesh.indexCount / 3);
      }
      commands.cmdDrawIndexed(mesh.indexCount);
    }
  }

  void drawShadowPass(lvk::ICommandBuffer& commands, const Scene& scene) {
    const std::uint32_t size = shadowTextureSize;
    lvk::RenderPass pass;
    pass.depth.loadOp = lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.depthStencil.texture = shadowTexture;

    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuBegin(commands, metrics::GpuStage::Shadow);
    }
    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport({size, size}));
    commands.cmdBindScissorRect({0, 0, size, size});
    commands.cmdBindRenderPipeline(shadowPipeline);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    commands.cmdSetDepthBiasEnable(true);
    commands.cmdSetDepthBias(1.25f, 1.75f, 0.0f);

    drawMeshes(commands, scene);
    commands.cmdSetDepthBiasEnable(false);
    commands.cmdEndRendering();
    commands.cmdTransitionToShaderReadOnly({static_cast<lvk::TextureHandle>(shadowTexture)}, lvk::Stage_Frag);
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuEnd(commands, metrics::GpuStage::Shadow);
    }
  }

  void drawScenePass(lvk::ICommandBuffer& commands, const Scene& scene, core::Extent2D extent) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Load;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    pass.depth.loadOp = lvk::LoadOp_Load;
    pass.depth.storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = graphics::colorTarget(device);
    framebuffer.depthStencil.texture = graphics::depthTarget(device);

    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuBegin(commands, metrics::GpuStage::Scene);
    }
    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindRenderPipeline(scenePipeline);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    drawMeshes(commands, scene);
    commands.cmdEndRendering();
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuEnd(commands, metrics::GpuStage::Scene);
    }
  }

  void drawBackground(const Scene& scene) {
    if (!scene.sky.enabled) {
      return;
    }
    const float aspect = safeAspect(device.extent());
    prepareFrame(scene, aspect);
    const SkyPushConstants parameters{context.gpuAddress(frameBuffer)};

    const core::Extent2D extent = device.extent();
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Load;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = graphics::colorTarget(device);

    lvk::ICommandBuffer& commands = context.acquireCommandBuffer();
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuBegin(commands, metrics::GpuStage::Sky);
    }
    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindRenderPipeline(skyPipeline);
    commands.cmdPushConstants(parameters);
    commands.cmdDraw(3);
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->recordDraw(1);
    }
    commands.cmdEndRendering();
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuEnd(commands, metrics::GpuStage::Sky);
    }
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    const lvk::SubmitHandle submitted = context.submit(commands, {});
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
    const auto waitStart = measure ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point{};
    context.wait(submitted);
    if (measure) {
      recorder->recordWait(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - waitStart).count(), metrics::WaitKind::Render);
    }
  }

  void draw(const Scene& scene) {
    const core::Extent2D extent = device.extent();
    const float aspect = safeAspect(extent);
    prepareFrame(scene, aspect);
    prepareObjects(scene);

    auto& commands = context.acquireCommandBuffer();
    drawShadowPass(commands, scene);
    drawScenePass(commands, scene, extent);
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    const lvk::SubmitHandle submitted = context.submit(commands, {});
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
    const auto waitStart = measure ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point{};
    context.wait(submitted);
    if (measure) {
      recorder->recordWait(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - waitStart).count(), metrics::WaitKind::Render);
    }
  }

  graphics::Device& device;
  lvk::IContext& context;
  lvk::Holder<lvk::ShaderModuleHandle> sceneVertex;
  lvk::Holder<lvk::ShaderModuleHandle> sceneFragment;
  lvk::Holder<lvk::ShaderModuleHandle> shadowVertex;
  lvk::Holder<lvk::ShaderModuleHandle> skyVertex;
  lvk::Holder<lvk::ShaderModuleHandle> skyFragment;
  lvk::Holder<lvk::RenderPipelineHandle> scenePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> shadowPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> skyPipeline;
  lvk::Holder<lvk::SamplerHandle> linearSampler;
  lvk::Holder<lvk::BufferHandle> frameBuffer;
  lvk::Holder<lvk::BufferHandle> objectBuffer;
  std::size_t objectBufferCapacity = 0;
  lvk::Holder<lvk::TextureHandle> shadowTexture;
  std::uint32_t shadowTextureSize = 0;
  std::unordered_map<const MeshData*, MeshGpu> meshes;
  std::unordered_map<const Material*, MaterialGpu> materials;
  std::unordered_map<std::string, lvk::Holder<lvk::TextureHandle>> textureCache;
};

Renderer::Renderer(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {}
Renderer::~Renderer() = default;

void Renderer::drawBackground(const wyrm::Scene& scene) {
  impl_->drawBackground(scene);
}

void Renderer::draw(const wyrm::Scene& scene) {
  impl_->draw(scene);
}

}  // namespace wyrm::render3d
