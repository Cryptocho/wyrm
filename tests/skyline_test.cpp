#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using wyrm::graphics::Pixel;

bool near(std::uint8_t actual, int expected, int tolerance = 2) {
  return std::abs(static_cast<int>(actual) - expected) <= tolerance;
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void requireColor(Pixel actual, Pixel expected, std::string_view message) {
  require(near(actual.r, expected.r) && near(actual.g, expected.g) && near(actual.b, expected.b) &&
              near(actual.a, expected.a),
          message);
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
      throw std::invalid_argument("usage: wyrm_skyline_test [--validation]");
    }

    constexpr wyrm::core::Extent2D extent{8, 6};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});
    const std::array<Pixel, 2> atlas{{{255, 0, 0, 255}, {0, 255, 0, 128}}};
    wyrm::render2d::Texture texture(device, {2, 1}, atlas);
    wyrm::render2d::SpriteBatch batch(device);
    wyrm::render2d::SpriteBatch secondBatch(device);
    device.clear({20, 30, 40, 255});
    batch.begin();
    batch.draw(texture, {0.0f, 0.0f, 4.0f, 3.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
    batch.draw(texture, {4.0f, 0.0f, 4.0f, 3.0f}, {1.0f, 0.0f, 1.0f, 1.0f});
    batch.draw(texture, {0.0f, 3.0f, 4.0f, 3.0f}, {0.0f, 0.0f, 1.0f, 1.0f},
               {0.5f, 0.25f, 1.0f, 1.0f});
    batch.flush();
    secondBatch.begin();
    secondBatch.draw(texture, {4.0f, 3.0f, 4.0f, 3.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
    secondBatch.flush();

    const auto pixels = device.pixels();
    requireColor(pixels[1 * extent.width + 2], {255, 0, 0, 255}, "atlas source rectangle must select the opaque red texel");
    requireColor(pixels[1 * extent.width + 6], {10, 143, 20, 255},
                 "half-alpha atlas texel must composite over the clear color");
    requireColor(pixels[4 * extent.width + 2], {128, 0, 0, 255}, "sprite tint must modulate sampled color");
    requireColor(pixels[4 * extent.width + 6], {255, 0, 0, 255},
                 "a second batch may flush into the same active device slot");

    for (int frame = 0; frame < 4; ++frame) {
      device.clear({20, 30, 40, 255});
      batch.begin();
      batch.draw(texture, {0.0f, 0.0f, 4.0f, 6.0f}, {0.0f, 0.0f, 1.0f, 1.0f});
      batch.flush();
      secondBatch.begin();
      secondBatch.draw(texture, {4.0f, 0.0f, 4.0f, 6.0f}, {1.0f, 0.0f, 1.0f, 1.0f});
      secondBatch.flush();
    }
    const auto alternatingPixels = device.pixels();
    requireColor(alternatingPixels[1 * extent.width + 2], {255, 0, 0, 255},
                 "first batch must remain correct across alternating in-flight slots");
    requireColor(alternatingPixels[1 * extent.width + 6], {10, 143, 20, 255},
                 "second batch must remain correct across alternating in-flight slots");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Skyline 2D rendering: " << error.what() << '\n';
    return 1;
  }
}
