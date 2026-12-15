#pragma once


#include <array>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifndef WYRM_BUILD_STAGE
#define WYRM_BUILD_STAGE "current"
#endif
#ifndef WYRM_SOURCE_COMMIT
#define WYRM_SOURCE_COMMIT "unknown"
#endif
#ifndef WYRM_GEOMETRY_SHA256
#define WYRM_GEOMETRY_SHA256 "unknown"
#endif
#ifndef WYRM_SHADER_SCENE_SHA256
#define WYRM_SHADER_SCENE_SHA256 "unknown"
#endif
#ifndef WYRM_SHADER_SKY_SHA256
#define WYRM_SHADER_SKY_SHA256 "unknown"
#endif
#ifndef WYRM_SHADER_HASHES_JSON
#define WYRM_SHADER_HASHES_JSON "{\"shaders/render3d/scene.slang\":\"" WYRM_SHADER_SCENE_SHA256 "\",\"shaders/render3d/sky.slang\":\"" WYRM_SHADER_SKY_SHA256 "\"}"
#endif
#ifndef WYRM_SHOTS_FILE
#define WYRM_SHOTS_FILE "examples/archive/shots.json"
#endif

namespace wyrm::examples {

struct CommandLine final {
  std::string scene;
  std::string camera = "hero";
  std::string version = WYRM_BUILD_STAGE;
  std::uint32_t frames = 1;
  std::uint32_t frame = 0;
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  bool widthExplicit = false;
  bool cameraExplicit = false;
  bool heightExplicit = false;
  bool frameLimitExplicit = false;
  bool limitFrames = false;
  bool headless = false;
  bool selfTest = false;
  bool validationSync = false;
  bool playPath = false;
  bool validation =
#ifdef WYRM_DEFAULT_VALIDATION
      true;
#else
      false;
#endif
  std::filesystem::path shots = WYRM_SHOTS_FILE;
  std::filesystem::path assets;
  std::string component;
  std::vector<std::filesystem::path> reloads;
  std::filesystem::path reloadSnapshots;
  std::filesystem::path screenshot;
  std::filesystem::path metadata;
  std::filesystem::path sequenceDir;
  std::filesystem::path benchmark;
  std::string debug = "final";
  std::vector<std::string> disableEffects;
  std::vector<std::string> enableEffects;
  std::optional<float> exposure;
};

inline constexpr std::array<std::string_view, 5> kAssetComponentNames{
    "meridian", "orbits", "shrine", "arcade", "dressing"};


inline std::string shaderHashesJson() { return WYRM_SHADER_HASHES_JSON; }
inline std::string sourceCommit() { return WYRM_SOURCE_COMMIT; }
inline std::string geometrySourceSha256() { return WYRM_GEOMETRY_SHA256; }

inline std::uint32_t parseUnsigned(std::string_view value, std::string_view option, bool allowZero = false) {
  std::uint32_t parsed = 0;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (error != std::errc{} || end != value.data() + value.size() || (!allowZero && parsed == 0))
    throw std::invalid_argument(std::string(option) + " must be " + (allowZero ? "an unsigned integer" : "a positive integer"));
  return parsed;
}

inline CommandLine parseCommandLine(int argc, char** argv, std::string_view defaultScene) {
  CommandLine options;
  bool validationDisabledExplicit = false;
  options.scene = defaultScene;
  bool benchmarkExplicitFrames = false;
  const auto valueFor = [&](int& index, std::string_view option) -> std::string_view {
    if (index + 1 >= argc || argv[index + 1][0] == '\0' ||
        std::string_view(argv[index + 1]).starts_with("--")) {
      if (option == "--screenshot") throw std::invalid_argument("--screenshot path must not be empty");
      throw std::invalid_argument(std::string(option) + " requires a non-empty value");
    }
    return argv[++index];
  };
  const bool has3DRenderer = defaultScene == "3d" || defaultScene == "mixed";
  const auto requireRendererSettings = [&](std::string_view option) {
    if (!has3DRenderer)
      throw std::invalid_argument(std::string(option) + " is only available to 3D examples");
    if (std::string_view(WYRM_BUILD_STAGE) == "A")
      throw std::invalid_argument("the immutable A build does not expose " + std::string(option));
  };
  const auto validEffect = [](std::string_view effect) {
    constexpr std::array<std::string_view, 7> effects{
        "ibl", "ao", "volume", "bloom", "aa", "point-glow", "fog"};
    return std::find(effects.begin(), effects.end(), effect) != effects.end();
  };
  const auto unique = [](const std::vector<std::string>& values) {
    for (auto it = values.begin(); it != values.end(); ++it)
      if (std::find(std::next(it), values.end(), *it) != values.end()) return false;
    return true;
  };
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--headless") {
      options.headless = true;
    } else if (argument == "--self-test") {
      options.selfTest = true;
    } else if (argument == "--validation") {
      options.validation = true;
      validationDisabledExplicit = false;
    } else if (argument == "--no-validation") {
      options.validation = false;
      validationDisabledExplicit = true;
    } else if (argument == "--validation-sync") {
      if (!has3DRenderer)
        throw std::invalid_argument("--validation-sync is only available to 3D examples");
      options.validationSync = true;
    } else if (argument == "--play-path") {
      options.playPath = true;
    } else if (argument == "--frames") {
      const auto value = valueFor(index, argument);
      options.frames = parseUnsigned(value, argument);
      options.limitFrames = true;
      options.frameLimitExplicit = true;
      benchmarkExplicitFrames = true;
    } else if (argument == "--frame") {
      options.frame = parseUnsigned(valueFor(index, argument), argument, true);
    } else if (argument == "--width") {
      options.width = parseUnsigned(valueFor(index, argument), argument);
      options.widthExplicit = true;
    } else if (argument == "--height") {
      options.height = parseUnsigned(valueFor(index, argument), argument);
      options.heightExplicit = true;
    } else if (argument == "--scene") {
      options.scene = valueFor(index, argument);
    } else if (argument == "--camera") {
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
    } else if (argument == "--reload-snapshots") {
      requireRendererSettings(argument);
      options.reloadSnapshots = valueFor(index, argument);
    } else if (argument == "--shots") {
      options.shots = valueFor(index, argument);
    } else if (argument == "--screenshot") {
      options.screenshot = valueFor(index, argument);
    } else if (argument == "--metadata") {
      options.metadata = valueFor(index, argument);
    } else if (argument == "--sequence-dir") {
      options.sequenceDir = valueFor(index, argument);
    } else if (argument == "--benchmark") {
      options.benchmark = valueFor(index, argument);
    } else if (argument == "--debug") {
      requireRendererSettings(argument);
      const auto value = valueFor(index, argument);
      constexpr std::array<std::string_view, 10> views{
          "final", "linear", "normal", "roughness", "depth", "shadow", "ao", "bloom", "metallic", "albedo"};
      if (std::find(views.begin(), views.end(), value) == views.end())
        throw std::invalid_argument("--debug has an unsupported view: " + std::string(value));
      options.debug = value;
    } else if (argument == "--disable" || argument == "--enable") {
      requireRendererSettings(argument);
      const auto value = valueFor(index, argument);
      if (!validEffect(value))
        throw std::invalid_argument(std::string(argument) + " has an unsupported effect: " + std::string(value));
      auto& values = argument == "--disable" ? options.disableEffects : options.enableEffects;
      values.emplace_back(value.data(), value.size());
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
      std::cout << argv[0] << " [--scene " << defaultScene << "] [--shots FILE] [--camera hero|detail|ground|reverse|path]"
                << " [--frame N] [--width W --height H] [--frames N] [--screenshot PNG] [--metadata JSON]"
                << " [--sequence-dir DIR] [--play-path] [--benchmark JSON]"
                << " [--assets DIR [--component NAME]] [--reload /path/NAME.glb] [--reload-snapshots DIR]";
      if (has3DRenderer) std::cout << " [--validation-sync]";
      std::cout << '\n'
                << "离屏序列每帧以 60 Hz 固定步长导出；桌面示例未指定帧数时运行至窗口关闭。\n";
      if (has3DRenderer && std::string_view(WYRM_BUILD_STAGE) != "A")
        std::cout << "3D render settings: [--debug final|linear|normal|roughness|depth|shadow|ao|bloom|metallic|albedo]"
                  << " [--disable EFFECT] [--enable EFFECT] [--exposure EV]"
                  << " (EFFECT: ibl|ao|volume|bloom|aa|point-glow|fog)\n";
      std::exit(EXIT_SUCCESS);
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(argument));
    }
  }
  if (options.validationSync && validationDisabledExplicit)
    throw std::invalid_argument("--validation-sync cannot be combined with --no-validation");
  if (options.validationSync) options.validation = true;
  if (!unique(options.disableEffects) || !unique(options.enableEffects))
    throw std::invalid_argument("--disable/--enable effects may not be repeated");
  for (const auto& effect : options.disableEffects)
    if (std::find(options.enableEffects.begin(), options.enableEffects.end(), effect) != options.enableEffects.end())
      throw std::invalid_argument("an effect cannot be both enabled and disabled: " + effect);
  if (options.scene.empty()) throw std::invalid_argument("scene name must not be empty");
  if (options.playPath) {
    if (options.cameraExplicit && options.camera != "path") throw std::invalid_argument("--play-path requires --camera path");
    options.camera = "path";
    if (options.frameLimitExplicit && options.frames != 480)
      throw std::invalid_argument("--play-path plays exactly 480 frames");
    options.frames = 480;
    options.limitFrames = true;
  }
  if (!options.sequenceDir.empty()) {
    if (options.cameraExplicit && options.camera != "path") throw std::invalid_argument("--sequence-dir requires --camera path");
    options.camera = "path";
    if (options.frameLimitExplicit && options.frames != 480)
      throw std::invalid_argument("--sequence-dir exports exactly 480 path frames");
    options.frames = 480;
    options.limitFrames = true;
  }
  if (!options.benchmark.empty()) {
    if (options.playPath || !options.sequenceDir.empty()) throw std::invalid_argument("--benchmark is separate from path playback and sequence export");
    if (options.cameraExplicit && options.camera != "path") throw std::invalid_argument("--benchmark requires --camera path");
    options.camera = "path";
    if (benchmarkExplicitFrames && options.frames != 720)
      throw std::invalid_argument("--benchmark measures 120 warmup plus 600 samples (720 frames)");
    if (!options.reloads.empty())
      throw std::invalid_argument("--reload is not allowed in a performance benchmark");
    options.frames = 720;
    options.limitFrames = true;
  }
  if (options.playPath && !options.sequenceDir.empty())
    throw std::invalid_argument("--play-path is desktop playback; use --sequence-dir for image export");
  if (!options.benchmark.empty() &&
      (options.headless || options.playPath || !options.sequenceDir.empty() || options.selfTest ||
       !options.screenshot.empty() || !options.metadata.empty() || options.validation))
    throw std::invalid_argument("--benchmark requires a non-validation desktop run without screenshots or metadata");
  if (!options.sequenceDir.empty() && !options.headless)
    throw std::invalid_argument("--sequence-dir requires --headless");
  if (!options.benchmark.empty() && options.headless)
    throw std::invalid_argument("--benchmark is desktop-only");
  if (!options.sequenceDir.empty() && !options.screenshot.empty())
    throw std::invalid_argument("--sequence-dir and --screenshot cannot be used together");
  if (!options.component.empty() && options.assets.empty())
    throw std::invalid_argument("--component NAME requires --assets DIR");
  if (!options.reloads.empty() && options.assets.empty())
    throw std::invalid_argument("--reload requires --assets DIR");
  if (!options.reloadSnapshots.empty()) {
    if (options.assets.empty() || options.reloads.empty())
      throw std::invalid_argument("--reload-snapshots requires --assets and at least one --reload");
    if (!options.headless)
      throw std::invalid_argument("--reload-snapshots requires --headless");
  }
  if (!options.reloadSnapshots.empty() && (!options.sequenceDir.empty() || options.playPath))
    throw std::invalid_argument("--reload-snapshots requires a fixed camera, not path playback or sequence export");
#ifndef WYRM_WITH_ASSETS
  if (!options.assets.empty())
    throw std::invalid_argument("asset replacement requires a build configured with WYRM_BUILD_ASSETS=ON");
#endif
  if (options.width == 0 || options.height == 0) throw std::invalid_argument("--width and --height must be positive");
  return options;
}

}  // namespace wyrm::examples
