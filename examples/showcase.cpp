#include "camera_path.hpp"
#include "cli.hpp"
#include "observatory.hpp"
#include "render_settings.hpp"
#ifdef WYRM_WITH_ASSETS
#include "scene_assets.hpp"
#endif
#ifdef WYRM_SHOWCASE_WITH_2D
#include "instrument.hpp"
#include <wyrm/render2d.hpp>
#include <optional>
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef WYRM_SHOWCASE_SCENE
#error WYRM_SHOWCASE_SCENE must be provided by CMake
#endif

namespace {

constexpr std::string_view kScene = WYRM_SHOWCASE_SCENE;

std::filesystem::path sequenceFramePath(const std::filesystem::path& directory, std::uint32_t frame) {
  std::ostringstream name;
  name << "frame_" << std::setw(3) << std::setfill('0') << frame << ".png";
  return directory / name.str();
}

#ifdef WYRM_SHOWCASE_WITH_2D
void drawInstrumentOverlay(wyrm::render2d::SpriteBatch& batch, wyrm::render2d::Texture& atlas,
                           wyrm::core::Extent2D extent) {
  batch.begin();
  wyrm::examples::drawInstrumentHud(batch, atlas, extent);
  batch.flush();
}
#endif

}  // namespace

int main(int argc, char** argv) {
  try {
    auto options = wyrm::examples::parseCommandLine(argc, argv, kScene);
    if (options.scene != kScene)
      throw std::invalid_argument("this executable contains the '" + std::string(kScene) + "' scene");
    if (!options.sequenceDir.empty() && options.frame != 0)
      throw std::invalid_argument("--sequence-dir exports the complete camera path from frame 0");
    if ((!options.sequenceDir.empty() || options.playPath) && options.frames != wyrm::examples::kCameraPathFrameCount)
      throw std::invalid_argument("path playback frame count does not match the 480-frame camera path");

    if (options.width == 0) options.width = wyrm::examples::kDefaultRenderWidth;
    if (options.height == 0) options.height = wyrm::examples::kDefaultRenderHeight;
    if (!options.sequenceDir.empty()) {
      std::error_code error;
      std::filesystem::create_directories(options.sequenceDir, error);
      if (error) throw std::runtime_error("cannot create sequence directory: " + error.message());
      if (!std::filesystem::is_directory(options.sequenceDir))
        throw std::runtime_error("--sequence-dir exists but is not a directory");
      if (std::filesystem::directory_iterator(options.sequenceDir) != std::filesystem::directory_iterator{})
        throw std::runtime_error("--sequence-dir must be empty to avoid overwriting existing files");
    }

#ifdef WYRM_WITH_ASSETS
    auto setup = wyrm::examples::makeSceneWithAssets(options.assets, options.component);
    auto& scene = setup.scene;
#else
    auto scene = observatory::makeScene();
#endif
    const auto extent = wyrm::core::Extent2D{options.width, options.height};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = options.validation,
                                   .enableValidationSync = options.validationSync});
    wyrm::render3d::Renderer renderer(device);
#ifdef WYRM_WITH_ASSETS
    wyrm::examples::prepareSceneObjects(setup, renderer);
    wyrm::examples::reloadSceneComponentsAndReport(setup, renderer, options.reloads);
#endif
    wyrm::examples::applyRenderSettings(renderer, options);

    const bool sequentialPath = !options.sequenceDir.empty() || options.playPath;
#ifdef WYRM_SHOWCASE_WITH_2D
    std::optional<wyrm::render2d::Texture> instrument;
    std::optional<wyrm::render2d::SpriteBatch> sprites;
    if (!sequentialPath) {
      instrument.emplace(wyrm::examples::makeInstrumentTexture(device));
      sprites.emplace(device);
    }
#endif
    const auto statsStart = options.stats ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
    for (std::uint32_t localFrame = 0; localFrame < options.frames; ++localFrame) {
      const auto cameraFrame = sequentialPath ? localFrame : options.frame;
      wyrm::examples::applyCamera(scene, wyrm::examples::cameraAt(options.camera, cameraFrame));
      renderer.renderFrame(scene);
#ifdef WYRM_SHOWCASE_WITH_2D
      if (!sequentialPath) drawInstrumentOverlay(*sprites, *instrument, device.extent());
#endif
      if (!options.sequenceDir.empty()) {
        device.savePng(sequenceFramePath(options.sequenceDir, localFrame));
      }
    }
    if (options.sequenceDir.empty() && !options.screenshot.empty()) {
      device.savePng(options.screenshot);
    }
    if (options.stats) {
      const double wallMilliseconds = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - statsStart).count();
      std::cout << "Frame timing: " << options.frames << " frames, mean wall time "
                << wallMilliseconds / double(options.frames) << " ms/frame (including render and readback).\n";
      wyrm::examples::printGpuTimings(renderer);
    }
    std::cout << "Rendered the " << kScene << " scene at " << options.width << 'x' << options.height
              << " for " << options.frames << " frame(s)\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Showcase failed: " << error.what() << '\n';
    return 1;
  }
}
