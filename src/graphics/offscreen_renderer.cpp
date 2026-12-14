#include <wyrm/graphics/offscreen_renderer.hpp>

#include "device_access.hpp"
#include "png_writer.hpp"
#include "shader_loader.hpp"

#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::graphics {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

struct OffscreenRenderer::Impl final {
  explicit Impl(const OffscreenConfig& config)
      : device({.extent = config.extent, .enableValidation = config.enableValidation}),
        ctx(context(device)),
        pixels(device.pixels()) {
    lvk::Result result;
    const auto vertex = loadShaderSpirv(config.vertexSpirvPath);
    const auto fragment = loadShaderSpirv(config.fragmentSpirvPath);
    vertexShader = ctx.createShaderModule(
        lvk::ShaderModuleDesc(vertex.data(), vertex.size() * sizeof(std::uint32_t), lvk::Stage_Vert, "wyrm-triangle-vertex"), &result);
    requireResult(result, "LVK create vertex shader module");
    fragmentShader = ctx.createShaderModule(
        lvk::ShaderModuleDesc(fragment.data(), fragment.size() * sizeof(std::uint32_t), lvk::Stage_Frag, "wyrm-triangle-fragment"), &result);
    requireResult(result, "LVK create fragment shader module");

    lvk::RenderPipelineDesc pipelineDesc;
    pipelineDesc.smVert = vertexShader;
    pipelineDesc.smFrag = fragmentShader;
    pipelineDesc.color[0].format = lvk::Format_RGBA_UN8;
    pipelineDesc.cullMode = lvk::CullMode_None;
    pipeline = ctx.createRenderPipeline(pipelineDesc, &result);
    requireResult(result, "LVK create render pipeline");
    if (!pipeline.valid()) {
      throw std::runtime_error("LVK createRenderPipeline returned an invalid pipeline");
    }
  }

  void draw(core::Extent2D extent) {
    lvk::RenderPass renderPass;
    renderPass.color[0].loadOp = lvk::LoadOp_Clear;
    renderPass.color[0].storeOp = lvk::StoreOp_Store;
    renderPass.color[0].clearColor.float32[0] = 0.04f;
    renderPass.color[0].clearColor.float32[1] = 0.08f;
    renderPass.color[0].clearColor.float32[2] = 0.12f;
    renderPass.color[0].clearColor.float32[3] = 1.0f;

    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = colorTarget(device);

    lvk::ICommandBuffer& commandBuffer = ctx.acquireCommandBuffer();
    commandBuffer.cmdBeginRendering(renderPass, framebuffer);
    commandBuffer.cmdBindViewport({0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    commandBuffer.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commandBuffer.cmdBindRenderPipeline(pipeline);
    commandBuffer.cmdDraw(3);
    commandBuffer.cmdEndRendering();

    ctx.submit(commandBuffer);
    pixels = device.pixels();
    rendered = true;
  }

  Device device;
  lvk::IContext& ctx;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::RenderPipelineHandle> pipeline;
  std::span<const Pixel> pixels;
  bool rendered = false;
};

OffscreenRenderer::OffscreenRenderer(OffscreenConfig config) : config_(std::move(config)) {
  static_assert(sizeof(Pixel) == 4);
  if (config_.extent.empty()) {
    throw std::invalid_argument("offscreen extent must be non-zero");
  }
  if (config_.extent.width > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
      config_.extent.height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
    throw std::invalid_argument("offscreen extent exceeds supported range");
  }
  if (config_.vertexSpirvPath.empty() || config_.fragmentSpirvPath.empty()) {
    throw std::invalid_argument("vertex and fragment SPIR-V paths must be set");
  }
  impl_ = std::make_unique<Impl>(config_);
}

OffscreenRenderer::~OffscreenRenderer() = default;

void OffscreenRenderer::render() {
  impl_->draw(config_.extent);
}

void OffscreenRenderer::savePng(const std::filesystem::path& path) const {
  if (!impl_->rendered) {
    throw std::logic_error("render must complete before saving a screenshot");
  }
  detail::writePng(path, config_.extent, impl_->pixels);
}

core::Extent2D OffscreenRenderer::extent() const noexcept {
  return config_.extent;
}

std::span<const Pixel> OffscreenRenderer::pixels() const noexcept {
  return impl_->pixels;
}

Pixel OffscreenRenderer::pixelAt(std::uint32_t x, std::uint32_t y) const {
  if (x >= config_.extent.width || y >= config_.extent.height) {
    throw std::out_of_range("pixel coordinates are outside the offscreen image");
  }
  return impl_->pixels[static_cast<std::size_t>(y) * config_.extent.width + x];
}

}  // namespace wyrm::graphics
