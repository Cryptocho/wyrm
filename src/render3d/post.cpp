#include "post.hpp"

#include "graphics/shader_loader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wyrm::render3d::detail {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

lvk::Holder<lvk::ShaderModuleHandle> loadShader(lvk::IContext& context,
                                                  const std::filesystem::path& path,
                                                  lvk::ShaderStage stage,
                                                  const char* name) {
  const std::vector<std::uint32_t> code = graphics::loadShaderSpirv(path);
  lvk::Result result;
  auto shader = context.createShaderModule(
      lvk::ShaderModuleDesc(code.data(), code.size() * sizeof(std::uint32_t), stage, name), &result);
  requireResult(result, "LVK create post shader module");
  if (!shader.valid()) {
    throw std::runtime_error(std::string("LVK returned an invalid post shader module: ") + name);
  }
  return shader;
}

std::size_t passIndex(PostPass pass) {
  const auto index = static_cast<std::size_t>(pass);
  if (index >= 4) {
    throw std::invalid_argument("invalid Render3D post pass");
  }
  return index;
}

const char* passName(PostPass pass) {
  switch (pass) {
    case PostPass::BloomDown: return "bloom-down";
    case PostPass::BloomUp: return "bloom-up";
    case PostPass::ToneMap: return "tone-map";
    case PostPass::FXAA: return "fxaa";
  }
  throw std::invalid_argument("invalid Render3D post pass");
}

}  // namespace

struct PostProcessor::Impl final {
  Impl(lvk::IContext& renderContext, const PostShaderFiles& shaders)
      : context(renderContext),
        vertex(loadShader(context, shaders.vertex, lvk::Stage_Vert, "wyrm-post-vertex")),
        fragments{
            loadShader(context, shaders.bloomDown, lvk::Stage_Frag, "wyrm-post-bloom-down"),
            loadShader(context, shaders.bloomUp, lvk::Stage_Frag, "wyrm-post-bloom-up"),
            loadShader(context, shaders.toneMap, lvk::Stage_Frag, "wyrm-post-tone-map"),
            loadShader(context, shaders.fxaa, lvk::Stage_Frag, "wyrm-post-fxaa")} {
    constexpr std::array<lvk::Format, 2> formats{lvk::Format_RGBA_F16, lvk::Format_RGBA_UN8};
    for (std::size_t index = 0; index < 4; ++index) {
      const auto pass = static_cast<PostPass>(index);
      for (const lvk::Format format : formats) {
        (void)pipeline(pass, format);
      }
    }
  }

  lvk::RenderPipelineHandle pipeline(PostPass pass, lvk::Format outputFormat) {
    const std::size_t index = passIndex(pass);
    if (outputFormat == lvk::Format_Invalid) {
      throw std::invalid_argument("Render3D post pipeline requires a valid color format");
    }
    const std::uint16_t key = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(index) * 256u + static_cast<std::uint8_t>(outputFormat));
    if (const auto found = pipelines.find(key); found != pipelines.end()) {
      return found->second;
    }

    lvk::RenderPipelineDesc desc;
    desc.smVert = vertex;
    desc.smFrag = fragments[index];
    desc.color[0].format = outputFormat;
    desc.cullMode = lvk::CullMode_None;
    const std::string name = std::string("wyrm-post-") + passName(pass);
    desc.debugName = name.c_str();

    lvk::Result result;
    auto created = context.createRenderPipeline(desc, &result);
    requireResult(result, "LVK create post pipeline");
    if (!created.valid()) {
      throw std::runtime_error(std::string("LVK returned an invalid post pipeline: ") + name);
    }
    const auto [inserted, wasInserted] = pipelines.emplace(key, std::move(created));
    (void)wasInserted;
    return inserted->second;
  }

  lvk::IContext& context;
  lvk::Holder<lvk::ShaderModuleHandle> vertex;
  std::array<lvk::Holder<lvk::ShaderModuleHandle>, 4> fragments;
  std::unordered_map<std::uint16_t, lvk::Holder<lvk::RenderPipelineHandle>> pipelines;
};

PostProcessor::PostProcessor(lvk::IContext& context, PostShaderFiles shaders)
    : impl_(std::make_unique<Impl>(context, shaders)) {}
PostProcessor::~PostProcessor() = default;
PostProcessor::PostProcessor(PostProcessor&&) noexcept = default;
PostProcessor& PostProcessor::operator=(PostProcessor&&) noexcept = default;

void PostProcessor::draw(lvk::ICommandBuffer& commands, PostPass pass,
                         const lvk::RenderPass& renderPass, const lvk::Framebuffer& framebuffer,
                         core::Extent2D extent, ldr::Span<lvk::TextureHandle> sampledImages,
                         const gpu::FullscreenPushConstants& push, lvk::Format outputFormat) {
  if (extent.width == 0 || extent.height == 0) {
    throw std::invalid_argument("Render3D post pass requires a non-zero extent");
  }
  if (sampledImages.empty()) {
    throw std::invalid_argument("Render3D post pass requires sampled-image dependencies");
  }
  if (outputFormat != lvk::Format_RGBA_F16 && outputFormat != lvk::Format_RGBA_UN8) {
    throw std::invalid_argument("Render3D post pass output format was not prewarmed");
  }
  const lvk::RenderPipelineHandle pipeline = impl_->pipeline(pass, outputFormat);
  gpu::FullscreenPushConstants constants = push;
  constants.op = static_cast<std::uint32_t>(pass);

  commands.cmdBeginRendering(renderPass, framebuffer, {.sampledImages = sampledImages});
  const float width = static_cast<float>(extent.width);
  const float height = static_cast<float>(extent.height);
  commands.cmdBindViewport({0.0f, height, width, -height, 0.0f, 1.0f});
  commands.cmdBindScissorRect({0, 0, extent.width, extent.height});
  commands.cmdBindRenderPipeline(pipeline);
  commands.cmdPushConstants(constants);
  commands.cmdDraw(3);
  commands.cmdEndRendering();
}

}  // namespace wyrm::render3d::detail
