#include "observatory.hpp"
#include "cli.hpp"
#ifdef WYRM_WITH_ASSETS
#include "scene_assets.hpp"
#endif
#include "archive/manifest.hpp"
#ifdef WYRM_SHOWCASE_WITH_2D
#include "instrument.hpp"
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>
#ifdef WYRM_SHOWCASE_WITH_2D
#include <wyrm/render2d.hpp>
#endif
#include <filesystem>
#include <iomanip>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <sstream>
#include <string_view>
#include <optional>
#include <vector>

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

void verifyThreeDimensionalScene(std::span<const wyrm::graphics::Pixel> pixels, wyrm::core::Extent2D extent) {
  const auto expectedCount = static_cast<std::size_t>(extent.width) * extent.height;
  if (pixels.size() != expectedCount) {
    throw std::runtime_error("3D showcase readback size did not match the configured extent");
  }

  std::size_t warmPixels = 0;
  std::size_t brightPixels = 0;
  std::size_t coolSky = 0;
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    const auto& pixel = pixels[i];
    const auto x = i % extent.width;
    const auto y = i / extent.width;
    if (y < extent.height / 4 && pixel.b > pixel.r && pixel.g > pixel.r) {
      ++coolSky;
    }
    if (x < extent.width * 2 / 5 || x > extent.width * 3 / 5 ||
        y < extent.height / 4 || y > extent.height * 3 / 5) {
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
void drawInstrumentOverlay(wyrm::render2d::SpriteBatch& batch, wyrm::render2d::Texture& atlas,
                           wyrm::core::Extent2D extent) {
  batch.begin();
  wyrm::examples::drawInstrumentHud(batch, atlas, extent);
  batch.flush();
}

void verifyMixedOverlay(std::span<const wyrm::graphics::Pixel> before,
                        std::span<const wyrm::graphics::Pixel> after, wyrm::core::Extent2D extent) {
  std::size_t changed = 0;
  for (std::size_t i = 0; i < before.size(); ++i) {
    if (before[i] == after[i]) {
      continue;
    }
    const auto y = i / extent.width;
    if (y >= extent.height / 3 && y < extent.height * 2 / 3) {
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
    auto options = wyrm::examples::parseCommandLine(argc, argv, kScene);
    if (options.scene != kScene)
      throw std::invalid_argument("this executable contains the '" + std::string(kScene) + "' scene");
    if (!options.benchmark.empty())
      throw std::invalid_argument("--benchmark is desktop-only; use wyrm_desktop");
    const auto manifest = wyrm::examples::archive::loadManifest(options.shots);
    if (!options.widthExplicit) options.width = manifest.width;
    if (!options.heightExplicit) options.height = manifest.height;
    if (!options.sequenceDir.empty() && options.frame != 0)
      throw std::invalid_argument("--sequence-dir requires --frame 0; it exports the complete 0..479 path");
    if ((!options.sequenceDir.empty() || options.playPath) && options.frames != manifest.pathFrameCount)
      throw std::invalid_argument("path playback frame count does not match shots manifest");
    std::filesystem::path firstSequenceImage;
    if (!options.sequenceDir.empty()) {
      std::error_code error;
      std::filesystem::create_directories(options.sequenceDir, error);
      if (error) throw std::runtime_error("cannot create sequence directory: " + error.message());
      if (!std::filesystem::is_directory(options.sequenceDir))
        throw std::runtime_error("--sequence-dir exists but is not a directory");
      if (std::filesystem::directory_iterator(options.sequenceDir) != std::filesystem::directory_iterator{})
        throw std::runtime_error("--sequence-dir must be empty to avoid overwriting existing files");
      firstSequenceImage = sequenceFramePath(options.sequenceDir, 0);
    }

    auto scene = observatory::makeScene();
    wyrm::examples::archive::verifySceneInputs(scene, manifest);
    const auto extent = wyrm::core::Extent2D{options.width, options.height};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = options.validation,
                                   .enableValidationSync = options.validationSync});
    wyrm::render3d::Renderer renderer(device);
#ifdef WYRM_WITH_ASSETS
    std::optional<wyrm::examples::SceneAssetRuntime> assetRuntime;
    if (!options.assets.empty()) {
      assetRuntime.emplace(wyrm::examples::attachSceneAssets(
          scene, renderer, options.assets, options.component, wyrm::examples::geometrySourceSha256()));
      for (std::size_t index = 0; index < assetRuntime->components.size(); ++index)
        wyrm::examples::emitAssetReloadEvent("committed", assetRuntime->logicalPaths[index], *assetRuntime);
      if (options.reloadSnapshots.empty()) {
        for (const auto& path : options.reloads) {
          std::string error;
          if (wyrm::examples::reloadSceneComponent(*assetRuntime, scene, renderer, path, &error))
            wyrm::examples::emitAssetReloadEvent("committed", path, *assetRuntime);
          else
            wyrm::examples::emitAssetReloadEvent("retained_previous", path, *assetRuntime, error);
        }
      }
    }
#endif
    if (options.version != "A") wyrm::examples::archive::applyRenderSettings(renderer, options);
#ifdef WYRM_SHOWCASE_WITH_2D
    auto instrument = wyrm::examples::makeInstrumentTexture(device);
    wyrm::render2d::SpriteBatch sprites(device);
#endif
#ifdef WYRM_WITH_ASSETS
    if (assetRuntime && !options.reloadSnapshots.empty()) {
      std::error_code snapshotError;
      std::filesystem::create_directories(options.reloadSnapshots, snapshotError);
      if (snapshotError) throw std::runtime_error("cannot create reload snapshot directory: " + snapshotError.message());
      if (!std::filesystem::is_directory(options.reloadSnapshots))
        throw std::runtime_error("--reload-snapshots exists but is not a directory");
      if (std::filesystem::directory_iterator(options.reloadSnapshots) != std::filesystem::directory_iterator{})
        throw std::runtime_error("--reload-snapshots must be empty to avoid overwriting existing files");

      wyrm::examples::archive::applyScene(
          scene, wyrm::examples::archive::cameraAt(manifest, options.camera, options.frame));
      const auto saveReloadSnapshot = [&](const std::filesystem::path& path) {
        renderer.renderFrame(scene);
#ifdef WYRM_SHOWCASE_WITH_2D
        if (options.sequenceDir.empty() && !options.playPath)
          drawInstrumentOverlay(sprites, instrument, device.extent());
#endif
        device.savePng(path);
      };
      for (std::size_t index = 0; index < options.reloads.size(); ++index) {
        std::ostringstream label;
        label << "reload-" << std::setw(3) << std::setfill('0') << index;
        const auto before = options.reloadSnapshots / (label.str() + "-before.png");
        const auto after = options.reloadSnapshots / (label.str() + "-after.png");
        saveReloadSnapshot(before);
        const auto& path = options.reloads[index];
        std::string error;
        if (wyrm::examples::reloadSceneComponent(*assetRuntime, scene, renderer, path, &error))
          wyrm::examples::emitAssetReloadEvent("committed", path, *assetRuntime);
        else
          wyrm::examples::emitAssetReloadEvent("retained_previous", path, *assetRuntime, error);
        saveReloadSnapshot(after);
        std::cout << "RELOAD_SNAPSHOT_JSON {\"attempt\":" << index
                  << ",\"before\":" << wyrm::examples::archive::escape(before.generic_string())
                  << ",\"after\":" << wyrm::examples::archive::escape(after.generic_string()) << "}\n";
      }
    }
#endif

    std::filesystem::path lastImage;
    std::uint32_t metadataFrame = options.frame;
    for (std::uint32_t localFrame = 0; localFrame < options.frames; ++localFrame) {
      const bool sequentialPath = !options.sequenceDir.empty() || options.playPath;
      metadataFrame = options.camera == "path" && sequentialPath ? localFrame : options.frame;
      const auto pose = wyrm::examples::archive::cameraAt(manifest, options.camera, metadataFrame);
      wyrm::examples::archive::applyScene(scene, pose);
      if (options.version == "A") {
        device.clear({3, 8, 16, 255});
        renderer.drawBackground(scene);
        renderer.draw(scene);
      } else {
        renderer.renderFrame(scene);
      }
      const bool checkFrame = options.selfTest && localFrame == options.frames - 1;
#ifdef WYRM_SHOWCASE_WITH_2D
      std::vector<wyrm::graphics::Pixel> beforeOverlay;
#endif
      if (checkFrame) {
        const auto pixels = device.pixels();
        verifyThreeDimensionalScene(pixels, device.extent());
#ifdef WYRM_SHOWCASE_WITH_2D
        beforeOverlay.assign(pixels.begin(), pixels.end());
#endif
      }
#ifdef WYRM_SHOWCASE_WITH_2D
      if (options.sequenceDir.empty() && !options.playPath) {
        drawInstrumentOverlay(sprites, instrument, device.extent());
        if (checkFrame) verifyMixedOverlay(beforeOverlay, device.pixels(), device.extent());
      }
#endif
      if (!options.sequenceDir.empty()) {
        lastImage = sequenceFramePath(options.sequenceDir, localFrame);
        device.savePng(lastImage);
      }
    }
    if (options.sequenceDir.empty() && !options.screenshot.empty()) {
      device.savePng(options.screenshot);
      lastImage = options.screenshot;
    }
    if (!options.metadata.empty()) {
      if (!options.sequenceDir.empty()) {
        metadataFrame = options.frame;
        wyrm::examples::archive::applyScene(scene, wyrm::examples::archive::cameraAt(manifest, options.camera, metadataFrame));
        if (options.version != "A") renderer.renderFrame(scene);
        lastImage = firstSequenceImage;
      }
      std::vector<wyrm::examples::archive::AssetIdentityMetadata> assetMetadata;
#ifdef WYRM_WITH_ASSETS
      if (assetRuntime) assetMetadata = wyrm::examples::assetIdentityMetadata(*assetRuntime);
#endif
      const std::span<const wyrm::examples::archive::AssetIdentityMetadata> assets{assetMetadata};
      wyrm::examples::archive::writeMetadata(
          options.metadata, manifest, options.version, wyrm::examples::sourceCommit(),
          wyrm::examples::shaderHashesJson(), wyrm::examples::geometrySourceSha256(),
          options.camera, metadataFrame, options.width, options.height, scene, lastImage,
          options.version == "A" ? nullptr : &renderer, assets);
    }
    wyrm::examples::archive::emitFinalCaptureEvent(lastImage);
    std::cout << "Rendered the " << kScene << " Sun Archive scene at " << options.width << 'x' << options.height
              << " for " << options.frames << " frame(s)\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Showcase failed: " << error.what() << '\n';
    return 1;
  }
}
