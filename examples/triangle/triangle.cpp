#include "triangle.hpp"

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"

#include <stdexcept>
#include <string>

#ifndef WYRM_VERTEX_SPIRV_HEADER
#error WYRM_VERTEX_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_FRAGMENT_SPIRV_HEADER
#error WYRM_FRAGMENT_SPIRV_HEADER must be provided by CMake
#endif

#include WYRM_VERTEX_SPIRV_HEADER
#include WYRM_FRAGMENT_SPIRV_HEADER

namespace wyrm::examples {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

struct TriangleRenderer::Impl final {
  explicit Impl(graphics::Device& device) : device(device), ctx(graphics::context(device)) {
    vertexShader =
        graphics::createShaderModule(ctx, wyrm::embedded::WYRM_VERTEX_SPIRV, lvk::Stage_Vert,
                                     "wyrm-triangle-vertex");
    fragmentShader =
        graphics::createShaderModule(ctx, wyrm::embedded::WYRM_FRAGMENT_SPIRV, lvk::Stage_Frag,
                                     "wyrm-triangle-fragment");

    lvk::Result result;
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

  void render() {
    const core::Extent2D extent = device.extent();
    lvk::RenderPass renderPass;
    renderPass.color[0].loadOp = lvk::LoadOp_Clear;
    renderPass.color[0].storeOp = lvk::StoreOp_Store;
    renderPass.color[0].clearColor.float32[0] = 0.04f;
    renderPass.color[0].clearColor.float32[1] = 0.08f;
    renderPass.color[0].clearColor.float32[2] = 0.12f;
    renderPass.color[0].clearColor.float32[3] = 1.0f;

    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = graphics::colorTarget(device);

    lvk::ICommandBuffer& commandBuffer = ctx.acquireCommandBuffer();
    commandBuffer.cmdBeginRendering(renderPass, framebuffer);
    commandBuffer.cmdBindViewport(
        {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    commandBuffer.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commandBuffer.cmdBindRenderPipeline(pipeline);
    commandBuffer.cmdDraw(3);
    commandBuffer.cmdEndRendering();

    ctx.submit(commandBuffer);
    (void)device.pixels();
  }

  graphics::Device& device;
  lvk::IContext& ctx;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::RenderPipelineHandle> pipeline;
};

TriangleRenderer::TriangleRenderer(graphics::Device& device) {
  impl_ = std::make_unique<Impl>(device);
}

TriangleRenderer::~TriangleRenderer() = default;

void TriangleRenderer::render() {
  impl_->render();
}

}  // namespace wyrm::examples
