#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using wyrm::graphics::Pixel;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

Pixel pixelAt(std::span<const Pixel> pixels, wyrm::core::Extent2D extent,
              std::uint32_t x, std::uint32_t y) {
  return pixels[static_cast<std::size_t>(y) * extent.width + x];
}

void requirePixel(Pixel actual, Pixel expected, std::string_view message) {
  constexpr int tolerance = 10;
  const auto close = [tolerance](std::uint8_t value, int reference) {
    return std::abs(static_cast<int>(value) - reference) <= tolerance;
  };
  require(close(actual.r, expected.r) && close(actual.g, expected.g) &&
              close(actual.b, expected.b) && close(actual.a, expected.a),
          message);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
    validation = true;
#endif
    for (int i = 1; i < argc; ++i) {
      if (std::string_view(argv[i]) == "--validation") {
        validation = true;
      } else {
        throw std::invalid_argument("usage: wyrm_render2d_geometry_render_test [--validation]");
      }
    }

    constexpr wyrm::core::Extent2D extent{64, 64};
    constexpr Pixel background{0, 0, 0, 255};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
    wyrm::render2d::SpriteBatch batch(device);

    device.clear(background);
    batch.begin();
    batch.pushClipRect({20.0f, 20.0f, 8.0f, 8.0f});
    batch.pushTransform({20.0f, 20.0f});
    batch.drawRoundedRect({0.0f, 0.0f, 16.0f, 16.0f}, 4.0f, {1.0f, 0.0f, 0.0f, 1.0f});
    batch.popTransform();
    batch.popClipRect();
    const std::array<glm::vec2, 3> corner{{{40.0f, 12.0f}, {50.0f, 12.0f}, {50.0f, 22.0f}}};
    batch.drawPolyline(corner, {1.0f, 0.0f, 0.0f, 0.5f}, 4.0f);
    batch.flush();

    const std::span<const Pixel> pixels = device.pixels();
    requirePixel(pixelAt(pixels, extent, 22, 22), {255, 0, 0, 255},
                 "transformed rounded rectangle should render inside its screen-space clip");
    requirePixel(pixelAt(pixels, extent, 29, 22), background,
                 "screen-space clipping should constrain transformed geometry");
    requirePixel(pixelAt(pixels, extent, 20, 20), background,
                 "rounded rectangle should leave its clipped corner transparent");
    requirePixel(pixelAt(pixels, extent, 49, 12), {128, 0, 0, 255},
                 "translucent polyline join should composite once without an overlapping segment");
    requirePixel(pixelAt(pixels, extent, 51, 10), {128, 0, 0, 255},
                 "translucent polyline join should render its outer miter exactly once");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "render2d geometry render test failed: " << error.what() << '\n';
    return 1;
  }
}
