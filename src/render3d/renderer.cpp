#include <wyrm/render3d.hpp>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "gpu.hpp"
#include "gpu_timings.hpp"
#include "graph_plan.hpp"
#include "ibl.hpp"
#include "post.hpp"

#include <lvk/LVK.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <string_view>
#include <span>

#include WYRM_RENDER3D_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_PREPASS_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SKY_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_AIR_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_AO_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_POST_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_BLOOM_DOWN_SPIRV_HEADER
#include WYRM_RENDER3D_BLOOM_UP_SPIRV_HEADER
#include WYRM_RENDER3D_TONE_MAP_SPIRV_HEADER
#include WYRM_RENDER3D_FXAA_SPIRV_HEADER

namespace wyrm::render3d {
namespace {

using FrameGpu = gpu::FrameData;
using ObjectGpu = gpu::ObjectData;
using ScenePushConstants = gpu::MeshPushConstants;
constexpr std::uint32_t kNoTexture = gpu::kNoTexture;

// Bloom is extracted in scene-linear units, before exposure; the soft knee excludes
// sub-white contributions.
constexpr float kBloomThreshold = 1.6f;
constexpr float kBloomSoftKnee = 0.6f;
constexpr float kBloomIntensity = 0.14f;
constexpr float kAoRadius = 0.7f;
constexpr float kAoIntensity = 0.9f;
constexpr float kAoDepthBias = 0.015f;
constexpr float kAoDenoiseStrength = 1.0f;
constexpr float kVolumeStartDistance = 4.0f;
constexpr std::uint32_t kVolumeSteps = 12;
constexpr std::uint32_t kIblEnvironmentVersion = 2;  // Smooth horizon and directional reflection bands.
constexpr detail::ibl::BakeConfig kIblBake{};

static_assert(sizeof(FrameGpu) == 688);
static_assert(sizeof(ObjectGpu) == 208);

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

std::string importedResourceKey(std::string_view kind, const std::string& assetId,
                                std::uint64_t generation, std::uint32_t index,
                                const void* fallbackAddress) {
  if (assetId.empty()) {
    return std::string(kind) + ":ptr:" +
           std::to_string(reinterpret_cast<std::uintptr_t>(fallbackAddress));
  }
  return std::string(kind) + ":asset:" + std::to_string(assetId.size()) + ":" + assetId +
         ":generation:" + std::to_string(generation) + ":index:" + std::to_string(index);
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
    std::string key;
    std::vector<std::weak_ptr<const MeshData>> owners;
    lvk::Holder<lvk::BufferHandle> vertices;
    lvk::Holder<lvk::BufferHandle> indices;
    std::uint32_t indexCount = 0;
  };

  struct MaterialGpu final {
    std::string key;
    std::vector<std::string> imageKeys;
    std::vector<std::weak_ptr<const Material>> owners;
    std::uint32_t baseColorTexture = kNoTexture;
    std::uint32_t metallicRoughnessTexture = kNoTexture;
    std::uint32_t normalTexture = kNoTexture;
    std::uint32_t emissiveTexture = kNoTexture;
    std::uint32_t occlusionTexture = kNoTexture;
  };

  struct TextureGpu final {
    lvk::Holder<lvk::TextureHandle> texture;
    std::vector<std::weak_ptr<const ImageData>> imageOwners;
    std::vector<std::weak_ptr<const Material>> materialOwners;
  };

  struct ImageTarget final {
    lvk::Holder<lvk::TextureHandle> texture;
    core::Extent2D extent{};
    graph::Format format = graph::Format::RGBA16Float;
    graph::Usage usage = graph::Usage::Sampled;
  };

  struct EnvironmentGpu final {
    detail::ibl::GpuData gpu;
    std::uint64_t hash = 0;
  };

  struct FrameSlot final {
    std::uint32_t index = 0;
    lvk::Holder<lvk::BufferHandle> frameBuffer;
    lvk::Holder<lvk::BufferHandle> objectBuffer;
    std::size_t objectBufferCapacity = 0;
    std::vector<ObjectGpu> objectData;
    lvk::SubmitHandle pending{};
    std::vector<ImageTarget> targets;
    std::vector<lvk::TextureHandle> sampledImages;
    std::unique_ptr<detail::GpuTimings> gpuTimings;
    bool hasGpuTimings = false;
    std::shared_ptr<EnvironmentGpu> environment;
    std::vector<SceneObject> retainedObjects;
    std::unordered_set<std::string> retainedMeshKeys;
    std::unordered_set<std::string> retainedMaterialKeys;
    std::unordered_set<std::string> retainedImageKeys;
  };
  struct RasterPipelines final {
    lvk::Holder<lvk::RenderPipelineHandle> doubleSided;
    lvk::Holder<lvk::RenderPipelineHandle> singleSidedCCW;
    lvk::Holder<lvk::RenderPipelineHandle> singleSidedMirrored;
  };

  struct CachedPlan final {
    core::Extent2D extent{};
    graph::PlanOptions options{};
    graph::FrameGraphPlan plan;
  };

  template <typename T>
  static void rememberOwner(std::vector<std::weak_ptr<const T>>& owners,
                            const std::shared_ptr<const T>& owner) {
    if (!owner) return;
    for (auto it = owners.begin(); it != owners.end();) {
      if (const std::shared_ptr<const T> live = it->lock()) {
        if (live == owner) return;
        ++it;
      } else {
        it = owners.erase(it);
      }
    }
    owners.emplace_back(owner);
  }

  template <typename T>
  static bool hasLiveOwner(std::vector<std::weak_ptr<const T>>& owners) {
    bool liveOwner = false;
    for (auto it = owners.begin(); it != owners.end();) {
      if (it->expired()) {
        it = owners.erase(it);
      } else {
        liveOwner = true;
        ++it;
      }
    }
    return liveOwner;
  }
  explicit Impl(graphics::Device& renderDevice)
      : device(renderDevice), context(graphics::context(renderDevice)) {
    VkPhysicalDeviceProperties deviceProperties{};
    vkGetPhysicalDeviceProperties(graphics::physicalDevice(device), &deviceProperties);
    maxStorageBufferRange = deviceProperties.limits.maxStorageBufferRange;
    sceneVertex = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-vertex");
    sceneFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-fragment");
    shadowVertex = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_SHADOW_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-shadow-vertex");
    prepassVertex = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_PREPASS_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-prepass-vertex");
    prepassFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-prepass-fragment");
    skyVertex = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_SKY_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-sky-vertex");
    skyFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_SKY_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-sky-fragment");
    airVertex = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_AIR_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-air-vertex");
    aoFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_AO_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-ao-fragment");
    aoDenoiseFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-ao-denoise-fragment");
    scatterFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-scatter-fragment");
    scatterCompositeFragment = graphics::createShaderModule(
        context, std::span{wyrm::embedded::WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-scatter-composite-fragment");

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
    sceneDesc.color[0].format = lvk::Format_RGBA_F16;
    sceneDesc.depthFormat = lvk::Format_Z_F32;
    sceneDesc.cullMode = lvk::CullMode_None;
    sceneDesc.debugName = "wyrm-render3d-hdr-pbr";
    configureVertexInput(sceneDesc.vertexInput);
    scenePipelines = createRasterPipelines(sceneDesc, "wyrm-render3d-hdr-pbr");

    lvk::RenderPipelineDesc shadowDesc;
    shadowDesc.smVert = shadowVertex;
    shadowDesc.depthFormat = lvk::Format_Z_F32;
    shadowDesc.cullMode = lvk::CullMode_None;
    shadowDesc.vertexInput.inputBindings[0] = sceneDesc.vertexInput.inputBindings[0];
    shadowDesc.vertexInput.attributes[0] = sceneDesc.vertexInput.attributes[0];
    shadowPipelines = createRasterPipelines(shadowDesc, "wyrm-render3d-directional-shadow");

    lvk::RenderPipelineDesc prepassDesc;
    prepassDesc.smVert = prepassVertex;
    prepassDesc.smFrag = prepassFragment;
    prepassDesc.color[0].format = lvk::Format_RGBA_F16;
    prepassDesc.depthFormat = lvk::Format_Z_F32;
    prepassDesc.cullMode = lvk::CullMode_None;
    prepassDesc.debugName = "wyrm-render3d-prepass";
    configureVertexInput(prepassDesc.vertexInput);
    prepassPipelines = createRasterPipelines(prepassDesc, "wyrm-render3d-prepass");

    lvk::RenderPipelineDesc skyDesc;
    skyDesc.smVert = skyVertex;
    skyDesc.smFrag = skyFragment;
    skyDesc.color[0].format = lvk::Format_RGBA_F16;
    skyDesc.depthFormat = lvk::Format_Z_F32;
    skyDesc.cullMode = lvk::CullMode_None;
    skyDesc.debugName = "wyrm-render3d-hdr-sky";
    skyPipeline = createPipeline(skyDesc, "LVK create HDR sky pipeline");

    aoPipeline = createAirPipeline(aoFragment, lvk::Format_R_UN8, "wyrm-render3d-ao");
    aoDenoisePipeline = createAirPipeline(aoDenoiseFragment, lvk::Format_R_UN8, "wyrm-render3d-ao-denoise");
    scatterPipeline = createAirPipeline(scatterFragment, lvk::Format_RGBA_F16, "wyrm-render3d-scatter");
    scatterCompositePipeline = createAirPipeline(scatterCompositeFragment, lvk::Format_RGBA_F16,
                                                   "wyrm-render3d-scatter-composite");

    postProcessor = std::make_unique<detail::PostProcessor>(
        context, detail::PostShaderFiles{
                     std::span{wyrm::embedded::WYRM_RENDER3D_POST_VERTEX_SPIRV},
                     std::span{wyrm::embedded::WYRM_RENDER3D_BLOOM_DOWN_SPIRV},
                     std::span{wyrm::embedded::WYRM_RENDER3D_BLOOM_UP_SPIRV},
                     std::span{wyrm::embedded::WYRM_RENDER3D_TONE_MAP_SPIRV},
                     std::span{wyrm::embedded::WYRM_RENDER3D_FXAA_SPIRV}});

    const std::uint32_t slots = graphics::frameSlotCount(device);
    frameSlots.reserve(slots);
    for (std::uint32_t i = 0; i < slots; ++i) {
      frameSlots.emplace_back();
      frameSlots.back().index = i;
    }
  }
  ~Impl() {
    for (FrameSlot& slot : frameSlots) waitForSlot(slot);
  }


  lvk::Holder<lvk::RenderPipelineHandle> createPipeline(const lvk::RenderPipelineDesc& desc,
                                                        const char* operation) {
    lvk::Result result;
    auto pipeline = context.createRenderPipeline(desc, &result);
    requireResult(result, operation);
    if (!pipeline.valid()) {
      throw std::runtime_error(std::string("LVK returned an invalid pipeline: ") + desc.debugName);
    }
    return pipeline;
  }

  RasterPipelines createRasterPipelines(const lvk::RenderPipelineDesc& baseDesc,
                                       const char* debugPrefix) {
    RasterPipelines pipelines;
    const std::string prefix(debugPrefix);
    lvk::RenderPipelineDesc desc = baseDesc;
    desc.cullMode = lvk::CullMode_None;
    const std::string doubleSidedName = prefix + "-double-sided";
    desc.debugName = doubleSidedName.c_str();
    pipelines.doubleSided = createPipeline(desc, "LVK create double-sided pipeline");

    desc.cullMode = lvk::CullMode_Back;
    desc.frontFace = lvk::WindingMode_CCW;
    const std::string ccwName = prefix + "-single-sided-ccw";
    desc.debugName = ccwName.c_str();
    pipelines.singleSidedCCW = createPipeline(desc, "LVK create CCW single-sided pipeline");

    // Preserve CCW front-face classification for the scene shader's determinant-aware TBN correction.
    // A reflection reverses winding, so CullMode_Front removes the reflected original backfaces.
    desc.cullMode = lvk::CullMode_Front;
    const std::string mirroredName = prefix + "-single-sided-mirrored";
    desc.debugName = mirroredName.c_str();
    pipelines.singleSidedMirrored = createPipeline(desc, "LVK create mirrored single-sided pipeline");
    return pipelines;
  }

  lvk::Holder<lvk::RenderPipelineHandle> createAirPipeline(lvk::Holder<lvk::ShaderModuleHandle>& fragment,
                                                            lvk::Format targetFormat,
                                                            const char* debugName) {
    lvk::RenderPipelineDesc desc;
    desc.smVert = airVertex;
    desc.smFrag = fragment;
    desc.color[0].format = targetFormat;
    desc.cullMode = lvk::CullMode_None;
    desc.debugName = debugName;
    return createPipeline(desc, "LVK create atmospheric pass pipeline");
  }

  static void configureVertexInput(lvk::VertexInput& input) {
    input.inputBindings[0].stride = sizeof(Vertex);
    input.attributes[0] = {.location = 0, .binding = 0, .format = lvk::VertexFormat_Float3,
                           .offset = offsetof(Vertex, position)};
    input.attributes[1] = {.location = 1, .binding = 0, .format = lvk::VertexFormat_Float3,
                           .offset = offsetof(Vertex, normal)};
    input.attributes[2] = {.location = 2, .binding = 0, .format = lvk::VertexFormat_Float2,
                           .offset = offsetof(Vertex, texCoord)};
    input.attributes[3] = {.location = 3, .binding = 0, .format = lvk::VertexFormat_Float4,
                           .offset = offsetof(Vertex, tangent)};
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
    return buffer;
  }

  void ensureFrameSlotBuffers(FrameSlot& slot) {
    if (!slot.frameBuffer.valid()) {
      const std::string name = "wyrm-render3d-slot" + std::to_string(slot.index) + "-frame-data";
      slot.frameBuffer = createStorageBuffer(sizeof(FrameGpu), name.c_str());
    }
  }
  std::size_t objectBufferCapacityForCount(std::size_t objectCount) const {
    constexpr std::size_t maxSize = std::numeric_limits<std::size_t>::max();
    const std::size_t count = std::max<std::size_t>(1, objectCount);
    if (count > maxSize / sizeof(ObjectGpu)) {
      throw std::invalid_argument("scene has too many objects for a storage buffer");
    }
    const std::size_t required = count * sizeof(ObjectGpu);
    std::size_t capacity = sizeof(ObjectGpu);
    while (capacity < required) {
      if (capacity > maxSize / 2U) {
        throw std::invalid_argument("scene object storage capacity overflows size_t");
      }
      capacity *= 2U;
    }
    const std::size_t limit = maxStorageBufferRange;
    if (capacity > limit) {
      throw std::invalid_argument("scene object data requires " + std::to_string(capacity) +
                                  " bytes, exceeding maxStorageBufferRange " +
                                  std::to_string(limit));
    }
    return capacity;
  }


  void ensureObjectBuffer(std::size_t objectCount, FrameSlot& slot) {
    const std::size_t newCapacity = objectBufferCapacityForCount(objectCount);
    if (newCapacity <= slot.objectBufferCapacity) {
      return;
    }
    const std::string name = "wyrm-render3d-slot" + std::to_string(slot.index) + "-object-data";
    slot.objectBuffer = createStorageBuffer(newCapacity, name.c_str());
    slot.objectBufferCapacity = newCapacity;
  }

  static lvk::Format lvkFormat(graph::Format format) {
    switch (format) {
      case graph::Format::R8Unorm: return lvk::Format_R_UN8;
      case graph::Format::R16Float: return lvk::Format_R_F16;
      case graph::Format::RGBA8Unorm: return lvk::Format_RGBA_UN8;
      case graph::Format::RGBA16Float: return lvk::Format_RGBA_F16;
      case graph::Format::D32Float: return lvk::Format_Z_F32;
    }
    throw std::invalid_argument("render graph requested an unknown LVK format");
  }

  static VkFormat vkFormat(graph::Format format) {
    switch (format) {
      case graph::Format::R8Unorm: return VK_FORMAT_R8_UNORM;
      case graph::Format::R16Float: return VK_FORMAT_R16_SFLOAT;
      case graph::Format::RGBA8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
      case graph::Format::RGBA16Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
      case graph::Format::D32Float: return VK_FORMAT_D32_SFLOAT;
    }
    throw std::invalid_argument("render graph requested an unknown Vulkan format");
  }

  void ensureGraphTargets(FrameSlot& slot, const graph::FrameGraphPlan& plan) {
    const std::vector<graph::Resource>& resources = plan.graph.resources();
    if (slot.targets.size() < resources.size()) slot.targets.resize(resources.size());
    for (std::size_t index = 0; index < resources.size(); ++index) {
      const graph::Resource& resource = resources[index];
      const graph::ResourceDesc& desc = resource.desc;
      if (desc.external) continue;
      if (desc.extent.empty()) {
        throw std::runtime_error("render graph produced an empty target: " + desc.name);
      }
      const ImageTarget& current = slot.targets[index];
      if (current.extent.width == desc.extent.width &&
          current.extent.height == desc.extent.height && current.format == desc.format &&
          current.usage == desc.usage && current.texture.valid()) {
        continue;
      }

      const bool depth = desc.format == graph::Format::D32Float;
      VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                     VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                     VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
      VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      if (graph::hasUsage(desc.usage, graph::Usage::Sampled)) {
        if (!depth) features |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
      }
      if (depth) {
        features |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
      } else {
        features |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
      }
      const std::string stage = "render3d graph resource " + desc.name;
      graphics::requireImageFormat(device, vkFormat(desc.format), features, usage, desc.extent, stage);
      const std::string debugName = "wyrm-render3d-slot" + std::to_string(slot.index) + "-" + desc.name;
      lvk::Result result;
      auto texture = context.createTexture({
          .type = lvk::TextureType_2D,
          .format = lvkFormat(desc.format),
          .dimensions = {desc.extent.width, desc.extent.height, 1},
          .usage = static_cast<lvk::TextureUsageFlags>(lvk::TextureUsageBits_Sampled |
                                                       lvk::TextureUsageBits_Attachment),
          .debugName = debugName.c_str()}, debugName.c_str(), &result);
      const std::string createOperation = "LVK create " + stage;
      requireResult(result, createOperation.c_str());
      if (!texture.valid() || context.getFormat(texture) != lvkFormat(desc.format)) {
        throw std::runtime_error("LVK created an incompatible " + stage + " (" +
                                 std::string(graph::toString(desc.format)) + ")");
      }
      ImageTarget& target = slot.targets[index];
      target.texture = std::move(texture);
      target.extent = desc.extent;
      target.format = desc.format;
      target.usage = desc.usage;
    }
  }

  lvk::TextureHandle targetFor(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                              graph::ResourceId id) {
    const graph::Resource& resource = plan.graph.resource(id);
    if (resource.desc.external) return graphics::colorTarget(device);
    return slot.targets[id.value].texture;
  }

  std::uint32_t targetIndex(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                            graph::ResourceId id) {
    return targetFor(slot, plan, id).index();
  }
  core::Extent2D resourceExtent(const graph::FrameGraphPlan& plan, graph::ResourceId id) const {
    return plan.graph.resource(id).desc.extent;
  }

  void sampledFor(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                  const graph::Pass& pass, std::vector<lvk::TextureHandle>& sampled) {
    sampled.clear();
    for (const graph::ResourceRead& read : pass.desc.reads) {
      if (read.access != graph::ReadAccess::Sampled) continue;
      const lvk::TextureHandle texture = targetFor(slot, plan, read.resource);
      const auto found = std::find_if(sampled.begin(), sampled.end(),
                                      [texture](lvk::TextureHandle item) {
                                        return item.index() == texture.index();
                                      });
      if (found == sampled.end()) sampled.push_back(texture);
    }
  }

  static gpu::FullscreenPushConstants fullscreenPush(std::uint64_t frameAddress, gpu::FullscreenOp op,
                                                       std::uint32_t level, glm::uvec4 sourceIds,
                                                       core::Extent2D input, core::Extent2D output) {
    return {frameAddress, static_cast<std::uint32_t>(op), level, sourceIds,
            glm::vec4(1.0f / static_cast<float>(input.width), 1.0f / static_cast<float>(input.height),
                      1.0f / static_cast<float>(output.width), 1.0f / static_cast<float>(output.height))};
  }
  void waitForSlot(FrameSlot& slot) {
    if (!slot.pending.empty() && !context.isReady(slot.pending)) {
      context.wait(slot.pending);
    }
    slot.pending = {};
    slot.retainedObjects.clear();
    slot.retainedMeshKeys.clear();
    slot.retainedMaterialKeys.clear();
    slot.retainedImageKeys.clear();
    pruneCompletedResources();
  }

  static std::uint64_t environmentHash(const SkySettings& sky, const DirectionalLight& light) {
    std::uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](std::uint32_t value) {
      for (unsigned int byte = 0; byte < 4; ++byte) {
        hash ^= (value >> (byte * 8U)) & 0xffU;
        hash *= 1099511628211ull;
      }
    };
    mix(kIblEnvironmentVersion);
    const float values[] = {
        sky.zenithColor.x, sky.zenithColor.y, sky.zenithColor.z,
        sky.horizonColor.x, sky.horizonColor.y, sky.horizonColor.z,
        light.direction.x, light.direction.y, light.direction.z,
        light.color.x, light.color.y, light.color.z, light.intensity};
    for (const float value : values) mix(std::bit_cast<std::uint32_t>(value));
    return hash;
  }

  void ensureEnvironment(const Scene& scene, std::uint64_t hash) {
    if (currentEnvironment && currentEnvironment->hash == hash) return;

    std::shared_ptr<EnvironmentGpu> matching;
    for (const FrameSlot& slot : frameSlots) {
      if (slot.environment && slot.environment->hash == hash) {
        matching = slot.environment;
        break;
      }
    }
    if (matching) {
      currentEnvironment = std::move(matching);
      return;
    }

    detail::ibl::CpuData cpu = detail::ibl::bake(scene.sky, scene.lighting.directional, kIblBake);
    auto environment = std::make_shared<EnvironmentGpu>();
    environment->gpu = detail::ibl::upload(context, graphics::physicalDevice(device), cpu,
                                           "wyrm-render3d-ibl");
    environment->hash = hash;
    currentEnvironment = std::move(environment);
  }

  void setSlotEnvironment(FrameSlot& slot, bool enabled) {
    if (slot.environment && (!enabled || slot.environment != currentEnvironment)) {
      slot.environment.reset();
    }
    if (enabled) slot.environment = currentEnvironment;
  }

  static std::string imageResourceKey(const std::shared_ptr<const ImageData>& image) {
    if (!image) throw std::invalid_argument("image resource identity requires decoded image data");
    if (image->colorSpace != ImageColorSpace::Linear && image->colorSpace != ImageColorSpace::SRGB) {
      throw std::invalid_argument("decoded material image has an unknown color space");
    }
    const bool srgb = image->colorSpace == ImageColorSpace::SRGB;
    return importedResourceKey("image", image->assetId, image->generation,
                               image->imageIndex, image.get()) +
           (srgb ? ":srgb" : ":linear");
  }
  std::uint32_t textureIndex(const std::shared_ptr<const ImageData>& image,
                             const std::filesystem::path& path, bool srgb,
                             const std::shared_ptr<const Material>& owner,
                             std::string& imageKey) {
    imageKey.clear();
    if (!image && path.empty()) return kNoTexture;

    const auto upload = [&](const std::string& key, const std::string& debugName,
                            std::uint32_t width, std::uint32_t height, const stbi_uc* pixels,
                            bool useSrgb) {
      graphics::checkTransferExtent({width, height});
      const std::uint32_t mipLevels = lvk::calcNumMipLevels(width, height);
      lvk::Result result;
      auto texture = context.createTexture({
          .type = lvk::TextureType_2D,
          .format = useSrgb ? lvk::Format_RGBA_SRGB8 : lvk::Format_RGBA_UN8,
          .dimensions = {width, height, 1},
          .usage = lvk::TextureUsageBits_Sampled,
          .numMipLevels = mipLevels,
          .data = pixels,
          .dataNumMipLevels = 1,
          .generateMipmaps = mipLevels > 1,
          .debugName = debugName.c_str()}, debugName.c_str(), &result);
      requireResult(result, "LVK create material texture");
      if (!texture.valid()) {
        throw std::runtime_error("LVK returned an invalid texture for: " + debugName);
      }

      TextureGpu gpu;
      gpu.texture = std::move(texture);
      if (image) rememberOwner(gpu.imageOwners, image);
      else rememberOwner(gpu.materialOwners, owner);
      const auto [entry, inserted] = textureCache.emplace(key, std::move(gpu));
      if (inserted) {
        ++imageUploads;
      } else {
        if (image) rememberOwner(entry->second.imageOwners, image);
        else rememberOwner(entry->second.materialOwners, owner);
        ++cacheHits;
      }
      return entry->second.texture.index();
    };

    const auto cachedTexture = [&](const std::string& key) -> std::optional<std::uint32_t> {
      const auto found = textureCache.find(key);
      if (found == textureCache.end()) return std::nullopt;
      if (image) rememberOwner(found->second.imageOwners, image);
      else rememberOwner(found->second.materialOwners, owner);
      ++cacheHits;
      return found->second.texture.index();
    };

    if (image) {
      if (image->width == 0 || image->height == 0) {
        throw std::invalid_argument("decoded material image has zero dimensions");
      }
      graphics::checkTransferExtent({image->width, image->height});
      const std::uint64_t pixelCount = static_cast<std::uint64_t>(image->width) * image->height;
      if (pixelCount > std::numeric_limits<std::uint64_t>::max() / 4U) {
        throw std::invalid_argument("decoded material image dimensions overflow RGBA8 storage");
      }
      const std::uint64_t pixelBytes = pixelCount * 4U;
      if (pixelBytes > std::numeric_limits<std::size_t>::max() ||
          image->rgba8.size() != static_cast<std::size_t>(pixelBytes)) {
        throw std::invalid_argument("decoded material image must contain exactly width*height RGBA8 bytes");
      }
      if (image->colorSpace != ImageColorSpace::Linear && image->colorSpace != ImageColorSpace::SRGB) {
        throw std::invalid_argument("decoded material image has an unknown color space");
      }
      const bool imageSrgb = image->colorSpace == ImageColorSpace::SRGB;
      imageKey = imageResourceKey(image);
      if (const auto found = cachedTexture(imageKey)) return *found;
      const std::string debugName = "wyrm-image:" + imageKey;
      return upload(imageKey, debugName, image->width, image->height,
                    image->rgba8.data(), imageSrgb);
    }

    std::error_code pathError;
    const std::filesystem::path resolvedPath = std::filesystem::canonical(path, pathError);
    if (pathError) {
      throw std::runtime_error("cannot resolve render3d texture '" + path.string() + "': " +
                               pathError.message());
    }
    const std::string filename = resolvedPath.generic_string();
    imageKey = "path:" + filename + (srgb ? ":srgb" : ":linear");
    if (!owner->assetId.empty()) {
      imageKey += ":owner:" + std::to_string(owner->assetId.size()) + ":" + owner->assetId +
                  ":generation:" + std::to_string(owner->generation);
    }
    if (const auto found = cachedTexture(imageKey)) return *found;

    int width = 0;
    int height = 0;
    int sourceChannels = 0;
    if (!stbi_info(filename.c_str(), &width, &height, &sourceChannels)) {
      throw std::runtime_error("cannot inspect render3d texture '" + filename + "': " +
                               stbi_failure_reason());
    }
    if (width <= 0 || height <= 0) {
      throw std::runtime_error("render3d texture has invalid dimensions: " + filename);
    }
    graphics::checkTransferExtent({static_cast<std::uint32_t>(width),
                                    static_cast<std::uint32_t>(height)});
    int decodedWidth = 0;
    int decodedHeight = 0;
    stbi_uc* pixels = stbi_load(filename.c_str(), &decodedWidth, &decodedHeight,
                                &sourceChannels, STBI_rgb_alpha);
    if (!pixels) {
      throw std::runtime_error("cannot load render3d texture '" + filename + "': " +
                               stbi_failure_reason());
    }
    const auto releasePixels = std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(pixels, stbi_image_free);
    if (decodedWidth != width || decodedHeight != height) {
      throw std::runtime_error("render3d texture dimensions changed while loading: " + filename);
    }
    return upload(imageKey, filename, static_cast<std::uint32_t>(width),
                  static_cast<std::uint32_t>(height), pixels, srgb);
  }

  static std::string meshResourceKey(const std::shared_ptr<const MeshData>& mesh) {
    if (!mesh) throw std::invalid_argument("renderable scene object has no mesh");
    return importedResourceKey("mesh", mesh->assetId, mesh->generation, mesh->meshIndex, mesh.get());
  }

  static std::string materialResourceKey(const std::shared_ptr<const Material>& material) {
    if (!material) throw std::invalid_argument("renderable mesh has no material");
    return importedResourceKey("material", material->assetId, material->generation,
                               material->materialIndex, material.get());
  }

  MeshGpu& meshFor(const std::shared_ptr<const MeshData>& mesh) {
    if (!mesh || mesh->vertices.empty() || mesh->indices.empty() || mesh->indices.size() % 3 != 0) {
      throw std::invalid_argument("renderable mesh must have vertices and a non-empty triangle index list");
    }
    const std::string key = meshResourceKey(mesh);
    if (const auto found = meshes.find(key); found != meshes.end()) {
      rememberOwner(found->second.owners, mesh);
      ++cacheHits;
      return found->second;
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
    MeshGpu gpu;
    gpu.key = key;
    gpu.vertices = std::move(vertices);
    gpu.indices = std::move(indices);
    gpu.indexCount = static_cast<std::uint32_t>(mesh->indices.size());
    gpu.owners.emplace_back(mesh);
    const auto [entry, inserted] = meshes.emplace(key, std::move(gpu));
    if (inserted) {
      ++meshUploads;
    } else {
      rememberOwner(entry->second.owners, mesh);
      ++cacheHits;
    }
    return entry->second;
  }

  MaterialGpu& materialFor(const std::shared_ptr<const Material>& material) {
    if (!material) throw std::invalid_argument("renderable mesh has no material");
    const std::string key = materialResourceKey(material);
    if (const auto found = materials.find(key); found != materials.end()) {
      rememberOwner(found->second.owners, material);
      const auto rememberDecodedImage = [&](const std::shared_ptr<const ImageData>& image) {
        if (!image) return;
        const auto texture = textureCache.find(imageResourceKey(image));
        if (texture != textureCache.end()) rememberOwner(texture->second.imageOwners, image);
      };
      rememberDecodedImage(material->baseColorImage);
      rememberDecodedImage(material->metallicRoughnessImage);
      rememberDecodedImage(material->normalImage);
      rememberDecodedImage(material->emissiveImage);
      rememberDecodedImage(material->occlusionImage);
      for (const std::string& imageKey : found->second.imageKeys) {
        if (const auto image = textureCache.find(imageKey); image != textureCache.end()) {
          rememberOwner(image->second.materialOwners, material);
        }
      }
      ++cacheHits;
      return found->second;
    }
    if (!std::isfinite(material->metallic) || !std::isfinite(material->roughness) ||
        !std::isfinite(material->normalScale) || !std::isfinite(material->occlusionStrength) ||
        !std::isfinite(material->emissiveStrength) || material->emissiveStrength < 0.0f ||
        !finiteVec3(material->emissive) || !std::isfinite(material->baseColor.r) ||
        !std::isfinite(material->baseColor.g) || !std::isfinite(material->baseColor.b) ||
        !std::isfinite(material->baseColor.a)) {
      throw std::invalid_argument("material factors must be finite and emissive strength non-negative");
    }
    MaterialGpu gpu;
    gpu.key = key;
    gpu.owners.emplace_back(material);
    const auto bindTexture = [&](const std::shared_ptr<const ImageData>& image,
                                 const std::filesystem::path& path, bool srgb) {
      std::string imageKey;
      const std::uint32_t index = textureIndex(image, path, srgb, material, imageKey);
      if (!imageKey.empty()) gpu.imageKeys.push_back(std::move(imageKey));
      return index;
    };
    gpu.baseColorTexture = bindTexture(material->baseColorImage, material->baseColorTexture, true);
    gpu.metallicRoughnessTexture =
        bindTexture(material->metallicRoughnessImage, material->metallicRoughnessTexture, false);
    gpu.normalTexture = bindTexture(material->normalImage, material->normalTexture, false);
    gpu.emissiveTexture = bindTexture(material->emissiveImage, material->emissiveTexture, true);
    gpu.occlusionTexture = bindTexture(material->occlusionImage, material->occlusionTexture, false);
    std::sort(gpu.imageKeys.begin(), gpu.imageKeys.end());
    gpu.imageKeys.erase(std::unique(gpu.imageKeys.begin(), gpu.imageKeys.end()), gpu.imageKeys.end());
    for (const std::string& imageKey : gpu.imageKeys) {
      if (const auto image = textureCache.find(imageKey); image != textureCache.end()) {
        rememberOwner(image->second.materialOwners, material);
      }
    }
    const auto [entry, inserted] = materials.emplace(key, std::move(gpu));
    if (inserted) {
      ++materialUploads;
    } else {
      rememberOwner(entry->second.owners, material);
      for (const std::string& imageKey : entry->second.imageKeys) {
        if (const auto image = textureCache.find(imageKey); image != textureCache.end()) {
          rememberOwner(image->second.materialOwners, material);
        }
      }
      ++cacheHits;
    }
    return entry->second;
  }
  void prepareScene(const Scene& scene) {
    (void)objectBufferCapacityForCount(scene.objects.size());
    pruneCompletedResources();

    std::unordered_set<std::string> oldMeshes;
    std::unordered_set<std::string> oldMaterials;
    std::unordered_set<std::string> oldTextures;
    oldMeshes.reserve(meshes.size());
    oldMaterials.reserve(materials.size());
    oldTextures.reserve(textureCache.size());
    for (const auto& [key, value] : meshes) {
      (void)value;
      oldMeshes.insert(key);
    }
    for (const auto& [key, value] : materials) {
      (void)value;
      oldMaterials.insert(key);
    }
    for (const auto& [key, value] : textureCache) {
      (void)value;
      oldTextures.insert(key);
    }

    try {
      for (const SceneObject& object : scene.objects) {
        meshFor(object.mesh);
        materialFor(object.material);
        const float determinant = glm::determinant(object.transform);
        if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) {
          throw std::invalid_argument("scene object transform must be finite and invertible");
        }
      }
    } catch (...) {
      for (auto it = textureCache.begin(); it != textureCache.end();) {
        if (oldTextures.contains(it->first)) {
          ++it;
          continue;
        }
        it = textureCache.erase(it);
      }
      for (auto it = materials.begin(); it != materials.end();) {
        if (oldMaterials.contains(it->first)) {
          ++it;
          continue;
        }
        it = materials.erase(it);
      }
      for (auto it = meshes.begin(); it != meshes.end();) {
        if (oldMeshes.contains(it->first)) {
          ++it;
          continue;
        }
        it = meshes.erase(it);
      }
      pruneCompletedResources();
      throw;
    }
    pruneCompletedResources();
  }

  void pruneCompletedResources() {
    const auto meshInFlight = [&](const std::string& key) {
      for (const FrameSlot& slot : frameSlots) {
        if (!slot.pending.empty() && slot.retainedMeshKeys.contains(key)) return true;
      }
      return false;
    };
    const auto materialInFlight = [&](const std::string& key) {
      for (const FrameSlot& slot : frameSlots) {
        if (!slot.pending.empty() && slot.retainedMaterialKeys.contains(key)) return true;
      }
      return false;
    };
    const auto imageInFlight = [&](const std::string& key) {
      for (const FrameSlot& slot : frameSlots) {
        if (!slot.pending.empty() && slot.retainedImageKeys.contains(key)) return true;
      }
      return false;
    };

    for (auto it = materials.begin(); it != materials.end();) {
      if (hasLiveOwner(it->second.owners) || materialInFlight(it->first)) {
        ++it;
      } else {
        it = materials.erase(it);
      }
    }
    for (auto it = textureCache.begin(); it != textureCache.end();) {
      const bool externallyOwned = hasLiveOwner(it->second.imageOwners) ||
                                   hasLiveOwner(it->second.materialOwners);
      if (externallyOwned || imageInFlight(it->first)) {
        ++it;
      } else {
        it = textureCache.erase(it);
      }
    }
    for (auto it = meshes.begin(); it != meshes.end();) {
      if (hasLiveOwner(it->second.owners) || meshInFlight(it->first)) {
        ++it;
      } else {
        it = meshes.erase(it);
      }
    }
  }

  void collectGarbage() {
    for (FrameSlot& slot : frameSlots) waitForSlot(slot);
    pruneCompletedResources();
    device.collectGarbage();
  }

  CacheStats cacheStats() const noexcept {
    return {
        .cachedMeshes = meshes.size(),
        .cachedMaterials = materials.size(),
        .cachedImages = textureCache.size(),
        .meshUploads = meshUploads,
        .materialUploads = materialUploads,
        .imageUploads = imageUploads,
        .cacheHits = cacheHits};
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
    const glm::vec3 right = safeNormalize(glm::cross(direction, up), "shadow light right");
    const glm::vec3 lightUp = safeNormalize(glm::cross(right, direction), "shadow light up");
    const std::uint32_t size = checkedTextureSize(light.shadowMapSize);
    const float worldTexel = (2.0f * light.shadowExtent) / static_cast<float>(size);
    const glm::vec3 center = scene.camera.target;
    const float centerRight = std::round(glm::dot(center, right) / worldTexel) * worldTexel;
    const float centerUp = std::round(glm::dot(center, lightUp) / worldTexel) * worldTexel;
    const float centerForward = glm::dot(center, direction);
    const glm::vec3 snappedCenter = right * centerRight + lightUp * centerUp + direction * centerForward;
    const glm::vec3 lightPosition =
        snappedCenter - direction * ((light.shadowNear + light.shadowFar) * 0.5f);
    const glm::mat4 view = glm::lookAtRH(lightPosition, snappedCenter, lightUp);
    glm::mat4 projection = glm::orthoRH_ZO(-light.shadowExtent, light.shadowExtent,
                                            -light.shadowExtent, light.shadowExtent,
                                            light.shadowNear, light.shadowFar);
    projection[1][1] *= -1.0f;
    return projection * view;
  }

  FrameGpu makeFrameData(const Scene& scene, float aspect, lvk::TextureHandle shadow,
                         core::Extent2D extent,
                         glm::uvec4 screenTextureIds,
                         const EnvironmentGpu* environment = nullptr) const {
    if (scene.lighting.pointLightCount > scene.lighting.pointLights.size()) {
      throw std::invalid_argument("Render3D supports at most four point lights per scene");
    }
    const DirectionalLight& directional = scene.lighting.directional;
    const glm::vec3 direction = safeNormalize(directional.direction, "directional light direction");
    FrameGpu frame;
    frame.viewProjection = scene.camera.projection(aspect) * scene.camera.view();
    frame.inverseViewProjection = glm::inverse(frame.viewProjection);
    frame.lightViewProjection = lightViewProjection(scene);
    frame.cameraPosition = glm::vec4(scene.camera.position, 1.0f);
    frame.ambientColor = glm::vec4(scene.lighting.ambientColor, 1.0f);
    frame.directionalDirectionIntensity = glm::vec4(direction, directional.intensity);
    frame.directionalColor = glm::vec4(directional.color, 1.0f);
    frame.pointLightCount = scene.lighting.pointLightCount;
    frame.shadowTexture = shadow.index();
    frame.linearSampler = linearSampler.index();
    frame.shadowMapSize = checkedTextureSize(directional.shadowMapSize);
    const float fogDensity = std::max(scene.sky.fogDensity, 0.0f);
    frame.environmentFogDensity = glm::vec4(scene.sky.fogColor, fogDensity);
    const bool useIbl = renderSettings.ibl && environment != nullptr;
    if (useIbl) {
      frame.iblTextureIds = glm::uvec4(environment->gpu.irradianceIndex(),
                                       environment->gpu.prefilteredSpecularIndex(),
                                       environment->gpu.brdfLutIndex(), kNoTexture);
    }
    frame.iblParameters = glm::vec4(useIbl ? static_cast<float>(environment->gpu.prefilteredMipCount) : 0.0f,
                                   renderSettings.iblRotationRadians,
                                   1.0f,
                                   static_cast<float>(useIbl ? environment->gpu.samplerIndex()
                                                             : linearSampler.index()));
    frame.effectFlags = glm::uvec4(static_cast<std::uint32_t>(useIbl),
                                   static_cast<std::uint32_t>(renderSettings.ao),
                                   static_cast<std::uint32_t>(renderSettings.volume),
                                   static_cast<std::uint32_t>(renderSettings.bloom));
    frame.debugFlags = glm::uvec4(static_cast<std::uint32_t>(renderSettings.aa),
                                  static_cast<std::uint32_t>(renderSettings.pointGlow),
                                  static_cast<std::uint32_t>(renderSettings.fog),
                                  static_cast<std::uint32_t>(renderSettings.debugView));
    frame.outputParams = glm::vec4(renderSettings.exposureEV,
                                   static_cast<float>(renderSettings.toneMap), 0.0f, 0.0f);
    frame.cameraPlanes = glm::vec4(scene.camera.nearPlane, scene.camera.farPlane,
                                   static_cast<float>(extent.width), static_cast<float>(extent.height));
    frame.bloomParameters = glm::vec4(kBloomThreshold, kBloomSoftKnee, kBloomIntensity, 0.0f);
    frame.aoParameters = glm::vec4(kAoRadius, kAoIntensity, kAoDepthBias, kAoDenoiseStrength);
    frame.volumeParameters = glm::vec4(fogDensity, kVolumeStartDistance,
                                       static_cast<float>(kVolumeSteps), scene.camera.farPlane);
    frame.screenTextureIds = screenTextureIds;

    const glm::vec3 forward = safeNormalize(scene.camera.target - scene.camera.position, "camera target-position");
    const glm::vec3 up = safeNormalize(scene.camera.up, "camera up");
    const glm::vec3 right = safeNormalize(glm::cross(forward, up), "camera right vector");
    const glm::vec3 correctedUp = safeNormalize(glm::cross(right, forward), "camera corrected up vector");
    const float tanHalfFov = std::tan(scene.camera.verticalFovRadians * 0.5f);
    frame.skyRightTanHalfFov = glm::vec4(right, tanHalfFov);
    frame.skyUpAspect = glm::vec4(correctedUp, aspect);
    frame.skyForwardFogDensity = glm::vec4(forward, fogDensity);
    frame.skyZenithStarDensity = glm::vec4(scene.sky.zenithColor, std::clamp(scene.sky.starDensity, 0.0f, 1.0f));
    frame.skyHorizonStarScale = glm::vec4(scene.sky.horizonColor, 1.0f);
    frame.skyStarColor = glm::vec4(scene.sky.starColor, 1.0f);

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
    return frame;
  }

  void prepareObjects(const Scene& scene, FrameSlot& slot) {
    ensureObjectBuffer(scene.objects.size(), slot);
    std::vector<ObjectGpu>& objects = slot.objectData;
    objects.clear();
    if (objects.capacity() < scene.objects.size()) objects.reserve(scene.objects.size());
    for (const SceneObject& object : scene.objects) {
      const MeshGpu& cachedMesh = meshFor(object.mesh);
      const MaterialGpu& cachedMaterial = materialFor(object.material);
      slot.retainedMeshKeys.insert(cachedMesh.key);
      slot.retainedMaterialKeys.insert(cachedMaterial.key);
      for (const std::string& imageKey : cachedMaterial.imageKeys) {
        slot.retainedImageKeys.insert(imageKey);
      }
      const Material& material = *object.material;
      const float determinant = glm::determinant(object.transform);
      if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) {
        throw std::invalid_argument("scene object transform must be finite and invertible");
      }
      ObjectGpu gpu;
      gpu.model = object.transform;
      gpu.normalMatrix = glm::transpose(glm::inverse(object.transform));
      gpu.baseColor = material.baseColor;
      gpu.materialFactors = glm::vec4(material.metallic, material.roughness,
                                     material.normalScale, material.occlusionStrength);
      gpu.emissive = glm::vec4(material.emissive * material.emissiveStrength, 1.0f);
      gpu.textureIds = glm::uvec4(cachedMaterial.baseColorTexture,
                                  cachedMaterial.metallicRoughnessTexture,
                                  cachedMaterial.normalTexture,
                                  cachedMaterial.emissiveTexture);
      gpu.extraTextureIds = glm::uvec4(cachedMaterial.occlusionTexture,
                                      kNoTexture, kNoTexture, kNoTexture);
      objects.push_back(gpu);
    }
    if (!objects.empty()) {
      requireResult(context.upload(slot.objectBuffer, objects.data(), objects.size() * sizeof(ObjectGpu)),
                    "LVK upload object data");
    }
  }

  void drawMeshes(lvk::ICommandBuffer& commands, const Scene& scene, FrameSlot& slot,
                  const RasterPipelines& pipelines) {
    const std::uint64_t frameAddress = context.gpuAddress(slot.frameBuffer);
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
      const SceneObject& object = scene.objects[i];
      const MeshGpu& mesh = meshes.at(meshResourceKey(object.mesh));
      const std::uint64_t objectAddress = context.gpuAddress(slot.objectBuffer, i * sizeof(ObjectGpu));
      const bool mirrored = glm::determinant(object.transform) < 0.0f;
      const auto& pipeline = object.material->doubleSided
                                 ? pipelines.doubleSided
                                 : (mirrored ? pipelines.singleSidedMirrored : pipelines.singleSidedCCW);
      commands.cmdBindRenderPipeline(pipeline);
      commands.cmdBindVertexBuffer(0, mesh.vertices);
      commands.cmdBindIndexBuffer(mesh.indices, lvk::IndexFormat_UI32);
      commands.cmdPushConstants(ScenePushConstants{frameAddress, objectAddress});
      commands.cmdDrawIndexed(mesh.indexCount);
    }
  }


  void drawShadowPass(lvk::ICommandBuffer& commands, const Scene& scene,
                      lvk::TextureHandle target, FrameSlot& slot) {
    const std::uint32_t size = checkedTextureSize(scene.lighting.directional.shadowMapSize);
    const lvk::TextureHandle shadowTarget = target;
    lvk::RenderPass pass;
    pass.depth.loadOp = lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.depthStencil.texture = shadowTarget;

    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport({size, size}));
    commands.cmdBindScissorRect({0, 0, size, size});
    commands.cmdBindRenderPipeline(shadowPipelines.doubleSided);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    commands.cmdSetDepthBiasEnable(true);
    commands.cmdSetDepthBias(1.25f, 1.75f, 0.0f);

    drawMeshes(commands, scene, slot, shadowPipelines);
    commands.cmdSetDepthBiasEnable(false);
    commands.cmdEndRendering();
    commands.cmdTransitionToShaderReadOnly({shadowTarget}, lvk::Stage_Frag);
  }

  void drawPrepass(lvk::ICommandBuffer& commands, const Scene& scene, core::Extent2D extent,
                   lvk::TextureHandle depth, lvk::TextureHandle normal, FrameSlot& slot) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Clear;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    pass.color[0].clearColor.float32[3] = 0.0f;
    pass.depth.loadOp = lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = normal;
    framebuffer.depthStencil.texture = depth;
    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindRenderPipeline(prepassPipelines.doubleSided);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    drawMeshes(commands, scene, slot, prepassPipelines);
    commands.cmdEndRendering();
  }

  void drawAirPass(lvk::ICommandBuffer& commands, lvk::RenderPipelineHandle pipeline,
                   lvk::TextureHandle target, core::Extent2D extent,
                   std::vector<lvk::TextureHandle>& sampledImages,
                   const gpu::FullscreenPushConstants& push) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Clear;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = target;
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(sampledImages.data(), sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindRenderPipeline(pipeline);
    commands.cmdPushConstants(push);
    commands.cmdDraw(3);
    commands.cmdEndRendering();
  }

  void drawSkyOpaque(lvk::ICommandBuffer& commands, const Scene& scene, core::Extent2D extent,
                     const graph::FrameGraphPlan& plan, FrameSlot& slot,
                     lvk::TextureHandle hdr, lvk::TextureHandle depth,
                     std::vector<lvk::TextureHandle>& sampledImages) {
    const bool depthPrepass = plan.ao.has_value();
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Clear;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    pass.color[0].clearColor.float32[0] = 0.0f;
    pass.color[0].clearColor.float32[1] = 0.0f;
    pass.color[0].clearColor.float32[2] = 0.0f;
    pass.color[0].clearColor.float32[3] = 1.0f;
    pass.depth.loadOp = depthPrepass ? lvk::LoadOp_Load : lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = hdr;
    framebuffer.depthStencil.texture = depth;
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(sampledImages.data(), sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    const DebugView debugView = renderSettings.debugView;
    const bool materialDiagnostic = debugView == DebugView::Normal || debugView == DebugView::Roughness ||
                                    debugView == DebugView::Metallic || debugView == DebugView::Albedo;
    if (scene.sky.enabled && !materialDiagnostic) {
      commands.cmdBindRenderPipeline(skyPipeline);
      commands.cmdBindDepthState({.compareOp = lvk::CompareOp_AlwaysPass, .isDepthWriteEnabled = false});
      commands.cmdPushConstants(gpu::SkyPushConstants{context.gpuAddress(slot.frameBuffer)});
      commands.cmdDraw(3);
    }
    if (!scene.objects.empty()) {
      commands.cmdBindRenderPipeline(scenePipelines.doubleSided);
      commands.cmdBindDepthState({.compareOp = depthPrepass ? lvk::CompareOp_LessEqual : lvk::CompareOp_Less,
                                  .isDepthWriteEnabled = !depthPrepass});
      drawMeshes(commands, scene, slot, scenePipelines);
    }
    commands.cmdEndRendering();
  }

  void renderFrame(const Scene& scene) {
    if (frameSlots.empty()) throw std::logic_error("Render3D Device has no frame slots");
    lastRenderedSlot.reset();
    const std::uint32_t slotIndex = static_cast<std::uint32_t>(renderSerial % frameSlots.size());
    graphics::selectFrameSlot(device, slotIndex);
    FrameSlot& slot = frameSlots.at(slotIndex);
    waitForSlot(slot);

    const core::Extent2D extent = graphics::frameSlotExtent(device);
    const float aspect = safeAspect(extent);
    graph::PlanOptions options;
    options.ao = renderSettings.ao;
    options.volume = renderSettings.volume;
    options.bloom = renderSettings.bloom;
    options.aa = renderSettings.aa;
    options.shadowSize = checkedTextureSize(scene.lighting.directional.shadowMapSize);
    options.debugView = static_cast<std::uint32_t>(renderSettings.debugView);
    if (!cachedPlan || cachedPlan->extent.width != extent.width ||
        cachedPlan->extent.height != extent.height || cachedPlan->options != options) {
      cachedPlan = CachedPlan{extent, options, graph::buildFrameGraphPlan(extent, options)};
    }
    const graph::FrameGraphPlan& plan = cachedPlan->plan;

    ensureGraphTargets(slot, plan);
    ensureFrameSlotBuffers(slot);
    prepareObjects(scene, slot);
    if (renderSettings.ibl) {
      ensureEnvironment(scene, environmentHash(scene.sky, scene.lighting.directional));
    }
    setSlotEnvironment(slot, renderSettings.ibl);

    const std::uint32_t aoId = plan.ao ? targetIndex(slot, plan, *plan.ao) : kNoTexture;
    const std::uint32_t depthId = targetIndex(slot, plan, plan.depth);
    const std::uint32_t normalId = plan.normal ? targetIndex(slot, plan, *plan.normal) : kNoTexture;
    const glm::uvec4 screenIds{aoId, depthId, normalId, kNoTexture};
    const FrameGpu frame = makeFrameData(scene, aspect, targetFor(slot, plan, plan.shadow),
                                         extent, screenIds, slot.environment.get());
    requireResult(context.upload(slot.frameBuffer, &frame, sizeof(frame)), "LVK upload frame-slot data");

    lvk::ICommandBuffer& commands = context.acquireCommandBuffer();
    bool recordGpuTimings = false;
    if (renderSettings.gpuTimings) {
      if (!slot.gpuTimings) {
        slot.gpuTimings = std::make_unique<detail::GpuTimings>(
            graphics::physicalDevice(device), graphics::vkDevice(device),
            graphics::graphicsQueueFamilyIndex(device));
      }
      if (slot.gpuTimings->supported()) {
        recordGpuTimings = slot.gpuTimings->beginFrame(
            static_cast<VkCommandBuffer>(commands), plan.execution.order.size());
      }
    }
    const std::uint64_t frameAddress = context.gpuAddress(slot.frameBuffer);
    std::vector<lvk::TextureHandle>& sampled = slot.sampledImages;
    sampled.clear();
    if (sampled.capacity() < 4) sampled.reserve(4);

    const auto makeSampledPush = [&](const graph::Pass& pass, gpu::FullscreenOp op,
                                     std::uint32_t level, glm::uvec4 sources,
                                     graph::ResourceId input, graph::ResourceId output) {
      (void)pass;
      return fullscreenPush(frameAddress, op, level, sources,
                            resourceExtent(plan, input), resourceExtent(plan, output));
    };
    const auto sourceIds = [&](std::initializer_list<graph::ResourceId> ids) {
      glm::uvec4 result(kNoTexture);
      std::size_t lane = 0;
      for (graph::ResourceId id : ids) {
        if (lane >= 4) break;
        result[static_cast<glm::length_t>(lane++)] = targetIndex(slot, plan, id);
      }
      return result;
    };

    for (graph::PassId passId : plan.execution.order) {
      const graph::Pass& pass = plan.graph.pass(passId);
      switch (pass.desc.op) {
        case graph::Op::Shadow: {
          drawShadowPass(commands, scene, targetFor(slot, plan, plan.shadow), slot);
          break;
        }
        case graph::Op::Prepass: {
          drawPrepass(commands, scene, extent, targetFor(slot, plan, plan.depth),
                      targetFor(slot, plan, *plan.normal), slot);
          break;
        }
        case graph::Op::AO: {
          const graph::ResourceId output = *plan.aoRaw;
          sampledFor(slot, plan, pass, sampled);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::AO, 0,
                                            sourceIds({plan.depth, *plan.normal}),
                                            plan.depth, output);
          drawAirPass(commands, aoPipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          break;
        }
        case graph::Op::AODenoise: {
          const graph::ResourceId output = *plan.ao;
          sampledFor(slot, plan, pass, sampled);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::AODenoise, 0,
                                            sourceIds({*plan.aoRaw, plan.depth, *plan.normal}),
                                            *plan.aoRaw, output);
          drawAirPass(commands, aoDenoisePipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          break;
        }
        case graph::Op::SkyOpaque: {
          sampledFor(slot, plan, pass, sampled);
          drawSkyOpaque(commands, scene, extent, plan, slot, targetFor(slot, plan, plan.hdr),
                        targetFor(slot, plan, plan.depth), sampled);
          break;
        }
        case graph::Op::Scatter: {
          const graph::ResourceId output = *plan.scatter;
          sampledFor(slot, plan, pass, sampled);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::Scatter, 0,
                                            sourceIds({plan.depth, plan.shadow}),
                                            plan.depth, output);
          drawAirPass(commands, scatterPipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          break;
        }
        case graph::Op::ScatterComposite: {
          const graph::ResourceId output = *plan.scatteredHdr;
          sampledFor(slot, plan, pass, sampled);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::ScatterComposite, 0,
                                            sourceIds({plan.hdr, *plan.scatter, plan.depth}),
                                            plan.hdr, output);
          drawAirPass(commands, scatterCompositePipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          break;
        }
        case graph::Op::BloomDown:
        case graph::Op::BloomUp: {
          const graph::ResourceId output = pass.desc.writes.front().resource;
          sampledFor(slot, plan, pass, sampled);
          if (sampled.empty()) throw std::logic_error("Bloom pass has no sampled input");
          glm::uvec4 sources(kNoTexture);
          for (std::size_t i = 0; i < std::min<std::size_t>(sampled.size(), 2); ++i) {
            sources[static_cast<glm::length_t>(i)] = sampled[i].index();
          }
          const std::uint32_t level = pass.desc.level;
          const graph::ResourceId firstInput = pass.desc.reads.front().resource;
          const auto push = makeSampledPush(pass,
              pass.desc.op == graph::Op::BloomDown ? gpu::FullscreenOp::BloomDown : gpu::FullscreenOp::BloomUp,
              level, sources, firstInput, output);
          lvk::RenderPass renderPass;
          renderPass.color[0].loadOp = lvk::LoadOp_Clear;
          renderPass.color[0].storeOp = lvk::StoreOp_Store;
          lvk::Framebuffer framebuffer;
          framebuffer.color[0].texture = targetFor(slot, plan, output);
          postProcessor->draw(commands,
              pass.desc.op == graph::Op::BloomDown ? detail::PostPass::BloomDown : detail::PostPass::BloomUp,
              renderPass, framebuffer, resourceExtent(plan, output),
              ldr::Span<lvk::TextureHandle>(sampled.data(), sampled.size()), push, lvk::Format_RGBA_F16);
          break;
        }
        case graph::Op::ToneMap: {
          const graph::ResourceId output = pass.desc.writes.front().resource;
          sampledFor(slot, plan, pass, sampled);
          std::uint32_t bloomTexture = plan.bloomOutput ? targetIndex(slot, plan, *plan.bloomOutput) : kNoTexture;
          std::uint32_t debugTexture = kNoTexture;
          if (plan.debugSource) {
            debugTexture = targetIndex(slot, plan, *plan.debugSource);
          } else if (renderSettings.debugView == DebugView::Final ||
                     renderSettings.debugView == DebugView::Linear) {
            debugTexture = targetIndex(slot, plan, plan.resolvedHdr);
          }
          const graph::ResourceId firstInput = plan.resolvedHdr;
          const auto push = fullscreenPush(frameAddress, gpu::FullscreenOp::ToneMap, 0,
                                           glm::uvec4(targetIndex(slot, plan, firstInput), bloomTexture,
                                                      kNoTexture, debugTexture),
                                           resourceExtent(plan, firstInput), resourceExtent(plan, output));
          lvk::RenderPass renderPass;
          renderPass.color[0].loadOp = lvk::LoadOp_Clear;
          renderPass.color[0].storeOp = lvk::StoreOp_Store;
          renderPass.color[0].clearColor.float32[3] = 1.0f;
          lvk::Framebuffer framebuffer;
          framebuffer.color[0].texture = targetFor(slot, plan, output);
          postProcessor->draw(commands, detail::PostPass::ToneMap, renderPass, framebuffer,
                              resourceExtent(plan, output),
                              ldr::Span<lvk::TextureHandle>(sampled.data(), sampled.size()), push,
                              lvkFormat(plan.graph.resource(output).desc.format));
          break;
        }
        case graph::Op::FXAA: {
          const graph::ResourceId input = pass.desc.reads.front().resource;
          const graph::ResourceId output = pass.desc.writes.front().resource;
          sampledFor(slot, plan, pass, sampled);
          const auto push = fullscreenPush(frameAddress, gpu::FullscreenOp::FXAA, 0,
                                           glm::uvec4(targetIndex(slot, plan, input), kNoTexture,
                                                      kNoTexture, kNoTexture),
                                           resourceExtent(plan, input), resourceExtent(plan, output));
          lvk::RenderPass renderPass;
          renderPass.color[0].loadOp = lvk::LoadOp_Clear;
          renderPass.color[0].storeOp = lvk::StoreOp_Store;
          lvk::Framebuffer framebuffer;
          framebuffer.color[0].texture = targetFor(slot, plan, output);
          postProcessor->draw(commands, detail::PostPass::FXAA, renderPass, framebuffer,
                              resourceExtent(plan, output),
                              ldr::Span<lvk::TextureHandle>(sampled.data(), sampled.size()), push,
                              lvk::Format_RGBA_UN8);
          break;
        }
      }
      if (recordGpuTimings) {
        slot.gpuTimings->endPass(static_cast<VkCommandBuffer>(commands));
      }
    }

    slot.retainedObjects = scene.objects;
    slot.pending = context.submit(commands, {});
    pruneCompletedResources();
    ++renderSerial;
    lastRenderedSlot = slot.index;
    slot.hasGpuTimings = recordGpuTimings;
  }

  std::string lastGraph() const {
    if (!lastRenderedSlot || !cachedPlan) return {};
    return cachedPlan->plan.graph.dump();
  }

  std::vector<PassTiming> lastGpuTimings() {
    if (!lastRenderedSlot || !cachedPlan) return {};
    FrameSlot& slot = frameSlots.at(*lastRenderedSlot);
    if (!slot.hasGpuTimings || !slot.gpuTimings || !slot.gpuTimings->supported()) return {};
    waitForSlot(slot);
    const std::vector<double> durations = slot.gpuTimings->read();
    const graph::FrameGraphPlan& plan = cachedPlan->plan;
    if (durations.size() != plan.execution.order.size()) return {};
    std::vector<PassTiming> timings;
    timings.reserve(durations.size());
    for (std::size_t index = 0; index < durations.size(); ++index) {
      const graph::Pass& pass = plan.graph.pass(plan.execution.order[index]);
      timings.push_back({pass.desc.name, durations[index]});
    }
    return timings;
  }

  static float decodeHalf(std::uint16_t value) {
    const std::uint32_t sign = static_cast<std::uint32_t>(value & 0x8000U) << 16U;
    std::uint32_t exponent = (value >> 10U) & 0x1fU;
    std::uint32_t mantissa = value & 0x03ffU;
    std::uint32_t bits = sign;
    if (exponent == 0U) {
      if (mantissa != 0U) {
        std::int32_t unbiased = -14;
        while ((mantissa & 0x0400U) == 0U) {
          mantissa <<= 1U;
          --unbiased;
        }
        mantissa &= 0x03ffU;
        bits |= static_cast<std::uint32_t>(unbiased + 127) << 23U;
        bits |= mantissa << 13U;
      }
    } else if (exponent == 0x1fU) {
      bits |= 0x7f800000U | (mantissa << 13U);
    } else {
      bits |= (exponent + 112U) << 23U;
      bits |= mantissa << 13U;
    }
    return std::bit_cast<float>(bits);
  }

  std::vector<glm::vec4> readLinear() {
    if (!lastRenderedSlot || !cachedPlan) {
      throw std::logic_error("readLinear requires a completed renderFrame");
    }
    FrameSlot& slot = frameSlots.at(*lastRenderedSlot);
    waitForSlot(slot);
    const graph::FrameGraphPlan& plan = cachedPlan->plan;
    const graph::ResourceDesc& resolved = plan.graph.resource(plan.resolvedHdr).desc;
    const ImageTarget& target = slot.targets.at(plan.resolvedHdr.value);
    if (!target.texture.valid()) {
      throw std::logic_error("readLinear HDR target is no longer available");
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(resolved.extent.width) *
                                     resolved.extent.height;
    constexpr std::uint64_t kMaxReadbackBytes = 120ULL * 1024ULL * 1024ULL;
    if (pixelCount > kMaxReadbackBytes / 8ULL ||
        pixelCount > std::numeric_limits<std::size_t>::max() / 4U) {
      throw std::runtime_error("readLinear exceeds the 120 MiB HDR staging limit");
    }
    if (context.getFormat(target.texture) != lvk::Format_RGBA_F16) {
      throw std::runtime_error("readLinear expected an RGBA16F resolved HDR resource");
    }
    std::vector<std::uint16_t> packed(static_cast<std::size_t>(pixelCount) * 4U);
    lvk::TextureRangeDesc range;
    range.dimensions = {resolved.extent.width, resolved.extent.height, 1};
    requireResult(context.download(target.texture, range, packed.data()),
                  "LVK download resolved HDR readLinear");
    std::vector<glm::vec4> linear;
    linear.reserve(static_cast<std::size_t>(pixelCount));
    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
      const std::size_t offset = pixel * 4U;
      linear.emplace_back(decodeHalf(packed[offset]), decodeHalf(packed[offset + 1U]),
                          decodeHalf(packed[offset + 2U]), decodeHalf(packed[offset + 3U]));
    }
    return linear;
  }
  graphics::Device& device;
  lvk::IContext& context;
  std::size_t maxStorageBufferRange = 0;
  lvk::Holder<lvk::ShaderModuleHandle> sceneVertex;
  lvk::Holder<lvk::ShaderModuleHandle> sceneFragment;
  lvk::Holder<lvk::ShaderModuleHandle> shadowVertex;
  lvk::Holder<lvk::ShaderModuleHandle> prepassVertex;
  lvk::Holder<lvk::ShaderModuleHandle> prepassFragment;
  lvk::Holder<lvk::ShaderModuleHandle> skyVertex;
  lvk::Holder<lvk::ShaderModuleHandle> skyFragment;
  lvk::Holder<lvk::ShaderModuleHandle> airVertex;
  lvk::Holder<lvk::ShaderModuleHandle> aoFragment;
  lvk::Holder<lvk::ShaderModuleHandle> aoDenoiseFragment;
  lvk::Holder<lvk::ShaderModuleHandle> scatterFragment;
  lvk::Holder<lvk::ShaderModuleHandle> scatterCompositeFragment;
  RasterPipelines scenePipelines;
  RasterPipelines shadowPipelines;
  RasterPipelines prepassPipelines;
  lvk::Holder<lvk::RenderPipelineHandle> skyPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoDenoisePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterCompositePipeline;
  std::unique_ptr<detail::PostProcessor> postProcessor;
  lvk::Holder<lvk::SamplerHandle> linearSampler;
  std::vector<FrameSlot> frameSlots;
  std::optional<CachedPlan> cachedPlan;
  std::shared_ptr<EnvironmentGpu> currentEnvironment;
  std::uint64_t renderSerial = 0;
  std::uint64_t meshUploads = 0;
  std::uint64_t materialUploads = 0;
  std::uint64_t imageUploads = 0;
  std::uint64_t cacheHits = 0;
  std::optional<std::uint32_t> lastRenderedSlot;
  std::unordered_map<std::string, MeshGpu> meshes;
  std::unordered_map<std::string, MaterialGpu> materials;
  std::unordered_map<std::string, TextureGpu> textureCache;
  RenderSettings renderSettings{};
};

Renderer::Renderer(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {}
Renderer::~Renderer() = default;

void Renderer::prepareScene(const wyrm::Scene& scene) {
  impl_->prepareScene(scene);
}

void Renderer::collectGarbage() {
  impl_->collectGarbage();
}

CacheStats Renderer::cacheStats() const noexcept {
  return impl_->cacheStats();
}
void Renderer::renderFrame(const wyrm::Scene& scene) {
  impl_->renderFrame(scene);
}

std::vector<glm::vec4> Renderer::readLinear() {
  return impl_->readLinear();
}

void Renderer::setSettings(const RenderSettings& settings) {
  if (!std::isfinite(settings.exposureEV) || !std::isfinite(settings.iblRotationRadians)) {
    throw std::invalid_argument("render settings exposure and IBL rotation must be finite");
  }
  if (settings.exposureEV < -16.0f || settings.exposureEV > 16.0f) {
    throw std::invalid_argument("render settings exposureEV must be within [-16,16]");
  }
  if (settings.toneMap != ToneMap::ACES && settings.toneMap != ToneMap::Linear) {
    throw std::invalid_argument("render settings contain an unknown tone mapper");
  }
  if (static_cast<std::uint32_t>(settings.debugView) > static_cast<std::uint32_t>(DebugView::Albedo)) {
    throw std::invalid_argument("render settings contain an unknown debug view");
  }
  impl_->renderSettings = settings;
}

const RenderSettings& Renderer::settings() const noexcept {
  return impl_->renderSettings;
}

std::string Renderer::lastGraph() const {
  return impl_->lastGraph();
}

std::vector<PassTiming> Renderer::lastGpuTimings() {
  return impl_->lastGpuTimings();
}

}  // namespace wyrm::render3d
