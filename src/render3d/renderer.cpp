#include <wyrm/render3d.hpp>
#include <wyrm/metrics/recorder.hpp>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "gpu.hpp"
#include "graph_plan.hpp"
#include "ibl.hpp"
#include "post.hpp"

#include <lvk/LVK.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <iomanip>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <locale>
#include <optional>
#include <stdexcept>
#include <string>
#include <chrono>
#include <unordered_map>
#include <sstream>
#include <unordered_set>
#include <utility>
#include <vector>
#include <string_view>

namespace wyrm::render3d {
namespace {

using FrameGpu = gpu::FrameData;
using ObjectGpu = gpu::ObjectData;
using ScenePushConstants = gpu::MeshPushConstants;
using SkyPushConstants = gpu::SkyPushConstants;
constexpr std::uint32_t kNoTexture = gpu::kNoTexture;

// Shared by the GPU upload and settingsJson(). Bloom is extracted in scene-linear
// units, before exposure; the soft knee excludes sub-white contributions.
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

static_assert(sizeof(FrameGpu) == 736);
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
    std::uint32_t occlusionTexture = kNoTexture;
  };
  struct ImageTarget final {
    lvk::Holder<lvk::TextureHandle> texture;
    core::Extent2D extent{};
    graph::Format format = graph::Format::RGBA16Float;
    std::uint64_t allocationBytes = 0;
    std::string allocationKey;
  };

  struct EnvironmentGpu final {
    SkySettings sky;
    DirectionalLight directional;
    detail::ibl::GpuData gpu;
    std::uint64_t hash = 0;
    std::uint64_t allocationBytes = 0;
    std::string allocationKey;
  };

  struct FrameSlot final {
    std::uint32_t index = 0;
    lvk::Holder<lvk::BufferHandle> frameBuffer;
    lvk::Holder<lvk::BufferHandle> objectBuffer;
    std::size_t objectBufferCapacity = 0;
    std::string frameAllocationKey;
    std::string objectAllocationKey;
    lvk::Holder<lvk::TextureHandle> legacyShadowTexture;
    std::uint32_t legacyShadowTextureSize = 0;
    std::string legacyShadowAllocationKey;
    lvk::SubmitHandle pending{};
    std::unordered_map<std::string, ImageTarget> targets;
    std::shared_ptr<EnvironmentGpu> environment;
  };

  explicit Impl(graphics::Device& renderDevice)
      : device(renderDevice), context(graphics::context(renderDevice)) {
    sceneVertex = createShader(context, WYRM_RENDER3D_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-vertex");
    sceneFragment = createShader(context, WYRM_RENDER3D_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-fragment");
    shadowVertex = createShader(context, WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-shadow-vertex");
    prepassVertex = createShader(context, WYRM_RENDER3D_PREPASS_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-prepass-vertex");
    prepassFragment = createShader(context, WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-prepass-fragment");
    skyVertex = createShader(context, WYRM_RENDER3D_SKY_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-sky-vertex");
    skyFragment = createShader(context, WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-sky-fragment");
    airVertex = createShader(context, WYRM_RENDER3D_AIR_VERTEX_SPIRV_FILE, lvk::Stage_Vert, "wyrm-render3d-air-vertex");
    aoFragment = createShader(context, WYRM_RENDER3D_AO_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-ao-fragment");
    aoDenoiseFragment = createShader(context, WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-ao-denoise-fragment");
    scatterFragment = createShader(context, WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-scatter-fragment");
    scatterCompositeFragment = createShader(context, WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV_FILE, lvk::Stage_Frag, "wyrm-render3d-scatter-composite-fragment");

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
    scenePipeline = createPipeline(sceneDesc, "LVK create HDR scene pipeline");

    lvk::RenderPipelineDesc legacySceneDesc = sceneDesc;
    legacySceneDesc.color[0].format = graphics::kDeviceColorFormat;
    legacySceneDesc.debugName = "wyrm-render3d-legacy-pbr";
    legacyScenePipeline = createPipeline(legacySceneDesc, "LVK create legacy scene pipeline");

    lvk::RenderPipelineDesc shadowDesc;
    shadowDesc.smVert = shadowVertex;
    shadowDesc.depthFormat = lvk::Format_Z_F32;
    shadowDesc.cullMode = lvk::CullMode_None;
    shadowDesc.debugName = "wyrm-render3d-directional-shadow";
    shadowDesc.vertexInput.inputBindings[0] = sceneDesc.vertexInput.inputBindings[0];
    shadowDesc.vertexInput.attributes[0] = sceneDesc.vertexInput.attributes[0];
    shadowPipeline = createPipeline(shadowDesc, "LVK create shadow pipeline");

    lvk::RenderPipelineDesc prepassDesc;
    prepassDesc.smVert = prepassVertex;
    prepassDesc.smFrag = prepassFragment;
    prepassDesc.color[0].format = lvk::Format_RGBA_F16;
    prepassDesc.depthFormat = lvk::Format_Z_F32;
    prepassDesc.cullMode = lvk::CullMode_None;
    prepassDesc.debugName = "wyrm-render3d-prepass";
    configureVertexInput(prepassDesc.vertexInput);
    prepassPipeline = createPipeline(prepassDesc, "LVK create prepass pipeline");

    lvk::RenderPipelineDesc skyDesc;
    skyDesc.smVert = skyVertex;
    skyDesc.smFrag = skyFragment;
    skyDesc.color[0].format = lvk::Format_RGBA_F16;
    skyDesc.depthFormat = lvk::Format_Z_F32;
    skyDesc.cullMode = lvk::CullMode_None;
    skyDesc.debugName = "wyrm-render3d-hdr-sky";
    skyPipeline = createPipeline(skyDesc, "LVK create HDR sky pipeline");

    lvk::RenderPipelineDesc legacySkyDesc;
    legacySkyDesc.smVert = skyVertex;
    legacySkyDesc.smFrag = skyFragment;
    legacySkyDesc.color[0].format = graphics::kDeviceColorFormat;
    legacySkyDesc.cullMode = lvk::CullMode_None;
    legacySkyDesc.debugName = "wyrm-render3d-legacy-sky";
    legacySkyPipeline = createPipeline(legacySkyDesc, "LVK create legacy sky pipeline");

    aoPipeline = createAirPipeline(aoFragment, lvk::Format_R_UN8, "wyrm-render3d-ao");
    aoDenoisePipeline = createAirPipeline(aoDenoiseFragment, lvk::Format_R_UN8, "wyrm-render3d-ao-denoise");
    scatterPipeline = createAirPipeline(scatterFragment, lvk::Format_RGBA_F16, "wyrm-render3d-scatter");
    scatterCompositePipeline = createAirPipeline(scatterCompositeFragment, lvk::Format_RGBA_F16,
                                                   "wyrm-render3d-scatter-composite");

    postProcessor = std::make_unique<detail::PostProcessor>(
        context, detail::PostShaderFiles{WYRM_RENDER3D_POST_VERTEX_SPIRV_FILE,
                                         WYRM_RENDER3D_BLOOM_DOWN_SPIRV_FILE,
                                         WYRM_RENDER3D_BLOOM_UP_SPIRV_FILE,
                                         WYRM_RENDER3D_TONE_MAP_SPIRV_FILE,
                                         WYRM_RENDER3D_FXAA_SPIRV_FILE});

    const std::uint32_t slots = graphics::frameSlotCount(device);
    frameSlots.reserve(slots);
    for (std::uint32_t i = 0; i < slots; ++i) {
      frameSlots.emplace_back();
      frameSlots.back().index = i;
    }
  }
  ~Impl() {
    for (FrameSlot& slot : frameSlots) {
      if (!slot.pending.empty() && !context.isReady(slot.pending)) context.wait(slot.pending);
    }
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    if (!recorder) return;
    for (FrameSlot& slot : frameSlots) {
      if (!slot.legacyShadowAllocationKey.empty()) {
        recorder->releaseAllocation(slot.legacyShadowAllocationKey);
      }
    }
    for (FrameSlot& slot : frameSlots) {
      if (!slot.frameAllocationKey.empty()) recorder->releaseAllocation(slot.frameAllocationKey);
      if (!slot.objectAllocationKey.empty()) recorder->releaseAllocation(slot.objectAllocationKey);
      for (auto& [name, target] : slot.targets) {
        (void)name;
        if (!target.allocationKey.empty()) recorder->releaseAllocation(target.allocationKey);
      }
    }
    for (const auto& [key, texture] : textureCache) {
      (void)texture;
      recorder->releaseAllocation("render3d-texture:" + key);
    }
    for (const auto& [mesh, gpuMesh] : meshes) {
      (void)gpuMesh;
      const std::string key = "render3d-mesh:" +
          std::to_string(reinterpret_cast<std::uintptr_t>(mesh));
      recorder->releaseAllocation(key + ":vertices");
      recorder->releaseAllocation(key + ":indices");
    }
    std::unordered_set<std::string> environments;
    const auto releaseEnvironment = [&](const std::shared_ptr<EnvironmentGpu>& environment) {
      if (environment && environments.insert(environment->allocationKey).second) {
        recorder->releaseAllocation(environment->allocationKey);
      }
    };
    releaseEnvironment(currentEnvironment);
    for (const FrameSlot& slot : frameSlots) releaseEnvironment(slot.environment);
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
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->trackAllocation(std::string("render3d-storage-buffer:") + debugName, size);
    }
    return buffer;
  }

  void ensureFrameSlotBuffers(FrameSlot& slot) {
    if (!slot.frameBuffer.valid()) {
      const std::string name = "wyrm-render3d-slot" + std::to_string(slot.index) + "-frame-data";
      slot.frameBuffer = createStorageBuffer(sizeof(FrameGpu), name.c_str());
      slot.frameAllocationKey = "render3d-storage-buffer:" + name;
    }
  }

  void ensureObjectBuffer(std::size_t objectCount, FrameSlot& slot) {
    const std::size_t required = std::max<std::size_t>(1, objectCount) * sizeof(ObjectGpu);
    if (required <= slot.objectBufferCapacity) {
      return;
    }
    std::size_t newCapacity = sizeof(ObjectGpu);
    while (newCapacity < required) {
      newCapacity *= 2;
    }
    if (!slot.objectAllocationKey.empty()) {
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->releaseAllocation(slot.objectAllocationKey);
      }
    }
    const std::string name = "wyrm-render3d-slot" + std::to_string(slot.index) + "-object-data";
    slot.objectBuffer = createStorageBuffer(newCapacity, name.c_str());
    slot.objectBufferCapacity = newCapacity;
    slot.objectAllocationKey = "render3d-storage-buffer:" + name;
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

  static std::uint32_t bytesPerPixel(graph::Format format) {
    switch (format) {
      case graph::Format::R8Unorm: return 1;
      case graph::Format::R16Float: return 2;
      case graph::Format::RGBA8Unorm: return 4;
      case graph::Format::RGBA16Float: return 8;
      case graph::Format::D32Float: return 4;
    }
    throw std::invalid_argument("render graph requested an unknown bytes-per-pixel format");
  }

  void releaseImageTarget(ImageTarget& target) noexcept {
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      if (!target.allocationKey.empty()) recorder->releaseAllocation(target.allocationKey);
    }
  }

  void ensureGraphTargets(FrameSlot& slot, const graph::FrameGraphPlan& plan) {
    std::unordered_set<std::string> required;
    for (const graph::Resource& resource : plan.graph.resources()) {
      if (resource.desc.external) continue;
      required.insert(resource.desc.name);
    }
    for (auto it = slot.targets.begin(); it != slot.targets.end();) {
      if (required.contains(it->first)) {
        ++it;
      } else {
        releaseImageTarget(it->second);
        it = slot.targets.erase(it);
      }
    }

    for (const graph::Resource& resource : plan.graph.resources()) {
      const graph::ResourceDesc& desc = resource.desc;
      if (desc.external) continue;
      if (desc.extent.empty()) {
        throw std::runtime_error("render graph produced an empty target: " + desc.name);
      }
      auto found = slot.targets.find(desc.name);
      if (found != slot.targets.end() && found->second.extent.width == desc.extent.width &&
          found->second.extent.height == desc.extent.height && found->second.format == desc.format &&
          found->second.texture.valid()) {
        continue;
      }
      if (found != slot.targets.end()) {
        releaseImageTarget(found->second);
        slot.targets.erase(found);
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
      ImageTarget target;
      target.texture = std::move(texture);
      target.extent = desc.extent;
      target.format = desc.format;
      target.allocationBytes = static_cast<std::uint64_t>(desc.extent.width) *
                               desc.extent.height * bytesPerPixel(desc.format);
      target.allocationKey = "render3d." + debugName;
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->trackAllocation(target.allocationKey, target.allocationBytes);
      }
      slot.targets.emplace(desc.name, std::move(target));
    }
  }

  lvk::TextureHandle targetFor(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                              graph::ResourceId id) {
    const graph::Resource& resource = plan.graph.resource(id);
    if (resource.desc.external) return graphics::colorTarget(device);
    return slot.targets.at(resource.desc.name).texture;
  }

  std::uint32_t targetIndex(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                            graph::ResourceId id) {
    return targetFor(slot, plan, id).index();
  }
  core::Extent2D resourceExtent(const graph::FrameGraphPlan& plan, graph::ResourceId id) const {
    return plan.graph.resource(id).desc.extent;
  }

  std::vector<lvk::TextureHandle> sampledFor(FrameSlot& slot, const graph::FrameGraphPlan& plan,
                                             const graph::Pass& pass) {
    std::vector<lvk::TextureHandle> sampled;
    std::unordered_set<std::uint32_t> seen;
    for (const graph::ResourceRead& read : pass.desc.reads) {
      if (read.access != graph::ReadAccess::Sampled) continue;
      const lvk::TextureHandle texture = targetFor(slot, plan, read.resource);
      if (seen.insert(texture.index()).second) sampled.push_back(texture);
    }
    return sampled;
  }

  static gpu::FullscreenPushConstants fullscreenPush(std::uint64_t frameAddress, gpu::FullscreenOp op,
                                                       std::uint32_t level, glm::uvec4 sourceIds,
                                                       core::Extent2D input, core::Extent2D output) {
    return {frameAddress, static_cast<std::uint32_t>(op), level, sourceIds,
            glm::vec4(1.0f / static_cast<float>(input.width), 1.0f / static_cast<float>(input.height),
                      1.0f / static_cast<float>(output.width), 1.0f / static_cast<float>(output.height))};
  }
  void waitForSlot(FrameSlot& slot) {
    if (slot.pending.empty() || context.isReady(slot.pending)) return;
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto waitStart = measure ? std::chrono::steady_clock::now()
                                   : std::chrono::steady_clock::time_point{};
    context.wait(slot.pending);
    if (measure) {
      recorder->recordWait(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - waitStart).count(), metrics::WaitKind::Render);
    }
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

  static std::string environmentHashString(std::uint64_t hash) {
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text << std::hex << std::setfill('0') << std::setw(16) << hash;
    return text.str();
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
      const bool oldOnlyRenderer = currentEnvironment && currentEnvironment.use_count() == 1;
      const std::string oldKey = oldOnlyRenderer ? currentEnvironment->allocationKey : std::string{};
      currentEnvironment = std::move(matching);
      if (oldOnlyRenderer) {
        if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
          recorder->releaseAllocation(oldKey);
        }
      }
      return;
    }

    const bool oldOnlyRenderer = currentEnvironment && currentEnvironment.use_count() == 1;
    const std::string oldKey = oldOnlyRenderer ? currentEnvironment->allocationKey : std::string{};
    detail::ibl::CpuData cpu = detail::ibl::bake(scene.sky, scene.lighting.directional, kIblBake);
    std::uint64_t pixelCount = cpu.irradiance.pixels.size() + cpu.brdfLut.pixels.size();
    for (const detail::ibl::Image& level : cpu.prefilteredSpecular) pixelCount += level.pixels.size();
    auto environment = std::make_shared<EnvironmentGpu>();
    environment->sky = scene.sky;
    environment->directional = scene.lighting.directional;
    environment->gpu = detail::ibl::upload(context, graphics::physicalDevice(device), cpu,
                                           "wyrm-render3d-ibl");
    environment->hash = hash;
    environment->allocationBytes = pixelCount * 8U;
    environment->allocationKey = "render3d-ibl-instance:" + std::to_string(++iblAllocationSerial) +
                                 ":" + environmentHashString(hash);
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->trackAllocation(environment->allocationKey, environment->allocationBytes);
      if (oldOnlyRenderer) recorder->releaseAllocation(oldKey);
    }
    currentEnvironment = std::move(environment);
  }

  void setSlotEnvironment(FrameSlot& slot, bool enabled) {
    if (slot.environment && (!enabled || slot.environment != currentEnvironment)) {
      if (slot.environment != currentEnvironment && slot.environment.use_count() == 1) {
        if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
          recorder->releaseAllocation(slot.environment->allocationKey);
        }
      }
      slot.environment.reset();
    }
    if (enabled) slot.environment = currentEnvironment;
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
        !std::isfinite(material->normalScale) || !std::isfinite(material->occlusionStrength) ||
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
    gpu.occlusionTexture = textureIndex(material->occlusionTexture, false);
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

  FrameGpu makeFrameData(const Scene& scene, float aspect, bool legacyOutput,
                         lvk::TextureHandle shadow, core::Extent2D extent,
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
    frame.environmentZenith = glm::vec4(scene.sky.zenithColor, 1.0f);
    frame.environmentHorizon = glm::vec4(scene.sky.horizonColor, 1.0f);
    const float fogDensity = std::max(scene.sky.fogDensity, 0.0f);
    frame.environmentFogDensity = glm::vec4(scene.sky.fogColor, fogDensity);
    const bool useIbl = !legacyOutput && renderSettings.ibl && environment != nullptr;
    if (useIbl) {
      frame.iblTextureIds = glm::uvec4(environment->gpu.irradianceIndex(),
                                       environment->gpu.prefilteredSpecularIndex(),
                                       environment->gpu.brdfLutIndex(), kNoTexture);
    }
    frame.iblParameters = glm::vec4(useIbl ? static_cast<float>(environment->gpu.prefilteredMipCount) : 0.0f,
                                   legacyOutput ? 0.0f : renderSettings.iblRotationRadians,
                                   1.0f,
                                   static_cast<float>(useIbl ? environment->gpu.samplerIndex()
                                                             : linearSampler.index()));
    frame.effectFlags = legacyOutput
                            ? glm::uvec4(0)
                            : glm::uvec4(static_cast<std::uint32_t>(useIbl),
                                         static_cast<std::uint32_t>(renderSettings.ao),
                                         static_cast<std::uint32_t>(renderSettings.volume),
                                         static_cast<std::uint32_t>(renderSettings.bloom));
    frame.debugFlags = glm::uvec4(legacyOutput ? 0U : static_cast<std::uint32_t>(renderSettings.aa),
                                  legacyOutput ? 1U : static_cast<std::uint32_t>(renderSettings.pointGlow),
                                  legacyOutput ? 1U : static_cast<std::uint32_t>(renderSettings.fog),
                                  legacyOutput ? 0U : static_cast<std::uint32_t>(renderSettings.debugView));
    frame.outputParams = glm::vec4(legacyOutput ? 0.0f : renderSettings.exposureEV,
                                   legacyOutput ? 0.0f : static_cast<float>(renderSettings.toneMap),
                                   legacyOutput ? 1.0f : 0.0f, 0.0f);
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
    return frame;
  }

  void prepareFrame(const Scene& scene, float aspect, FrameSlot& slot, bool legacyOutput = false) {
    const std::uint32_t shadowSize = checkedTextureSize(scene.lighting.directional.shadowMapSize);
    ensureLegacyShadowTexture(slot, shadowSize);
    const FrameGpu frame = makeFrameData(scene, aspect, legacyOutput, slot.legacyShadowTexture,
                                         device.extent(), glm::uvec4(kNoTexture));
    requireResult(context.upload(slot.frameBuffer, &frame, sizeof(frame)), "LVK upload frame data");
  }

  void ensureLegacyShadowTexture(FrameSlot& slot, std::uint32_t size) {
    if (slot.legacyShadowTexture.valid() && slot.legacyShadowTextureSize == size) {
      return;
    }
    constexpr VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                             VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                             VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                             VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    graphics::requireImageFormat(device, VK_FORMAT_D32_SFLOAT, features, usage, {size, size},
                                 "render3d legacy shadow map D32");
    if (!slot.legacyShadowAllocationKey.empty()) {
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->releaseAllocation(slot.legacyShadowAllocationKey);
      }
    }
    const std::string name = "wyrm-render3d-slot" + std::to_string(slot.index) + "-legacy-shadow-map";
    lvk::Result result;
    auto texture = context.createTexture({
        .type = lvk::TextureType_2D,
        .format = lvk::Format_Z_F32,
        .dimensions = {size, size, 1},
        .usage = static_cast<lvk::TextureUsageFlags>(lvk::TextureUsageBits_Sampled |
                                                     lvk::TextureUsageBits_Attachment),
        .debugName = name.c_str()},
        name.c_str(), &result);
    requireResult(result, "LVK create directional shadow map");
    if (!texture.valid() || context.getFormat(texture) != lvk::Format_Z_F32) {
      throw std::runtime_error("LVK returned an incompatible D32 shadow map");
    }
    slot.legacyShadowTexture = std::move(texture);
    slot.legacyShadowTextureSize = size;
    slot.legacyShadowAllocationKey = "render3d-shadow-map:" + name;
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      const std::uint64_t shadowBytes = static_cast<std::uint64_t>(size) * size * sizeof(float);
      recorder->trackAllocation(slot.legacyShadowAllocationKey, shadowBytes);
    }
  }

  void prepareObjects(const Scene& scene, FrameSlot& slot) {
    ensureObjectBuffer(scene.objects.size(), slot);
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
      gpu.materialFactors = glm::vec4(material.source->metallic, material.source->roughness,
                                     material.source->normalScale, material.source->occlusionStrength);
      gpu.emissive = glm::vec4(material.source->emissive, 1.0f);
      gpu.textureIds = glm::uvec4(material.baseColorTexture,
                                  material.metallicRoughnessTexture,
                                  material.normalTexture,
                                  material.emissiveTexture);
      gpu.extraTextureIds = glm::uvec4(material.occlusionTexture, kNoTexture, kNoTexture, kNoTexture);
      objects.push_back(gpu);
    }
    if (!objects.empty()) {
      requireResult(context.upload(slot.objectBuffer, objects.data(), objects.size() * sizeof(ObjectGpu)),
                    "LVK upload object data");
    }
  }

  void drawMeshes(lvk::ICommandBuffer& commands, const Scene& scene, FrameSlot& slot) {
    const std::uint64_t frameAddress = context.gpuAddress(slot.frameBuffer);
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
      const MeshGpu& mesh = meshes.at(scene.objects[i].mesh.get());
      const std::uint64_t objectAddress = context.gpuAddress(slot.objectBuffer, i * sizeof(ObjectGpu));
      commands.cmdBindVertexBuffer(0, mesh.vertices);
      commands.cmdBindIndexBuffer(mesh.indices, lvk::IndexFormat_UI32);
      commands.cmdPushConstants(ScenePushConstants{frameAddress, objectAddress});
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->recordDraw(mesh.indexCount / 3);
      }
      commands.cmdDrawIndexed(mesh.indexCount);
    }
  }


  void drawShadowPass(lvk::ICommandBuffer& commands, const Scene& scene,
                      lvk::TextureHandle target = {}, FrameSlot* slot = nullptr,
                      bool legacyTiming = true) {
    const std::uint32_t size = checkedTextureSize(scene.lighting.directional.shadowMapSize);
    if (!target.valid()) {
      if (slot == nullptr || !slot->legacyShadowTexture.valid()) {
        throw std::logic_error("legacy shadow pass requires a prepared frame slot target");
      }
      target = slot->legacyShadowTexture;
    }
    const lvk::TextureHandle shadowTarget = target;
    lvk::RenderPass pass;
    pass.depth.loadOp = lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.depthStencil.texture = shadowTarget;

    if (legacyTiming) {
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->gpuBegin(commands, metrics::GpuStage::Shadow);
      }
    }
    commands.cmdBeginRendering(pass, framebuffer);
    commands.cmdBindViewport(viewport({size, size}));
    commands.cmdBindScissorRect({0, 0, size, size});
    commands.cmdBindRenderPipeline(shadowPipeline);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    commands.cmdSetDepthBiasEnable(true);
    commands.cmdSetDepthBias(1.25f, 1.75f, 0.0f);

    drawMeshes(commands, scene, *slot);
    commands.cmdSetDepthBiasEnable(false);
    commands.cmdEndRendering();
    commands.cmdTransitionToShaderReadOnly({shadowTarget}, lvk::Stage_Frag);
    if (legacyTiming) {
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->gpuEnd(commands, metrics::GpuStage::Shadow);
      }
    }
  }

  void drawScenePass(lvk::ICommandBuffer& commands, const Scene& scene, core::Extent2D extent,
                     FrameSlot& slot) {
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
    commands.cmdBindRenderPipeline(legacyScenePipeline);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    drawMeshes(commands, scene, slot);
    commands.cmdEndRendering();
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->gpuEnd(commands, metrics::GpuStage::Scene);
    }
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
    commands.cmdBindRenderPipeline(prepassPipeline);
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    drawMeshes(commands, scene, slot);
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
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->recordDraw(1);
      }
    }
    if (!scene.objects.empty()) {
      commands.cmdBindRenderPipeline(scenePipeline);
      commands.cmdBindDepthState({.compareOp = depthPrepass ? lvk::CompareOp_LessEqual : lvk::CompareOp_Less,
                                  .isDepthWriteEnabled = !depthPrepass});
      drawMeshes(commands, scene, slot);
    }
    commands.cmdEndRendering();
  }

  void renderFrame(const Scene& scene) {
    if (frameSlots.empty()) throw std::logic_error("Render3D Device has no frame slots");
    environmentFingerprint = environmentHash(scene.sky, scene.lighting.directional);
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
    graph::FrameGraphPlan plan = graph::buildFrameGraphPlan(extent, options);

    ensureGraphTargets(slot, plan);
    ensureFrameSlotBuffers(slot);
    prepareObjects(scene, slot);
    if (renderSettings.ibl) ensureEnvironment(scene, *environmentFingerprint);
    setSlotEnvironment(slot, renderSettings.ibl);

    const std::uint32_t aoId = plan.ao ? targetIndex(slot, plan, *plan.ao) : kNoTexture;
    const std::uint32_t depthId = targetIndex(slot, plan, plan.depth);
    const std::uint32_t normalId = plan.normal ? targetIndex(slot, plan, *plan.normal) : kNoTexture;
    const glm::uvec4 screenIds{aoId, depthId, normalId, kNoTexture};
    const FrameGpu frame = makeFrameData(scene, aspect, false, targetFor(slot, plan, plan.shadow),
                                         extent, screenIds, slot.environment.get());
    requireResult(context.upload(slot.frameBuffer, &frame, sizeof(frame)), "LVK upload frame-slot data");

    lvk::ICommandBuffer& commands = context.acquireCommandBuffer();
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    if (recorder) recorder->gpuFrameBegin(commands);
    const std::uint64_t frameAddress = context.gpuAddress(slot.frameBuffer);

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
      if (recorder) recorder->gpuBegin(commands, std::string_view(pass.desc.name));
      switch (pass.desc.op) {
        case graph::Op::Shadow: {
          drawShadowPass(commands, scene, targetFor(slot, plan, plan.shadow), &slot, false);
          break;
        }
        case graph::Op::Prepass: {
          drawPrepass(commands, scene, extent, targetFor(slot, plan, plan.depth),
                      targetFor(slot, plan, *plan.normal), slot);
          break;
        }
        case graph::Op::AO: {
          const graph::ResourceId output = *plan.aoRaw;
          auto sampled = sampledFor(slot, plan, pass);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::AO, 0,
                                            sourceIds({plan.depth, *plan.normal}),
                                            plan.depth, output);
          drawAirPass(commands, aoPipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::AODenoise: {
          const graph::ResourceId output = *plan.ao;
          auto sampled = sampledFor(slot, plan, pass);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::AODenoise, 0,
                                            sourceIds({*plan.aoRaw, plan.depth, *plan.normal}),
                                            *plan.aoRaw, output);
          drawAirPass(commands, aoDenoisePipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::SkyOpaque: {
          auto sampled = sampledFor(slot, plan, pass);
          drawSkyOpaque(commands, scene, extent, plan, slot, targetFor(slot, plan, plan.hdr),
                        targetFor(slot, plan, plan.depth), sampled);
          break;
        }
        case graph::Op::Scatter: {
          const graph::ResourceId output = *plan.scatter;
          auto sampled = sampledFor(slot, plan, pass);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::Scatter, 0,
                                            sourceIds({plan.depth, plan.shadow}),
                                            plan.depth, output);
          drawAirPass(commands, scatterPipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::ScatterComposite: {
          const graph::ResourceId output = *plan.scatteredHdr;
          auto sampled = sampledFor(slot, plan, pass);
          const auto push = makeSampledPush(pass, gpu::FullscreenOp::ScatterComposite, 0,
                                            sourceIds({plan.hdr, *plan.scatter, plan.depth}),
                                            plan.hdr, output);
          drawAirPass(commands, scatterCompositePipeline, targetFor(slot, plan, output),
                      resourceExtent(plan, output), sampled, push);
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::BloomDown:
        case graph::Op::BloomUp: {
          const graph::ResourceId output = pass.desc.writes.front().resource;
          auto sampled = sampledFor(slot, plan, pass);
          if (sampled.empty()) throw std::logic_error("Bloom pass has no sampled input");
          glm::uvec4 sources(kNoTexture);
          for (std::size_t i = 0; i < std::min<std::size_t>(sampled.size(), 2); ++i) {
            sources[static_cast<glm::length_t>(i)] = sampled[i].index();
          }
          const std::size_t dot = pass.desc.name.find('.');
          const std::uint32_t level = dot == std::string::npos ? 0U
              : static_cast<std::uint32_t>(std::stoul(pass.desc.name.substr(dot + 1U)));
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
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::ToneMap: {
          const graph::ResourceId output = pass.desc.writes.front().resource;
          auto sampled = sampledFor(slot, plan, pass);
          std::uint32_t bloomTexture = plan.bloomOutput ? targetIndex(slot, plan, *plan.bloomOutput) : kNoTexture;
          std::uint32_t debugTexture = targetIndex(slot, plan, plan.resolvedHdr);
          switch (renderSettings.debugView) {
            case DebugView::Normal:
            case DebugView::Roughness:
            case DebugView::Metallic:
            case DebugView::Albedo:
              debugTexture = targetIndex(slot, plan, plan.hdr);
              break;
            case DebugView::Depth:
              debugTexture = targetIndex(slot, plan, plan.depth);
              break;
            case DebugView::Shadow:
              debugTexture = targetIndex(slot, plan, plan.shadow);
              break;
            case DebugView::AO:
              debugTexture = plan.ao ? targetIndex(slot, plan, *plan.ao) : kNoTexture;
              break;
            case DebugView::Bloom:
              debugTexture = plan.bloomOutput ? targetIndex(slot, plan, *plan.bloomOutput) : kNoTexture;
              break;
            case DebugView::Final:
            case DebugView::Linear:
              break;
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
          if (recorder) recorder->recordDraw(1);
          break;
        }
        case graph::Op::FXAA: {
          const graph::ResourceId input = pass.desc.reads.front().resource;
          const graph::ResourceId output = pass.desc.writes.front().resource;
          auto sampled = sampledFor(slot, plan, pass);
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
          if (recorder) recorder->recordDraw(1);
          break;
        }
      }
      if (recorder) recorder->gpuEnd(commands, std::string_view(pass.desc.name));
    }

    if (recorder) recorder->gpuFrameEnd(commands);
    const bool measureSubmit = recorder != nullptr && recorder->collectingFrame();
    const auto submitStart = measureSubmit ? std::chrono::steady_clock::now()
                                           : std::chrono::steady_clock::time_point{};
    slot.pending = context.submit(commands, {});
    if (measureSubmit) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
    ++renderSerial;
    lastRenderedSlot = slot.index;
    lastLinearName = plan.graph.resource(plan.resolvedHdr).desc.name;
    lastLinearExtent = extent;
    graphDump = plan.execution.dump();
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
    if (!lastRenderedSlot) throw std::logic_error("readLinear requires a completed renderFrame");
    FrameSlot& slot = frameSlots.at(*lastRenderedSlot);
    waitForSlot(slot);
    const auto found = slot.targets.find(lastLinearName);
    if (found == slot.targets.end() || !found->second.texture.valid()) {
      throw std::logic_error("readLinear HDR target is no longer available");
    }
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(lastLinearExtent.width) *
                                     lastLinearExtent.height;
    constexpr std::uint64_t kMaxReadbackBytes = 120ULL * 1024ULL * 1024ULL;
    if (pixelCount > kMaxReadbackBytes / 8ULL ||
        pixelCount > std::numeric_limits<std::size_t>::max() / 4U) {
      throw std::runtime_error("readLinear exceeds the 120 MiB HDR staging limit");
    }
    if (context.getFormat(found->second.texture) != lvk::Format_RGBA_F16) {
      throw std::runtime_error("readLinear expected an RGBA16F resolved HDR resource");
    }
    std::vector<std::uint16_t> packed(static_cast<std::size_t>(pixelCount) * 4U);
    lvk::TextureRangeDesc range;
    range.dimensions = {lastLinearExtent.width, lastLinearExtent.height, 1};
    requireResult(context.download(found->second.texture, range, packed.data()),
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


  void drawBackground(const Scene& scene) {
    if (!scene.sky.enabled) {
      return;
    }
    if (frameSlots.empty()) throw std::logic_error("Render3D Device has no frame slots");
    FrameSlot& slot = frameSlots.at(graphics::frameSlot(device));
    waitForSlot(slot);
    ensureFrameSlotBuffers(slot);
    const float aspect = safeAspect(device.extent());
    prepareFrame(scene, aspect, slot, true);
    const SkyPushConstants parameters{context.gpuAddress(slot.frameBuffer)};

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
    commands.cmdBindRenderPipeline(legacySkyPipeline);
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
    slot.pending = context.submit(commands, {});
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
  }

  void draw(const Scene& scene) {
    if (frameSlots.empty()) throw std::logic_error("Render3D Device has no frame slots");
    FrameSlot& slot = frameSlots.at(graphics::frameSlot(device));
    waitForSlot(slot);
    ensureFrameSlotBuffers(slot);
    const core::Extent2D extent = device.extent();
    const float aspect = safeAspect(extent);
    prepareFrame(scene, aspect, slot, true);
    prepareObjects(scene, slot);

    auto& commands = context.acquireCommandBuffer();
    drawShadowPass(commands, scene, {}, &slot);
    drawScenePass(commands, scene, extent, slot);
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    slot.pending = context.submit(commands, {});
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
  }

  graphics::Device& device;
  lvk::IContext& context;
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
  lvk::Holder<lvk::RenderPipelineHandle> scenePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> legacyScenePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> shadowPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> prepassPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> skyPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> legacySkyPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoDenoisePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterCompositePipeline;
  std::unique_ptr<detail::PostProcessor> postProcessor;
  lvk::Holder<lvk::SamplerHandle> linearSampler;
  std::vector<FrameSlot> frameSlots;
  std::shared_ptr<EnvironmentGpu> currentEnvironment;
  std::optional<std::uint64_t> environmentFingerprint;
  std::uint64_t iblAllocationSerial = 0;
  std::uint64_t renderSerial = 0;
  std::optional<std::uint32_t> lastRenderedSlot;
  std::string lastLinearName;
  core::Extent2D lastLinearExtent{};
  std::unordered_map<const MeshData*, MeshGpu> meshes;
  std::unordered_map<const Material*, MaterialGpu> materials;
  std::unordered_map<std::string, lvk::Holder<lvk::TextureHandle>> textureCache;
  RenderSettings renderSettings{};
  std::string graphDump;
};

Renderer::Renderer(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {}
Renderer::~Renderer() = default;
void Renderer::renderFrame(const wyrm::Scene& scene) {
  impl_->renderFrame(scene);
}

std::vector<glm::vec4> Renderer::readLinear() {
  return impl_->readLinear();
}


void Renderer::drawBackground(const wyrm::Scene& scene) {
  impl_->drawBackground(scene);
}

void Renderer::draw(const wyrm::Scene& scene) {
  impl_->draw(scene);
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

const std::string& Renderer::lastGraph() const noexcept {
  return impl_->graphDump;
}

std::string Renderer::settingsJson() const {
  const RenderSettings& s = impl_->renderSettings;
  std::ostringstream json;
  json.imbue(std::locale::classic());
  const char* debug = "final";
  switch (s.debugView) {
    case DebugView::Final: debug = "final"; break;
    case DebugView::Linear: debug = "linear"; break;
    case DebugView::Normal: debug = "normal"; break;
    case DebugView::Roughness: debug = "roughness"; break;
    case DebugView::Depth: debug = "depth"; break;
    case DebugView::Shadow: debug = "shadow"; break;
    case DebugView::AO: debug = "ao"; break;
    case DebugView::Bloom: debug = "bloom"; break;
    case DebugView::Metallic: debug = "metallic"; break;
    case DebugView::Albedo: debug = "albedo"; break;
  }
  const std::string environmentHash = impl_->environmentFingerprint
      ? Impl::environmentHashString(*impl_->environmentFingerprint) : "uninitialized";
  json << std::setprecision(9)
       << "{\"ibl\":" << (s.ibl ? "true" : "false")
       << ",\"ao\":" << (s.ao ? "true" : "false")
       << ",\"volume\":" << (s.volume ? "true" : "false")
       << ",\"bloom\":" << (s.bloom ? "true" : "false")
       << ",\"aa\":" << (s.aa ? "true" : "false")
       << ",\"point_glow\":" << (s.pointGlow ? "true" : "false")
       << ",\"fog\":" << (s.fog ? "true" : "false")
       << ",\"exposure_ev\":" << s.exposureEV
       << ",\"tone_map\":\"" << (s.toneMap == ToneMap::ACES ? "aces" : "linear") << "\""
       << ",\"debug\":\"" << debug << "\""
       << ",\"ibl_rotation_radians\":" << s.iblRotationRadians
       << ",\"ibl_environment_version\":\"procedural-sky-v" << kIblEnvironmentVersion << "\""
       << ",\"ibl_environment_hash\":\"" << environmentHash << "\""
       << ",\"ibl_bake\":{\"specular_width\":" << kIblBake.specularWidth
       << ",\"specular_height\":" << kIblBake.specularHeight
       << ",\"irradiance_width\":" << kIblBake.irradianceWidth
       << ",\"irradiance_height\":" << kIblBake.irradianceHeight
       << ",\"brdf_width\":" << kIblBake.brdfSize
       << ",\"brdf_height\":" << kIblBake.brdfSize
       << ",\"irradiance_samples\":" << kIblBake.irradianceSamples
       << ",\"specular_samples\":" << kIblBake.specularSamples
       << ",\"brdf_samples\":" << kIblBake.brdfSamples << '}'
       << std::setprecision(std::numeric_limits<float>::digits10)
       << ",\"tuning\":{\"bloom_threshold\":" << kBloomThreshold
       << ",\"bloom_soft_knee\":" << kBloomSoftKnee
       << ",\"bloom_intensity\":" << kBloomIntensity
       << ",\"ao_radius\":" << kAoRadius
       << ",\"ao_intensity\":" << kAoIntensity
       << ",\"ao_depth_bias\":" << kAoDepthBias
       << ",\"ao_denoise_strength\":" << kAoDenoiseStrength
       << ",\"volume_start_distance\":" << kVolumeStartDistance
       << ",\"volume_steps\":" << kVolumeSteps << '}'
       << '}';
  return json.str();
}

}  // namespace wyrm::render3d
