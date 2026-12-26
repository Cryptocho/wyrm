#include <algorithm>
#include <array>
#include <bit>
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

#include "canvas_impl.hpp"
#include "effect_impl.hpp"
#include "geometry.hpp"
#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "shader_reflection.hpp"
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
  std::uint32_t additionalTextureId;
  std::uint32_t additionalSamplerId;
  std::uint32_t sourcePremultiplied;
};
static_assert(sizeof(PushConstants) == 28);
static_assert(offsetof(PushConstants, sourcePremultiplied) == 24);

struct BasePushConstants final {
  std::uint32_t textureId;
  std::uint32_t samplerId;
  float extentWidth;
  float extentHeight;
};
static_assert(sizeof(BasePushConstants) == 16);

struct EffectPushConstants final {
  std::uint32_t textureId;
  std::uint32_t samplerId;
  float extentWidth;
  float extentHeight;
  std::uint32_t additionalTextureId;
  std::uint32_t additionalSamplerId;
  std::uint32_t sourcePremultiplied;
  std::uint32_t additionalPremultiplied;
  EffectParameters parameters;
};
static_assert(sizeof(EffectPushConstants) == 96);
static_assert(offsetof(EffectPushConstants, additionalPremultiplied) == 28);
static_assert(offsetof(EffectPushConstants, parameters) == 32);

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

bool sameParameters(const EffectParameters& lhs, const EffectParameters& rhs) {
  for (std::size_t index = 0; index < lhs.size(); ++index) {
    if (std::bit_cast<std::uint32_t>(lhs[index]) != std::bit_cast<std::uint32_t>(rhs[index])) {
      return false;
    }
  }
  return true;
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

void configureBlend(lvk::ColorAttachment& attachment, BlendMode mode) {
  attachment.format = graphics::kDeviceColorFormat;
  attachment.blendEnabled = true;
  attachment.rgbBlendOp = lvk::BlendOp_Add;
  attachment.alphaBlendOp = lvk::BlendOp_Add;
  switch (mode) {
    case BlendMode::Alpha:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_One;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      return;
    case BlendMode::Add:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_One;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_Zero;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_One;
      return;
    case BlendMode::Multiply:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_DstColor;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_Zero;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_One;
      return;
    case BlendMode::Replace:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_Zero;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_One;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_Zero;
      return;
  }
  throw std::invalid_argument("sprite blend mode is invalid");
}

}  // namespace

struct SpriteBatch::Impl final {
  struct SampledImage final {
    std::shared_ptr<Texture::Impl> texture;
    std::shared_ptr<Canvas::Impl> canvas;

    [[nodiscard]] bool valid() const noexcept { return texture || canvas; }
    [[nodiscard]] lvk::TextureHandle handle() const noexcept {
      if (canvas) {
        return canvas->texture;
      }
      if (texture) {
        return texture->texture;
      }
      return {};
    }
    [[nodiscard]] TextureFilter filter() const noexcept {
      return canvas ? canvas->samplingFilter : (texture ? texture->filter : TextureFilter::Nearest);
    }
    [[nodiscard]] bool sameResource(const SampledImage& other) const noexcept {
      return handle() == other.handle();
    }
  };

  struct DrawRun final {
    SampledImage texture;
    SampledImage effectTexture;
    std::shared_ptr<Effect::Impl> effect;
    EffectParameters parameters{};
    BlendMode blendMode = BlendMode::Alpha;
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
    std::vector<std::shared_ptr<Canvas::Impl>> retainedCanvases;
    std::vector<std::shared_ptr<Effect::Impl>> retainedEffects;
  };

  explicit Impl(graphics::Device& renderDevice, std::span<const std::uint32_t> vertexCode,
                std::span<const std::uint32_t> fragmentCode, bool useLegacyPushConstants = false)
      : device(renderDevice), context(&graphics::context(renderDevice)),
        frameSlots(graphics::frameSlotCount(renderDevice)), legacyPushConstants(useLegacyPushConstants) {
    if (frameSlots.empty()) {
      throw std::invalid_argument("SpriteBatch requires a Device with at least one frame slot");
    }
    vertexShader = graphics::createShaderModule(*context, vertexCode, lvk::Stage_Vert,
                                                "wyrm-render2d-vertex");
    fragmentShader = graphics::createShaderModule(*context, fragmentCode, lvk::Stage_Frag,
                                                  "wyrm-render2d-fragment");

    nearestSampler = createSampler(lvk::SamplerFilter_Nearest, lvk::SamplerMip_Disabled,
                                   "wyrm-render2d-nearest-sampler");
    linearSampler = createSampler(lvk::SamplerFilter_Linear, lvk::SamplerMip_Disabled,
                                  "wyrm-render2d-linear-sampler");
    mipmappedSampler = createSampler(lvk::SamplerFilter_Linear, lvk::SamplerMip_Linear,
                                     "wyrm-render2d-linear-mipmap-sampler");

    lvk::RenderPipelineDesc pipelineDesc;
    pipelineDesc.smVert = vertexShader;
    pipelineDesc.smFrag = fragmentShader;
    configureBlend(pipelineDesc.color[0], BlendMode::Alpha);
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
    pipelines[static_cast<std::size_t>(BlendMode::Alpha)] =
        context->createRenderPipeline(pipelineDesc, &result);
    requireResult(result, "LVK create sprite pipeline");
    if (!pipelines[static_cast<std::size_t>(BlendMode::Alpha)].valid()) {
      throw std::runtime_error("LVK createRenderPipeline returned an invalid sprite pipeline");
    }
    for (const BlendMode mode : {BlendMode::Add, BlendMode::Multiply, BlendMode::Replace}) {
      configureBlend(pipelineDesc.color[0], mode);
      pipelineDesc.debugName = mode == BlendMode::Add ? "wyrm-render2d-sprite-add-pipeline"
                             : mode == BlendMode::Multiply ? "wyrm-render2d-sprite-multiply-pipeline"
                                                           : "wyrm-render2d-sprite-replace-pipeline";
      const std::size_t index = static_cast<std::size_t>(mode);
      pipelines[index] = context->createRenderPipeline(pipelineDesc, &result);
      requireResult(result, "LVK create sprite blend pipeline");
      if (!pipelines[index].valid()) {
        throw std::runtime_error("LVK createRenderPipeline returned an invalid sprite blend pipeline");
      }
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
      slot.retainedCanvases.clear();
      slot.retainedEffects.clear();
    }
  }

  lvk::Holder<lvk::SamplerHandle> createSampler(lvk::SamplerFilter filter, lvk::SamplerMip mipMap,
                                                const char* name) {
    lvk::SamplerStateDesc desc;
    desc.minFilter = filter;
    desc.magFilter = filter;
    desc.mipMap = mipMap;
    desc.wrapU = lvk::SamplerWrap_Clamp;
    desc.wrapV = lvk::SamplerWrap_Clamp;
    lvk::Holder<lvk::SamplerHandle> sampler = context->createSampler(desc, &result);
    requireResult(result, "LVK create sprite sampler");
    if (!sampler.valid()) {
      throw std::runtime_error(std::string("LVK createSampler returned an invalid sampler: ") + name);
    }
    return sampler;
  }

  [[nodiscard]] std::uint32_t samplerFor(TextureFilter filter) const {
    switch (filter) {
      case TextureFilter::Nearest:
        return nearestSampler.index();
      case TextureFilter::Linear:
        return linearSampler.index();
      case TextureFilter::LinearMipmap:
        return mipmappedSampler.index();
    }
    throw std::invalid_argument("sprite texture filter is invalid");
  }

  void validateRecording() const {
    if (!recording) {
      throw std::logic_error("sprite batch operation requires begin()");
    }
  }

  void begin(const Camera2D* camera, std::shared_ptr<Canvas::Impl> canvas = {},
             CanvasLoadOp loadOp = CanvasLoadOp::Clear) {
    if (recording) {
      throw std::logic_error("sprite batch begin called before the previous batch was flushed");
    }
    if (loadOp != CanvasLoadOp::Clear && loadOp != CanvasLoadOp::Preserve) {
      throw std::invalid_argument("canvas load operation must be Clear or Preserve");
    }
    if (canvas && canvas->context != context) {
      throw std::invalid_argument("canvas and sprite batch must use the same graphics Device");
    }
    const std::uint32_t selectedSlot = graphics::frameSlot(device);
    if (selectedSlot >= frameSlots.size()) {
      throw std::out_of_range("graphics frame slot index changed after SpriteBatch construction");
    }
    activeFrameSerial = graphics::frameSerial(device);
    activeFrameSlot = selectedSlot;
    beginFrameSlot(frameSlots[activeFrameSlot], activeFrameSerial);

    activeCanvas = std::move(canvas);
    canvasLoadOp = loadOp;
    targetExtent = activeCanvas ? activeCanvas->canvasExtent : graphics::frameSlotExtent(device);
    const core::Extent2D extent = targetExtent;
    if (extent.empty()) {
      throw std::logic_error("cannot begin a sprite batch for a zero-sized target");
    }
    vertices.clear();
    indices.clear();
    runs.clear();
    clips.clear();
    clips.push_back({0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height)});
    localTransform.reset();
    currentBlendMode = BlendMode::Alpha;
    currentEffect.reset();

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

  [[nodiscard]] SampledImage image(std::shared_ptr<Texture::Impl> texture) const {
    SampledImage result;
    result.texture = std::move(texture);
    return result;
  }

  [[nodiscard]] SampledImage image(std::shared_ptr<Canvas::Impl> canvas) const {
    SampledImage result;
    result.canvas = std::move(canvas);
    return result;
  }

  void pushRun(const SampledImage& texture, Rect clip) {
    if (!texture.valid() || texture.handle().empty()) {
      throw std::logic_error("sprite texture has a zero extent");
    }
    std::shared_ptr<Effect::Impl> activeEffect = currentEffect;
    const SampledImage extra = activeEffect && activeEffect->sampledTexture
                                   ? image(activeEffect->sampledTexture)
                               : activeEffect && activeEffect->sampledCanvas
                                   ? image(activeEffect->sampledCanvas)
                                   : SampledImage{};
    if (activeCanvas &&
        (texture.handle() == activeCanvas->texture ||
         (extra.valid() && extra.handle() == activeCanvas->texture))) {
      throw std::logic_error("a canvas cannot be sampled while it is the active write target");
    }
    const EffectParameters parameters = activeEffect ? activeEffect->parameters : EffectParameters{};
    const SampledImage effectImage = extra.valid() ? extra : texture;
    if (!runs.empty()) {
      const DrawRun& previous = runs.back();
      if (previous.texture.sameResource(texture) && previous.effectTexture.sameResource(effectImage) &&
          previous.effect == activeEffect && sameParameters(previous.parameters, parameters) &&
          previous.blendMode == currentBlendMode && sameRect(previous.clip, clip)) {
        return;
      }
    }
    if (indices.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK indexed draw limit");
    }
    DrawRun run;
    run.texture = texture;
    run.effectTexture = effectImage;
    run.effect = std::move(activeEffect);
    run.parameters = parameters;
    run.blendMode = currentBlendMode;
    run.firstIndex = static_cast<std::uint32_t>(indices.size());
    run.clip = clip;
    runs.push_back(std::move(run));
  }

  std::uint32_t appendVertex(glm::vec2 position, glm::vec2 uv, Color tint) {
    if (vertices.size() >= std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("sprite batch exceeds the LVK vertex index limit");
    }
    const glm::vec2 transformed = localTransform.apply(position);
    const glm::vec2 screen = toScreen(transformed);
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

  void appendQuad(const SampledImage& texture, Rect clip, const std::array<glm::vec2, 4>& points,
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

  void appendQuad(const std::shared_ptr<Texture::Impl>& texture, Rect clip,
                  const std::array<glm::vec2, 4>& points, const std::array<glm::vec2, 4>& uvs, Color tint) {
    appendQuad(image(texture), clip, points, uvs, tint);
  }

  void appendTriangle(const SampledImage& texture, Rect clip, glm::vec2 a, glm::vec2 b, glm::vec2 c,
                      Color tint) {
    pushRun(texture, clip);
    const std::uint32_t base = appendVertex(a, {0.5f, 0.5f}, tint);
    (void)appendVertex(b, {0.5f, 0.5f}, tint);
    (void)appendVertex(c, {0.5f, 0.5f}, tint);
    appendIndex(base);
    appendIndex(base + 1U);
    appendIndex(base + 2U);
  }

  void appendTriangle(const std::shared_ptr<Texture::Impl>& texture, Rect clip, glm::vec2 a,
                      glm::vec2 b, glm::vec2 c, Color tint) {
    appendTriangle(image(texture), clip, a, b, c, tint);
  }

  void appendMesh(const detail::TriangleMesh& mesh, Color tint) {
    const SampledImage solid = image(whiteTexture->impl_);
    for (const detail::Triangle& triangle : mesh) {
      appendTriangle(solid, currentClip(), triangle.a, triangle.b, triangle.c, tint);
    }
  }

  void drawSprite(Texture& texture, const SpriteDraw& sprite) {
    validateRecording();
    if (!texture.impl_ || !texture.impl_->texture.valid()) {
      throw std::invalid_argument("sprite texture has no live LVK resource");
    }
    if (texture.impl_->context != context) {
      throw std::invalid_argument("sprite texture and batch must use the same graphics Device");
    }
    drawSpriteImage(image(texture.impl_), sprite);
  }

  void drawSprite(Canvas& canvas, const SpriteDraw& sprite) {
    validateRecording();
    if (!canvas.impl_ || !canvas.impl_->texture.valid()) {
      throw std::invalid_argument("sprite canvas has no live LVK resource");
    }
    if (canvas.impl_->context != context) {
      throw std::invalid_argument("sprite canvas and batch must use the same graphics Device");
    }
    drawSpriteImage(image(canvas.impl_), sprite);
  }

  void drawSpriteImage(const SampledImage& sampledImage, const SpriteDraw& sprite) {
    validateRecording();
    const core::Extent2D textureExtent =
        sampledImage.canvas ? sampledImage.canvas->canvasExtent : sampledImage.texture->textureExtent;
    if (textureExtent.empty()) {
      throw std::logic_error("sprite texture has a zero extent");
    }
    validateRectangle(sprite.destination, "sprite destination");
    if (!isFiniteColor(sprite.tint) || !isValidTint(sprite.tint)) {
      throw std::invalid_argument("sprite tint channels must be finite values in the range [0, 1]");
    }
    if (!std::isfinite(sprite.origin.x) || !std::isfinite(sprite.origin.y) ||
        !std::isfinite(sprite.rotationRadians)) {
      throw std::invalid_argument("sprite origin and rotation must be finite");
    }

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
    appendQuad(sampledImage, currentClip(), points, uvs, sprite.tint);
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
    slot.retainedCanvases.clear();
    slot.retainedEffects.clear();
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
      if (activeCanvas && canvasLoadOp == CanvasLoadOp::Clear) {
        FrameSlot& slot = frameSlots[activeFrameSlot];
        lvk::RenderPass renderPass;
        renderPass.color[0].loadOp = lvk::LoadOp_Clear;
        renderPass.color[0].storeOp = lvk::StoreOp_Store;
        renderPass.color[0].clearColor.float32[0] = 0.0f;
        renderPass.color[0].clearColor.float32[1] = 0.0f;
        renderPass.color[0].clearColor.float32[2] = 0.0f;
        renderPass.color[0].clearColor.float32[3] = 0.0f;
        lvk::Framebuffer framebuffer;
        framebuffer.color[0].texture = activeCanvas->texture;
        lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
        commandBuffer.cmdBeginRendering(renderPass, framebuffer);
        commandBuffer.cmdEndRendering();
        slot.pending = graphics::submit(device, commandBuffer);
        if (std::find(slot.retainedCanvases.begin(), slot.retainedCanvases.end(), activeCanvas) ==
            slot.retainedCanvases.end()) {
          slot.retainedCanvases.push_back(activeCanvas);
        }
      }
      vertices.clear();
      runs.clear();
      clips.clear();
      activeCanvas.reset();
      return;
    }

    if (targetExtent.empty()) {
      throw std::logic_error("cannot draw sprites to a zero-sized target");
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
    sampledTextures.reserve(runs.size() * 2U);
    const auto retainImage = [&slot](const SampledImage& image) {
      if (image.texture) {
        if (std::find_if(slot.retainedTextures.begin(), slot.retainedTextures.end(),
                         [&image](const auto& retained) { return retained.get() == image.texture.get(); }) ==
            slot.retainedTextures.end()) {
          slot.retainedTextures.push_back(image.texture);
        }
      } else if (image.canvas) {
        if (std::find_if(slot.retainedCanvases.begin(), slot.retainedCanvases.end(),
                         [&image](const auto& retained) { return retained.get() == image.canvas.get(); }) ==
            slot.retainedCanvases.end()) {
          slot.retainedCanvases.push_back(image.canvas);
        }
      }
    };
    const auto retainHandle = [&sampledTextures](lvk::TextureHandle handle) {
      if (std::find(sampledTextures.begin(), sampledTextures.end(), handle) == sampledTextures.end()) {
        sampledTextures.push_back(handle);
      }
    };
    for (const DrawRun& run : runs) {
      for (const SampledImage* image : {&run.texture, &run.effectTexture}) {
        if (image->texture) {
          image->texture->flushAtlasUpload();
        }
        retainHandle(image->handle());
        retainImage(*image);
      }
      if (run.effect &&
          std::find(slot.retainedEffects.begin(), slot.retainedEffects.end(), run.effect) ==
              slot.retainedEffects.end()) {
        slot.retainedEffects.push_back(run.effect);
      }
    }
    if (activeCanvas &&
        std::find(slot.retainedCanvases.begin(), slot.retainedCanvases.end(), activeCanvas) ==
            slot.retainedCanvases.end()) {
      slot.retainedCanvases.push_back(activeCanvas);
    }

    lvk::RenderPass renderPass;
    renderPass.color[0].loadOp = activeCanvas && canvasLoadOp == CanvasLoadOp::Clear
                                     ? lvk::LoadOp_Clear
                                     : lvk::LoadOp_Load;
    renderPass.color[0].storeOp = lvk::StoreOp_Store;
    if (renderPass.color[0].loadOp == lvk::LoadOp_Clear) {
      renderPass.color[0].clearColor.float32[0] = 0.0f;
      renderPass.color[0].clearColor.float32[1] = 0.0f;
      renderPass.color[0].clearColor.float32[2] = 0.0f;
      renderPass.color[0].clearColor.float32[3] = 0.0f;
    }
    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture =
        activeCanvas ? activeCanvas->texture : graphics::colorTarget(device);

    lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
    const lvk::Dependencies dependencies{
        .sampledImages = {sampledTextures.data(), sampledTextures.size()}};
    commandBuffer.cmdBeginRendering(renderPass, framebuffer, dependencies);
    commandBuffer.cmdBindViewport(
        {0.0f, 0.0f, static_cast<float>(targetExtent.width), static_cast<float>(targetExtent.height),
         0.0f, 1.0f});
    commandBuffer.cmdBindScissorRect({0, 0, targetExtent.width, targetExtent.height});
    commandBuffer.cmdBindVertexBuffer(0, pair.vertices);
    commandBuffer.cmdBindIndexBuffer(pair.indices, lvk::IndexFormat_UI32);
    for (const DrawRun& run : runs) {
      const lvk::ScissorRect scissor = scissorFor(run.clip, targetExtent);
      if (scissor.width == 0 || scissor.height == 0 || run.indexCount == 0) {
        continue;
      }
      const std::size_t blendIndex = static_cast<std::size_t>(run.blendMode);
      const lvk::RenderPipelineHandle selectedPipeline =
          run.effect ? run.effect->pipelines[blendIndex] : pipelines[blendIndex];
      commandBuffer.cmdBindRenderPipeline(selectedPipeline);
      commandBuffer.cmdBindScissorRect(scissor);
      const std::uint32_t textureId = run.texture.handle().index();
      const std::uint32_t samplerId = samplerFor(run.texture.filter());
      if (run.effect && run.effect->usesEffectPushConstants) {
        const EffectPushConstants pushConstants{
            .textureId = textureId,
            .samplerId = samplerId,
            .extentWidth = static_cast<float>(targetExtent.width),
            .extentHeight = static_cast<float>(targetExtent.height),
            .additionalTextureId = run.effectTexture.handle().index(),
            .additionalSamplerId = samplerFor(run.effectTexture.filter()),
            .sourcePremultiplied = run.texture.canvas ? 1U : 0U,
            .additionalPremultiplied = run.effectTexture.canvas ? 1U : 0U,
            .parameters = run.parameters,
        };
        commandBuffer.cmdPushConstants(pushConstants);
      } else if (run.effect || legacyPushConstants) {
        const BasePushConstants pushConstants{
            .textureId = textureId,
            .samplerId = samplerId,
            .extentWidth = static_cast<float>(targetExtent.width),
            .extentHeight = static_cast<float>(targetExtent.height),
        };
        commandBuffer.cmdPushConstants(pushConstants);
      } else {
        const PushConstants pushConstants{
            .textureId = textureId,
            .samplerId = samplerId,
            .extentWidth = static_cast<float>(targetExtent.width),
            .extentHeight = static_cast<float>(targetExtent.height),
            .additionalTextureId = run.effectTexture.handle().index(),
            .additionalSamplerId = samplerFor(run.effectTexture.filter()),
            .sourcePremultiplied = run.texture.canvas ? 1U : 0U,
        };
        commandBuffer.cmdPushConstants(pushConstants);
      }
      commandBuffer.cmdDrawIndexed(run.indexCount, 1, run.firstIndex);
    }
    commandBuffer.cmdEndRendering();
    slot.pending = graphics::submit(device, commandBuffer);

    vertices.clear();
    indices.clear();
    runs.clear();
    clips.clear();
    activeCanvas.reset();
  }

  graphics::Device& device;
  lvk::IContext* context;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::SamplerHandle> nearestSampler;
  lvk::Holder<lvk::SamplerHandle> linearSampler;
  lvk::Holder<lvk::SamplerHandle> mipmappedSampler;
  std::array<lvk::Holder<lvk::RenderPipelineHandle>, 4> pipelines;
  std::vector<FrameSlot> frameSlots;
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<DrawRun> runs;
  std::vector<Rect> clips;
  std::unique_ptr<Texture> whiteTexture;
  std::shared_ptr<Canvas::Impl> activeCanvas;
  std::shared_ptr<Effect::Impl> currentEffect;
  detail::LocalTransform localTransform;
  core::Extent2D targetExtent{};
  CanvasLoadOp canvasLoadOp = CanvasLoadOp::Clear;
  BlendMode currentBlendMode = BlendMode::Alpha;
  bool legacyPushConstants = false;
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
  const bool legacyPushConstants =
      !detail::shaderHasPushConstantMember(fragmentCode, "sourcePremultiplied", 24);
  impl_ = std::make_unique<Impl>(device, vertexCode, fragmentCode, legacyPushConstants);
}

SpriteBatch::~SpriteBatch() = default;

void SpriteBatch::begin() { impl_->begin(nullptr); }
void SpriteBatch::begin(const Camera2D& camera) { impl_->begin(&camera); }
void SpriteBatch::begin(Canvas& target, CanvasLoadOp loadOp) {
  if (!target.impl_) {
    throw std::invalid_argument("cannot begin a batch on a moved-from canvas");
  }
  impl_->begin(nullptr, target.impl_, loadOp);
}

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

void SpriteBatch::draw(Canvas& canvas, Rect destination) {
  impl_->drawSprite(canvas, SpriteDraw{
                                .destination = destination,
                                .source = {},
                                .origin = {0.0f, 0.0f},
                                .rotationRadians = 0.0f,
                                .tint = {},
                                .flipX = false,
                                .flipY = false,
                            });
}

void SpriteBatch::drawSprite(Texture& texture, const SpriteDraw& sprite) { impl_->drawSprite(texture, sprite); }

namespace {

SpriteDraw makePlacedDraw(core::Extent2D textureExtent, glm::vec2 position,
                          const SpritePlacement& placement) {
  if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
      !std::isfinite(placement.anchor.x) || !std::isfinite(placement.anchor.y) ||
      placement.anchor.x < 0.0f || placement.anchor.x > 1.0f ||
      placement.anchor.y < 0.0f || placement.anchor.y > 1.0f) {
    throw std::invalid_argument("sprite position and normalized anchor must be finite and in range [0, 1]");
  }
  Rect source = placement.source;
  if (source.x == 0.0f && source.y == 0.0f && source.width == 0.0f && source.height == 0.0f) {
    source = {0.0f, 0.0f, static_cast<float>(textureExtent.width),
              static_cast<float>(textureExtent.height)};
  }
  const glm::vec2 size = placement.size.value_or(glm::vec2{source.width, source.height});
  if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x <= 0.0f || size.y <= 0.0f) {
    throw std::invalid_argument("sprite placement size must have finite positive dimensions");
  }
  const glm::vec2 origin = placement.anchor * size;
  return {
      .destination = {position.x - origin.x, position.y - origin.y, size.x, size.y},
      .source = source,
      .origin = origin,
      .rotationRadians = placement.rotationRadians,
      .tint = placement.tint,
      .flipX = placement.flipX,
      .flipY = placement.flipY,
  };
}

}  // namespace

void SpriteBatch::drawAt(Texture& texture, glm::vec2 position, const SpritePlacement& placement) {
  if (!texture.impl_) {
    throw std::invalid_argument("cannot draw a moved-from sprite texture");
  }
  impl_->drawSprite(texture, makePlacedDraw(texture.impl_->textureExtent, position, placement));
}

void SpriteBatch::drawAt(Canvas& canvas, glm::vec2 position, const SpritePlacement& placement) {
  if (!canvas.impl_) {
    throw std::invalid_argument("cannot draw a moved-from canvas");
  }
  impl_->drawSprite(canvas, makePlacedDraw(canvas.impl_->canvasExtent, position, placement));
}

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

void SpriteBatch::drawRoundedRect(Rect rectangle, float radius, Color tint,
                                 std::uint32_t segmentsPerCorner) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("rounded rectangle tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateRoundedRect(rectangle, radius, segmentsPerCorner), tint);
}

void SpriteBatch::drawRoundedRectOutline(Rect rectangle, float radius, Color tint, float thickness,
                                         std::uint32_t segmentsPerCorner) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("rounded rectangle outline tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateRoundedRectOutline(rectangle, radius, thickness, segmentsPerCorner), tint);
}

void SpriteBatch::drawEllipse(glm::vec2 center, glm::vec2 radii, Color tint, std::uint32_t segments) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("ellipse tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateEllipse(center, radii, segments), tint);
}

void SpriteBatch::drawEllipseOutline(glm::vec2 center, glm::vec2 radii, Color tint, float thickness,
                                     std::uint32_t segments) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("ellipse outline tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateEllipseOutline(center, radii, thickness, segments), tint);
}

void SpriteBatch::drawPolygon(std::span<const glm::vec2> points, Color tint) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("polygon tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellatePolygon(points), tint);
}

void SpriteBatch::drawPolygonOutline(std::span<const glm::vec2> points, Color tint, float thickness) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("polygon outline tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellatePolygonOutline(points, thickness), tint);
}

void SpriteBatch::drawArc(glm::vec2 center, float radius, float startRadians, float sweepRadians,
                          Color tint, float thickness, std::uint32_t segments) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("arc tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateArc(center, radius, startRadians, sweepRadians, thickness, segments), tint);
}

void SpriteBatch::drawSector(glm::vec2 center, float radius, float startRadians, float sweepRadians,
                             Color tint, std::uint32_t segments) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("sector tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellateSector(center, radius, startRadians, sweepRadians, segments), tint);
}

void SpriteBatch::drawPolyline(std::span<const glm::vec2> points, Color tint, float thickness) {
  impl_->validateRecording();
  if (!isValidTint(tint)) {
    throw std::invalid_argument("polyline tint channels must be finite values in [0, 1]");
  }
  impl_->appendMesh(detail::tessellatePolyline(points, thickness), tint);
}

void SpriteBatch::pushTransform(glm::vec2 translation, float rotationRadians, glm::vec2 scale) {
  impl_->validateRecording();
  impl_->localTransform.push(translation, rotationRadians, scale);
}

void SpriteBatch::popTransform() {
  impl_->validateRecording();
  impl_->localTransform.pop();
}

void SpriteBatch::setBlendMode(BlendMode mode) {
  impl_->validateRecording();
  if (static_cast<std::size_t>(mode) >= impl_->pipelines.size()) {
    throw std::invalid_argument("sprite blend mode is invalid");
  }
  impl_->currentBlendMode = mode;
}

void SpriteBatch::setEffect(Effect& effect) {
  impl_->validateRecording();
  if (!effect.impl_) {
    throw std::invalid_argument("cannot set a moved-from render2d effect");
  }
  if (effect.impl_->context != impl_->context) {
    throw std::invalid_argument("effect and sprite batch must use the same graphics Device");
  }
  impl_->currentEffect = effect.impl_;
}

void SpriteBatch::clearEffect() {
  impl_->validateRecording();
  impl_->currentEffect.reset();
}

bool SpriteBatch::usesDevice(const graphics::Device& device) const noexcept {
  return impl_ && &impl_->device == &device;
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
