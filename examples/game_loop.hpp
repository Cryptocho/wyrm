#pragma once

#include <wyrm/audio.hpp>
#include <wyrm/core/fixed_step_clock.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d/font.hpp>

#ifdef WYRM_GAME_DESKTOP
#include <wyrm/platform/vulkan_presenter.hpp>
#include <wyrm/platform/window.hpp>
#endif

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace demo {
namespace detail {

struct Options {
  bool headless = false;
  bool validation =
#ifdef WYRM_DEFAULT_VALIDATION
      true;
#else
      false;
#endif
  std::optional<std::uint64_t> scriptedFrames;
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  std::filesystem::path screenshot;
  std::filesystem::path font;
  std::filesystem::path data;
  bool help = false;
};

inline std::string_view valueFor(int& index, int argc, char** argv, std::string_view option) {
  if (index + 1 >= argc || argv[index + 1][0] == '\0' ||
      std::string_view(argv[index + 1]).starts_with("--"))
    throw std::invalid_argument(std::string(option) + " requires a value");
  return argv[++index];
}

inline std::uint64_t parseUnsigned(std::string_view value, std::string_view option, bool allowZero) {
  std::uint64_t parsed = 0;
  const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
  if (error != std::errc{} || end != value.data() + value.size() || (!allowZero && parsed == 0))
    throw std::invalid_argument(std::string(option) + " must be " +
                                (allowZero ? "an unsigned integer" : "a positive integer"));
  return parsed;
}

inline std::uint32_t parseDimension(std::string_view value, std::string_view option) {
  const auto parsed = parseUnsigned(value, option, false);
  if (parsed > std::numeric_limits<std::uint32_t>::max())
    throw std::invalid_argument(std::string(option) + " exceeds the supported range");
  return static_cast<std::uint32_t>(parsed);
}

inline Options parseOptions(int argc, char** argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--headless") {
      options.headless = true;
    } else if (argument == "--scripted-frames") {
      options.scriptedFrames = parseUnsigned(valueFor(index, argc, argv, argument), argument, true);
    } else if (argument == "--screenshot") {
      options.screenshot = valueFor(index, argc, argv, argument);
    } else if (argument == "--width") {
      options.width = parseDimension(valueFor(index, argc, argv, argument), argument);
    } else if (argument == "--height") {
      options.height = parseDimension(valueFor(index, argc, argv, argument), argument);
    } else if (argument == "--validation") {
      options.validation = true;
    } else if (argument == "--font") {
      options.font = valueFor(index, argc, argv, argument);
    } else if (argument == "--data") {
      options.data = valueFor(index, argc, argv, argument);
    } else if (argument == "--help" || argument == "-h") {
      options.help = true;
      return options;
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(argument));
    }
  }
  return options;
}

inline std::filesystem::path executablePath(const char* argv0) {
  std::error_code error;
  std::filesystem::path executable = argv0 ? argv0 : "";
  if (executable.has_parent_path()) return std::filesystem::absolute(executable, error);
  if (std::filesystem::exists(executable, error)) return std::filesystem::absolute(executable, error);

  if (const char* path = std::getenv("PATH")) {
    std::string_view searchPath(path);
    while (!searchPath.empty()) {
      const auto separator = searchPath.find(':');
      const auto directory = searchPath.substr(0, separator);
      auto candidate = (directory.empty() ? std::filesystem::current_path(error)
                                          : std::filesystem::path(directory)) / executable;
      if (std::filesystem::exists(candidate, error)) return std::filesystem::absolute(candidate, error);
      if (separator == std::string_view::npos) break;
      searchPath.remove_prefix(separator + 1);
    }
  }
  return std::filesystem::absolute(executable, error);
}

inline std::filesystem::path dataDirectory(const Options& options, const char* argv0) {
  std::error_code error;
  if (!options.data.empty()) return std::filesystem::absolute(options.data, error);
  const auto alongsideBinary = executablePath(argv0).parent_path() / "data";
  if (std::filesystem::is_directory(alongsideBinary, error)) return alongsideBinary;
  const auto repositoryData = std::filesystem::current_path(error) / "examples" / "data";
  if (std::filesystem::is_directory(repositoryData, error)) return repositoryData;
  return alongsideBinary;
}

inline std::optional<std::filesystem::path> configuredFont(const Options& options) {
  if (!options.font.empty()) return options.font;
  if (const char* environmentFont = std::getenv("WYRM_FONT"); environmentFont && *environmentFont)
    return std::filesystem::path(environmentFont);
#ifdef WYRM_EXAMPLE_FONT
  if (std::string_view(WYRM_EXAMPLE_FONT).size() != 0)
    return std::filesystem::path(WYRM_EXAMPLE_FONT);
#endif
  return std::nullopt;
}

template <class Game>
void tick(Game& game, wyrm::audio::AudioDevice& audio, wyrm::core::InputState& input,
          wyrm::core::FixedStepClock& clock, bool scripted) {
  const auto frame = clock.advance();
  if (scripted) game.script(input, frame.frameIndex - 1);
  input.beginStep();
  const float dt = std::chrono::duration<float>(frame.delta).count();
  game.update(input, dt);
  audio.update(static_cast<double>(dt));
}

template <class Game>
bool lockCursor(const Game& game) {
  if constexpr (requires { game.lockCursor(); }) return static_cast<bool>(game.lockCursor());
  return false;
}

inline constexpr std::chrono::nanoseconds fixedStep{16'666'667};
inline constexpr std::uint32_t maxCatchupSteps = 8;

#ifdef WYRM_GAME_DESKTOP
template <class Game>
int runDesktop(Game& game, wyrm::graphics::Device& device, wyrm::audio::AudioDevice& audio,
               const Options& options, wyrm::platform::Window& window,
               wyrm::platform::VulkanPresenter& presenter) {
  wyrm::core::InputState input;
  wyrm::core::FixedStepClock clock(fixedStep);
  auto previousTime = std::chrono::steady_clock::now();
  std::chrono::nanoseconds accumulator{};
  const auto step = clock.step();
  const auto maxAccumulator = step * maxCatchupSteps;
  accumulator = step;
  bool rendered = false;
  bool cursorLocked = false;

  while (!window.shouldClose()) {
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - previousTime);
    previousTime = now;
    if (elapsed > maxAccumulator - accumulator)
      accumulator = maxAccumulator;
    else
      accumulator += elapsed;

    window.pollEvents(input);
    std::uint32_t steps = 0;
    while (accumulator >= step && steps < maxCatchupSteps && !window.shouldClose()) {
      tick(game, audio, input, clock, false);
      accumulator -= step;
      ++steps;
      const bool shouldLockCursor = lockCursor(game);
      if (shouldLockCursor != cursorLocked) {
        window.setCursorMode(shouldLockCursor ? wyrm::platform::CursorMode::Locked
                                              : wyrm::platform::CursorMode::Normal);
        cursorLocked = shouldLockCursor;
      }
      if (input.keyPressed(wyrm::core::Key::Escape)) window.requestClose();
    }

    const auto extent = window.framebufferExtent();
    if (steps != 0 && extent.width != 0 && extent.height != 0) {
      if (device.extent().width != extent.width || device.extent().height != extent.height) {
        device.resize(extent);
        presenter.resize(extent);
      }
      game.draw();
      (void)presenter.present();
      rendered = true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  if (!options.screenshot.empty()) {
    if (!rendered) {
      game.draw();
    }
    device.savePng(options.screenshot);
  }
  presenter.drain();
  std::cout << game.summary() << '\n';
  return 0;
}
#endif

}  // namespace detail

template <class Game>
int run(int argc, char** argv, const char* title, float fontPixelHeight = 24.0f) {
  try {
#ifndef WYRM_GAME_DESKTOP
    (void)title;
#endif
    const auto options = detail::parseOptions(argc, argv);
    if (options.help) {
      std::cout << argv[0] << " [--headless] [--scripted-frames N] [--screenshot FILE]"
                << " [--width W --height H] [--validation] [--font PATH] [--data DIR]\n";
      return 0;
    }

#ifdef WYRM_GAME_DESKTOP
    const bool interactive = !options.headless && !options.scriptedFrames.has_value();
#else
    const bool interactive = false;
#endif
    constexpr std::uint64_t defaultScriptedFrames = 1;
    const auto scriptedFrames = options.scriptedFrames.value_or(defaultScriptedFrames);
    const auto dataDir = detail::dataDirectory(options, argv[0]);

    std::unique_ptr<wyrm::graphics::Device> device;
#ifdef WYRM_GAME_DESKTOP
    std::unique_ptr<wyrm::platform::Window> window;
    std::unique_ptr<wyrm::platform::VulkanPresenter> presenter;
    std::vector<const char*> extensions;
    if (interactive) {
      window = std::make_unique<wyrm::platform::Window>(wyrm::platform::WindowConfig{
          .extent = {options.width, options.height}, .title = title});
      extensions = window->requiredVulkanInstanceExtensions();
      auto extent = window->framebufferExtent();
      if (extent.width == 0 || extent.height == 0) extent = {options.width, options.height};
      device = std::make_unique<wyrm::graphics::Device>(wyrm::graphics::DeviceConfig{
          .extent = extent, .enableValidation = options.validation, .instanceExtensions = extensions,
          .framesInFlight = 2});
      presenter = std::make_unique<wyrm::platform::VulkanPresenter>(*window, *device);
    }
#endif
    if (!device) {
      device = std::make_unique<wyrm::graphics::Device>(wyrm::graphics::DeviceConfig{
          .extent = {options.width, options.height}, .enableValidation = options.validation});
    }

    wyrm::audio::AudioDevice audio({.headless = !interactive});
    std::optional<wyrm::render2d::Font> font;
    const auto fontPath = detail::configuredFont(options);
    if (fontPath) {
      try {
        font.emplace(wyrm::render2d::Font::load(*device, *fontPath, fontPixelHeight));
      } catch (const std::exception& error) {
        if (!options.font.empty())
          throw std::runtime_error("could not load requested font '" + fontPath->string() +
                                   "': " + error.what());
        std::cerr << "Could not load font '" << fontPath->string() << "': " << error.what()
                  << "; using the built-in ASCII font.\n";
      }
    } else {
      std::cerr << "No CJK font configured (set WYRM_FONT or use --font); using the built-in ASCII font.\n";
    }
    if (!font) font.emplace(wyrm::render2d::Font::builtin(*device));

    Game game(*device, audio, dataDir, *font);
    if (interactive) {
#ifdef WYRM_GAME_DESKTOP
      return detail::runDesktop(game, *device, audio, options, *window, *presenter);
#endif
    }

    wyrm::core::InputState input;
    wyrm::core::FixedStepClock clock(detail::fixedStep);
    for (std::uint64_t tick = 0; tick < scriptedFrames; ++tick)
      detail::tick(game, audio, input, clock, true);
    game.draw();
    if (!options.screenshot.empty()) device->savePng(options.screenshot);
    std::cout << game.summary() << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "game: " << error.what() << '\n';
    return 1;
  }
}

}  // namespace demo
