#pragma once

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace wyrm::examples {

struct CommandLine final {
  std::string scene;
  std::uint32_t frames = 1;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool framesSpecified = false;
  bool headless = false;
  bool validation =
#ifdef WYRM_DEFAULT_VALIDATION
      true;
#else
      false;
#endif
  std::filesystem::path assets;
  std::filesystem::path screenshot;
};

inline std::uint32_t parseUnsigned(std::string_view value, std::string_view option) {
  std::uint32_t parsed = 0;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (error != std::errc{} || end != value.data() + value.size() || parsed == 0)
    throw std::invalid_argument(std::string(option) + " must be a positive integer");
  return parsed;
}

inline CommandLine parseCommandLine(int argc, char** argv, std::string_view defaultScene,
                                    bool desktop = false) {
  CommandLine options;
  options.scene = defaultScene;
  const bool has3DRenderer = defaultScene == "3d" || defaultScene == "mixed";
  const auto valueFor = [&](int& index, std::string_view option) -> std::string_view {
    if (index + 1 >= argc || argv[index + 1][0] == '\0' ||
        std::string_view(argv[index + 1]).starts_with("--"))
      throw std::invalid_argument(std::string(option) + " requires a non-empty value");
    return argv[++index];
  };
  const auto require3D = [&](std::string_view option) {
    if (!has3DRenderer)
      throw std::invalid_argument(std::string(option) + " is only available to 3D examples");
  };

  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--headless") {
      require3D(argument);
      if (desktop) throw std::invalid_argument("--headless is only available to offscreen examples");
      options.headless = true;
    } else if (argument == "--validation") {
      options.validation = true;
    } else if (argument == "--no-validation") {
      options.validation = false;
    } else if (argument == "--frames") {
      options.frames = parseUnsigned(valueFor(index, argument), argument);
      options.framesSpecified = true;
    } else if (argument == "--width") {
      require3D(argument);
      options.width = parseUnsigned(valueFor(index, argument), argument);
    } else if (argument == "--height") {
      require3D(argument);
      options.height = parseUnsigned(valueFor(index, argument), argument);
    } else if (argument == "--scene") {
      options.scene = valueFor(index, argument);
    } else if (argument == "--assets") {
      require3D(argument);
      options.assets = valueFor(index, argument);
    } else if (argument == "--screenshot") {
      options.screenshot = valueFor(index, argument);
    } else if (argument == "--help" || argument == "-h") {
      std::cout << argv[0] << " [--scene " << defaultScene << "] [--frames N] [--screenshot PNG]"
                << " [--validation|--no-validation]";
      if (has3DRenderer) {
        std::cout << " [--width W --height H]";
#ifdef WYRM_WITH_ASSETS
        std::cout << " [--assets DIR]";
#endif
        if (!desktop) std::cout << " [--headless]";
        std::cout << '\n';
#ifdef WYRM_WITH_ASSETS
        std::cout << "DIR holds the five Sun Archive component GLBs.\n";
#endif
      } else {
        std::cout << '\n';
      }
      if (desktop) std::cout << "Move with WASD/QE, look with the arrow keys, hold Shift to move faster, Esc to quit.\n";
      std::exit(EXIT_SUCCESS);
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(argument));
    }
  }

  if (options.scene.empty()) throw std::invalid_argument("scene name must not be empty");
#ifndef WYRM_WITH_ASSETS
  if (!options.assets.empty())
    throw std::invalid_argument(
        "GLB assets require WYRM_MODULES=assets (or legacy WYRM_BUILD_ASSETS=ON)");
#endif
  return options;
}

}  // namespace wyrm::examples
