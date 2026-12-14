#include <wyrm/graphics/offscreen_renderer.hpp>

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifndef WYRM_VERTEX_SPIRV_FILE
#error WYRM_VERTEX_SPIRV_FILE must be provided by CMake
#endif
#ifndef WYRM_FRAGMENT_SPIRV_FILE
#error WYRM_FRAGMENT_SPIRV_FILE must be provided by CMake
#endif

namespace {

bool near(std::uint8_t value, int expected, int tolerance = 3) {
  return static_cast<int>(value) >= expected - tolerance && static_cast<int>(value) <= expected + tolerance;
}

void verifyPattern(const wyrm::graphics::OffscreenRenderer& renderer) {
  const auto extent = renderer.extent();
  const wyrm::graphics::Pixel foreground = renderer.pixelAt(extent.width / 2, extent.height / 2);
  const wyrm::graphics::Pixel background = renderer.pixelAt(2, 2);
  if (foreground.r < 230 || foreground.g < 45 || foreground.g > 65 || foreground.b < 15 || foreground.b > 40 ||
      foreground.a < 250) {
    throw std::runtime_error("foreground pixel did not match the triangle; got " + std::to_string(foreground.r) + "," +
                             std::to_string(foreground.g) + "," + std::to_string(foreground.b) + "," +
                             std::to_string(foreground.a));
  }
  if (!near(background.r, 10) || !near(background.g, 20) || !near(background.b, 31) || background.a < 250) {
    throw std::runtime_error("background pixel did not match the clear color; got " + std::to_string(background.r) + "," +
                             std::to_string(background.g) + "," + std::to_string(background.b) + "," +
                             std::to_string(background.a));
  }
}

std::vector<wyrm::graphics::Pixel> renderAndVerify(const wyrm::graphics::OffscreenConfig& config, std::uint32_t frames,
                                                   const std::filesystem::path& screenshot, bool checkSingleton) {
  wyrm::graphics::OffscreenRenderer renderer(config);
  if (checkSingleton) {
    bool rejectedSecondContext = false;
    try {
      wyrm::graphics::OffscreenRenderer duplicate(config);
    } catch (const std::runtime_error& error) {
      rejectedSecondContext = std::string_view(error.what()).find("only one active Wyrm offscreen renderer") !=
                              std::string_view::npos;
      if (!rejectedSecondContext) {
        throw;
      }
    }
    if (!rejectedSecondContext) {
      throw std::runtime_error("a second simultaneous LVK context was not rejected");
    }
  }

  for (std::uint32_t frame = 0; frame < frames; ++frame) {
    renderer.render();
  }
  verifyPattern(renderer);
  if (!screenshot.empty()) {
    renderer.savePng(screenshot);
  }
  return {renderer.pixels().begin(), renderer.pixels().end()};
}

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
    bool checkResourceLifecycle = false;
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
      } else if (arg == "--self-test") {
        checkResourceLifecycle = true;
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

    wyrm::graphics::OffscreenConfig config;
    config.extent = {64, 64};
    config.vertexSpirvPath = WYRM_VERTEX_SPIRV_FILE;
    config.fragmentSpirvPath = WYRM_FRAGMENT_SPIRV_FILE;
    config.enableValidation = validation;

    std::vector<wyrm::graphics::Pixel> pixels =
        renderAndVerify(config, frames, checkResourceLifecycle ? std::filesystem::path{} : screenshot, checkResourceLifecycle);
    if (checkResourceLifecycle) {
      std::vector<wyrm::graphics::Pixel> nextRender = renderAndVerify(config, 1, screenshot, false);
      if (pixels != nextRender) {
        throw std::runtime_error("render output changed after LVK context destruction and recreation");
      }
      pixels = std::move(nextRender);
    }

    const auto foreground = pixels[32 * config.extent.width + 32];
    const auto background = pixels[2 * config.extent.width + 2];

    std::cout << "Headless Vulkan triangle passed; foreground=" << static_cast<int>(foreground.r) << ','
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
