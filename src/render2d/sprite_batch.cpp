#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "texture_impl.hpp"

#ifndef WYRM_RENDER2D_VERTEX_SPIRV_HEADER
#error WYRM_RENDER2D_VERTEX_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_FRAGMENT_SPIRV_HEADER
#error WYRM_RENDER2D_FRAGMENT_SPIRV_HEADER must be provided by CMake
#endif

#include WYRM_RENDER2D_VERTEX_SPIRV_HEADER
#include WYRM_RENDER2D_FRAGMENT_SPIRV_HEADER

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

struct BufferPair final {
  lvk::Holder<lvk::BufferHandle> vertices;
  lvk::Holder<lvk::BufferHandle> indices;
  std::size_t vertexCapacity = 0;
  std::size_t indexCapacity = 0;
};

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

bool isFiniteRect(const Rect& rect) {
  return std::isfinite(rect.x) && std::isfinite(rect.y) && std::isfinite(rect.width) &&
         std::isfinite(rect.height);
}

bool isFiniteColor(const Color& color) {
  return std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) &&
         std::isfinite(color.a);
}

bool isValidTint(const Color& tint) {
  return isFiniteColor(tint) && tint.r >= 0.0f && tint.r <= 1.0f && tint.g >= 0.0f &&
         tint.g <= 1.0f && tint.b >= 0.0f && tint.b <= 1.0f && tint.a >= 0.0f &&
         tint.a <= 1.0f;
}

void validateRectangle(Rect rectangle, const char* name) {
  if (!isFiniteRect(rectangle) || rectangle.width <= 0.0f || rectangle.height <= 0.0f) {
    throw std::invalid_argument(std::string(name) +
                                " must have finite coordinates and positive dimensions");
  }
}

bool sameRect(const Rect& lhs, const Rect& rhs) {
  return lhs.x == rhs.x && lhs.y == rhs.y && lhs.width == rhs.width && lhs.height == rhs.height;
}

Rect intersect(Rect lhs, Rect rhs) {
  const double left = std::max(static_cast<double>(lhs.x), static_cast<double>(rhs.x));
  const double top = std::max(static_cast<double>(lhs.y), static_cast<double>(rhs.y));
  const double right = std::min(static_cast<double>(lhs.x) + lhs.width,
                                static_cast<double>(rhs.x) + rhs.width);
  const double bottom = std::min(static_cast<double>(lhs.y) + lhs.height,
                                 static_cast<double>(rhs.y) + rhs.height);
  if (right <= left || bottom <= top) {
    return {static_cast<float>(left), static_cast<float>(top), 0.0f, 0.0f};
  }
  return {static_cast<float>(left), static_cast<float>(top), static_cast<float>(right - left),
          static_cast<float>(bottom - top)};
}

std::size_t grownCapacity(std::size_t oldCapacity, std::size_t required) {
  if (required <= oldCapacity) {
    return oldCapacity;
  }
  std::size_t capacity = std::max(oldCapacity, std::size_t{4096});
  while (capacity < required) {
    if (capacity > std::numeric_limits<std::size_t>::max() / 2U) {
      return required;
    }
    capacity *= 2U;
  }
  return capacity;
}

}  // namespace

struct SpriteBatch::Impl final {
  struct DrawRun final {
    std::shared_ptr<Texture::Impl> texture;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    Rect clip{};
  };

  struct FrameSlot final {
    std::uint64_t serial = std::numeric_limits<std::uint64_t>::max();
    lvk::SubmitHandle pending{};
    std::size_t nextBufferPair = 0;
    std::vector<BufferPair> bufferPairs;
    std::vector<std::shared_ptr<Texture::Impl>> retainedTextures;
  };

  explicit Impl(graphics::Device& renderDevice, std::span<const std::uint32_t> vertexCode,
                std::span<const std::uint32_t> fragmentCode)
      : device(renderDevice), context(&graphics::context(renderDevice)),
        frameSlots(graphics::frameSlotCount(renderDevice)) {
    if (frameSlots.empty()) {
      throw std::invalid_argument("SpriteBatch requires a Device with at least one frame slot");
    }
    vertexShader = graphics::createShaderModule(*context, vertexCode, lvk::Stage_Vert,
                                                "wyrm-render2d-vertex");
    fragmentShader = graphics::createShaderModule(*context, fragmentCode, lvk::Stage_Frag,
                                                  "wyrm-render2d-fragment");

    nearestSampler = createSampler(lvk::SamplerFilter_Nearest, "wyrm-render2d-nearest-sampler");
    linearSampler = createSampler(lvk::SamplerFilter_Linear, "wyrm-render2d-linear-sampler");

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

    const std::array<graphics::Pixel, 1> whitePixel{{{255, 255, 255, 255}}};
    whiteTexture = std::make_unique<Texture>(device, core::Extent2D{1, 1}, whitePixel,
                                             TextureFilter::Nearest);
  }

  ~Impl() {
    for (FrameSlot& slot : frameSlots) {
      if (!slot.pending.empty()) {
        context->wait(slot.pending);
        slot.pending = {};
      }
      slot.retainedTextures.clear();
    }
  }

  lvk::Holder<lvk::SamplerHandle> createSampler(lvk::SamplerFilter filter, const char* name) {
    lvk::SamplerStateDesc desc;
    desc.minFilter = filter;
    desc.magFilter = filter;
    desc.mipMap = lvk::SamplerMip_Disabled;
    desc.wrapU = lvk::SamplerWrap_Clamp;
    desc.wrapV = lvk::SamplerWrap_Clamp;
    lvk::Holder<lvk::SamplerHandle> sampler = context->createSampler(desc, &result);
    requireResult(result, "LVK create sprite sampler");
    if (!sampler.valid()) {
      throw std::runtime_error(std::string("LVK createSampler returned an invalid sampler: ") + name);
    }
    return sampler;
  }

  void validateRecording() const {
    if (!recording) {
      throw std::logic_error("sprite batch operation requires begin()");
    }
  }

  void begin(const Camera2D* camera) {
    if (recording) {
      throw std::logic_error("sprite batch begin called before the previous batch was flushed");
    }
    const std::uint32_t selectedSlot = graphics::frameSlot(device);
    if (selectedSlot >= frameSlots.size()) {
      throw std::out_of_range("graphics frame slot index changed after SpriteBatch construction");
    }
    activeFrameSerial = graphics::frameSerial(device);
    activeFrameSlot = selectedSlot;
    beginFrameSlot(frameSlots[activeFrameSlot], activeFrameSerial);

    const core::Extent2D extent = graphics::frameSlotExtent(device);
    if (extent.empty()) {
      throw std::logic_error("cannot begin a sprite batch for a zero-sized Device target");
    }
    vertices.clear();
    indices.clear();
    runs.clear();
    clips.clear();
    clips.push_back({0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height)});

    cameraEnabled = camera != nullptr;
    if (camera) {
      // Reuse Camera2D's public validation and make sure the supplied viewport is valid.
      (void)camera->worldToScreen(camera->position, extent);
      cameraPosition = camera->position;
      cameraOrigin = camera->origin;
      cameraZoom = camera->zoom;
      cameraCos = std::cos(camera->rotationRadians);
      cameraSin = std::sin(camera->rotationRadians);
    }
    recording = true;
  }

  [[nodiscard]] Rect currentClip() const {
    if (clips.empty()) {
      throw std::logic_error("sprite clip stack is empty");
    }
    return clips.back();
  }

  [[nodiscard]] glm::vec2 toScreen(glm::vec2 point) const {
    if (!cameraEnabled) {
      return point;
    }
    const glm::vec2 relative = point - cameraPosition;
    return cameraOrigin +
           glm::vec2(cameraCos * relative.x + cameraSin * relative.y,
                     -cameraSin * relative.x + cameraCos * relative.y) *
               cameraZoom;
  }

  void pushRun(const std::shared_ptr<Texture::Impl>& texture, Rect clip) {
    if (texture->textureExtent.empty()) {
      throw std::logic_error("sprite texture has a zero extent");
    }
    if (!runs.empty() && runs.back().texture.get() == texture.get() &&
        sameRect(runs.back().clip, clip)) {
      return;
    }
    if (indices.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK indexed draw limit");
    }
    runs.push_back({texture, static_cast<std::uint32_t>(indices.size()), 0, clip});
  }

  std::uint32_t appendVertex(glm::vec2 position, glm::vec2 uv, Color tint) {
    if (vertices.size() >= std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK vertex index limit");
    }
    const glm::vec2 screen = toScreen(position);
    if (!std::isfinite(screen.x) || !std::isfinite(screen.y)) {
      throw std::invalid_argument("sprite position overflows the current coordinate transform");
    }
    const std::uint32_t index = static_cast<std::uint32_t>(vertices.size());
    vertices.push_back({screen.x, screen.y, uv.x, uv.y, tint.r, tint.g, tint.b, tint.a});
    return index;
  }

  void appendIndex(std::uint32_t index) {
    if (indices.size() >= std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK indexed draw limit");
    }
    indices.push_back(index);
    ++runs.back().indexCount;
  }

  void appendQuad(const std::shared_ptr<Texture::Impl>& texture, Rect clip, const std::array<glm::vec2, 4>& points,
                  const std::array<glm::vec2, 4>& uvs, Color tint) {
    pushRun(texture, clip);
    const std::uint32_t base = appendVertex(points[0], uvs[0], tint);
    (void)appendVertex(points[1], uvs[1], tint);
    (void)appendVertex(points[2], uvs[2], tint);
    (void)appendVertex(points[3], uvs[3], tint);
    appendIndex(base);
    appendIndex(base + 1U);
    appendIndex(base + 2U);
    appendIndex(base + 2U);
    appendIndex(base + 3U);
    appendIndex(base);
  }

  void appendTriangle(const std::shared_ptr<Texture::Impl>& texture, Rect clip, glm::vec2 a, glm::vec2 b,
                      glm::vec2 c, Color tint) {
    pushRun(texture, clip);
    const std::uint32_t base = appendVertex(a, {0.5f, 0.5f}, tint);
    (void)appendVertex(b, {0.5f, 0.5f}, tint);
    (void)appendVertex(c, {0.5f, 0.5f}, tint);
    appendIndex(base);
    appendIndex(base + 1U);
    appendIndex(base + 2U);
  }

  void drawSprite(Texture& texture, const SpriteDraw& sprite) {
    validateRecording();
    if (!texture.impl_ || !texture.impl_->texture.valid()) {
      throw std::invalid_argument("sprite texture has no live LVK resource");
    }
    if (texture.impl_->context != context) {
      throw std::invalid_argument("sprite texture and batch must use the same graphics Device");
    }
    validateRectangle(sprite.destination, "sprite destination");
    if (!isFiniteColor(sprite.tint) || !isValidTint(sprite.tint)) {
      throw std::invalid_argument("sprite tint channels must be finite values in the range [0, 1]");
    }
    if (!std::isfinite(sprite.origin.x) || !std::isfinite(sprite.origin.y) ||
        !std::isfinite(sprite.rotationRadians)) {
      throw std::invalid_argument("sprite origin and rotation must be finite");
    }

    const core::Extent2D textureExtent = texture.impl_->textureExtent;
    Rect source = sprite.source;
    if (source.x == 0.0f && source.y == 0.0f && source.width == 0.0f && source.height == 0.0f) {
      source = {0.0f, 0.0f, static_cast<float>(textureExtent.width),
                static_cast<float>(textureExtent.height)};
    }
    if (!isFiniteRect(source) || source.x < 0.0f || source.y < 0.0f ||
        source.width <= 0.0f || source.height <= 0.0f ||
        static_cast<double>(source.x) + source.width > textureExtent.width ||
        static_cast<double>(source.y) + source.height > textureExtent.height) {
      throw std::out_of_range("sprite atlas source rectangle lies outside its texture");
    }

    const float u0 = source.x / static_cast<float>(textureExtent.width);
    const float v0 = source.y / static_cast<float>(textureExtent.height);
    const float u1 = (source.x + source.width) / static_cast<float>(textureExtent.width);
    const float v1 = (source.y + source.height) / static_cast<float>(textureExtent.height);
    const float x0 = sprite.destination.x;
    const float y0 = sprite.destination.y;
    const float x1 = x0 + sprite.destination.width;
    const float y1 = y0 + sprite.destination.height;
    const glm::vec2 pivot{x0 + sprite.origin.x, y0 + sprite.origin.y};
    const float cosine = std::cos(sprite.rotationRadians);
    const float sine = std::sin(sprite.rotationRadians);
    const auto rotate = [pivot, cosine, sine](glm::vec2 point) {
      const glm::vec2 local = point - pivot;
      return pivot + glm::vec2(cosine * local.x - sine * local.y,
                               sine * local.x + cosine * local.y);
    };
    const std::array<glm::vec2, 4> points{
        rotate({x0, y0}), rotate({x1, y0}), rotate({x1, y1}), rotate({x0, y1})};
    const float uLeft = sprite.flipX ? u1 : u0;
    const float uRight = sprite.flipX ? u0 : u1;
    const float vTop = sprite.flipY ? v1 : v0;
    const float vBottom = sprite.flipY ? v0 : v1;
    const std::array<glm::vec2, 4> uvs{
        glm::vec2{uLeft, vTop}, glm::vec2{uRight, vTop},
        glm::vec2{uRight, vBottom}, glm::vec2{uLeft, vBottom}};
    appendQuad(texture.impl_, currentClip(), points, uvs, sprite.tint);
  }

  [[nodiscard]] BufferPair& nextBufferPair(FrameSlot& slot) {
    const std::size_t index = slot.nextBufferPair++;
    if (index == slot.bufferPairs.size()) {
      slot.bufferPairs.emplace_back();
    }
    return slot.bufferPairs[index];
  }

  void ensureBuffer(lvk::Holder<lvk::BufferHandle>& buffer, std::size_t& capacity, std::size_t required,
                   lvk::BufferUsageBits usage, const char* name) {
    if (required <= capacity) {
      return;
    }
    const std::size_t newCapacity = grownCapacity(capacity, required);
    lvk::BufferDesc desc;
    desc.usage = usage;
    desc.storage = lvk::StorageType_HostVisible;
    desc.size = newCapacity;
    desc.debugName = name;
    lvk::Holder<lvk::BufferHandle> replacement = context->createBuffer(desc, name, &result);
    requireResult(result, "LVK create sprite staging buffer");
    if (!replacement.valid()) {
      throw std::runtime_error(std::string("LVK createBuffer returned an invalid sprite buffer: ") + name);
    }
    buffer = std::move(replacement);
    capacity = newCapacity;
  }

  void beginFrameSlot(FrameSlot& slot, std::uint64_t serial) {
    if (slot.serial == serial) {
      return;
    }
    // Device advances a slot serial only after its tracked frame tail has completed,
    // so this is safe to recycle without adding a wait or serializing batch flushes.
    slot.pending = {};
    slot.serial = serial;
    slot.nextBufferPair = 0;
    slot.retainedTextures.clear();
  }

  [[nodiscard]] lvk::ScissorRect scissorFor(Rect clip, core::Extent2D target) const {
    const double left = std::clamp(static_cast<double>(clip.x), 0.0, static_cast<double>(target.width));
    const double top = std::clamp(static_cast<double>(clip.y), 0.0, static_cast<double>(target.height));
    const double right = std::clamp(static_cast<double>(clip.x) + clip.width, 0.0,
                                    static_cast<double>(target.width));
    const double bottom = std::clamp(static_cast<double>(clip.y) + clip.height, 0.0,
                                     static_cast<double>(target.height));
    if (right <= left || bottom <= top) {
      return {};
    }
    const auto x0 = static_cast<std::uint32_t>(std::floor(left));
    const auto y0 = static_cast<std::uint32_t>(std::floor(top));
    const auto x1 = static_cast<std::uint32_t>(std::ceil(right));
    const auto y1 = static_cast<std::uint32_t>(std::ceil(bottom));
    return {x0, y0, x1 - x0, y1 - y0};
  }

  void flush() {
    validateRecording();
    recording = false;
    if (graphics::frameSlot(device) != activeFrameSlot ||
        graphics::frameSerial(device) != activeFrameSerial) {
      throw std::logic_error("Device frame advanced while a SpriteBatch was recording");
    }
    if (indices.empty()) {
      vertices.clear();
      runs.clear();
      clips.clear();
      return;
    }

    const core::Extent2D targetExtent = graphics::frameSlotExtent(device);
    if (targetExtent.empty()) {
      throw std::logic_error("cannot draw sprites to a zero-sized Device target");
    }
    if (vertices.size() > std::numeric_limits<std::uint32_t>::max() ||
        indices.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK indexed draw limit");
    }
    const std::size_t vertexBytes = vertices.size() * sizeof(Vertex);
    const std::size_t indexBytes = indices.size() * sizeof(std::uint32_t);
    FrameSlot& slot = frameSlots[activeFrameSlot];
    BufferPair& pair = nextBufferPair(slot);
    ensureBuffer(pair.vertices, pair.vertexCapacity, vertexBytes, lvk::BufferUsageBits_Vertex,
                 "wyrm-render2d-vertices");
    ensureBuffer(pair.indices, pair.indexCapacity, indexBytes, lvk::BufferUsageBits_Index,
                 "wyrm-render2d-indices");

    std::uint8_t* vertexMapped = context->getMappedPtr(pair.vertices);
    std::uint8_t* indexMapped = context->getMappedPtr(pair.indices);
    if (!vertexMapped || !indexMapped) {
      throw std::runtime_error("LVK sprite staging buffer is not host mapped");
    }
    std::memcpy(vertexMapped, vertices.data(), vertexBytes);
    std::memcpy(indexMapped, indices.data(), indexBytes);
    context->flushMappedMemory(pair.vertices, 0, vertexBytes);
    context->flushMappedMemory(pair.indices, 0, indexBytes);

    std::vector<lvk::TextureHandle> sampledTextures;
    sampledTextures.reserve(runs.size());
    for (const DrawRun& run : runs) {
      const lvk::TextureHandle handle = run.texture->texture;
      if (std::find(sampledTextures.begin(), sampledTextures.end(), handle) == sampledTextures.end()) {
        run.texture->flushAtlasUpload();
        sampledTextures.push_back(handle);
      }
      const auto found = std::find_if(slot.retainedTextures.begin(), slot.retainedTextures.end(),
                                      [&run](const auto& retained) { return retained.get() == run.texture.get(); });
      if (found == slot.retainedTextures.end()) {
        slot.retainedTextures.push_back(run.texture);
      }
    }

    lvk::RenderPass renderPass;
    renderPass.color[0].loadOp = lvk::LoadOp_Load;
    renderPass.color[0].storeOp = lvk::StoreOp_Store;
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = graphics::colorTarget(device);

    lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
    const lvk::Dependencies dependencies{
        .sampledImages = {sampledTextures.data(), sampledTextures.size()}};
    commandBuffer.cmdBeginRendering(renderPass, framebuffer, dependencies);
    commandBuffer.cmdBindViewport(
        {0.0f, 0.0f, static_cast<float>(targetExtent.width), static_cast<float>(targetExtent.height),
         0.0f, 1.0f});
    commandBuffer.cmdBindScissorRect({0, 0, targetExtent.width, targetExtent.height});
    commandBuffer.cmdBindRenderPipeline(pipeline);
    commandBuffer.cmdBindVertexBuffer(0, pair.vertices);
    commandBuffer.cmdBindIndexBuffer(pair.indices, lvk::IndexFormat_UI32);
    for (const DrawRun& run : runs) {
      const lvk::ScissorRect scissor = scissorFor(run.clip, targetExtent);
      if (scissor.width == 0 || scissor.height == 0 || run.indexCount == 0) {
        continue;
      }
      const PushConstants pushConstants{
          .textureId = run.texture->texture.index(),
          .samplerId = run.texture->filter == TextureFilter::Nearest ? nearestSampler.index()
                                                                     : linearSampler.index(),
          .extentWidth = static_cast<float>(targetExtent.width),
          .extentHeight = static_cast<float>(targetExtent.height),
      };
      commandBuffer.cmdBindScissorRect(scissor);
      commandBuffer.cmdPushConstants(pushConstants);
      commandBuffer.cmdDrawIndexed(run.indexCount, 1, run.firstIndex);
    }
    commandBuffer.cmdEndRendering();
    slot.pending = graphics::submit(device, commandBuffer);

    vertices.clear();
    indices.clear();
    runs.clear();
    clips.clear();
  }

  graphics::Device& device;
  lvk::IContext* context;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::SamplerHandle> nearestSampler;
  lvk::Holder<lvk::SamplerHandle> linearSampler;
  lvk::Holder<lvk::RenderPipelineHandle> pipeline;
  std::vector<FrameSlot> frameSlots;
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<DrawRun> runs;
  std::vector<Rect> clips;
  std::unique_ptr<Texture> whiteTexture;
  glm::vec2 cameraPosition{0.0f};
  glm::vec2 cameraOrigin{0.0f};
  float cameraZoom = 1.0f;
  float cameraCos = 1.0f;
  float cameraSin = 0.0f;
  std::uint32_t activeFrameSlot = 0;
  std::uint64_t activeFrameSerial = 0;
  bool cameraEnabled = false;
  bool recording = false;
  lvk::Result result;
};

SpriteBatch::SpriteBatch(graphics::Device& device)
    : impl_(std::make_unique<Impl>(
          device, std::span{wyrm::embedded::WYRM_RENDER2D_VERTEX_SPIRV},
          std::span{wyrm::embedded::WYRM_RENDER2D_FRAGMENT_SPIRV})) {}

SpriteBatch::SpriteBatch(graphics::Device& device, const std::filesystem::path& vertexSpirvPath,
                         const std::filesystem::path& fragmentSpirvPath) {
  if (vertexSpirvPath.empty() || fragmentSpirvPath.empty()) {
    throw std::invalid_argument("sprite vertex and fragment SPIR-V paths must be set");
  }
  const std::vector<std::uint32_t> vertexCode = graphics::loadShaderSpirv(vertexSpirvPath);
  const std::vector<std::uint32_t> fragmentCode = graphics::loadShaderSpirv(fragmentSpirvPath);
  impl_ = std::make_unique<Impl>(device, vertexCode, fragmentCode);
}

SpriteBatch::~SpriteBatch() = default;

void SpriteBatch::begin() { impl_->begin(nullptr); }
void SpriteBatch::begin(const Camera2D& camera) { impl_->begin(&camera); }

void SpriteBatch::draw(Texture& texture, Rect destination) {
  const core::Extent2D textureExtent = texture.extent();
  draw(texture, destination,
       Rect{0.0f, 0.0f, static_cast<float>(textureExtent.width), static_cast<float>(textureExtent.height)});
}

void SpriteBatch::draw(Texture& texture, Rect destination, Rect source, Color tint) {
  draw(texture, SpriteDraw{
                    .destination = destination,
                    .source = source,
                    .origin = {0.0f, 0.0f},
                    .rotationRadians = 0.0f,
                    .tint = tint,
                    .flipX = false,
                    .flipY = false,
                });
}

void SpriteBatch::drawSprite(Texture& texture, const SpriteDraw& sprite) { impl_->drawSprite(texture, sprite); }

void SpriteBatch::drawRect(Rect rectangle, Color tint) {
  impl_->validateRecording();
  validateRectangle(rectangle, "rectangle");
  if (!isValidTint(tint)) {
    throw std::invalid_argument("rectangle tint channels must be finite values in the range [0, 1]");
  }
  const float x0 = rectangle.x;
  const float y0 = rectangle.y;
  const float x1 = x0 + rectangle.width;
  const float y1 = y0 + rectangle.height;
  const std::array<glm::vec2, 4> points{
      glm::vec2{x0, y0}, glm::vec2{x1, y0}, glm::vec2{x1, y1}, glm::vec2{x0, y1}};
  const std::array<glm::vec2, 4> uvs{
      glm::vec2{0.0f, 0.0f}, glm::vec2{1.0f, 0.0f},
      glm::vec2{1.0f, 1.0f}, glm::vec2{0.0f, 1.0f}};
  impl_->appendQuad(impl_->whiteTexture->impl_, impl_->currentClip(), points, uvs, tint);
}

void SpriteBatch::drawRectOutline(Rect rectangle, Color tint, float thickness) {
  impl_->validateRecording();
  validateRectangle(rectangle, "rectangle outline");
  if (!isValidTint(tint) || !std::isfinite(thickness) || thickness <= 0.0f) {
    throw std::invalid_argument("rectangle outline requires a valid tint and positive finite thickness");
  }
  const float t = std::min(thickness, std::min(rectangle.width, rectangle.height));
  if (rectangle.width <= 2.0f * t || rectangle.height <= 2.0f * t) {
    drawRect(rectangle, tint);
    return;
  }
  const float right = rectangle.x + rectangle.width;
  const float bottom = rectangle.y + rectangle.height;
  drawRect({rectangle.x, rectangle.y, rectangle.width, t}, tint);
  drawRect({rectangle.x, bottom - t, rectangle.width, t}, tint);
  drawRect({rectangle.x, rectangle.y + t, t, rectangle.height - 2.0f * t}, tint);
  drawRect({right - t, rectangle.y + t, t, rectangle.height - 2.0f * t}, tint);
}

void SpriteBatch::drawLine(glm::vec2 from, glm::vec2 to, Color tint, float thickness) {
  impl_->validateRecording();
  if (!std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(to.x) ||
      !std::isfinite(to.y) || !isValidTint(tint) || !std::isfinite(thickness) || thickness <= 0.0f) {
    throw std::invalid_argument("line endpoints, tint, and positive finite thickness are required");
  }
  const glm::vec2 delta = to - from;
  const float length = glm::length(delta);
  if (!std::isfinite(length)) {
    throw std::invalid_argument("line length is not finite");
  }
  if (length <= std::numeric_limits<float>::epsilon()) {
    drawRect({from.x - thickness * 0.5f, from.y - thickness * 0.5f, thickness, thickness}, tint);
    return;
  }
  const glm::vec2 perpendicular{-delta.y / length * thickness * 0.5f,
                                  delta.x / length * thickness * 0.5f};
  const std::array<glm::vec2, 4> points{
      from - perpendicular, to - perpendicular, to + perpendicular, from + perpendicular};
  const std::array<glm::vec2, 4> uvs{
      glm::vec2{0.0f, 0.0f}, glm::vec2{1.0f, 0.0f},
      glm::vec2{1.0f, 1.0f}, glm::vec2{0.0f, 1.0f}};
  impl_->appendQuad(impl_->whiteTexture->impl_, impl_->currentClip(), points, uvs, tint);
}

void SpriteBatch::drawCircle(glm::vec2 center, float radius, Color tint, std::uint32_t segments) {
  impl_->validateRecording();
  if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(radius) ||
      radius <= 0.0f || !isValidTint(tint) || segments < 3 || segments > 4096) {
    throw std::invalid_argument("circle requires a finite center, positive radius, valid tint, and 3-4096 segments");
  }
  const Rect clip = impl_->currentClip();
  constexpr float kTau = 6.28318530717958647692f;
  for (std::uint32_t i = 0; i < segments; ++i) {
    const float a0 = kTau * static_cast<float>(i) / static_cast<float>(segments);
    const float a1 = kTau * static_cast<float>(i + 1U) / static_cast<float>(segments);
    impl_->appendTriangle(impl_->whiteTexture->impl_, clip, center,
                          center + glm::vec2{std::cos(a0), std::sin(a0)} * radius,
                          center + glm::vec2{std::cos(a1), std::sin(a1)} * radius, tint);
  }
}

void SpriteBatch::drawCircleOutline(glm::vec2 center, float radius, Color tint, float thickness,
                                    std::uint32_t segments) {
  impl_->validateRecording();
  if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(radius) ||
      radius <= 0.0f || !std::isfinite(thickness) || thickness <= 0.0f || !isValidTint(tint) ||
      segments < 3 || segments > 4096) {
    throw std::invalid_argument(
        "circle outline requires a finite center, positive radius/thickness, valid tint, and 3-4096 segments");
  }
  const float outerRadius = radius + thickness * 0.5f;
  const float innerRadius = std::max(0.0f, radius - thickness * 0.5f);
  const Rect clip = impl_->currentClip();
  constexpr float kTau = 6.28318530717958647692f;
  const auto pointAt = [center](float angle, float r) {
    return center + glm::vec2{std::cos(angle), std::sin(angle)} * r;
  };
  const std::array<glm::vec2, 4> uvs{
      glm::vec2{0.0f, 0.0f}, glm::vec2{1.0f, 0.0f},
      glm::vec2{1.0f, 1.0f}, glm::vec2{0.0f, 1.0f}};
  for (std::uint32_t i = 0; i < segments; ++i) {
    const float a0 = kTau * static_cast<float>(i) / static_cast<float>(segments);
    const float a1 = kTau * static_cast<float>(i + 1U) / static_cast<float>(segments);
    const std::array<glm::vec2, 4> points{
        pointAt(a0, innerRadius), pointAt(a1, innerRadius),
        pointAt(a1, outerRadius), pointAt(a0, outerRadius)};
    impl_->appendQuad(impl_->whiteTexture->impl_, clip, points, uvs, tint);
  }
}

void SpriteBatch::drawTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, Color tint) {
  impl_->validateRecording();
  if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y) ||
      !std::isfinite(c.x) || !std::isfinite(c.y) || !isValidTint(tint)) {
    throw std::invalid_argument("triangle vertices and tint must be finite and tint channels in [0, 1]");
  }
  impl_->appendTriangle(impl_->whiteTexture->impl_, impl_->currentClip(), a, b, c, tint);
}

void SpriteBatch::pushClipRect(Rect rectangle) {
  impl_->validateRecording();
  if (!isFiniteRect(rectangle) || rectangle.width < 0.0f || rectangle.height < 0.0f) {
    throw std::invalid_argument("clip rectangle must have finite coordinates and non-negative dimensions");
  }
  impl_->clips.push_back(intersect(impl_->currentClip(), rectangle));
}

void SpriteBatch::popClipRect() {
  impl_->validateRecording();
  if (impl_->clips.size() <= 1) {
    throw std::logic_error("cannot pop the root sprite clip rectangle");
  }
  impl_->clips.pop_back();
}

void SpriteBatch::flush() { impl_->flush(); }

}  // namespace wyrm::render2d
