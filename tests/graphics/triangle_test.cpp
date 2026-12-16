#include <wyrm/graphics/device.hpp>

#include "graphics/device_access.hpp"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using wyrm::graphics::Pixel;

constexpr char kVertexShader[] = R"glsl(
#version 450
void main() {
  const vec2 positions[3] = vec2[3](
      vec2(-0.8, -0.8),
      vec2( 0.8, -0.8),
      vec2( 0.0,  0.8));
  gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
}
)glsl";

constexpr char kFragmentShader[] = R"glsl(
#version 450
layout(location = 0) out vec4 color;
void main() {
  color = vec4(0.95, 0.2, 0.1, 1.0);
}
)glsl";

bool nearByte(std::uint8_t value, int expected) {
  const int difference = static_cast<int>(value) - expected;
  return difference >= -3 && difference <= 3;
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

std::vector<Pixel> renderTriangle(bool validation) {
  constexpr wyrm::core::Extent2D extent{64, 64};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
  lvk::IContext& context = wyrm::graphics::context(device);

  lvk::Result result;
  auto vertexShader = context.createShaderModule(
      lvk::ShaderModuleDesc(kVertexShader, lvk::Stage_Vert, "wyrm-test-triangle-vertex"), &result);
  if (!result.isOk() || !vertexShader.valid()) {
    throw std::runtime_error(std::string("LVK create triangle vertex shader: ") + result.message);
  }
  auto fragmentShader = context.createShaderModule(
      lvk::ShaderModuleDesc(kFragmentShader, lvk::Stage_Frag, "wyrm-test-triangle-fragment"), &result);
  if (!result.isOk() || !fragmentShader.valid()) {
    throw std::runtime_error(std::string("LVK create triangle fragment shader: ") + result.message);
  }

  lvk::RenderPipelineDesc pipelineDesc;
  pipelineDesc.smVert = vertexShader;
  pipelineDesc.smFrag = fragmentShader;
  pipelineDesc.color[0].format = lvk::Format_RGBA_UN8;
  pipelineDesc.cullMode = lvk::CullMode_None;
  auto pipeline = context.createRenderPipeline(pipelineDesc, &result);
  if (!result.isOk() || !pipeline.valid()) {
    throw std::runtime_error(std::string("LVK create triangle render pipeline: ") + result.message);
  }

  lvk::RenderPass renderPass;
  renderPass.color[0].loadOp = lvk::LoadOp_Clear;
  renderPass.color[0].storeOp = lvk::StoreOp_Store;
  renderPass.color[0].clearColor.float32[0] = 0.04f;
  renderPass.color[0].clearColor.float32[1] = 0.08f;
  renderPass.color[0].clearColor.float32[2] = 0.12f;
  renderPass.color[0].clearColor.float32[3] = 1.0f;

  lvk::Framebuffer framebuffer;
  framebuffer.color[0].texture = wyrm::graphics::colorTarget(device);
  lvk::ICommandBuffer& commandBuffer = context.acquireCommandBuffer();
  commandBuffer.cmdBeginRendering(renderPass, framebuffer);
  commandBuffer.cmdBindViewport(
      {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
  commandBuffer.cmdBindScissorRect({0, 0, extent.width, extent.height});
  commandBuffer.cmdBindRenderPipeline(pipeline);
  commandBuffer.cmdDraw(3);
  commandBuffer.cmdEndRendering();
  context.submit(commandBuffer);

  const auto pixels = device.pixels();
  require(pixels.size() == static_cast<std::size_t>(extent.width) * extent.height,
          "triangle rendering must return one pixel per target texel");
  const Pixel foreground = pixels[(extent.height / 2) * extent.width + extent.width / 2];
  const Pixel background = pixels[2 * extent.width + 2];
  require(foreground.r >= 230 && foreground.g >= 45 && foreground.g <= 65 &&
              foreground.b >= 15 && foreground.b <= 40 && foreground.a >= 250,
          "triangle center pixel must retain its expected foreground color");
  require(nearByte(background.r, 10) && nearByte(background.g, 20) &&
              nearByte(background.b, 31) && background.a >= 250,
          "off-triangle pixel must retain its expected opaque clear color");
  return {pixels.begin(), pixels.end()};
}

}  // namespace

int main(int argc, char** argv) {
  try {
    bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
    validation = true;
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--validation") {
      validation = true;
    } else if (argc > 1) {
      throw std::invalid_argument("usage: wyrm_graphics_triangle_test [--validation]");
    }

    const std::vector<Pixel> first = renderTriangle(validation);
    require(first == renderTriangle(validation),
            "triangle rendering must remain byte-identical after Device context recreation");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Graphics triangle: " << error.what() << '\n';
    return 1;
  }
}
