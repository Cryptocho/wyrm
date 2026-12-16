#pragma once

#include <wyrm/audio.hpp>
#include <wyrm/core/fixed_step_clock.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d/font.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef WYRM_GAME_DESKTOP
#include <wyrm/platform/desktop.hpp>
#endif

#include <array>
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

inline std::filesystem::path pathFromUtf8(std::string_view value) {
#ifdef _WIN32
  std::u8string encoded;
  encoded.reserve(value.size());
  for (const char byte : value) {
    encoded.push_back(static_cast<char8_t>(static_cast<unsigned char>(byte)));
  }
  return std::filesystem::path(encoded);
#else
  return std::filesystem::path(std::string(value));
#endif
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
      const auto value = valueFor(index, argc, argv, argument);
      options.screenshot = pathFromUtf8(value);
    } else if (argument == "--width") {
      options.width = parseDimension(valueFor(index, argc, argv, argument), argument);
    } else if (argument == "--height") {
      options.height = parseDimension(valueFor(index, argc, argv, argument), argument);
    } else if (argument == "--validation") {
      options.validation = true;
    } else if (argument == "--font") {
      const auto value = valueFor(index, argc, argv, argument);
      options.font = pathFromUtf8(value);
    } else if (argument == "--data") {
      const auto value = valueFor(index, argc, argv, argument);
      options.data = pathFromUtf8(value);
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
#ifdef _WIN32
  (void)argv0;
  std::vector<wchar_t> buffer(32768);
  const DWORD length =
      GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (length == 0 || static_cast<std::size_t>(length) >= buffer.size()) {
    throw std::runtime_error("could not determine the game executable path");
  }
  return std::filesystem::path(std::wstring(buffer.data(), length));
#else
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
#endif
}

inline std::filesystem::path dataDirectory(const Options& options, const char* argv0) {
  std::error_code error;
  if (!options.data.empty()) return std::filesystem::absolute(options.data, error);
  return executablePath(argv0).parent_path() / "data";
}

inline std::string pathToUtf8(const std::filesystem::path& path) {
  const auto value = path.u8string();
  return {reinterpret_cast<const char*>(value.data()), value.size()};
}

inline std::optional<std::filesystem::path> configuredFont(
    const Options& options, const std::filesystem::path& dataDir) {
  if (!options.font.empty()) return options.font;
#ifdef _WIN32
  if (const wchar_t* environmentFont = _wgetenv(L"WYRM_FONT");
      environmentFont && *environmentFont) {
    return std::filesystem::path(environmentFont);
  }
#else
  if (const char* environmentFont = std::getenv("WYRM_FONT"); environmentFont && *environmentFont)
    return pathFromUtf8(environmentFont);
#endif
  std::error_code error;
  const auto bundledFont = dataDir / "font.otf";
  if (std::filesystem::is_regular_file(bundledFont, error)) return bundledFont;
#ifdef WYRM_EXAMPLE_FONT
  if (std::string_view(WYRM_EXAMPLE_FONT).size() != 0)
    return pathFromUtf8(WYRM_EXAMPLE_FONT);
#endif
#ifdef _WIN32
  std::vector<wchar_t> windowsDirectory(32768);
  const UINT directoryLength =
      GetWindowsDirectoryW(windowsDirectory.data(), static_cast<UINT>(windowsDirectory.size()));
  if (directoryLength != 0 &&
      static_cast<std::size_t>(directoryLength) < windowsDirectory.size()) {
    const auto fontsDirectory =
        std::filesystem::path(std::wstring(windowsDirectory.data(), directoryLength)) / L"Fonts";
    constexpr std::array<std::wstring_view, 9> cjkFonts{
        L"msyh.ttc", L"simsun.ttc", L"simhei.ttf", L"msgothic.ttc", L"meiryo.ttc",
        L"malgun.ttf", L"gulim.ttc", L"batang.ttc", L"mingliu.ttc"};
    for (const auto font : cjkFonts) {
      const auto candidate = fontsDirectory / std::wstring(font);
      if (std::filesystem::is_regular_file(candidate, error)) return candidate;
      error.clear();
    }
  }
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
int runDesktop(Game& game, wyrm::audio::AudioDevice& audio, const Options& options,
               wyrm::platform::Desktop& desktop) {
  auto& device = desktop.device();
  auto& window = desktop.window();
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

    if (steps != 0 && desktop.beginFrame()) {
      game.draw();
      desktop.present();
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
  desktop.drain();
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

    std::unique_ptr<wyrm::graphics::Device> offscreenDevice;
#ifdef WYRM_GAME_DESKTOP
    std::unique_ptr<wyrm::platform::Desktop> desktop;
    if (interactive) {
      desktop = std::make_unique<wyrm::platform::Desktop>(wyrm::platform::DesktopConfig{
          .window = {.extent = {options.width, options.height}, .title = title},
          .enableValidation = options.validation,
          .framesInFlight = 2,
      });
    }
#endif
    if (!interactive) {
      offscreenDevice = std::make_unique<wyrm::graphics::Device>(wyrm::graphics::DeviceConfig{
          .extent = {options.width, options.height}, .enableValidation = options.validation});
    }
#ifdef WYRM_GAME_DESKTOP
    auto& device = desktop ? desktop->device() : *offscreenDevice;
#else
    auto& device = *offscreenDevice;
#endif

    wyrm::audio::AudioDevice audio({.headless = !interactive});
    std::optional<wyrm::render2d::Font> font;
    const auto fontPath = detail::configuredFont(options, dataDir);
    if (fontPath) {
      try {
        font.emplace(wyrm::render2d::Font::load(device, *fontPath, fontPixelHeight));
      } catch (const std::exception& error) {
        if (!options.font.empty())
          throw std::runtime_error("could not load requested font '" + detail::pathToUtf8(*fontPath) +
                                   "': " + error.what());
        std::cerr << "Could not load font '" << detail::pathToUtf8(*fontPath) << "': " << error.what()
                  << "; using the built-in ASCII font.\n";
      }
    } else {
      std::cerr << "No CJK font configured (set WYRM_FONT or use --font); using the built-in ASCII font.\n";
    }
    if (!font) font.emplace(wyrm::render2d::Font::builtin(device));

    Game game(device, audio, dataDir, *font);
    if (interactive) {
#ifdef WYRM_GAME_DESKTOP
      return detail::runDesktop(game, audio, options, *desktop);
#endif
    }

    wyrm::core::InputState input;
    wyrm::core::FixedStepClock clock(detail::fixedStep);
    for (std::uint64_t tick = 0; tick < scriptedFrames; ++tick)
      detail::tick(game, audio, input, clock, true);
    game.draw();
    if (!options.screenshot.empty()) device.savePng(options.screenshot);
    std::cout << game.summary() << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "game: " << error.what() << '\n';
    return 1;
  }
}

#ifdef _WIN32
template <class Game>
inline int run(int argc, wchar_t** argv, const char* title, float fontPixelHeight = 24.0f) {
  std::vector<std::string> utf8Arguments;
  std::vector<char*> arguments;
  utf8Arguments.reserve(static_cast<std::size_t>(argc));
  arguments.reserve(static_cast<std::size_t>(argc));
  for (int index = 0; index < argc; ++index) {
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1,
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) throw std::runtime_error("could not decode a Windows command-line argument");
    std::vector<char> buffer(static_cast<std::size_t>(length));
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[index], -1, buffer.data(),
                            length, nullptr, nullptr) != length) {
      throw std::runtime_error("could not decode a Windows command-line argument");
    }
    utf8Arguments.emplace_back(buffer.data(), static_cast<std::size_t>(length - 1));
  }
  for (auto& argument : utf8Arguments) arguments.push_back(argument.data());
  return run<Game>(argc, arguments.data(), title, fontPixelHeight);
}
#endif

}  // namespace demo
