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

struct CommandLine {
  std::string scene;
  std::uint32_t frames = 1;
  bool limitFrames = false;
  bool headless = false;
  bool selfTest = false;
#ifdef WYRM_DEFAULT_VALIDATION
  bool validation = true;
#else
  bool validation = false;
#endif
  std::filesystem::path screenshot;
};

inline CommandLine parseCommandLine(int argc, char** argv, std::string_view defaultScene) {
  CommandLine options;
  options.scene = defaultScene;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument(argv[index]);
    if (argument == "--headless") {
      options.headless = true;
    } else if (argument == "--self-test") {
      options.selfTest = true;
    } else if (argument == "--validation") {
      options.validation = true;
    } else if (argument == "--no-validation") {
      options.validation = false;
    } else if (argument == "--frames" || argument == "--scene" || argument == "--screenshot") {
      if (index + 1 >= argc || argv[index + 1][0] == '\0' || std::string_view(argv[index + 1]).starts_with("--")) {
        if (argument == "--screenshot") {
          throw std::invalid_argument("--screenshot path must not be empty");
        }
        throw std::invalid_argument(std::string(argument) + " requires a non-empty value");
      }
      const std::string_view value(argv[++index]);
      if (argument == "--scene") {
        options.scene = value;
      } else if (argument == "--screenshot") {
        options.screenshot = value;
      } else {
        options.limitFrames = true;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), options.frames);
        if (error != std::errc{} || end != value.data() + value.size() || options.frames == 0) {
          throw std::invalid_argument("--frames must be a positive integer");
        }
      }
    } else if (argument == "--help" || argument == "-h") {
      std::cout << argv[0] << " [--scene " << defaultScene << "] [--frames N] [--screenshot PATH]"
                << " [--self-test] [--validation|--no-validation]\n"
                << "离屏示例支持 --headless；桌面示例未指定帧数时运行至窗口关闭。\n";
      std::exit(EXIT_SUCCESS);
    } else {
      throw std::invalid_argument("unknown argument: " + std::string(argument));
    }
  }
  if (options.scene.empty()) {
    throw std::invalid_argument("scene name must not be empty");
  }
  return options;
}

}  // namespace wyrm::examples
