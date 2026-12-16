#include "ibl.hpp"

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>

#include WYRM_RENDER3D_IBL_BRDF_SPIRV_HEADER
#include WYRM_RENDER3D_IBL_PROBE_SPIRV_HEADER

namespace wyrm::render3d::detail::ibl {
namespace {

constexpr core::Extent2D kBrdfSize{128, 128};
constexpr core::Extent2D kIrradianceSize{32, 16};
constexpr core::Extent2D kSpecularSize{256, 128};

lvk::Holder<lvk::TextureHandle> createTarget(graphics::Device& device, core::Extent2D extent,
                                             const char* name, std::uint32_t levels = 1) {
  graphics::requireImageFormat(device, VK_FORMAT_R16G16B16A16_SFLOAT,
      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
          VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent, name);
  lvk::Result result;
  auto texture = graphics::context(device).createTexture({
      .type = lvk::TextureType_2D,
      .format = lvk::Format_RGBA_F16,
      .dimensions = {extent.width, extent.height, 1},
      .usage = lvk::TextureUsageBits_Sampled | lvk::TextureUsageBits_Attachment,
      .numMipLevels = levels,
      .debugName = name}, name, &result);
  if (!result.isOk() || !texture.valid()) {
    throw std::runtime_error(std::string("IBL target creation failed for ") + name + ": " + result.message);
  }
  return texture;
}

struct BakePush final {
  glm::vec4 sunDirectionAlpha;
  glm::vec2 texelSize;
  std::uint32_t diffuse;
};
static_assert(offsetof(BakePush, texelSize) == 16 && offsetof(BakePush, diffuse) == 24);

void draw(lvk::ICommandBuffer& commands, lvk::RenderPipelineHandle pipeline,
          lvk::TextureHandle target, core::Extent2D extent, std::uint8_t level,
          glm::vec3 sunDirection, float alpha, bool diffuse) {
  lvk::RenderPass pass;
  pass.color[0].loadOp = lvk::LoadOp_DontCare;
  pass.color[0].level = level;
  lvk::Framebuffer framebuffer;
  framebuffer.color[0].texture = target;
  // LVK sets viewport and scissor to the selected mip. SV_Position gives
  // texel centers in storage order, including the lat-long south pole row.
  commands.cmdBeginRendering(pass, framebuffer);
  commands.cmdBindRenderPipeline(pipeline);
  commands.cmdPushConstants(BakePush{glm::vec4(sunDirection, alpha),
      {1.0f / (extent.width >> level), 1.0f / (extent.height >> level)}, diffuse});
  commands.cmdDraw(3);
  commands.cmdEndRendering();
}

}  // namespace

Probe::Probe(graphics::Device& device)
    : irradiance(createTarget(device, kIrradianceSize, "wyrm-ibl-irradiance")),
      prefilteredSpecular(createTarget(device, kSpecularSize, "wyrm-ibl-ggx", mipCount)) {}

Baker::Baker(graphics::Device& device, lvk::ShaderModuleHandle fullscreenVertex)
    : brdfLut(createTarget(device, kBrdfSize, "wyrm-ibl-brdf")) {
  auto& context = graphics::context(device);
  lvk::Result result;
  sampler = context.createSampler({
      .minFilter = lvk::SamplerFilter_Linear,
      .magFilter = lvk::SamplerFilter_Linear,
      .mipMap = lvk::SamplerMip_Linear,
      .wrapU = lvk::SamplerWrap_Repeat,
      .wrapV = lvk::SamplerWrap_Clamp,
      .wrapW = lvk::SamplerWrap_Clamp,
      .maxAnisotropic = 1,
      .debugName = "wyrm-ibl-latlong"}, &result);
  if (!result.isOk() || !sampler.valid()) {
    throw std::runtime_error(std::string("IBL sampler creation failed: ") + result.message);
  }

  const auto makePipeline = [&](lvk::ShaderModuleHandle fragment, const char* name) {
    lvk::RenderPipelineDesc desc;
    desc.smVert = fullscreenVertex;
    desc.smFrag = fragment;
    desc.color[0].format = lvk::Format_RGBA_F16;
    desc.cullMode = lvk::CullMode_None;
    desc.debugName = name;
    auto pipeline = context.createRenderPipeline(desc, &result);
    if (!result.isOk() || !pipeline.valid()) {
      throw std::runtime_error(std::string("IBL pipeline creation failed for ") + name + ": " + result.message);
    }
    return pipeline;
  };
  brdfFragment_ = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_IBL_BRDF_SPIRV},
                                                lvk::Stage_Frag, "wyrm-ibl-brdf-fragment");
  probeFragment_ = graphics::createShaderModule(context, std::span{wyrm::embedded::WYRM_RENDER3D_IBL_PROBE_SPIRV},
                                                 lvk::Stage_Frag, "wyrm-ibl-probe-fragment");
  brdfPipeline_ = makePipeline(brdfFragment_, "wyrm-ibl-brdf");
  probePipeline_ = makePipeline(probeFragment_, "wyrm-ibl-probe");
}

void Baker::record(lvk::ICommandBuffer& commands, Probe& probe, glm::vec3 sunDirection) {
  if (!brdfReady_) {
    draw(commands, brdfPipeline_, brdfLut, kBrdfSize, 0, glm::vec3(0.0f), 0.0f, false);
    brdfReady_ = true;
  }
  if (probe.sunDirection == sunDirection) return;
  draw(commands, probePipeline_, probe.irradiance, kIrradianceSize, 0, sunDirection, 0.0f, true);
  for (std::uint8_t level = 0; level < Probe::mipCount; ++level) {
    // Match the GGX alpha = roughness^2 spacing used for LOD in pbr.slang.
    const float alpha = static_cast<float>((1u << level) - 1u) / ((1u << (Probe::mipCount - 1u)) - 1u);
    draw(commands, probePipeline_, probe.prefilteredSpecular, kSpecularSize, level, sunDirection, alpha, false);
  }
  probe.sunDirection = sunDirection;
}

}  // namespace wyrm::render3d::detail::ibl
