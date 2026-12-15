#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace wyrm::examples {

struct CommandLine final {
  std::string scene;
  std::string camera = "hero";
  std::uint32_t frames = 1;
  std::uint32_t frame = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool cameraExplicit = false;
  bool framesSpecified = false;
  bool headless = false;
  bool validationSync = false;
  bool playPath = false;
  bool stats = false;
  bool validation =
#ifdef WYRM_DEFAULT_VALIDATION
      true;
#else
      false;
#endif
  std::filesystem::path assets;
  std::string component;
  std::vector<std::filesystem::path> reloads;
  std::filesystem::path screenshot;
  std::filesystem::path sequenceDir;
  std::string debug = "final";
  std::vector<std::string> disableEffects;
  std::vector<std::string> enableEffects;
  std::optional<float> exposure;
};

inline constexpr std::array<std::string_view, 5> kAssetComponentNames{
    "meridian", "orbits", "shrine", "arcade", "dressing"};

inline std::uint32_t parseUnsigned(std::string_view value, std::string_view option, bool allowZero = false) {
  std::uint32_t parsed = 0;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (error != std::errc{} || end != value.data() + value.size() || (!allowZero && parsed == 0))
    throw std::invalid_argument(std::string(option) + " must be " +
                                (allowZero ? "an unsigned integer" : "a positive integer"));
  return parsed;
}

inline CommandLine parseCommandLine(int argc, char** argv, std::string_view defaultScene,
                                    bool desktop = false) {
  CommandLine options;
  options.scene = defaultScene;
  bool validationDisabledExplicit = false;
  const bool has3DRenderer = defaultScene == "3d" || defaultScene == "mixed";
  const auto valueFor = [&](int& index, std::string_view option) -> std::string_view {
    if (index + 1 >= argc || argv[index + 1][0] == '\0' ||
        std::string_view(argv[index + 1]).starts_with("--"))
      throw std::invalid_argument(std::string(option) + " requires a non-empty value");
    return argv[++index];
  };
  const auto requireRendererSettings = [&](std::string_view option) {
    if (!has3DRenderer)
      throw std::invalid_argument(std::string(option) + " is only available to 3D examples");
  };
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--headless") {
      if (!has3DRenderer || desktop)
        throw std::invalid_argument("--headless is only available to offscreen 3D examples");
      options.headless = true;
    } else if (argument == "--validation") {
      options.validation = true;
      validationDisabledExplicit = false;
    } else if (argument == "--no-validation") {
      options.validation = false;
      validationDisabledExplicit = true;
    } else if (argument == "--validation-sync") {
      requireRendererSettings(argument);
      options.validationSync = true;
    } else if (argument == "--stats") {
      requireRendererSettings(argument);
      options.stats = true;
    } else if (argument == "--play-path") {
      requireRendererSettings(argument);
      options.playPath = true;
    } else if (argument == "--frames") {
      options.frames = parseUnsigned(valueFor(index, argument), argument);
      options.framesSpecified = true;
    } else if (argument == "--frame") {
      requireRendererSettings(argument);
      options.frame = parseUnsigned(valueFor(index, argument), argument, true);
    } else if (argument == "--width") {
      requireRendererSettings(argument);
      options.width = parseUnsigned(valueFor(index, argument), argument);
    } else if (argument == "--height") {
      requireRendererSettings(argument);
      options.height = parseUnsigned(valueFor(index, argument), argument);
    } else if (argument == "--scene") {
      options.scene = valueFor(index, argument);
    } else if (argument == "--camera") {
      requireRendererSettings(argument);
      options.camera = valueFor(index, argument);
      options.cameraExplicit = true;
    } else if (argument == "--assets") {
      requireRendererSettings(argument);
      options.assets = valueFor(index, argument);
    } else if (argument == "--component") {
      requireRendererSettings(argument);
      options.component = valueFor(index, argument);
      if (std::find(kAssetComponentNames.begin(), kAssetComponentNames.end(), options.component) ==
          kAssetComponentNames.end())
        throw std::invalid_argument("--component must be one of meridian, orbits, shrine, arcade, dressing");
    } else if (argument == "--reload") {
      requireRendererSettings(argument);
      options.reloads.emplace_back(valueFor(index, argument));
    } else if (argument == "--screenshot") {
      options.screenshot = valueFor(index, argument);
    } else if (argument == "--sequence-dir") {
      requireRendererSettings(argument);
      if (desktop) throw std::invalid_argument("--sequence-dir is only available to offscreen examples");
      options.sequenceDir = valueFor(index, argument);
    } else if (argument == "--debug") {
      requireRendererSettings(argument);
      options.debug = valueFor(index, argument);
    } else if (argument == "--disable" || argument == "--enable") {
      requireRendererSettings(argument);
      const auto value = valueFor(index, argument);
      auto& values = argument == "--disable" ? options.disableEffects : options.enableEffects;
      values.emplace_back(value);
    } else if (argument == "--exposure") {
      requireRendererSettings(argument);
      const auto value = valueFor(index, argument);
      float exposure = 0.0f;
      const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), exposure,
                                                 std::chars_format::general);
      if (error != std::errc{} || end != value.data() + value.size() || !std::isfinite(exposure))
        throw std::invalid_argument("--exposure must be a finite number of EV");
      options.exposure = exposure;
    } else if (argument == "--help" || argument == "-h") {
      std::cout << argv[0] << " [--scene " << defaultScene << "] [--frames N] [--screenshot PNG]"
                << " [--validation|--no-validation]\n";
      if (has3DRenderer) {
        std::cout << "3D options: [--camera hero|detail|ground|reverse|path] [--frame N]"
                  << " [--width W --height H] [--play-path] [--stats]";
        if (!desktop) std::cout << " [--headless] [--sequence-dir DIR]";
#ifdef WYRM_WITH_ASSETS
        std::cout << " [--assets DIR [--component NAME]] [--reload /path/NAME.glb]";
#endif
        std::cout << " [--validation-sync]\n"
                  << "Render settings: [--debug final|linear|normal|roughness|depth|shadow|ao|bloom|metallic|albedo]"
                  << " [--disable EFFECT] [--enable EFFECT] [--exposure EV]"
                  << " (EFFECT: ibl|ao|volume|bloom|aa|point-glow|fog)\n";
        if (desktop)
          std::cout << "Desktop runs until the window closes unless --frames or --play-path is specified.\n";
        else
          std::cout << "Offscreen examples render a still frame by default.\n";
      } else {
        std::cout << "Skyline renders offscreen; available options are --frames, --screenshot, and validation.\n";
      }
      std::exit(EXIT_SUCCESS);
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(argument));
    }
  }

  if (options.validationSync && validationDisabledExplicit)
    throw std::invalid_argument("--validation-sync cannot be combined with --no-validation");
  if (options.validationSync) options.validation = true;
  for (const auto& effect : options.disableEffects)
    if (std::find(options.enableEffects.begin(), options.enableEffects.end(), effect) != options.enableEffects.end())
      throw std::invalid_argument("an effect cannot be both enabled and disabled: " + effect);
  if (options.scene.empty()) throw std::invalid_argument("scene name must not be empty");

  constexpr std::uint32_t pathFrames = 480;
  if (options.playPath) {
    if (options.cameraExplicit && options.camera != "path")
      throw std::invalid_argument("--play-path requires --camera path");
    if (options.framesSpecified && options.frames != pathFrames)
      throw std::invalid_argument("--play-path uses the fixed 480-frame camera path");
    options.camera = "path";
    options.frames = pathFrames;
  }
  if (!options.sequenceDir.empty()) {
    if (options.cameraExplicit && options.camera != "path")
      throw std::invalid_argument("--sequence-dir requires --camera path");
    if (options.framesSpecified && options.frames != pathFrames)
      throw std::invalid_argument("--sequence-dir exports exactly 480 path frames");
    options.camera = "path";
    options.frames = pathFrames;
    if (!options.headless) throw std::invalid_argument("--sequence-dir requires --headless");
    if (!options.screenshot.empty())
      throw std::invalid_argument("--sequence-dir and --screenshot cannot be used together");
  }
  if (options.playPath && !options.sequenceDir.empty())
    throw std::invalid_argument("--play-path is desktop playback; use --sequence-dir for image export");
  if (!options.component.empty() && options.assets.empty())
    throw std::invalid_argument("--component NAME requires --assets DIR");
  if (!options.reloads.empty() && options.assets.empty())
    throw std::invalid_argument("--reload requires --assets DIR");
#ifndef WYRM_WITH_ASSETS
  if (!options.assets.empty())
    throw std::invalid_argument("asset replacement requires a build configured with WYRM_BUILD_ASSETS=ON");
#endif
  if (options.camera == "path" && options.frame >= pathFrames)
    throw std::invalid_argument("--frame must be in [0, 479] for the camera path");
  return options;
}

}  // namespace wyrm::examples
