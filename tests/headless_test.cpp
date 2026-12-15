#include <wyrm/graphics/device.hpp>

#include "triangle.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef WYRM_VERTEX_SPIRV_HEADER
#error WYRM_VERTEX_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_FRAGMENT_SPIRV_HEADER
#error WYRM_FRAGMENT_SPIRV_HEADER must be provided by CMake
#endif

#include WYRM_VERTEX_SPIRV_HEADER
#include WYRM_FRAGMENT_SPIRV_HEADER

namespace {

using wyrm::graphics::Pixel;

bool near(std::uint8_t actual, int expected, int tolerance = 3) {
  return static_cast<int>(actual) >= expected - tolerance && static_cast<int>(actual) <= expected + tolerance;
}

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

std::vector<Pixel> renderAndCheck(bool validation) {
  constexpr wyrm::core::Extent2D extent{64, 64};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
  wyrm::examples::TriangleRenderer triangle(device, wyrm::embedded::WYRM_VERTEX_SPIRV,
                                           wyrm::embedded::WYRM_FRAGMENT_SPIRV);
  triangle.render();
  const auto pixels = device.pixels();
  const Pixel foreground = pixels[(extent.height / 2) * extent.width + extent.width / 2];
  const Pixel background = pixels[2 * extent.width + 2];
  require(foreground.r >= 230 && foreground.g >= 45 && foreground.g <= 65 && foreground.b >= 15 &&
              foreground.b <= 40 && foreground.a >= 250,
          "triangle center pixel must retain its expected foreground color");
  require(near(background.r, 10) && near(background.g, 20) && near(background.b, 31) && background.a >= 250,
          "off-triangle pixel must retain the expected opaque clear color");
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
      throw std::invalid_argument("usage: wyrm_headless_test [--validation]");
    }

    const std::vector<Pixel> first = renderAndCheck(validation);
    require(first == renderAndCheck(validation),
            "the custom-shader triangle must remain byte-identical after Device context recreation");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Headless triangle: " << error.what() << '\n';
    return 1;
  }
}
