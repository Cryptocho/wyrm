#include "observatory.hpp"

#ifdef WYRM_SHOWCASE_TEST_MIXED
#include "instrument.hpp"
#include <wyrm/render2d.hpp>
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

void verifyThreeDimensionalScene(std::span<const wyrm::graphics::Pixel> pixels,
                                wyrm::core::Extent2D extent) {
  const std::size_t expectedCount = static_cast<std::size_t>(extent.width) * extent.height;
  require(pixels.size() == expectedCount, "showcase readback size does not match the configured extent");

  std::size_t warmPixels = 0;
  std::size_t brightPixels = 0;
  std::size_t coolSky = 0;
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    const auto& pixel = pixels[i];
    const std::size_t x = i % extent.width;
    const std::size_t y = i / extent.width;
    if (y < extent.height / 4 && pixel.b > pixel.r && pixel.g > pixel.r) ++coolSky;
    if (x < extent.width * 2 / 5 || x > extent.width * 3 / 5 ||
        y < extent.height / 4 || y > extent.height * 3 / 5) {
      continue;
    }
    if (pixel.r > 64 && pixel.r > pixel.g + 14 && pixel.g > pixel.b + 5) ++warmPixels;
    if (std::max({pixel.r, pixel.g, pixel.b}) > 180) ++brightPixels;
  }
  require(warmPixels >= 300 && brightPixels >= 300,
          "3D showcase is missing its warm, illuminated focal point");
  require(coolSky >= pixels.size() / 100,
          "3D showcase background did not retain its midnight-teal palette");
}

#ifdef WYRM_SHOWCASE_TEST_MIXED
void verifyMixedOverlay(std::span<const wyrm::graphics::Pixel> before,
                        std::span<const wyrm::graphics::Pixel> after,
                        wyrm::core::Extent2D extent) {
  require(before.size() == after.size(), "mixed overlay readback extents differ");
  std::size_t changed = 0;
  for (std::size_t i = 0; i < before.size(); ++i) {
    if (before[i] == after[i]) continue;
    const std::size_t y = i / extent.width;
    require(y < extent.height / 3 || y >= extent.height * 2 / 3,
            "mixed overlay unexpectedly replaced the center of the 3D scene");
    ++changed;
  }
  require(changed >= 200, "mixed showcase celestial 2D overlay was not composited");
}
#endif

void run(bool validation) {
  const wyrm::core::Extent2D extent{960, 540};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
  wyrm::render3d::Renderer renderer(device);
  auto settings = renderer.settings();
  settings.exposureEV = -0.75f;
  renderer.setSettings(settings);
  auto scene = observatory::makeScene();
  renderer.renderFrame(scene);
  const std::span<const wyrm::graphics::Pixel> basePixels = device.pixels();
  verifyThreeDimensionalScene(basePixels, extent);

#ifdef WYRM_SHOWCASE_TEST_MIXED
  const std::vector<wyrm::graphics::Pixel> before(basePixels.begin(), basePixels.end());
  auto atlas = wyrm::examples::makeInstrumentTexture(device);
  wyrm::render2d::SpriteBatch sprites(device);
  sprites.begin();
  wyrm::examples::drawInstrumentHud(sprites, atlas, extent);
  sprites.flush();
  verifyMixedOverlay(before, device.pixels(), extent);
#endif
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const bool validation = argc == 2 && std::string_view(argv[1]) == "--validation";
    if (argc > 1 && !validation) {
      throw std::invalid_argument("usage: wyrm_showcase_pixels_test [--validation]");
    }
    run(validation);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Showcase pixels: " << error.what() << '\n';
    return 1;
  }
}
