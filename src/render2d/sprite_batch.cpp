#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "texture_impl.hpp"

#ifndef WYRM_RENDER2D_VERTEX_SPIRV_FILE
#error WYRM_RENDER2D_VERTEX_SPIRV_FILE must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_FRAGMENT_SPIRV_FILE
#error WYRM_RENDER2D_FRAGMENT_SPIRV_FILE must be provided by CMake
#endif

namespace wyrm::render2d {
namespace {

struct Vertex final {
  float x;
  float y;
  float u;
  float v;
  float r;
  float g;
  float b;
  float a;
};

struct PushConstants final {
  std::uint32_t textureId;
  std::uint32_t samplerId;
  float extentWidth;
  float extentHeight;
};

struct DrawItem final {
  Texture* texture;
  Rect destination;
  Rect source;
  Color tint;
};

struct DrawRun final {
  Texture* texture;
  std::uint32_t firstVertex;
  std::uint32_t vertexCount;
};

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

bool isFiniteRect(const Rect& rect) {
  return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) && std::isfinite(rect.height);
}

bool isFiniteColor(const Color& color) {
  return std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) && std::isfinite(color.a);
}

void validateDraw(const Texture& texture, Rect destination, Rect source, Color tint) {
  if (!isFiniteRect(destination) || destination.width <= 0.0f || destination.height <= 0.0f) {
    throw std::invalid_argument("sprite destination must have finite coordinates and positive dimensions");
  }
  if (!isFiniteRect(source) || source.x < 0.0f || source.y < 0.0f || source.width <= 0.0f || source.height <= 0.0f) {
    throw std::invalid_argument("sprite atlas source rectangle must have finite coordinates and positive dimensions");
  }
  const core::Extent2D extent = texture.extent();
  if (source.x + source.width > static_cast<float>(extent.width) ||
      source.y + source.height > static_cast<float>(extent.height)) {
    throw std::out_of_range("sprite atlas source rectangle lies outside its texture");
  }
  if (!isFiniteColor(tint) || tint.r < 0.0f || tint.r > 1.0f || tint.g < 0.0f || tint.g > 1.0f || tint.b < 0.0f ||
      tint.b > 1.0f || tint.a < 0.0f || tint.a > 1.0f) {
    throw std::invalid_argument("sprite tint channels must be finite values in the range [0, 1]");
  }
}

void appendQuad(std::vector<Vertex>& vertices, const DrawItem& item) {
  const core::Extent2D textureExtent = item.texture->extent();
  const float u0 = item.source.x / static_cast<float>(textureExtent.width);
  const float v0 = item.source.y / static_cast<float>(textureExtent.height);
  const float u1 = (item.source.x + item.source.width) / static_cast<float>(textureExtent.width);
  const float v1 = (item.source.y + item.source.height) / static_cast<float>(textureExtent.height);
  const float x0 = item.destination.x;
  const float y0 = item.destination.y;
  const float x1 = x0 + item.destination.width;
  const float y1 = y0 + item.destination.height;
  const Color& tint = item.tint;

  const auto vertex = [&vertices, &tint](float x, float y, float u, float v) {
    vertices.push_back({x, y, u, v, tint.r, tint.g, tint.b, tint.a});
  };
  vertex(x0, y0, u0, v0);
  vertex(x1, y0, u1, v0);
  vertex(x1, y1, u1, v1);
  vertex(x1, y1, u1, v1);
  vertex(x0, y1, u0, v1);
  vertex(x0, y0, u0, v0);
}

}  // namespace

struct SpriteBatch::Impl final {
  explicit Impl(graphics::Device& renderDevice, const std::filesystem::path& vertexSpirvPath,
                const std::filesystem::path& fragmentSpirvPath)
      : device(renderDevice), context(&graphics::context(renderDevice)) {
    const std::vector<std::uint32_t> vertexCode = graphics::loadShaderSpirv(vertexSpirvPath);
    const std::vector<std::uint32_t> fragmentCode = graphics::loadShaderSpirv(fragmentSpirvPath);

    lvk::ShaderModuleDesc vertexDesc(vertexCode.data(), vertexCode.size() * sizeof(std::uint32_t), lvk::Stage_Vert,
                                     "wyrm-render2d-vertex");
    vertexShader = context->createShaderModule(vertexDesc, &result);
    requireResult(result, "LVK create sprite vertex shader");
    if (!vertexShader.valid()) {
      throw std::runtime_error("LVK createShaderModule returned an invalid sprite vertex shader");
    }

    lvk::ShaderModuleDesc fragmentDesc(fragmentCode.data(), fragmentCode.size() * sizeof(std::uint32_t),
                                       lvk::Stage_Frag, "wyrm-render2d-fragment");
    fragmentShader = context->createShaderModule(fragmentDesc, &result);
    requireResult(result, "LVK create sprite fragment shader");
    if (!fragmentShader.valid()) {
      throw std::runtime_error("LVK createShaderModule returned an invalid sprite fragment shader");
    }

    lvk::SamplerStateDesc samplerDesc;
    samplerDesc.minFilter = lvk::SamplerFilter_Nearest;
    samplerDesc.magFilter = lvk::SamplerFilter_Nearest;
    samplerDesc.mipMap = lvk::SamplerMip_Disabled;
    samplerDesc.wrapU = lvk::SamplerWrap_Clamp;
    samplerDesc.wrapV = lvk::SamplerWrap_Clamp;
    sampler = context->createSampler(samplerDesc, &result);
    requireResult(result, "LVK create sprite sampler");
    if (!sampler.valid()) {
      throw std::runtime_error("LVK createSampler returned an invalid sprite sampler");
    }

    lvk::RenderPipelineDesc pipelineDesc;
    pipelineDesc.smVert = vertexShader;
    pipelineDesc.smFrag = fragmentShader;
    pipelineDesc.color[0].format = graphics::kDeviceColorFormat;
    pipelineDesc.color[0].blendEnabled = true;
    pipelineDesc.color[0].srcRGBBlendFactor = lvk::BlendFactor_One;
    pipelineDesc.color[0].dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    pipelineDesc.color[0].srcAlphaBlendFactor = lvk::BlendFactor_One;
    pipelineDesc.color[0].dstAlphaBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
    pipelineDesc.cullMode = lvk::CullMode_None;
    pipelineDesc.vertexInput.inputBindings[0] = {
        .stride = static_cast<std::uint32_t>(sizeof(Vertex)),
        .inputRate = lvk::VertexInputRate_Vertex,
    };
    pipelineDesc.vertexInput.attributes[0] = {
        .location = 0,
        .binding = 0,
        .format = lvk::VertexFormat_Float2,
        .offset = offsetof(Vertex, x),
    };
    pipelineDesc.vertexInput.attributes[1] = {
        .location = 1,
        .binding = 0,
        .format = lvk::VertexFormat_Float2,
        .offset = offsetof(Vertex, u),
    };
    pipelineDesc.vertexInput.attributes[2] = {
        .location = 2,
        .binding = 0,
        .format = lvk::VertexFormat_Float4,
        .offset = offsetof(Vertex, r),
    };
    pipelineDesc.debugName = "wyrm-render2d-sprite-pipeline";
    pipeline = context->createRenderPipeline(pipelineDesc, &result);
    requireResult(result, "LVK create sprite pipeline");
    if (!pipeline.valid()) {
      throw std::runtime_error("LVK createRenderPipeline returned an invalid sprite pipeline");
    }
  }

  graphics::Device& device;
  lvk::IContext* context;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::SamplerHandle> sampler;
  lvk::Holder<lvk::RenderPipelineHandle> pipeline;
  lvk::Holder<lvk::BufferHandle> vertexBuffer;
  std::size_t vertexBufferCapacity = 0;
  std::vector<DrawItem> draws;
  bool recording = false;
  lvk::Result result;
};

SpriteBatch::SpriteBatch(graphics::Device& device)
    : SpriteBatch(device, WYRM_RENDER2D_VERTEX_SPIRV_FILE, WYRM_RENDER2D_FRAGMENT_SPIRV_FILE) {}

SpriteBatch::SpriteBatch(graphics::Device& device, const std::filesystem::path& vertexSpirvPath,
                         const std::filesystem::path& fragmentSpirvPath) {
  if (vertexSpirvPath.empty() || fragmentSpirvPath.empty()) {
    throw std::invalid_argument("sprite vertex and fragment SPIR-V paths must be set");
  }
  impl_ = std::make_unique<Impl>(device, vertexSpirvPath, fragmentSpirvPath);
}

SpriteBatch::~SpriteBatch() = default;

void SpriteBatch::begin() {
  if (impl_->recording) {
    throw std::logic_error("sprite batch begin called before the previous batch was flushed");
  }
  impl_->draws.clear();
  impl_->recording = true;
}

void SpriteBatch::draw(Texture& texture, Rect destination, Rect source, Color tint) {
  if (!impl_->recording) {
    throw std::logic_error("sprite batch draw requires begin()");
  }
  if (!texture.impl_ || !texture.impl_->texture.valid()) {
    throw std::invalid_argument("sprite texture has no live LVK resource");
  }
  if (texture.impl_->context != impl_->context) {
    throw std::invalid_argument("sprite texture and batch must use the same graphics Device");
  }
  validateDraw(texture, destination, source, tint);
  impl_->draws.push_back({&texture, destination, source, tint});
}

void SpriteBatch::draw(Texture& texture, Rect destination) {
  const core::Extent2D textureExtent = texture.extent();
  draw(texture, destination,
       {0.0f, 0.0f, static_cast<float>(textureExtent.width), static_cast<float>(textureExtent.height)});
}

void SpriteBatch::flush() {
  if (!impl_->recording) {
    throw std::logic_error("sprite batch flush requires begin()");
  }
  impl_->recording = false;
  std::vector<DrawItem> draws = std::move(impl_->draws);
  impl_->draws.clear();
  if (draws.empty()) {
    return;
  }

  const core::Extent2D targetExtent = impl_->device.extent();
  if (targetExtent.empty()) {
    throw std::logic_error("cannot draw sprites to a zero-sized Device target");
  }
  if (draws.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max() / 6U)) {
    throw std::length_error("sprite batch exceeds the LVK draw vertex limit");
  }

  std::vector<Vertex> vertices;
  vertices.reserve(draws.size() * 6U);
  std::vector<DrawRun> runs;
  runs.reserve(draws.size());
  for (const DrawItem& item : draws) {
    const std::uint32_t firstVertex = static_cast<std::uint32_t>(vertices.size());
    appendQuad(vertices, item);
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(vertices.size()) - firstVertex;
    if (!runs.empty() && runs.back().texture == item.texture) {
      runs.back().vertexCount += vertexCount;
    } else {
      runs.push_back({item.texture, firstVertex, vertexCount});
    }
  }

  const std::size_t byteCount = vertices.size() * sizeof(Vertex);
  if (byteCount > impl_->vertexBufferCapacity) {
    const std::size_t capacity = std::max(byteCount, std::size_t{4096});
    lvk::BufferDesc bufferDesc;
    bufferDesc.usage = lvk::BufferUsageBits_Vertex;
    bufferDesc.storage = lvk::StorageType_HostVisible;
    bufferDesc.size = capacity;
    bufferDesc.debugName = "wyrm-render2d-vertices";
    lvk::Holder<lvk::BufferHandle> newVertexBuffer =
        impl_->context->createBuffer(bufferDesc, bufferDesc.debugName, &impl_->result);
    requireResult(impl_->result, "LVK create sprite vertex buffer");
    if (!newVertexBuffer.valid()) {
      throw std::runtime_error("LVK createBuffer returned an invalid sprite vertex buffer");
    }
    impl_->vertexBuffer = std::move(newVertexBuffer);
    impl_->vertexBufferCapacity = capacity;
  }

  std::uint8_t* mapped = impl_->context->getMappedPtr(impl_->vertexBuffer);
  if (!mapped) {
    throw std::runtime_error("LVK sprite vertex buffer is not host mapped");
  }
  std::memcpy(mapped, vertices.data(), byteCount);
  impl_->context->flushMappedMemory(impl_->vertexBuffer, 0, byteCount);

  std::vector<lvk::TextureHandle> sampledTextures;
  sampledTextures.reserve(runs.size());
  for (const DrawRun& run : runs) {
    const lvk::TextureHandle handle = run.texture->impl_->texture;
    if (std::find(sampledTextures.begin(), sampledTextures.end(), handle) == sampledTextures.end()) {
      sampledTextures.push_back(handle);
    }
  }

  lvk::RenderPass renderPass;
  renderPass.color[0].loadOp = lvk::LoadOp_Load;
  renderPass.color[0].storeOp = lvk::StoreOp_Store;
  lvk::Framebuffer framebuffer;
  framebuffer.color[0].texture = graphics::colorTarget(impl_->device);

  lvk::ICommandBuffer& commandBuffer = impl_->context->acquireCommandBuffer();
  const lvk::Dependencies dependencies{.sampledImages = {sampledTextures.data(), sampledTextures.size()}};
  commandBuffer.cmdBeginRendering(renderPass, framebuffer, dependencies);
  commandBuffer.cmdBindViewport(
      {0.0f, 0.0f, static_cast<float>(targetExtent.width), static_cast<float>(targetExtent.height), 0.0f, 1.0f});
  commandBuffer.cmdBindScissorRect({0, 0, targetExtent.width, targetExtent.height});
  commandBuffer.cmdBindRenderPipeline(impl_->pipeline);
  commandBuffer.cmdBindVertexBuffer(0, impl_->vertexBuffer);
  for (const DrawRun& run : runs) {
    const PushConstants pushConstants{
        .textureId = run.texture->impl_->texture.index(),
        .samplerId = impl_->sampler.index(),
        .extentWidth = static_cast<float>(targetExtent.width),
        .extentHeight = static_cast<float>(targetExtent.height),
    };
    commandBuffer.cmdPushConstants(pushConstants);
    commandBuffer.cmdDraw(run.vertexCount, 1, run.firstVertex);
  }
  commandBuffer.cmdEndRendering();
  const lvk::SubmitHandle submitted = impl_->context->submit(commandBuffer, {});
  impl_->context->wait(submitted);
}

}  // namespace wyrm::render2d
