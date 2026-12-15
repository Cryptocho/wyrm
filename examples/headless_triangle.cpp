#include <wyrm/graphics/device.hpp>

#include "triangle.hpp"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef WYRM_VERTEX_SPIRV_HEADER
#error WYRM_VERTEX_SPIRV_HEADER must be provided by CMake
#endif
#ifndef WYRM_FRAGMENT_SPIRV_HEADER
#error WYRM_FRAGMENT_SPIRV_HEADER must be provided by CMake
#endif

#include WYRM_VERTEX_SPIRV_HEADER
#include WYRM_FRAGMENT_SPIRV_HEADER

namespace {

std::uint32_t parseFrames(std::string_view text) {
  std::uint32_t frames = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), frames);
  if (error != std::errc{} || end != text.data() + text.size() || frames == 0) {
    throw std::invalid_argument("--frames must be a positive integer");
  }
  return frames;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
    validation = true;
#endif
    std::uint32_t frames = 1;
    std::filesystem::path screenshot;

    for (int i = 1; i < argc; ++i) {
      const std::string_view arg(argv[i]);
      if (arg == "--headless") {
        continue;
      }
      if (arg == "--validation") {
        validation = true;
      } else if (arg == "--no-validation") {
        validation = false;
      } else if (arg == "--frames") {
        if (++i >= argc) {
          throw std::invalid_argument("--frames requires a value");
        }
        frames = parseFrames(argv[i]);
      } else if (arg == "--screenshot") {
        if (++i >= argc) {
          throw std::invalid_argument("--screenshot requires a path");
        }
        screenshot = argv[i];
        if (screenshot.empty()) {
          throw std::invalid_argument("--screenshot path must not be empty");
        }
      } else {
        throw std::invalid_argument("unknown argument: " + std::string(arg));
      }
    }

    constexpr wyrm::core::Extent2D extent{64, 64};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
    wyrm::examples::TriangleRenderer triangle(device, wyrm::embedded::WYRM_VERTEX_SPIRV,
                                             wyrm::embedded::WYRM_FRAGMENT_SPIRV);
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
      triangle.render();
    }
    if (!screenshot.empty()) {
      device.savePng(screenshot);
    }

    const auto pixels = device.pixels();
    const auto foreground = pixels[(extent.height / 2) * extent.width + extent.width / 2];
    const auto background = pixels[2 * extent.width + 2];

    std::cout << "Headless Vulkan triangle; foreground=" << static_cast<int>(foreground.r) << ','
              << static_cast<int>(foreground.g) << ',' << static_cast<int>(foreground.b) << " background="
              << static_cast<int>(background.r) << ',' << static_cast<int>(background.g) << ','
              << static_cast<int>(background.b);
    if (!screenshot.empty()) {
      std::cout << " screenshot=" << screenshot.string();
    }
    if (validation) {
      std::cout << " validation=enabled";
    }
    std::cout << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Headless example failed: " << error.what() << '\n';
    return 1;
  }
}
