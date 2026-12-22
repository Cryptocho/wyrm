#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef WYRM_RENDER2D_TEST_EFFECT_SPIRV_HEADER
#error WYRM_RENDER2D_TEST_EFFECT_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_BAD_BINDING_SPIRV_HEADER
#error WYRM_RENDER2D_BAD_BINDING_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_UV_ONLY_SPIRV_HEADER
#error WYRM_RENDER2D_UV_ONLY_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_CONSTANT_SPIRV_HEADER
#error WYRM_RENDER2D_CONSTANT_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_RENDER2D_MALFORMED_PUSH_SPIRV_HEADER
#error WYRM_RENDER2D_MALFORMED_PUSH_SPIRV_HEADER must be provided by CMake
#endif
#include WYRM_RENDER2D_TEST_EFFECT_SPIRV_HEADER
#include WYRM_RENDER2D_BAD_BINDING_SPIRV_HEADER
#include WYRM_RENDER2D_UV_ONLY_SPIRV_HEADER
#include WYRM_RENDER2D_CONSTANT_SPIRV_HEADER
#include WYRM_RENDER2D_MALFORMED_PUSH_SPIRV_HEADER

namespace {

using wyrm::graphics::Pixel;
using wyrm::render2d::BlendMode;
using wyrm::render2d::Canvas;
using wyrm::render2d::CanvasLoadOp;
using wyrm::render2d::Effect;
using wyrm::render2d::Rect;
using wyrm::render2d::SpriteBatch;
using wyrm::render2d::SpritePlacement;
using wyrm::render2d::Texture;
using wyrm::render2d::TextureFilter;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

bool near(std::uint8_t actual, int expected, int tolerance = 10) {
  return std::abs(static_cast<int>(actual) - expected) <= tolerance;
}

void requirePixel(Pixel actual, Pixel expected, std::string_view message, int tolerance = 10) {
  if (!near(actual.r, expected.r, tolerance) || !near(actual.g, expected.g, tolerance) ||
      !near(actual.b, expected.b, tolerance) || !near(actual.a, expected.a, tolerance)) {
    throw std::runtime_error(std::string(message) + " (actual RGBA=" + std::to_string(actual.r) + "," +
                             std::to_string(actual.g) + "," + std::to_string(actual.b) + "," +
                             std::to_string(actual.a) + ")");
  }
}

Pixel pixelAt(std::span<const Pixel> pixels, wyrm::core::Extent2D extent, std::uint32_t x,
              std::uint32_t y) {
  return pixels[static_cast<std::size_t>(y) * extent.width + x];
}

void testCanvasAndOverlay(wyrm::graphics::Device& device, SpriteBatch& batch, Canvas& canvas,
                          Texture& halfRed, Texture& opaqueBlue) {
  batch.begin(canvas);
  batch.draw(halfRed, {0.0f, 0.0f, 2.0f, 2.0f});
  batch.flush();

  batch.begin();
  batch.draw(canvas, {0.0f, 0.0f, 2.0f, 2.0f});
  batch.drawRect({2.0f, 0.0f, 2.0f, 2.0f}, {0.0f, 1.0f, 0.0f, 1.0f});
  batch.flush();
  auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {255, 0, 0, 128},
               "sampling a transparent canvas must preserve premultiplied RGB and alpha");
  requirePixel(pixelAt(pixels, device.extent(), 3, 0), {0, 255, 0, 255},
               "native overlay must draw after canvas sampling in the same frame");

  batch.begin(canvas, CanvasLoadOp::Preserve);
  batch.draw(opaqueBlue, {1.0f, 0.0f, 1.0f, 2.0f});
  batch.flush();
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.draw(canvas, {0.0f, 0.0f, 2.0f, 2.0f});
  batch.flush();
  pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {255, 0, 0, 128},
               "CanvasLoadOp::Preserve must retain untouched pixels");
  requirePixel(pixelAt(pixels, device.extent(), 1, 0), {0, 0, 255, 255},
               "a later batch must sample newly written canvas pixels");

  device.clear({255, 255, 255, 255});
  batch.begin(canvas, CanvasLoadOp::Clear);
  batch.flush();
  batch.begin();
  batch.setBlendMode(BlendMode::Replace);
  batch.draw(canvas, {0.0f, 0.0f, 2.0f, 2.0f});
  batch.flush();
  pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {0, 0, 0, 0},
               "Replace must allow transparent canvas pixels to overwrite opaque content");
}

void testPathLoadedOfficialShader(wyrm::graphics::Device& device, Texture& halfRed) {
  Canvas canvas(device, {1, 1}, TextureFilter::Nearest);
  SpriteBatch batch(device, std::filesystem::path(WYRM_RENDER2D_DEFAULT_VERTEX_SPIRV_PATH),
                    std::filesystem::path(WYRM_RENDER2D_DEFAULT_FRAGMENT_SPIRV_PATH));
  device.clear({0, 0, 0, 0});
  batch.begin(canvas);
  batch.draw(halfRed, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();
  batch.begin();
  batch.draw(canvas, {8.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();
  auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 8, 0), {255, 0, 0, 128},
               "path-loaded Wyrm shader must pass the canvas premultiplication flag");
}

void testPathLoadedLegacyShader(wyrm::graphics::Device& device, Texture& halfRed) {
  SpriteBatch batch(device, std::filesystem::path(WYRM_RENDER2D_DEFAULT_VERTEX_SPIRV_PATH),
                    std::filesystem::path(WYRM_RENDER2D_LEGACY_TEST_SPIRV_PATH));
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.draw(halfRed, {9.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();
  const auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 9, 0), {255, 0, 0, 128},
               "path-loaded legacy custom shader must keep its 16-byte push constants");
}

void testOrderedBlends(wyrm::graphics::Device& device, SpriteBatch& batch, Texture& halfRed,
                       Texture& transparent) {
  device.clear({0, 0, 255, 255});
  batch.begin();
  batch.drawRect({0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.drawRect({1.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.drawRect({2.0f, 0.0f, 1.0f, 1.0f}, {0.5f, 0.5f, 0.5f, 1.0f});
  batch.drawRect({3.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.draw(halfRed, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.setBlendMode(BlendMode::Add);
  batch.draw(halfRed, {1.0f, 0.0f, 1.0f, 1.0f});
  batch.setBlendMode(BlendMode::Multiply);
  batch.draw(halfRed, {2.0f, 0.0f, 1.0f, 1.0f});
  batch.setBlendMode(BlendMode::Replace);
  batch.draw(transparent, {3.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();
  const auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {128, 0, 127, 255},
               "Alpha blend mode should use premultiplied source-over math");
  requirePixel(pixelAt(pixels, device.extent(), 1, 0), {128, 0, 255, 255},
               "Add blend mode should add RGB and preserve destination alpha");
  requirePixel(pixelAt(pixels, device.extent(), 2, 0), {128, 64, 64, 255},
               "Multiply blend mode should combine source RGB with destination and preserve alpha");
  requirePixel(pixelAt(pixels, device.extent(), 3, 0), {0, 0, 0, 0},
               "Replace blend mode should replace opaque destination with transparent source");
}

void testCanvasLinearSampling(wyrm::graphics::Device& device, SpriteBatch& batch) {
  constexpr std::array<Pixel, 2> texels{{{255, 0, 0, 255}, {0, 0, 255, 255}}};
  Texture source(device, {2, 1}, texels, TextureFilter::Nearest);
  Canvas linearCanvas(device, {2, 1}, TextureFilter::Linear);
  batch.begin(linearCanvas);
  batch.draw(source, {0.0f, 0.0f, 2.0f, 1.0f});
  batch.flush();
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.draw(linearCanvas, {0.0f, 0.0f, 4.0f, 1.0f});
  batch.flush();
  const auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 1, 0), {191, 0, 64, 255},
               "Canvas linear filtering should interpolate between adjacent source texels", 20);
}

void testParameterizedEffect(wyrm::graphics::Device& device, SpriteBatch& batch, Texture& opaqueRed,
                             Texture& halfBlue, Texture& opaqueBlue, Canvas& canvas) {
  bool bindingRejected = false;
  try {
    Effect invalid(device, std::span{wyrm::embedded::WYRM_RENDER2D_BAD_BINDING_SPIRV}, {"value"});
    (void)invalid;
  } catch (const std::invalid_argument& error) {
    const std::string_view message(error.what());
    bindingRejected = message.find("overlay") != std::string_view::npos &&
                      message.find("set 2 binding 0") != std::string_view::npos;
  }
  require(bindingRejected, "incompatible effect binding must be rejected with its name and set/binding");

  Effect effect(device, std::span{wyrm::embedded::WYRM_RENDER2D_TEST_EFFECT_SPIRV},
                {"spriteScale", "auxScale"});
  effect.setTexture(halfBlue);
  bool unknownRejected = false;
  try {
    effect.setParameter("missing", 1.0f);
  } catch (const std::invalid_argument& error) {
    unknownRejected = std::string_view(error.what()).find("missing") != std::string_view::npos;
  }
  require(unknownRejected, "unknown effect parameter diagnostics must identify the parameter");

  device.clear({0, 0, 0, 0});
  effect.setParameter("spriteScale", 0.25f);
  effect.setParameter("auxScale", 0.5f);
  batch.begin();
  batch.setEffect(effect);
  batch.draw(opaqueRed, {0.0f, 0.0f, 1.0f, 1.0f});
  effect.setTexture(opaqueBlue);
  effect.setParameter("spriteScale", 0.75f);
  effect.setParameter("auxScale", 0.25f);
  batch.draw(opaqueRed, {1.0f, 0.0f, 1.0f, 1.0f});
  batch.clearEffect();
  batch.flush();
  auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {128, 0, 128, 128},
               "queued effect draws must snapshot numeric values and auxiliary texture binding");
  requirePixel(pixelAt(pixels, device.extent(), 1, 0), {191, 0, 64, 255},
               "later effect draws must snapshot updated values and texture without rebuilding the shader");

  effect.setParameter("spriteScale", 1.0f);
  effect.setParameter("auxScale", -0.0f);
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.setEffect(effect);
  batch.draw(opaqueRed, {2.0f, 0.0f, 1.0f, 1.0f});
  effect.setParameter("auxScale", 0.0f);
  batch.draw(opaqueRed, {3.0f, 0.0f, 1.0f, 1.0f});
  batch.clearEffect();
  batch.flush();
  pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 2, 0), {0, 255, 0, 255},
               "negative-zero effect parameter snapshot must remain distinct");
  requirePixel(pixelAt(pixels, device.extent(), 3, 0), {255, 0, 0, 255},
               "positive-zero effect parameter snapshot must remain distinct");

  Canvas auxiliaryCanvas(device, {1, 1}, TextureFilter::Nearest);
  batch.begin(auxiliaryCanvas);
  batch.draw(halfBlue, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();
  effect.setTexture(auxiliaryCanvas);
  effect.setParameter("spriteScale", 0.0f);
  effect.setParameter("auxScale", 1.0f);
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.setEffect(effect);
  batch.draw(opaqueRed, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.clearEffect();
  batch.flush();
  pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 0, 0), {0, 0, 255, 128},
               "additional canvas sampling must not premultiply its RGB twice");

  effect.setTexture(canvas);
  batch.begin(canvas, CanvasLoadOp::Clear);
  batch.setEffect(effect);
  bool feedbackRejected = false;
  try {
    batch.draw(opaqueRed, {0.0f, 0.0f, 1.0f, 1.0f});
  } catch (const std::logic_error& error) {
    feedbackRejected = std::string_view(error.what()).find("active write target") != std::string_view::npos;
  }
  require(feedbackRejected, "an effect's auxiliary texture must not sample the active canvas target");
  batch.flush();
  effect.clearTexture();

  batch.begin(canvas, CanvasLoadOp::Preserve);
  bool primaryFeedbackRejected = false;
  try {
    batch.draw(canvas, {0.0f, 0.0f, 1.0f, 1.0f});
  } catch (const std::logic_error&) {
    primaryFeedbackRejected = true;
  }
  require(primaryFeedbackRejected, "a canvas must not sample itself as the active write target");
  batch.flush();
}

void testEffectsWithoutPushConstants(wyrm::graphics::Device& device, SpriteBatch& batch,
                                     Texture& white) {
  bool malformedPushRejected = false;
  try {
    Effect invalid(device, std::span{wyrm::embedded::WYRM_RENDER2D_MALFORMED_PUSH_SPIRV}, {});
    (void)invalid;
  } catch (const std::invalid_argument& error) {
    malformedPushRejected =
        std::string_view(error.what()).find("push block") != std::string_view::npos;
  }
  require(malformedPushRejected, "an incomplete present effect push block must be rejected");

  Effect uvEffect(device, std::span{wyrm::embedded::WYRM_RENDER2D_UV_ONLY_SPIRV}, {});
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.setEffect(uvEffect);
  batch.draw(white, {0.0f, 0.0f, 4.0f, 4.0f});
  batch.clearEffect();
  batch.flush();
  auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 2, 2), {159, 159, 0, 255},
               "a UV-only effect without fragment push constants must draw using the vertex extent",
               18);

  Effect constantEffect(device, std::span{wyrm::embedded::WYRM_RENDER2D_CONSTANT_SPIRV}, {});
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.setEffect(constantEffect);
  batch.draw(white, {4.0f, 0.0f, 2.0f, 2.0f});
  batch.clearEffect();
  batch.flush();
  pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 4, 1), {64, 128, 191, 255},
               "a constant effect without fragment inputs, resources, or push constants must draw");
}

void testPlacementAndTransform(wyrm::graphics::Device& device, SpriteBatch& batch, Texture& white) {
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.pushTransform({8.0f, 0.0f}, 0.0f, {1.0f, 1.0f});
  batch.drawAt(white, {4.0f, 4.0f}, SpritePlacement{.size = glm::vec2{2.0f, 2.0f},
                                                    .anchor = {1.0f, 1.0f}});
  batch.popTransform();
  batch.flush();
  const auto pixels = device.pixels();
  requirePixel(pixelAt(pixels, device.extent(), 10, 2), {255, 255, 255, 255},
               "drawAt anchor and local transform should reach the vertex path");
  requirePixel(pixelAt(pixels, device.extent(), 9, 1), {0, 0, 0, 0},
               "drawAt anchor must remain at the supplied position during transform");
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
      throw std::invalid_argument("usage: wyrm_render2d_compositing_test [--validation]");
    }

    constexpr wyrm::core::Extent2D extent{32, 16};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
    SpriteBatch batch(device);
    Canvas canvas(device, {2, 2}, TextureFilter::Nearest);
    const std::array<Pixel, 1> halfRedPixel{{{255, 0, 0, 128}}};
    const std::array<Pixel, 1> opaqueRedPixel{{{255, 0, 0, 255}}};
    const std::array<Pixel, 1> halfBluePixel{{{0, 0, 255, 128}}};
    const std::array<Pixel, 1> opaqueBluePixel{{{0, 0, 255, 255}}};
    const std::array<Pixel, 1> transparentPixel{{{255, 255, 255, 0}}};
    const std::array<Pixel, 1> whitePixel{{{255, 255, 255, 255}}};
    Texture halfRed(device, {1, 1}, halfRedPixel);
    Texture opaqueRed(device, {1, 1}, opaqueRedPixel);
    Texture halfBlue(device, {1, 1}, halfBluePixel);
    Texture opaqueBlue(device, {1, 1}, opaqueBluePixel);
    Texture transparent(device, {1, 1}, transparentPixel);
    Texture white(device, {1, 1}, whitePixel);

    testCanvasAndOverlay(device, batch, canvas, halfRed, opaqueBlue);
    testPathLoadedOfficialShader(device, halfRed);
    testPathLoadedLegacyShader(device, halfRed);
    testOrderedBlends(device, batch, halfRed, transparent);
    testCanvasLinearSampling(device, batch);
    testParameterizedEffect(device, batch, opaqueRed, halfBlue, opaqueBlue, canvas);
    testEffectsWithoutPushConstants(device, batch, white);
    testPlacementAndTransform(device, batch, white);
    std::cout << "render2d compositing tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "render2d compositing test failed: " << error.what() << '\n';
    return 1;
  }
}
