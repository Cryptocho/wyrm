#include <wyrm/render3d.hpp>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "gpu.hpp"
#include "ibl.hpp"
#include "lines.hpp"
#include "post.hpp"
#include "resources.hpp"

#include <lvk/LVK.h>
#include <vulkan/vulkan.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include WYRM_RENDER3D_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SHADOW_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_SHADOW_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_PREPASS_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SKY_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_SKY_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_AIR_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_AO_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_DEBUG_LINE_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_DEBUG_LINE_FRAGMENT_SPIRV_HEADER
#include WYRM_RENDER3D_POST_VERTEX_SPIRV_HEADER
#include WYRM_RENDER3D_BLOOM_DOWN_SPIRV_HEADER
#include WYRM_RENDER3D_BLOOM_UP_SPIRV_HEADER
#include WYRM_RENDER3D_TONE_MAP_SPIRV_HEADER
#include WYRM_RENDER3D_FXAA_SPIRV_HEADER

namespace wyrm::render3d {
namespace {

using FrameGpu = gpu::FrameData;
using ObjectGpu = gpu::ObjectData;
constexpr std::uint32_t kNoTexture = gpu::kNoTexture;
constexpr std::uint32_t kMaxShadowCascades = 4;
constexpr float kAoDepthBias = 0.015f;
constexpr float kAoDenoiseStrength = 1.0f;

enum class MaterialSamplePass : std::uint8_t { Shadow, Prepass, Shading };

static_assert(sizeof(ObjectGpu) == 208);

lvk::Viewport viewport(core::Extent2D extent) {
  const float height = static_cast<float>(extent.height);
  return {0.0f, height, static_cast<float>(extent.width), -height, 0.0f, 1.0f};
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) throw std::runtime_error(std::string(operation) + ": " + result.message);
}

bool finiteVec3(const glm::vec3& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finiteMat3(const glm::mat3& value) {
  for (std::size_t column = 0; column < 3; ++column) {
    for (std::size_t row = 0; row < 3; ++row) {
      if (!std::isfinite(value[column][row])) return false;
    }
  }
  return true;
}

float safeAspect(core::Extent2D extent) {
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

VkFormat vkFormat(lvk::Format format) {
  switch (format) {
    case lvk::Format_R_UN8: return VK_FORMAT_R8_UNORM;
    case lvk::Format_RGBA_UN8: return VK_FORMAT_R8G8B8A8_UNORM;
    case lvk::Format_RGBA_SRGB8: return VK_FORMAT_R8G8B8A8_SRGB;
    case lvk::Format_RGBA_F16: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case lvk::Format_Z_F32: return VK_FORMAT_D32_SFLOAT;
    default: throw std::invalid_argument("Render3D target has an unsupported LVK format");
  }
}

void addSampled(std::vector<lvk::TextureHandle>& images, lvk::TextureHandle image) {
  if (!image.valid()) return;
  const auto found = std::find_if(images.begin(), images.end(), [image](lvk::TextureHandle candidate) {
    return candidate.index() == image.index();
  });
  if (found == images.end()) images.push_back(image);
}

void addTextureSample(std::vector<lvk::TextureHandle>& images,
                      std::vector<std::shared_ptr<TextureGpu>>& retainedTextures,
                      const TextureHandle& texture) {
  if (!texture || !texture->gpu || !texture->gpu->texture.valid()) return;
  const std::shared_ptr<TextureGpu>& gpuTexture = texture->gpu;
  addSampled(images, gpuTexture->texture);
  const auto retained = std::find_if(retainedTextures.begin(), retainedTextures.end(),
      [&gpuTexture](const std::shared_ptr<TextureGpu>& candidate) {
        return candidate.get() == gpuTexture.get();
      });
  if (retained == retainedTextures.end()) retainedTextures.push_back(gpuTexture);
}

void addMaterialSamples(std::vector<lvk::TextureHandle>& images,
                        std::vector<std::shared_ptr<TextureGpu>>& retainedTextures,
                        const std::vector<detail::DrawItem>& draws,
                        MaterialSamplePass pass) {
  for (const detail::DrawItem& draw : draws) {
    const MaterialDesc& material = detail::materialResource(draw.material).desc;
    if (pass == MaterialSamplePass::Prepass && material.alphaMode == AlphaMode::Blend) continue;
    if (pass == MaterialSamplePass::Shading || material.alphaMode == AlphaMode::Mask) {
      addTextureSample(images, retainedTextures, material.baseColorTexture);
    }
    if (pass == MaterialSamplePass::Shadow || material.unlit) continue;
    addTextureSample(images, retainedTextures, material.metallicRoughnessTexture);
    addTextureSample(images, retainedTextures, material.normalTexture);
    if (pass == MaterialSamplePass::Shading) {
      addTextureSample(images, retainedTextures, material.emissiveTexture);
      addTextureSample(images, retainedTextures, material.occlusionTexture);
    }
  }
}

void validateSettings(const RenderSettings& settings) {
  const auto finite = [](float value) { return std::isfinite(value); };
  if (!finite(settings.exposureEV) || !finite(settings.iblRotationRadians) ||
      !finite(settings.bloomThreshold) || !finite(settings.bloomSoftKnee) ||
      !finite(settings.bloomIntensity) || !finite(settings.aoRadius) ||
      !finite(settings.aoIntensity) || !finite(settings.volumeDensity) ||
      !finite(settings.volumeStart) || !finite(settings.volumeDistance) ||
      !finite(settings.ambientFillIntensity)) {
    throw std::invalid_argument("Render3D settings must be finite");
  }
  if (settings.exposureEV < -16.0f || settings.exposureEV > 16.0f) {
    throw std::invalid_argument("Render3D exposureEV must be within [-16,16]");
  }
  if (settings.toneMap != ToneMap::ACES && settings.toneMap != ToneMap::Linear) {
    throw std::invalid_argument("Render3D settings contain an unknown tone mapper");
  }
  if (settings.bloomThreshold < 0.0f || settings.bloomSoftKnee < 0.0f ||
      settings.bloomSoftKnee > 1.0f || settings.bloomIntensity < 0.0f ||
      settings.aoRadius <= 0.0f || settings.aoIntensity < 0.0f ||
      settings.volumeDensity < 0.0f || settings.volumeStart < 0.0f ||
      settings.volumeSteps < 4 || settings.volumeSteps > 12 || settings.volumeDistance <= 0.0f) {
    throw std::invalid_argument("Render3D effect tuning values are outside their supported ranges");
  }
  if (settings.ambientFillIntensity < 0.0f || settings.toonSteps < 2U) {
    throw std::invalid_argument("Render3D ambient fill and toon values are "
                                "outside their supported ranges");
  }
}

}  // namespace

struct Renderer::Impl final {
  struct Target final {
    lvk::Holder<lvk::TextureHandle> texture;
    core::Extent2D extent{};
    lvk::Format format = lvk::Format_Invalid;
  };

  struct FrameSlot final {
    lvk::Holder<lvk::BufferHandle> frameBuffer;
    lvk::Holder<lvk::BufferHandle> objectBuffer;
    lvk::Holder<lvk::BufferHandle> jointBuffer;
    lvk::Holder<lvk::BufferHandle> lightBuffer;
    std::size_t objectCapacity = 0;
    std::size_t jointCapacity = 0;
    std::size_t lightCapacity = 0;
    std::string targetNamePrefix;
    std::string frameBufferName;
    std::string objectBufferName;
    std::string jointBufferName;
    std::string lightBufferName;
    Target depth;
    Target hdr;
    Target normal;
    Target aoRaw;
    Target ao;
    Target scatter;
    Target scatteredHdr;
    Target toneMapped;
    std::array<Target, kMaxShadowCascades> shadows;
    std::array<Target, 6> bloomDown;
    std::array<Target, 6> bloomUp;
    std::vector<lvk::TextureHandle> sampledImages;
    std::vector<std::shared_ptr<TextureGpu>> retainedTextures;
    std::vector<gpu::PointLightData> pointLightData;
    detail::PreparedDraws prepared;
    detail::DebugLineBatch debugLines;
    std::shared_ptr<detail::ibl::Probe> environment;
  };

  struct RasterPipelines final {
    lvk::Holder<lvk::RenderPipelineHandle> doubleSided;
    lvk::Holder<lvk::RenderPipelineHandle> singleSidedCCW;
    lvk::Holder<lvk::RenderPipelineHandle> singleSidedMirrored;
  };

  struct Cascades final {
    std::array<glm::mat4, kMaxShadowCascades> viewProjection{
        glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)};
    glm::vec4 splits{};
    std::uint32_t count = 1;
  };

  static void configureFrameSlot(FrameSlot& slot, const std::string& prefix) {
    slot.targetNamePrefix = prefix;
    slot.frameBufferName = prefix + "frame-data";
    slot.objectBufferName = prefix + "object-data";
    slot.jointBufferName = prefix + "joint-data";
    slot.lightBufferName = prefix + "point-light-data";
    slot.sampledImages.reserve(32);
  }

  void ensureOffscreenFrameSlots() {
    if (!offscreenFrameSlots.empty()) return;
    const std::uint32_t slots = std::max(2U, graphics::frameSlotCount(device));
    offscreenFrameSlots.resize(slots);
    for (std::uint32_t index = 0; index < slots; ++index) {
      configureFrameSlot(offscreenFrameSlots[index],
          "wyrm-render3d-offscreen-slot" + std::to_string(index) + "-");
    }
    offscreenFrameCursor = 0;
  }

  explicit Impl(graphics::Device& renderDevice)
      : device(renderDevice), context(graphics::context(renderDevice)) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(graphics::physicalDevice(device), &properties);
    maxStorageBufferRange = properties.limits.maxStorageBufferRange;

    sceneVertex = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_VERTEX_SPIRV},
                                                lvk::Stage_Vert, "wyrm-render3d-vertex");
    sceneFragment = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_FRAGMENT_SPIRV},
                                                  lvk::Stage_Frag, "wyrm-render3d-fragment");
    shadowVertex = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_SHADOW_VERTEX_SPIRV},
                                                 lvk::Stage_Vert, "wyrm-render3d-shadow-vertex");
    shadowFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_SHADOW_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-shadow-fragment");
    prepassVertex = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_PREPASS_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-prepass-vertex");
    prepassFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_PREPASS_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-prepass-fragment");
    skyVertex = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_SKY_VERTEX_SPIRV},
                                              lvk::Stage_Vert, "wyrm-render3d-sky-vertex");
    skyFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_SKY_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-sky-fragment");
    airVertex = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_AIR_VERTEX_SPIRV},
                                              lvk::Stage_Vert, "wyrm-render3d-air-vertex");
    aoFragment = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_AO_FRAGMENT_SPIRV},
                                               lvk::Stage_Frag, "wyrm-render3d-ao-fragment");
    aoDenoiseFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_AO_DENOISE_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-ao-denoise-fragment");
    scatterFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_SCATTER_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-scatter-fragment");
    scatterCompositeFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_SCATTER_COMPOSITE_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-scatter-composite-fragment");
    debugLineVertex = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_DEBUG_LINE_VERTEX_SPIRV}, lvk::Stage_Vert,
        "wyrm-render3d-debug-line-vertex");
    debugLineFragment = graphics::createShaderModule(context,
        std::span{wyrm::embedded::WYRM_RENDER3D_DEBUG_LINE_FRAGMENT_SPIRV}, lvk::Stage_Frag,
        "wyrm-render3d-debug-line-fragment");

    // Four option bits encode min, mag, mip, and address choices.
    lvk::Result samplerResult;
    for (std::uint32_t variant = 0; variant < materialSamplers.size(); ++variant) {
      const bool nearestMin = (variant & 1U) != 0U;
      const bool nearestMag = (variant & 2U) != 0U;
      const bool nearestMip = (variant & 4U) != 0U;
      const bool clamp = (variant & 8U) != 0U;
      const bool allLinear = (variant & 7U) == 0U;
      materialSamplers[variant] = context.createSampler({
          .minFilter = nearestMin ? lvk::SamplerFilter_Nearest : lvk::SamplerFilter_Linear,
          .magFilter = nearestMag ? lvk::SamplerFilter_Nearest : lvk::SamplerFilter_Linear,
          .mipMap = nearestMip ? lvk::SamplerMip_Nearest : lvk::SamplerMip_Linear,
          .wrapU = clamp ? lvk::SamplerWrap_Clamp : lvk::SamplerWrap_Repeat,
          .wrapV = clamp ? lvk::SamplerWrap_Clamp : lvk::SamplerWrap_Repeat,
          .wrapW = clamp ? lvk::SamplerWrap_Clamp : lvk::SamplerWrap_Repeat,
          .maxAnisotropic = static_cast<std::uint8_t>(allLinear ? 4 : 1),
          .debugName = "wyrm-render3d-material-sampler"}, &samplerResult);
      requireResult(samplerResult, "LVK create material sampler");
      if (!materialSamplers[variant].valid()) {
        throw std::runtime_error("LVK returned an invalid material sampler");
      }
    }
    for (std::uint32_t variant = 0; variant < skySamplers.size(); ++variant) {
      const bool nearestMin = (variant & 1U) != 0U;
      const bool nearestMag = (variant & 2U) != 0U;
      const bool nearestMip = (variant & 4U) != 0U;
      const bool allLinear = variant == 0U;
      skySamplers[variant] = context.createSampler({
          .minFilter = nearestMin ? lvk::SamplerFilter_Nearest : lvk::SamplerFilter_Linear,
          .magFilter = nearestMag ? lvk::SamplerFilter_Nearest : lvk::SamplerFilter_Linear,
          .mipMap = nearestMip ? lvk::SamplerMip_Nearest : lvk::SamplerMip_Linear,
          .wrapU = lvk::SamplerWrap_Repeat,
          .wrapV = lvk::SamplerWrap_Clamp,
          .wrapW = lvk::SamplerWrap_Clamp,
          .maxAnisotropic = static_cast<std::uint8_t>(allLinear ? 4 : 1),
          .debugName = "wyrm-render3d-equirectangular-sampler"}, &samplerResult);
      requireResult(samplerResult, "LVK create equirectangular sampler");
      if (!skySamplers[variant].valid()) {
        throw std::runtime_error("LVK returned an invalid equirectangular sampler");
      }
    }

    lvk::RenderPipelineDesc sceneDesc;
    sceneDesc.smVert = sceneVertex;
    sceneDesc.smFrag = sceneFragment;
    sceneDesc.color[0].format = lvk::Format_RGBA_F16;
    sceneDesc.depthFormat = lvk::Format_Z_F32;
    sceneDesc.cullMode = lvk::CullMode_None;
    configureVertexInput(sceneDesc.vertexInput);
    opaquePipelines = createRasterPipelines(sceneDesc, "wyrm-render3d-hdr-pbr");
    sceneDesc.color[0].blendEnabled = true;
    sceneDesc.color[0].srcRGBBlendFactor = lvk::BlendFactor_SrcAlpha;
    sceneDesc.color[0].dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    sceneDesc.color[0].srcAlphaBlendFactor = lvk::BlendFactor_One;
    sceneDesc.color[0].dstAlphaBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    blendPipelines = createRasterPipelines(sceneDesc, "wyrm-render3d-hdr-blend");

    lvk::RenderPipelineDesc shadowDesc;
    shadowDesc.smVert = shadowVertex;
    shadowDesc.smFrag = shadowFragment;
    shadowDesc.depthFormat = lvk::Format_Z_F32;
    shadowDesc.cullMode = lvk::CullMode_None;
    configureVertexInput(shadowDesc.vertexInput);
    shadowPipelines = createRasterPipelines(shadowDesc, "wyrm-render3d-directional-shadow");

    lvk::RenderPipelineDesc prepassDesc;
    prepassDesc.smVert = prepassVertex;
    prepassDesc.smFrag = prepassFragment;
    prepassDesc.color[0].format = lvk::Format_RGBA_F16;
    prepassDesc.depthFormat = lvk::Format_Z_F32;
    prepassDesc.cullMode = lvk::CullMode_None;
    configureVertexInput(prepassDesc.vertexInput);
    prepassPipelines = createRasterPipelines(prepassDesc, "wyrm-render3d-prepass");

    lvk::RenderPipelineDesc skyDesc;
    skyDesc.smVert = skyVertex;
    skyDesc.smFrag = skyFragment;
    skyDesc.color[0].format = lvk::Format_RGBA_F16;
    skyDesc.depthFormat = lvk::Format_Z_F32;
    skyDesc.cullMode = lvk::CullMode_None;
    skyPipeline = createPipeline(skyDesc, "LVK create HDR sky pipeline");

    lvk::RenderPipelineDesc lineDesc;
    lineDesc.smVert = debugLineVertex;
    lineDesc.smFrag = debugLineFragment;
    lineDesc.color[0].format = lvk::Format_RGBA_F16;
    lineDesc.color[0].blendEnabled = true;
    lineDesc.color[0].srcRGBBlendFactor = lvk::BlendFactor_SrcAlpha;
    lineDesc.color[0].dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    lineDesc.color[0].srcAlphaBlendFactor = lvk::BlendFactor_One;
    lineDesc.color[0].dstAlphaBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    lineDesc.depthFormat = lvk::Format_Z_F32;
    lineDesc.topology = lvk::Topology_Line;
    lineDesc.cullMode = lvk::CullMode_None;
    configureLineVertexInput(lineDesc.vertexInput);
    linePipeline = createPipeline(lineDesc, "LVK create debug line pipeline");

    aoPipeline = createAirPipeline(aoFragment, lvk::Format_R_UN8, "wyrm-render3d-ao");
    aoDenoisePipeline = createAirPipeline(aoDenoiseFragment, lvk::Format_R_UN8,
                                           "wyrm-render3d-ao-denoise");
    scatterPipeline = createAirPipeline(scatterFragment, lvk::Format_RGBA_F16, "wyrm-render3d-scatter");
    scatterCompositePipeline = createAirPipeline(scatterCompositeFragment, lvk::Format_RGBA_F16,
                                                 "wyrm-render3d-scatter-composite");

    postProcessor = std::make_unique<detail::PostProcessor>(context, detail::PostShaderFiles{
        std::span{wyrm::embedded::WYRM_RENDER3D_POST_VERTEX_SPIRV},
        std::span{wyrm::embedded::WYRM_RENDER3D_BLOOM_DOWN_SPIRV},
        std::span{wyrm::embedded::WYRM_RENDER3D_BLOOM_UP_SPIRV},
        std::span{wyrm::embedded::WYRM_RENDER3D_TONE_MAP_SPIRV},
        std::span{wyrm::embedded::WYRM_RENDER3D_FXAA_SPIRV}});

    const std::uint32_t slots = graphics::frameSlotCount(device);
    if (slots == 0) throw std::invalid_argument("Render3D requires a Device with a frame slot");
    frameSlots.resize(slots);
    for (std::uint32_t index = 0; index < slots; ++index) {
      configureFrameSlot(frameSlots[index], "wyrm-render3d-slot" + std::to_string(index) + "-");
    }
  }

  lvk::Holder<lvk::RenderPipelineHandle> createPipeline(const lvk::RenderPipelineDesc& desc,
                                                        const char* operation) {
    lvk::Result result;
    auto created = context.createRenderPipeline(desc, &result);
    requireResult(result, operation);
    if (!created.valid()) {
      throw std::runtime_error(std::string("LVK returned an invalid pipeline: ") + desc.debugName);
    }
    return created;
  }

  RasterPipelines createRasterPipelines(const lvk::RenderPipelineDesc& baseDesc,
                                         const char* debugPrefix) {
    RasterPipelines pipelines;
    const std::string prefix(debugPrefix);
    lvk::RenderPipelineDesc desc = baseDesc;
    desc.cullMode = lvk::CullMode_None;
    const std::string doubleName = prefix + "-double-sided";
    desc.debugName = doubleName.c_str();
    pipelines.doubleSided = createPipeline(desc, "LVK create double-sided pipeline");
    desc.cullMode = lvk::CullMode_Back;
    desc.frontFace = lvk::WindingMode_CCW;
    const std::string ccwName = prefix + "-single-sided-ccw";
    desc.debugName = ccwName.c_str();
    pipelines.singleSidedCCW = createPipeline(desc, "LVK create CCW single-sided pipeline");
    desc.cullMode = lvk::CullMode_Front;
    const std::string mirroredName = prefix + "-single-sided-mirrored";
    desc.debugName = mirroredName.c_str();
    pipelines.singleSidedMirrored = createPipeline(desc, "LVK create mirrored single-sided pipeline");
    return pipelines;
  }

  lvk::Holder<lvk::RenderPipelineHandle> createAirPipeline(
      lvk::Holder<lvk::ShaderModuleHandle>& fragment, lvk::Format targetFormat,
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
    input.attributes[4] = {.location = 4, .binding = 0, .format = lvk::VertexFormat_UInt4,
                           .offset = offsetof(Vertex, joints)};
    input.attributes[5] = {.location = 5, .binding = 0, .format = lvk::VertexFormat_Float4,
                           .offset = offsetof(Vertex, weights)};
  }

  static void configureLineVertexInput(lvk::VertexInput& input) {
    input.inputBindings[0].stride = sizeof(gpu::DebugLineVertex);
    input.attributes[0] = {.location = 0, .binding = 0, .format = lvk::VertexFormat_Float3,
                           .offset = offsetof(gpu::DebugLineVertex, position)};
    input.attributes[1] = {.location = 1, .binding = 0, .format = lvk::VertexFormat_Float4,
                           .offset = offsetof(gpu::DebugLineVertex, color)};
  }

  lvk::Holder<lvk::BufferHandle> createStorageBuffer(std::size_t size, const char* name) {
    lvk::Result result;
    auto buffer = context.createBuffer({.usage = lvk::BufferUsageBits_Storage,
                                        .storage = lvk::StorageType_HostVisible,
                                        .size = size,
                                        .debugName = name}, name, &result);
    requireResult(result, "LVK create Render3D storage buffer");
    if (!buffer.valid()) throw std::runtime_error(std::string("LVK returned an invalid buffer: ") + name);
    return buffer;
  }

  void ensureFrameBuffer(FrameSlot& slot) {
    if (slot.frameBuffer.valid()) return;
    slot.frameBuffer = createStorageBuffer(sizeof(FrameGpu), slot.frameBufferName.c_str());
  }

  void ensureStorageBuffer(lvk::Holder<lvk::BufferHandle>& buffer, std::size_t& capacity,
                           std::size_t required, const std::string& name) {
    if (required == 0 || required <= capacity) return;
    std::size_t newCapacity = std::max<std::size_t>(16, capacity);
    while (newCapacity < required) {
      if (newCapacity > std::numeric_limits<std::size_t>::max() / 2U) {
        throw std::invalid_argument("Render3D storage-buffer capacity overflows size_t");
      }
      newCapacity *= 2U;
    }
    if (newCapacity > maxStorageBufferRange) {
      throw std::invalid_argument(name + " exceeds maxStorageBufferRange");
    }
    buffer = createStorageBuffer(newCapacity, name.c_str());
    capacity = newCapacity;
  }

  lvk::TextureHandle ensureTarget(FrameSlot& slot, Target& target, const char* name,
                                  core::Extent2D extent, lvk::Format format) {
    if (extent.width == 0 || extent.height == 0) {
      throw std::invalid_argument(std::string("Render3D target '") + name + "' has an empty extent");
    }
    if (target.texture.valid() && target.extent.width == extent.width &&
        target.extent.height == extent.height && target.format == format) {
      return target.texture;
    }
    const VkFormat imageFormat = vkFormat(format);
    VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    if (format == lvk::Format_Z_F32) {
      features |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
      usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else {
      features |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
      usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    const std::string stage = std::string("Render3D target ") + name;
    graphics::requireImageFormat(device, imageFormat, features, usage, extent, stage);
    const std::string debugName = slot.targetNamePrefix + name;
    lvk::Result result;
    auto texture = context.createTexture({.type = lvk::TextureType_2D,
                                          .format = format,
                                          .dimensions = {extent.width, extent.height, 1},
                                          .usage = static_cast<lvk::TextureUsageFlags>(
                                              lvk::TextureUsageBits_Sampled | lvk::TextureUsageBits_Attachment),
                                          .debugName = debugName.c_str()}, debugName.c_str(), &result);
    requireResult(result, "LVK create Render3D target");
    if (!texture.valid() || context.getFormat(texture) != format) {
      throw std::runtime_error(std::string("LVK created an incompatible Render3D target: ") + name);
    }
    target.texture = std::move(texture);
    target.extent = extent;
    target.format = format;
    return target.texture;
  }

  TextureHandle createRenderTarget(core::Extent2D extent) {
    graphics::checkTransferExtent(extent);
    const VkFormat format = VK_FORMAT_R8G8B8A8_SRGB;
    const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    graphics::requireImageFormat(device, format, features, usage, extent, "Render3D render target");
    lvk::Result result;
    auto image = context.createTexture({.type = lvk::TextureType_2D,
                                        .format = lvk::Format_RGBA_SRGB8,
                                        .dimensions = {extent.width, extent.height, 1},
                                        .usage = static_cast<lvk::TextureUsageFlags>(
                                            lvk::TextureUsageBits_Sampled | lvk::TextureUsageBits_Attachment),
                                        .debugName = "wyrm-render3d-user-target"},
                                       "wyrm-render3d-user-target", &result);
    requireResult(result, "LVK create Render3D render target");
    if (!image.valid() || context.getFormat(image) != lvk::Format_RGBA_SRGB8) {
      throw std::runtime_error("LVK returned an incompatible Render3D render target");
    }
    auto target = std::make_shared<Texture>();
    target->device = &device;
    target->gpu = std::make_shared<TextureGpu>();
    target->gpu->texture = std::move(image);
    target->extent = extent;
    target->colorSpace = ImageColorSpace::SRGB;
    target->options = {.minFilter = TextureFilter::Linear,
                       .magFilter = TextureFilter::Linear,
                       .mipFilter = TextureFilter::Linear,
                       .addressMode = TextureAddressMode::ClampToEdge,
                       .generateMipmaps = false};
    target->renderTarget = true;
    return target;
  }

  void validateEnvironment(const Scene& scene) const {
    const auto& sky = scene.sky;
    const auto& light = scene.lighting.directional;
    if (!finiteVec3(sky.zenithColor) || !finiteVec3(sky.horizonColor) ||
        !finiteVec3(sky.starColor) || !finiteVec3(sky.fogColor)) {
      throw std::invalid_argument("sky colors must be finite");
    }
    const float skyRotationDeterminant = glm::determinant(sky.equirectangularRotation);
    if (!finiteVec3(sky.equirectangularTint) || glm::any(glm::lessThan(sky.equirectangularTint,
        glm::vec3(0.0f))) || !finiteMat3(sky.equirectangularRotation) ||
        !std::isfinite(skyRotationDeterminant) || std::abs(skyRotationDeterminant) < 1e-8f) {
      throw std::invalid_argument("equirectangular sky rotation and linear tint must be finite and usable");
    }
    if (sky.equirectangularTexture) {
      const TextureHandle& texture = sky.equirectangularTexture;
      if (texture->device != &device || !texture->gpu || !texture->gpu->texture.valid()) {
        throw std::invalid_argument("equirectangular sky texture must be valid and belong to the Renderer Device");
      }
    }
    if (!std::isfinite(sky.fogDensity) || !std::isfinite(sky.starDensity)) {
      throw std::invalid_argument("sky fogDensity and starDensity must be finite");
    }
    if (!finiteVec3(light.color) || !std::isfinite(light.intensity) || light.intensity < 0.0f) {
      throw std::invalid_argument("directional light color and intensity must be finite, with non-negative intensity");
    }
    (void)safeNormalize(light.direction, "directional light direction");
  }

  void validateRenderTarget(const TextureHandle& target) const {
    if (!target || target->device != &device || !target->renderTarget ||
        !target->gpu || !target->gpu->texture.valid() ||
        target->extent.width == 0 || target->extent.height == 0 ||
        context.getFormat(target->gpu->texture) != lvk::Format_RGBA_SRGB8) {
      throw std::invalid_argument("renderToTexture requires a valid render target created by this Renderer");
    }
  }

  static bool hasVisibleLitObject(const detail::PreparedDraws& prepared) {
    return std::any_of(prepared.visible.begin(), prepared.visible.end(),
        [](const detail::DrawItem& draw) {
          return !detail::materialResource(draw.material).desc.unlit;
        });
  }

  void validateRenderTargetFeedback(const TextureHandle& target, const Scene& scene,
                                    const detail::PreparedDraws& prepared,
                                    bool samplesEnvironmentTexture) const {
    const std::uint32_t targetIndex = target->gpu->texture.index();
    const auto aliasesTarget = [targetIndex](const TextureHandle& texture) {
      return texture && texture->gpu && texture->gpu->texture.valid() &&
             texture->gpu->texture.index() == targetIndex;
    };
    if (samplesEnvironmentTexture && aliasesTarget(scene.sky.equirectangularTexture)) {
      throw std::invalid_argument("renderToTexture cannot sample its output target as the environment");
    }
    for (const detail::DrawItem& draw : prepared.visible) {
      const MaterialDesc& material = detail::materialResource(draw.material).desc;
      const bool readsTarget = aliasesTarget(material.baseColorTexture) ||
          (!material.unlit && (aliasesTarget(material.metallicRoughnessTexture) ||
                               aliasesTarget(material.normalTexture) ||
                               aliasesTarget(material.emissiveTexture) ||
                               aliasesTarget(material.occlusionTexture)));
      if (readsTarget) {
        throw std::invalid_argument("renderToTexture cannot sample its output target from a material");
      }
    }
    for (const detail::DrawItem& draw : prepared.all) {
      if (draw.alphaMode == AlphaMode::Mask &&
          aliasesTarget(detail::materialResource(draw.material).desc.baseColorTexture)) {
        throw std::invalid_argument("renderToTexture cannot sample its output target from a shadow mask");
      }
    }
  }

  glm::vec3 ensureEnvironment(FrameSlot& slot, const Scene& scene) {
    const auto& light = scene.lighting.directional;
    const glm::vec3 sunDirection = -safeNormalize(light.direction, "directional light direction");
    if (!iblBaker) iblBaker = std::make_unique<detail::ibl::Baker>(device, airVertex);
    const auto shareEnvironment = [&](const std::vector<FrameSlot>& candidates) {
      for (const FrameSlot& other : candidates) {
        if (other.environment && other.environment->sunDirection == sunDirection) {
          slot.environment = other.environment;
          return true;
        }
      }
      return false;
    };
    if (shareEnvironment(frameSlots) || shareEnvironment(offscreenFrameSlots)) return sunDirection;
    // The selected slot has retired. Reuse its probe unless another frame
    // still samples it; steady motion needs at most one pair per slot.
    if (slot.environment.use_count() != 1) {
      slot.environment = std::make_shared<detail::ibl::Probe>(device);
    }
    return sunDirection;
  }

  glm::mat4 singleCascadeViewProjection(const Scene& scene) const {
    const DirectionalLight& light = scene.lighting.directional;
    const glm::vec3 direction = safeNormalize(light.direction, "directional light direction");
    if (!finiteVec3(scene.camera.target) || !std::isfinite(light.shadowExtent) || light.shadowExtent <= 0.0f ||
        !std::isfinite(light.shadowNear) || !std::isfinite(light.shadowFar) || light.shadowNear <= 0.0f ||
        light.shadowFar <= light.shadowNear) {
      throw std::invalid_argument("directional shadow camera has invalid bounds");
    }
    glm::vec3 up(0.0f, 1.0f, 0.0f);
    if (std::abs(glm::dot(direction, up)) > 0.98f) up = glm::vec3(0.0f, 0.0f, 1.0f);
    const glm::vec3 right = safeNormalize(glm::cross(direction, up), "shadow light right");
    const glm::vec3 lightUp = safeNormalize(glm::cross(right, direction), "shadow light up");
    const std::uint32_t size = checkedTextureSize(light.shadowMapSize);
    const float worldTexel = (2.0f * light.shadowExtent) / static_cast<float>(size);
    const glm::vec3 center = scene.camera.target;
    const float centerRight = std::round(glm::dot(center, right) / worldTexel) * worldTexel;
    const float centerUp = std::round(glm::dot(center, lightUp) / worldTexel) * worldTexel;
    const glm::vec3 snappedCenter = right * centerRight + lightUp * centerUp +
                                    direction * glm::dot(center, direction);
    const glm::vec3 lightPosition = snappedCenter - direction * ((light.shadowNear + light.shadowFar) * 0.5f);
    glm::mat4 projection = glm::orthoRH_ZO(-light.shadowExtent, light.shadowExtent,
        -light.shadowExtent, light.shadowExtent, light.shadowNear, light.shadowFar);
    projection[1][1] *= -1.0f;
    return projection * glm::lookAtRH(lightPosition, snappedCenter, lightUp);
  }

  Cascades cascadeData(const Scene& scene, float aspect) const {
    const DirectionalLight& light = scene.lighting.directional;
    const std::uint32_t count = light.shadowCascades;
    if (count == 0 || count > kMaxShadowCascades) {
      throw std::invalid_argument("directional shadow cascades must be between 1 and 4");
    }
    (void)checkedTextureSize(light.shadowMapSize);
    if (!std::isfinite(light.shadowExtent) || light.shadowExtent <= 0.0f ||
        !std::isfinite(light.shadowNear) || !std::isfinite(light.shadowFar) ||
        light.shadowNear <= 0.0f || light.shadowFar <= light.shadowNear) {
      throw std::invalid_argument("directional shadow camera has invalid bounds");
    }
    Cascades result;
    result.count = count;
    if (count == 1) {
      result.viewProjection[0] = singleCascadeViewProjection(scene);
      return result;
    }

    const glm::vec3 direction = safeNormalize(light.direction, "directional light direction");
    const glm::vec3 cameraForward = safeNormalize(scene.camera.target - scene.camera.position,
                                                   "camera target-position");
    const glm::vec3 cameraUp = safeNormalize(scene.camera.up, "camera up");
    const glm::vec3 cameraRight = safeNormalize(glm::cross(cameraForward, cameraUp), "camera right vector");
    const glm::vec3 correctedUp = safeNormalize(glm::cross(cameraRight, cameraForward), "camera corrected up vector");
    glm::vec3 lightReferenceUp(0.0f, 1.0f, 0.0f);
    if (std::abs(glm::dot(direction, lightReferenceUp)) > 0.98f) lightReferenceUp = glm::vec3(0, 0, 1);
    const glm::vec3 lightRight = safeNormalize(glm::cross(direction, lightReferenceUp), "shadow light right");
    const glm::vec3 lightUp = safeNormalize(glm::cross(lightRight, direction), "shadow light up");

    const float nearPlane = scene.camera.nearPlane;
    const float farPlane = scene.camera.farPlane;
    const float tanHalfFov = std::tan(scene.camera.verticalFovRadians * 0.5f);
    float previousSplit = nearPlane;
    for (std::uint32_t cascade = 0; cascade < count; ++cascade) {
      float nextSplit = farPlane;
      if (cascade + 1U < count) {
        const float ratio = static_cast<float>(cascade + 1U) / static_cast<float>(count);
        const float logarithmic = nearPlane * std::pow(farPlane / nearPlane, ratio);
        const float uniform = nearPlane + (farPlane - nearPlane) * ratio;
        nextSplit = 0.5f * (logarithmic + uniform);
        result.splits[cascade] = nextSplit;
      }
      std::array<glm::vec3, 8> corners{};
      std::size_t cornerIndex = 0;
      for (float distance : {previousSplit, nextSplit}) {
        const float halfHeight = tanHalfFov * distance;
        const float halfWidth = halfHeight * aspect;
        const glm::vec3 center = scene.camera.position + cameraForward * distance;
        for (float y : {-1.0f, 1.0f}) {
          for (float x : {-1.0f, 1.0f}) {
            corners[cornerIndex++] = center + cameraRight * (x * halfWidth) + correctedUp * (y * halfHeight);
          }
        }
      }
      glm::vec3 center(0.0f);
      for (const glm::vec3& corner : corners) center += corner;
      center /= static_cast<float>(corners.size());
      float radius = 0.0f;
      for (const glm::vec3& corner : corners) radius = std::max(radius, glm::length(corner - center));
      radius = std::max(std::ceil(radius * 16.0f) / 16.0f, 0.25f);
      const float texel = (2.0f * radius) / static_cast<float>(light.shadowMapSize);
      const float rightCenter = std::round(glm::dot(center, lightRight) / texel) * texel;
      const float upCenter = std::round(glm::dot(center, lightUp) / texel) * texel;
      const glm::vec3 snappedCenter = lightRight * rightCenter + lightUp * upCenter +
                                      direction * glm::dot(center, direction);
      // Extend toward the light as well as beyond the receiver slice: off-frustum
      // casters must remain in the cascade's depth range to cast onto visible receivers.
      const float casterDepthPadding = std::max(light.shadowFar, 10.0f);
      const float depthRange = 2.0f * radius + 2.0f * casterDepthPadding;
      const glm::vec3 lightPosition =
          snappedCenter - direction * (radius + light.shadowNear + casterDepthPadding);
      glm::mat4 projection = glm::orthoRH_ZO(-radius, radius, -radius, radius,
                                               light.shadowNear, depthRange);
      projection[1][1] *= -1.0f;
      result.viewProjection[cascade] = projection * glm::lookAtRH(lightPosition, snappedCenter, lightUp);
      previousSplit = nextSplit;
    }
    return result;
  }

  FrameGpu makeFrameData(const Scene& scene, const glm::mat4& viewProjection,
                         float aspect, const Cascades& cascades,
                         const std::array<lvk::TextureHandle, kMaxShadowCascades>& shadows,
                         core::Extent2D extent, std::uint32_t aoId, std::uint32_t depthId,
                         std::uint32_t normalId, FrameSlot& slot,
                         const RenderSettings& settings) const {
    const DirectionalLight& directional = scene.lighting.directional;
    const glm::vec3 direction = safeNormalize(directional.direction, "directional light direction");
    FrameGpu frame;
    frame.viewProjection = viewProjection;
    frame.inverseViewProjection = glm::inverse(frame.viewProjection);
    for (std::uint32_t cascade = 0; cascade < cascades.count; ++cascade) {
      frame.lightViewProjection[cascade] = cascades.viewProjection[cascade];
      frame.shadowTextureIds[cascade] = shadows[cascade].index();
    }
    frame.cascadeSplits = cascades.splits;
    frame.cascadeCount = cascades.count;
    frame.cameraPosition = glm::vec4(scene.camera.position, 1.0f);
    frame.ambientColor = glm::vec4(
        scene.lighting.ambientColor * settings.ambientFillIntensity, 1.0f);
    frame.directionalDirectionIntensity = glm::vec4(direction, directional.intensity);
    frame.directionalColor = glm::vec4(directional.color, 1.0f);
    frame.pointLightCount = static_cast<std::uint32_t>(scene.lighting.pointLights.size());
    frame.pointLightsAddress = context.gpuAddress(slot.lightBuffer);
    frame.jointMatricesAddress = context.gpuAddress(slot.jointBuffer);
    frame.linearSampler = materialSamplers[0].index();
    frame.shadowMapSize = checkedTextureSize(directional.shadowMapSize);
    const float fogDensity = std::max(scene.sky.fogDensity, 0.0f);
    frame.environmentFogDensity = glm::vec4(scene.sky.fogColor, fogDensity);
    const bool useIbl = settings.ibl && slot.environment != nullptr;
    if (useIbl) {
      frame.iblTextureIds = glm::uvec4(slot.environment->irradiance.index(),
                                      slot.environment->prefilteredSpecular.index(),
                                      iblBaker->brdfLut.index(), kNoTexture);
    }
    frame.iblParameters = glm::vec4(useIbl ? static_cast<float>(detail::ibl::Probe::mipCount) : 0.0f,
                                    settings.iblRotationRadians, settings.ambientFillIntensity,
                                    static_cast<float>(useIbl ? iblBaker->sampler.index()
                                                              : materialSamplers[0].index()));
    frame.effectFlags = glm::uvec4(static_cast<std::uint32_t>(useIbl),
        static_cast<std::uint32_t>(settings.ao), static_cast<std::uint32_t>(settings.volume),
        static_cast<std::uint32_t>(settings.bloom));
    frame.renderFlags =
        glm::uvec4(static_cast<std::uint32_t>(settings.aa),
                   static_cast<std::uint32_t>(settings.pointGlow),
                   static_cast<std::uint32_t>(settings.fog),
                   settings.toonShading ? settings.toonSteps : 0U);
    frame.outputParams = glm::vec4(settings.exposureEV, static_cast<float>(settings.toneMap), 0.0f, 0.0f);
    frame.cameraPlanes = glm::vec4(scene.camera.nearPlane, scene.camera.farPlane,
                                   static_cast<float>(extent.width), static_cast<float>(extent.height));
    frame.bloomParameters = glm::vec4(settings.bloomThreshold, settings.bloomSoftKnee,
                                      settings.bloomIntensity, 0.0f);
    frame.aoParameters = glm::vec4(settings.aoRadius, settings.aoIntensity,
                                   kAoDepthBias, kAoDenoiseStrength);
    frame.volumeParameters = glm::vec4(settings.volumeDensity, settings.volumeStart,
                                       static_cast<float>(settings.volumeSteps),
                                       settings.volumeDistance);
    frame.screenTextureIds = glm::uvec4(aoId, depthId, normalId, kNoTexture);
    for (std::uint32_t variant = 0; variant < materialSamplers.size(); ++variant) {
      frame.materialSamplers[variant] = materialSamplers[variant].index();
    }

    const glm::vec3 forward = safeNormalize(scene.camera.target - scene.camera.position,
                                            "camera target-position");
    const glm::vec3 up = safeNormalize(scene.camera.up, "camera up");
    const glm::vec3 right = safeNormalize(glm::cross(forward, up), "camera right vector");
    const glm::vec3 correctedUp = safeNormalize(glm::cross(right, forward), "camera corrected up vector");
    frame.skyRightTanHalfFov = glm::vec4(right, std::tan(scene.camera.verticalFovRadians * 0.5f));
    frame.skyUpAspect = glm::vec4(correctedUp, aspect);
    frame.skyForwardFogDensity = glm::vec4(forward, fogDensity);
    frame.skyZenithStarDensity = glm::vec4(scene.sky.zenithColor, std::clamp(scene.sky.starDensity, 0.0f, 1.0f));
    frame.skyHorizonStarScale = glm::vec4(scene.sky.horizonColor, 1.0f);
    frame.skyStarColor = glm::vec4(scene.sky.starColor, 1.0f);
    frame.skyRotation = glm::mat4(scene.sky.equirectangularRotation);
    frame.skyTint = glm::vec4(scene.sky.equirectangularTint, 1.0f);
    if (scene.sky.equirectangularTexture) {
      constexpr std::uint32_t kTextureIndexMask = (1U << 28U) - 1U;
      const TextureHandle& texture = scene.sky.equirectangularTexture;
      const std::uint32_t textureIndex = texture->gpu->texture.index();
      if (textureIndex > kTextureIndexMask) {
        throw std::runtime_error("equirectangular sky texture index exceeds the supported descriptor range");
      }
      const std::uint32_t samplerVariant = detail::textureSamplerVariant(texture->options) & 7U;
      const std::uint32_t samplerIndex = skySamplers[samplerVariant].index();
      frame.iblTextureIds.w = textureIndex;
      frame.skyTexture = glm::uvec4(
          scene.sky.showEquirectangularBackground ? textureIndex : kNoTexture,
          samplerIndex, 0U, 0U);
    }
    return frame;
  }

  static gpu::FullscreenPushConstants fullscreenPush(std::uint64_t frameAddress,
      gpu::FullscreenOp op, std::uint32_t level, glm::uvec4 sourceIds,
      core::Extent2D input, core::Extent2D output) {
    return {frameAddress, static_cast<std::uint32_t>(op), level, sourceIds,
            glm::vec4(1.0f / static_cast<float>(input.width), 1.0f / static_cast<float>(input.height),
                      1.0f / static_cast<float>(output.width), 1.0f / static_cast<float>(output.height))};
  }

  void drawAirPass(lvk::ICommandBuffer& commands, lvk::RenderPipelineHandle pipeline,
                   lvk::TextureHandle output, core::Extent2D extent,
                   std::vector<lvk::TextureHandle>& sampled,
                   const gpu::FullscreenPushConstants& push) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Clear;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = output;
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(sampled.data(), sampled.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindRenderPipeline(pipeline);
    commands.cmdPushConstants(push);
    commands.cmdDraw(3);
    commands.cmdEndRendering();
  }

  void drawPost(lvk::ICommandBuffer& commands, detail::PostPass passType,
                lvk::TextureHandle output, lvk::Format format, core::Extent2D extent,
                std::vector<lvk::TextureHandle>& sampled,
                const gpu::FullscreenPushConstants& push, bool clear = true) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = clear ? lvk::LoadOp_Clear : lvk::LoadOp_Load;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    if (clear) pass.color[0].clearColor.float32[3] = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = output;
    postProcessor->draw(commands, passType, pass, framebuffer, extent,
                        ldr::Span<lvk::TextureHandle>(sampled.data(), sampled.size()), push, format);
  }

  void drawItems(lvk::ICommandBuffer& commands, FrameSlot& slot,
                 const std::vector<detail::DrawItem>& draws, const RasterPipelines& pipelines,
                 std::uint64_t frameAddress, bool shadow, std::uint32_t cascade,
                 bool includeBlend, bool includeOpaque) {
    lvk::RenderPipelineHandle boundPipeline{};
    for (const detail::DrawItem& draw : draws) {
      const bool blend = draw.alphaMode == AlphaMode::Blend;
      if ((blend && !includeBlend) || (!blend && !includeOpaque)) continue;
      const Material& material = detail::materialResource(draw.material);
      lvk::RenderPipelineHandle pipeline;
      const bool skinned = slot.prepared.objectData[draw.objectIndex].extraTextureIds.z != 0U;
      // A blended skin can change parity per vertex, so only static objects
      // have a draw-wide winding. Single-sided skinned faces are shader-culled.
      if (material.desc.doubleSided || skinned) pipeline = pipelines.doubleSided;
      else if (draw.mirrored) pipeline = pipelines.singleSidedMirrored;
      else pipeline = pipelines.singleSidedCCW;
      if (!boundPipeline.valid() || boundPipeline.index() != pipeline.index()) {
        commands.cmdBindRenderPipeline(pipeline);
        boundPipeline = pipeline;
      }
      const Mesh& mesh = detail::meshResource(draw.mesh);
      commands.cmdBindVertexBuffer(0, mesh.vertexBuffer);
      commands.cmdBindIndexBuffer(mesh.indexBuffer, lvk::IndexFormat_UI32);
      const std::uint64_t objectAddress = context.gpuAddress(
          slot.objectBuffer, static_cast<std::size_t>(draw.objectIndex) * sizeof(ObjectGpu));
      commands.cmdPushConstants(gpu::MeshPushConstants{frameAddress, objectAddress,
                                                       shadow ? cascade : 0U, 0U});
      commands.cmdDrawIndexed(mesh.indexCount);
    }
  }

  void drawShadowPass(lvk::ICommandBuffer& commands, FrameSlot& slot,
                      lvk::TextureHandle shadowTarget, std::uint32_t cascade,
                      std::uint32_t shadowSize, std::uint64_t frameAddress) {
    lvk::RenderPass pass;
    pass.depth.loadOp = lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.depthStencil.texture = shadowTarget;
    slot.sampledImages.clear();
    addMaterialSamples(slot.sampledImages, slot.retainedTextures, slot.prepared.all,
                       MaterialSamplePass::Shadow);
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(slot.sampledImages.data(), slot.sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport({shadowSize, shadowSize}));
    commands.cmdBindScissorRect({0, 0, shadowSize, shadowSize});
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = true});
    commands.cmdSetDepthBiasEnable(true);
    commands.cmdSetDepthBias(1.25f, 1.75f, 0.0f);
    drawItems(commands, slot, slot.prepared.all, shadowPipelines, frameAddress, true, cascade, false, true);
    commands.cmdSetDepthBiasEnable(false);
    commands.cmdEndRendering();
    commands.cmdTransitionToShaderReadOnly({shadowTarget}, lvk::Stage_Frag);
  }

  void drawPrepass(lvk::ICommandBuffer& commands, FrameSlot& slot, core::Extent2D extent,
                   lvk::TextureHandle depth, lvk::TextureHandle normal,
                   std::uint64_t frameAddress) {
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
    slot.sampledImages.clear();
    addMaterialSamples(slot.sampledImages, slot.retainedTextures, slot.prepared.visible,
                       MaterialSamplePass::Prepass);
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(slot.sampledImages.data(), slot.sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commands.cmdBindDepthState({.compareOp = lvk::CompareOp_LessEqual, .isDepthWriteEnabled = true});
    drawItems(commands, slot, slot.prepared.visible, prepassPipelines, frameAddress,
              false, 0, false, true);
    commands.cmdEndRendering();
  }

  void drawSkyOpaque(lvk::ICommandBuffer& commands, FrameSlot& slot, core::Extent2D extent,
                     lvk::TextureHandle hdr, lvk::TextureHandle depth, bool depthPrepass,
                     std::uint64_t frameAddress, const std::array<lvk::TextureHandle, kMaxShadowCascades>& shadows,
                     std::uint32_t cascadeCount, lvk::TextureHandle ao,
                     const TextureHandle& skyTexture, bool skyEnabled,
                     bool sampleEnvironmentTexture) {
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Clear;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    pass.color[0].clearColor.float32[3] = 1.0f;
    pass.depth.loadOp = depthPrepass ? lvk::LoadOp_Load : lvk::LoadOp_Clear;
    pass.depth.storeOp = lvk::StoreOp_Store;
    pass.depth.clearDepth = 1.0f;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = hdr;
    framebuffer.depthStencil.texture = depth;
    slot.sampledImages.clear();
    for (std::uint32_t i = 0; i < cascadeCount; ++i) addSampled(slot.sampledImages, shadows[i]);
    if (ao.valid()) addSampled(slot.sampledImages, ao);
    addMaterialSamples(slot.sampledImages, slot.retainedTextures, slot.prepared.visible,
                       MaterialSamplePass::Shading);
    if (slot.environment) {
      addSampled(slot.sampledImages, slot.environment->irradiance);
      addSampled(slot.sampledImages, slot.environment->prefilteredSpecular);
      addSampled(slot.sampledImages, iblBaker->brdfLut);
    }
    if (sampleEnvironmentTexture) {
      addTextureSample(slot.sampledImages, slot.retainedTextures, skyTexture);
    }
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(slot.sampledImages.data(), slot.sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    if (skyEnabled) {
      commands.cmdBindRenderPipeline(skyPipeline);
      commands.cmdBindDepthState({.compareOp = lvk::CompareOp_AlwaysPass, .isDepthWriteEnabled = false});
      commands.cmdPushConstants(gpu::SkyPushConstants{frameAddress});
      commands.cmdDraw(3);
    }
    commands.cmdBindDepthState({.compareOp = depthPrepass ? lvk::CompareOp_LessEqual : lvk::CompareOp_Less,
                                .isDepthWriteEnabled = !depthPrepass});
    drawItems(commands, slot, slot.prepared.visible, opaquePipelines, frameAddress,
              false, 0, false, true);
    commands.cmdEndRendering();
  }

  void drawBlendAndLines(lvk::ICommandBuffer& commands, FrameSlot& slot,
                         lvk::TextureHandle hdr, lvk::TextureHandle depth,
                         core::Extent2D extent, std::uint64_t frameAddress,
                         const std::array<lvk::TextureHandle, kMaxShadowCascades>& shadows,
                         std::uint32_t cascadeCount, lvk::TextureHandle ao,
                         const TextureHandle& skyTexture, bool sampleEnvironmentTexture) {
    const bool hasBlend = std::any_of(slot.prepared.visible.begin(), slot.prepared.visible.end(),
        [](const detail::DrawItem& draw) { return draw.alphaMode == AlphaMode::Blend; });
    const bool hasLines = slot.debugLines.tested.vertexCount != 0 || slot.debugLines.overlay.vertexCount != 0;
    if (!hasBlend && !hasLines) return;
    lvk::RenderPass pass;
    pass.color[0].loadOp = lvk::LoadOp_Load;
    pass.color[0].storeOp = lvk::StoreOp_Store;
    pass.depth.loadOp = lvk::LoadOp_Load;
    pass.depth.storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = hdr;
    framebuffer.depthStencil.texture = depth;
    slot.sampledImages.clear();
    for (std::uint32_t i = 0; i < cascadeCount; ++i) addSampled(slot.sampledImages, shadows[i]);
    if (ao.valid()) addSampled(slot.sampledImages, ao);
    addMaterialSamples(slot.sampledImages, slot.retainedTextures, slot.prepared.visible,
                       MaterialSamplePass::Shading);
    if (slot.environment) {
      addSampled(slot.sampledImages, slot.environment->irradiance);
      addSampled(slot.sampledImages, slot.environment->prefilteredSpecular);
      addSampled(slot.sampledImages, iblBaker->brdfLut);
    }
    if (sampleEnvironmentTexture) {
      addTextureSample(slot.sampledImages, slot.retainedTextures, skyTexture);
    }
    const lvk::Dependencies dependencies{
        .sampledImages = ldr::Span<lvk::TextureHandle>(slot.sampledImages.data(), slot.sampledImages.size())};
    commands.cmdBeginRendering(pass, framebuffer, dependencies);
    commands.cmdBindViewport(viewport(extent));
    commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
    if (hasBlend) {
      commands.cmdBindDepthState({.compareOp = lvk::CompareOp_Less, .isDepthWriteEnabled = false});
      drawItems(commands, slot, slot.prepared.visible, blendPipelines, frameAddress,
                false, 0, true, false);
    }
    if (hasLines) {
      detail::drawDebugLines(commands, slot.debugLines, linePipeline, frameAddress, DebugLineDepth::Test);
      detail::drawDebugLines(commands, slot.debugLines, linePipeline, frameAddress, DebugLineDepth::Overlay);
    }
    commands.cmdEndRendering();
  }

  void renderFrame(const Scene& scene, const RenderSettings& settings,
                   const TextureHandle& outputTexture = {}) {
    validateEnvironment(scene);
    if (outputTexture) validateRenderTarget(outputTexture);
    std::uint32_t slotIndex;
    FrameSlot* selectedSlot;
    if (outputTexture) {
      ensureOffscreenFrameSlots();
      slotIndex = offscreenFrameCursor;
      graphics::beginOffscreenSlot(device, slotIndex);
      offscreenFrameCursor = (offscreenFrameCursor + 1U) %
          static_cast<std::uint32_t>(offscreenFrameSlots.size());
      selectedSlot = &offscreenFrameSlots.at(slotIndex);
    } else {
      slotIndex = graphics::beginFrame(device);
      selectedSlot = &frameSlots.at(slotIndex);
    }
    FrameSlot& slot = *selectedSlot;
    slot.retainedTextures.clear();
    const core::Extent2D extent = outputTexture ? outputTexture->extent : graphics::frameSlotExtent(device);
    if (outputTexture) slot.retainedTextures.push_back(outputTexture->gpu);
    const float aspect = safeAspect(extent);
    const glm::mat4 viewProjection = scene.camera.projection(aspect) * scene.camera.view();
    detail::prepareDraws(scene, device, viewProjection, slot.prepared);
    const bool samplesEnvironmentTexture = scene.sky.equirectangularTexture &&
        ((scene.sky.enabled && scene.sky.showEquirectangularBackground) ||
         (settings.ibl && hasVisibleLitObject(slot.prepared)));
    if (outputTexture) {
      validateRenderTargetFeedback(outputTexture, scene, slot.prepared, samplesEnvironmentTexture);
    }
    detail::uploadDebugLines(context, scene.debugLines, slot.debugLines);
    const bool hasVisibleUnlitOpaque = settings.volume &&
        std::any_of(slot.prepared.visible.begin(), slot.prepared.visible.end(),
            [](const detail::DrawItem& draw) {
              return draw.alphaMode != AlphaMode::Blend &&
                     detail::materialResource(draw.material).desc.unlit;
            });
    const bool depthPrepass = settings.ao || hasVisibleUnlitOpaque;
    const std::size_t maxDraws = std::max(slot.prepared.all.size(), slot.prepared.visible.size());
    if (maxDraws > (std::numeric_limits<std::size_t>::max() - 16U) / 5U) {
      throw std::invalid_argument("scene has too many material textures for Render3D dependencies");
    }
    slot.sampledImages.reserve(std::max<std::size_t>(32U, maxDraws * 5U + 16U));
    slot.retainedTextures.reserve(maxDraws * 5U);
    constexpr std::size_t sizeLimit = std::numeric_limits<std::size_t>::max();
    if (slot.prepared.objectData.size() > sizeLimit / sizeof(ObjectGpu) ||
        slot.prepared.jointMatrices.size() > sizeLimit / sizeof(glm::mat4) ||
        scene.lighting.pointLights.size() > sizeLimit / sizeof(gpu::PointLightData) ||
        scene.lighting.pointLights.size() > maxStorageBufferRange / sizeof(gpu::PointLightData) ||
        scene.lighting.pointLights.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::invalid_argument("scene GPU storage exceeds Render3D device limits");
    }

    ensureFrameBuffer(slot);
    ensureStorageBuffer(slot.objectBuffer, slot.objectCapacity,
        slot.prepared.objectData.size() * sizeof(ObjectGpu),
        slot.objectBufferName);
    ensureStorageBuffer(slot.jointBuffer, slot.jointCapacity,
        std::max<std::size_t>(sizeof(glm::mat4),
                              slot.prepared.jointMatrices.size() * sizeof(glm::mat4)),
        slot.jointBufferName);
    slot.pointLightData.resize(scene.lighting.pointLights.size());
    const std::size_t lightBytes = slot.pointLightData.size() * sizeof(gpu::PointLightData);
    ensureStorageBuffer(slot.lightBuffer, slot.lightCapacity,
        std::max<std::size_t>(sizeof(gpu::PointLightData), lightBytes),
        slot.lightBufferName);
    if (!slot.prepared.objectData.empty()) {
      requireResult(context.upload(slot.objectBuffer, slot.prepared.objectData.data(),
                                   slot.prepared.objectData.size() * sizeof(ObjectGpu)),
                    "LVK upload object data");
    }
    if (!slot.prepared.jointMatrices.empty()) {
      requireResult(context.upload(slot.jointBuffer, slot.prepared.jointMatrices.data(),
                                   slot.prepared.jointMatrices.size() * sizeof(glm::mat4)),
                    "LVK upload joint palette");
    } else {
      const glm::mat4 safeJointMatrix(1.0f);
      requireResult(context.upload(slot.jointBuffer, &safeJointMatrix, sizeof(safeJointMatrix)),
                    "LVK initialize empty joint palette");
    }
    if (!slot.pointLightData.empty()) {
      // Filled below after validating the complete light list.
      for (std::size_t i = 0; i < scene.lighting.pointLights.size(); ++i) {
        const PointLight& light = scene.lighting.pointLights[i];
        if (!finiteVec3(light.position) || !finiteVec3(light.color) || !std::isfinite(light.intensity) ||
            !std::isfinite(light.range) || light.range <= 0.0f || !std::isfinite(light.glowRadius) ||
            light.glowRadius < 0.0f) {
          throw std::invalid_argument("point light values must be finite, with positive range and non-negative glow radius");
        }
        slot.pointLightData[i] = {glm::vec4(light.position, light.range),
                                  glm::vec4(light.color, light.intensity),
                                  glm::vec4(light.glowRadius, 0.0f, 0.0f, 0.0f)};
      }
      requireResult(context.upload(slot.lightBuffer, slot.pointLightData.data(), lightBytes),
                    "LVK upload point-light data");
    } else {
      const gpu::PointLightData safePointLight{};
      requireResult(context.upload(slot.lightBuffer, &safePointLight, sizeof(safePointLight)),
                    "LVK initialize empty point-light storage");
    }

    glm::vec3 sunDirection{};
    if (settings.ibl) {
      sunDirection = ensureEnvironment(slot, scene);
    } else {
      slot.environment.reset();
    }

    const Cascades cascades = cascadeData(scene, aspect);
    const std::uint32_t shadowSize = checkedTextureSize(scene.lighting.directional.shadowMapSize);
    std::array<lvk::TextureHandle, kMaxShadowCascades> shadows{};
    constexpr std::array<const char*, kMaxShadowCascades> shadowNames{
        "Shadow.0", "Shadow.1", "Shadow.2", "Shadow.3"};
    for (std::uint32_t i = 0; i < cascades.count; ++i) {
      shadows[i] = ensureTarget(slot, slot.shadows[i], shadowNames[i],
                                {shadowSize, shadowSize}, lvk::Format_Z_F32);
    }
    const lvk::TextureHandle depth = ensureTarget(slot, slot.depth, "Scene.Depth",
                                                  extent, lvk::Format_Z_F32);
    const lvk::TextureHandle hdr = ensureTarget(slot, slot.hdr, "Scene.HDR",
                                                extent, lvk::Format_RGBA_F16);
    lvk::TextureHandle normal{};
    lvk::TextureHandle aoRaw{};
    lvk::TextureHandle ao{};
    const core::Extent2D halfExtent{extent.width / 2U + extent.width % 2U,
                                    extent.height / 2U + extent.height % 2U};
    if (depthPrepass) {
      normal = ensureTarget(slot, slot.normal, "Prepass.Normal", extent, lvk::Format_RGBA_F16);
    }
    if (settings.ao) {
      aoRaw = ensureTarget(slot, slot.aoRaw, "AO.Raw", halfExtent, lvk::Format_R_UN8);
      ao = ensureTarget(slot, slot.ao, "AO", extent, lvk::Format_R_UN8);
    }
    lvk::TextureHandle scatter{};
    lvk::TextureHandle scatteredHdr{};
    if (settings.volume) {
      scatter = ensureTarget(slot, slot.scatter, "Scatter", halfExtent, lvk::Format_RGBA_F16);
      scatteredHdr = ensureTarget(slot, slot.scatteredHdr, "Scattered.HDR",
                                  extent, lvk::Format_RGBA_F16);
    }
    constexpr std::array<const char*, 6> bloomDownNames{
        "Bloom.Down.0", "Bloom.Down.1", "Bloom.Down.2",
        "Bloom.Down.3", "Bloom.Down.4", "Bloom.Down.5"};
    constexpr std::array<const char*, 6> bloomUpNames{
        "Bloom.Up.0", "Bloom.Up.1", "Bloom.Up.2",
        "Bloom.Up.3", "Bloom.Up.4", "Bloom.Up.5"};
    std::size_t bloomLevelCount = 0;
    if (settings.bloom) {
      core::Extent2D bloomExtent = halfExtent;
      while (bloomLevelCount < slot.bloomDown.size()) {
        (void)ensureTarget(slot, slot.bloomDown[bloomLevelCount], bloomDownNames[bloomLevelCount],
                           bloomExtent, lvk::Format_RGBA_F16);
        ++bloomLevelCount;
        if (bloomExtent.width == 1 && bloomExtent.height == 1) break;
        bloomExtent = {bloomExtent.width / 2U + bloomExtent.width % 2U,
                       bloomExtent.height / 2U + bloomExtent.height % 2U};
      }
      for (std::size_t level = bloomLevelCount; level > 1; --level) {
        const std::size_t targetLevel = level - 2U;
        (void)ensureTarget(slot, slot.bloomUp[targetLevel], bloomUpNames[targetLevel],
                           slot.bloomDown[targetLevel].extent, lvk::Format_RGBA_F16);
      }
    }
    const lvk::TextureHandle finalTarget = outputTexture
        ? outputTexture->gpu->texture : graphics::colorTarget(device);
    const lvk::Format outputFormat = outputTexture ? lvk::Format_RGBA_SRGB8 : lvk::Format_RGBA_UN8;
    const lvk::Format toneFormat = settings.aa ? lvk::Format_RGBA_UN8 : outputFormat;
    const lvk::TextureHandle toneTarget = settings.aa
        ? ensureTarget(slot, slot.toneMapped, "Post.ToneMapped", extent, toneFormat) : finalTarget;
    const std::uint32_t aoId = settings.ao ? ao.index() : kNoTexture;
    FrameGpu frame = makeFrameData(scene, viewProjection, aspect, cascades, shadows, extent, aoId,
                                    depth.index(), depthPrepass ? normal.index() : kNoTexture,
                                    slot, settings);
    frame.outputParams.z = outputTexture ? 1.0f : 0.0f;
    requireResult(context.upload(slot.frameBuffer, &frame, sizeof(frame)), "LVK upload frame-slot data");

    lvk::ICommandBuffer& commands = context.acquireCommandBuffer();
    // The scene passes list the whole probe as sampled, so LVK transitions
    // it only after all mip writes. No host wait or partially baked frame.
    if (slot.environment) iblBaker->record(commands, *slot.environment, sunDirection);
    const std::uint64_t frameAddress = context.gpuAddress(slot.frameBuffer);
    for (std::uint32_t cascade = 0; cascade < cascades.count; ++cascade) {
      drawShadowPass(commands, slot, shadows[cascade], cascade, shadowSize, frameAddress);
    }

    if (depthPrepass) {
      drawPrepass(commands, slot, extent, depth, normal, frameAddress);
    }
    if (settings.ao) {
      slot.sampledImages = {depth, normal};
      const auto aoPush = fullscreenPush(frameAddress, gpu::FullscreenOp::AO, 0,
          glm::uvec4(depth.index(), normal.index(), kNoTexture, kNoTexture), extent, halfExtent);
      drawAirPass(commands, aoPipeline, aoRaw, halfExtent, slot.sampledImages, aoPush);
      slot.sampledImages = {aoRaw, depth, normal};
      const auto denoisePush = fullscreenPush(frameAddress, gpu::FullscreenOp::AODenoise, 0,
          glm::uvec4(aoRaw.index(), depth.index(), normal.index(), kNoTexture), halfExtent, extent);
      drawAirPass(commands, aoDenoisePipeline, ao, extent, slot.sampledImages, denoisePush);
    }

    drawSkyOpaque(commands, slot, extent, hdr, depth, depthPrepass, frameAddress,
                  shadows, cascades.count, ao, scene.sky.equirectangularTexture,
                  scene.sky.enabled, samplesEnvironmentTexture);

    lvk::TextureHandle resolvedHdr = hdr;
    if (settings.volume) {
      slot.sampledImages = {depth};
      for (std::uint32_t i = 0; i < cascades.count; ++i) addSampled(slot.sampledImages, shadows[i]);
      const auto scatterPush = fullscreenPush(frameAddress, gpu::FullscreenOp::Scatter, 0,
          glm::uvec4(depth.index(), shadows[0].index(), shadows[1].valid() ? shadows[1].index() : kNoTexture,
                     shadows[2].valid() ? shadows[2].index() : kNoTexture), extent, halfExtent);
      drawAirPass(commands, scatterPipeline, scatter, halfExtent, slot.sampledImages, scatterPush);
      slot.sampledImages = {hdr, scatter, depth};
      if (depthPrepass) addSampled(slot.sampledImages, normal);
      const auto compositePush = fullscreenPush(frameAddress, gpu::FullscreenOp::ScatterComposite, 0,
          glm::uvec4(hdr.index(), scatter.index(), depth.index(),
                     depthPrepass ? normal.index() : kNoTexture), extent, extent);
      drawAirPass(commands, scatterCompositePipeline, scatteredHdr, extent,
                  slot.sampledImages, compositePush);
      resolvedHdr = scatteredHdr;
    }

    drawBlendAndLines(commands, slot, resolvedHdr, depth, extent, frameAddress,
                      shadows, cascades.count, ao, scene.sky.equirectangularTexture,
                      samplesEnvironmentTexture);

    lvk::TextureHandle bloomOutput{};
    if (settings.bloom) {
      lvk::TextureHandle previous = resolvedHdr;
      core::Extent2D previousExtent = extent;
      for (std::size_t level = 0; level < bloomLevelCount; ++level) {
        const lvk::TextureHandle output = slot.bloomDown[level].texture;
        const core::Extent2D outputExtent = slot.bloomDown[level].extent;
        slot.sampledImages = {previous};
        const auto push = fullscreenPush(frameAddress, gpu::FullscreenOp::BloomDown,
            static_cast<std::uint32_t>(level),
            glm::uvec4(previous.index(), kNoTexture, kNoTexture, kNoTexture),
            previousExtent, outputExtent);
        drawPost(commands, detail::PostPass::BloomDown, output, lvk::Format_RGBA_F16,
                 outputExtent, slot.sampledImages, push);
        previous = output;
        previousExtent = outputExtent;
      }
      bloomOutput = slot.bloomDown[bloomLevelCount - 1U].texture;
      if (bloomLevelCount > 1) {
        lvk::TextureHandle accumulated = slot.bloomDown[bloomLevelCount - 1U].texture;
        for (std::size_t level = bloomLevelCount - 1U; level > 0; --level) {
          const std::size_t targetLevel = level - 1U;
          const lvk::TextureHandle output = slot.bloomUp[targetLevel].texture;
          slot.sampledImages = {accumulated, slot.bloomDown[targetLevel].texture};
          const auto push = fullscreenPush(frameAddress, gpu::FullscreenOp::BloomUp,
              static_cast<std::uint32_t>(targetLevel),
              glm::uvec4(accumulated.index(), slot.bloomDown[targetLevel].texture.index(),
                         kNoTexture, kNoTexture),
              slot.bloomDown[level].extent, slot.bloomDown[targetLevel].extent);
          drawPost(commands, detail::PostPass::BloomUp, output, lvk::Format_RGBA_F16,
                   slot.bloomDown[targetLevel].extent, slot.sampledImages, push);
          accumulated = output;
        }
        bloomOutput = accumulated;
      }
    }

    slot.sampledImages.clear();
    addSampled(slot.sampledImages, resolvedHdr);
    if (settings.bloom) addSampled(slot.sampledImages, bloomOutput);
    const glm::uvec4 toneSources{resolvedHdr.index(), settings.bloom ? bloomOutput.index() : kNoTexture,
                                 kNoTexture, kNoTexture};
    const auto tonePush = fullscreenPush(frameAddress, gpu::FullscreenOp::ToneMap, 0,
                                         toneSources, extent, extent);
    drawPost(commands, detail::PostPass::ToneMap, toneTarget, toneFormat,
             extent, slot.sampledImages, tonePush);

    if (settings.aa) {
      slot.sampledImages = {toneTarget};
      const auto fxaaPush = fullscreenPush(frameAddress, gpu::FullscreenOp::FXAA, 0,
          glm::uvec4(toneTarget.index(), kNoTexture, kNoTexture, kNoTexture), extent, extent);
      drawPost(commands, detail::PostPass::FXAA, finalTarget, outputFormat,
               extent, slot.sampledImages, fxaaPush);
    }

    if (outputTexture) {
      (void)graphics::submitOffscreen(device, commands, slotIndex);
    } else {
      (void)graphics::submit(device, commands);
    }
  }

  graphics::Device& device;
  lvk::IContext& context;
  std::size_t maxStorageBufferRange = 0;
  lvk::Holder<lvk::ShaderModuleHandle> sceneVertex;
  lvk::Holder<lvk::ShaderModuleHandle> sceneFragment;
  lvk::Holder<lvk::ShaderModuleHandle> shadowVertex;
  lvk::Holder<lvk::ShaderModuleHandle> shadowFragment;
  lvk::Holder<lvk::ShaderModuleHandle> prepassVertex;
  lvk::Holder<lvk::ShaderModuleHandle> prepassFragment;
  lvk::Holder<lvk::ShaderModuleHandle> skyVertex;
  lvk::Holder<lvk::ShaderModuleHandle> skyFragment;
  lvk::Holder<lvk::ShaderModuleHandle> airVertex;
  lvk::Holder<lvk::ShaderModuleHandle> aoFragment;
  lvk::Holder<lvk::ShaderModuleHandle> aoDenoiseFragment;
  lvk::Holder<lvk::ShaderModuleHandle> scatterFragment;
  lvk::Holder<lvk::ShaderModuleHandle> scatterCompositeFragment;
  lvk::Holder<lvk::ShaderModuleHandle> debugLineVertex;
  lvk::Holder<lvk::ShaderModuleHandle> debugLineFragment;
  RasterPipelines opaquePipelines;
  RasterPipelines blendPipelines;
  RasterPipelines shadowPipelines;
  RasterPipelines prepassPipelines;
  lvk::Holder<lvk::RenderPipelineHandle> skyPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> linePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> aoDenoisePipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterPipeline;
  lvk::Holder<lvk::RenderPipelineHandle> scatterCompositePipeline;
  std::unique_ptr<detail::PostProcessor> postProcessor;
  std::array<lvk::Holder<lvk::SamplerHandle>, 16> materialSamplers;
  std::array<lvk::Holder<lvk::SamplerHandle>, 8> skySamplers;
  std::vector<FrameSlot> frameSlots;
  std::vector<FrameSlot> offscreenFrameSlots;
  std::uint32_t offscreenFrameCursor = 0;
  std::unique_ptr<detail::ibl::Baker> iblBaker;
  RenderSettings renderSettings{};
};

Renderer::Renderer(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {}
Renderer::~Renderer() = default;

MeshHandle Renderer::createMesh(const MeshData& data) {
  return detail::createMesh(impl_->context, impl_->device, data);
}

MaterialHandle Renderer::createMaterial(const MaterialDesc& desc) {
  return detail::createMaterial(impl_->device, desc);
}

TextureHandle Renderer::createTexture(const ImageData& data, TextureOptions options) {
  return detail::createTexture(impl_->context, impl_->device, data, options);
}

TextureHandle Renderer::createTexture(const std::filesystem::path& path, ImageColorSpace colorSpace,
                                      TextureOptions options) {
  return detail::createTexture(impl_->context, impl_->device, path, colorSpace, options);
}

TextureHandle Renderer::createRenderTarget(core::Extent2D extent) {
  return impl_->createRenderTarget(extent);
}

void Renderer::updateTexture(const TextureHandle& texture, std::span<const std::uint8_t> rgba8) {
  detail::updateTexture(impl_->context, impl_->device, texture, rgba8);
}

void Renderer::renderFrame(const wyrm::Scene& scene) {
  impl_->renderFrame(scene, impl_->renderSettings);
}

void Renderer::renderFrame(const wyrm::Scene& scene, const RenderSettings& settings) {
  validateSettings(settings);
  impl_->renderFrame(scene, settings);
}

void Renderer::renderToTexture(const wyrm::Scene& scene, const TextureHandle& target) {
  if (!target) throw std::invalid_argument("renderToTexture requires a non-null render target");
  impl_->renderFrame(scene, impl_->renderSettings, target);
}

void Renderer::renderToTexture(const wyrm::Scene& scene, const TextureHandle& target,
                               const RenderSettings& settings) {
  if (!target) throw std::invalid_argument("renderToTexture requires a non-null render target");
  validateSettings(settings);
  impl_->renderFrame(scene, settings, target);
}

void Renderer::setSettings(const RenderSettings& settings) {
  validateSettings(settings);
  impl_->renderSettings = settings;
}

const RenderSettings& Renderer::settings() const noexcept {
  return impl_->renderSettings;
}

}  // namespace wyrm::render3d
