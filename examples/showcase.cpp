#include "observatory.hpp"
#include "cli.hpp"
#ifdef WYRM_SHOWCASE_WITH_2D
#include "instrument.hpp"
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>
#ifdef WYRM_SHOWCASE_WITH_2D
#include <wyrm/render2d.hpp>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef WYRM_SHOWCASE_SCENE
#error WYRM_SHOWCASE_SCENE must be provided by CMake
#endif

namespace {

constexpr std::string_view kScene = WYRM_SHOWCASE_SCENE;
constexpr wyrm::core::Extent2D kExtent{1280, 720};

void verifyThreeDimensionalScene(std::span<const wyrm::graphics::Pixel> pixels) {
  const auto expectedCount = static_cast<std::size_t>(kExtent.width) * kExtent.height;
  if (pixels.size() != expectedCount) {
    throw std::runtime_error("3D showcase readback size did not match the configured extent");
  }

  std::size_t warmPixels = 0;
  std::size_t brightPixels = 0;
  std::size_t coolSky = 0;
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    const auto& pixel = pixels[i];
    const auto x = i % kExtent.width;
    const auto y = i / kExtent.width;
    if (y < kExtent.height / 4 && pixel.b > pixel.r && pixel.g > pixel.r) {
      ++coolSky;
    }
    if (x < kExtent.width * 2 / 5 || x > kExtent.width * 3 / 5 ||
        y < kExtent.height / 4 || y > kExtent.height * 3 / 5) {
      continue;
    }
    if (pixel.r > 64 && pixel.r > pixel.g + 14 && pixel.g > pixel.b + 5) {
      ++warmPixels;
    }
    if (std::max({pixel.r, pixel.g, pixel.b}) > 180) {
      ++brightPixels;
    }
  }
  if (warmPixels < 300 || brightPixels < 300) {
    throw std::runtime_error("3D Sun Archive scene is missing its warm illuminated focal point");
  }

  if (coolSky < pixels.size() / 100) {
    throw std::runtime_error("3D Sun Archive background did not retain its midnight-teal palette");
  }
}

#ifdef WYRM_SHOWCASE_WITH_2D
void drawInstrumentOverlay(wyrm::render2d::SpriteBatch& batch, wyrm::render2d::Texture& atlas) {
  batch.begin();
  wyrm::examples::drawInstrumentHud(batch, atlas, kExtent);
  batch.flush();
}

void verifyMixedOverlay(std::span<const wyrm::graphics::Pixel> before,
                        std::span<const wyrm::graphics::Pixel> after) {
  std::size_t changed = 0;
  for (std::size_t i = 0; i < before.size(); ++i) {
    if (before[i] == after[i]) {
      continue;
    }
    const auto y = i / kExtent.width;
    if (y >= kExtent.height / 3 && y < kExtent.height * 2 / 3) {
      throw std::runtime_error("mixed overlay unexpectedly replaced the center of the 3D scene");
    }
    ++changed;
  }
  if (changed < 200) {
    throw std::runtime_error("mixed showcase celestial 2D overlay was not composited over the 3D scene");
  }
}
#endif

}  // namespace

int main(int argc, char** argv) {
  try {
    const auto options = wyrm::examples::parseCommandLine(argc, argv, kScene);
    if (options.scene != kScene) {
      throw std::invalid_argument("this executable contains the '" + std::string(kScene) + "' scene");
    }

    wyrm::graphics::Device device({.extent = kExtent, .enableValidation = options.validation});
    auto scene = observatory::makeScene();
    wyrm::render3d::Renderer renderer(device);
#ifdef WYRM_SHOWCASE_WITH_2D
    auto instrument = wyrm::examples::makeInstrumentTexture(device);
    wyrm::render2d::SpriteBatch sprites(device);
#endif

    for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
      device.clear({3, 8, 16, 255});
      renderer.drawBackground(scene);
      renderer.draw(scene);
      const bool checkFrame = options.selfTest && frame == options.frames - 1;
#ifdef WYRM_SHOWCASE_WITH_2D
      std::vector<wyrm::graphics::Pixel> beforeOverlay;
#endif
      if (checkFrame) {
        const auto pixels = device.pixels();
        verifyThreeDimensionalScene(pixels);
#ifdef WYRM_SHOWCASE_WITH_2D
        beforeOverlay.assign(pixels.begin(), pixels.end());
#endif
      }
#ifdef WYRM_SHOWCASE_WITH_2D
      drawInstrumentOverlay(sprites, instrument);
      if (checkFrame) {
        verifyMixedOverlay(beforeOverlay, device.pixels());
      }
#endif
    }
    if (!options.screenshot.empty()) {
      device.savePng(options.screenshot);
    }
    std::cout << "Rendered the " << kScene << " Sun Archive scene at " << kExtent.width << 'x' << kExtent.height
              << " for " << options.frames << " frame(s)\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Showcase failed: " << error.what() << '\n';
    return 1;
  }
}
