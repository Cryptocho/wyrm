#include "cli.hpp"
#include "archive/manifest.hpp"
#include "observatory.hpp"
#ifdef WYRM_WITH_ASSETS
#include "scene_assets.hpp"
#endif
#include <wyrm/graphics/device.hpp>
#include <wyrm/metrics/recorder.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include "desktop/self_test.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <optional>
#include <span>
#include <vector>

namespace {
using wyrm::platform::Key;

void navigate(const wyrm::platform::Window& window, wyrm::render3d::Camera& camera, float seconds) {
  const auto axis = [&](Key positive, Key negative) {
    return float(window.keyDown(positive)) - float(window.keyDown(negative));
  };
  const glm::vec3 look = camera.target - camera.position;
  const auto forward = glm::normalize(look);
  const auto right = glm::normalize(glm::cross(forward, camera.up));
  const auto velocity = axis(Key::W, Key::S) * forward + axis(Key::D, Key::A) * right +
                        axis(Key::E, Key::Q) * camera.up;
  const auto delta = velocity * seconds * (window.keyDown(Key::Shift) ? 8.f : 3.f);
  camera.position += delta;
  camera.target += delta;
  const float yaw = axis(Key::Right, Key::Left), pitch = axis(Key::Up, Key::Down);
  if (yaw != 0 || pitch != 0) {
    const float azimuth = std::atan2(forward.x, -forward.z) + yaw * seconds;
    const float elevation = std::clamp(std::asin(forward.y) + pitch * seconds, -1.52f, 1.52f);
    camera.target = camera.position + glm::length(look) * glm::vec3{
        std::sin(azimuth) * std::cos(elevation), std::sin(elevation), -std::cos(azimuth) * std::cos(elevation)};
  }
}

}  // namespace

int main(int argc, char** argv) try {
  auto options = wyrm::examples::parseCommandLine(argc, argv, "3d");
  if (options.headless || options.scene != "3d")
    throw std::invalid_argument("Use wyrm_showcase_3d for offscreen rendering");
  if (options.selfTest && !options.benchmark.empty())
    throw std::invalid_argument("--benchmark cannot be combined with --self-test");

  const auto manifest = wyrm::examples::archive::loadManifest(options.shots);
  const wyrm::core::Extent2D interactiveExtent{1600, 900};
  const bool fixedShot = options.cameraExplicit || options.playPath || !options.benchmark.empty();
  const auto defaultExtent = fixedShot ? wyrm::core::Extent2D{manifest.width, manifest.height} : interactiveExtent;
  if (!options.widthExplicit) options.width = defaultExtent.width;
  if (!options.heightExplicit) options.height = defaultExtent.height;
  auto window = wyrm::platform::Window({.extent = {options.width, options.height}});
  const wyrm::core::Extent2D requestedExtent{options.width, options.height};
  if (!options.benchmark.empty()) {
    const auto framebuffer = window.framebufferExtent();
    if (framebuffer.width != requestedExtent.width || framebuffer.height != requestedExtent.height)
      throw std::runtime_error("--benchmark framebuffer extent differs from requested --width/--height");
  }
  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = window.framebufferExtent(), .enableValidation = options.validation,
                                 .instanceExtensions = extensions, .framesInFlight = 2,
                                 .enableValidationSync = options.validationSync});
  std::unique_ptr<wyrm::metrics::Recorder> recorder;
  if (!options.benchmark.empty()) recorder = std::make_unique<wyrm::metrics::Recorder>(device);
  wyrm::platform::VulkanPresenter presenter(window, device, options.selfTest);
  auto scene = observatory::makeScene();
  wyrm::examples::archive::verifySceneInputs(scene, manifest);
  wyrm::examples::archive::applyScene(scene, wyrm::examples::archive::cameraAt(manifest, options.camera, options.frame));
  wyrm::render3d::Renderer renderer(device);
  if (options.version != "A") wyrm::examples::archive::applyRenderSettings(renderer, options);
#ifdef WYRM_WITH_ASSETS
  std::optional<wyrm::examples::SceneAssetRuntime> assetRuntime;
  if (!options.assets.empty()) {
    assetRuntime.emplace(wyrm::examples::attachSceneAssets(
        scene, renderer, options.assets, options.component, wyrm::examples::geometrySourceSha256()));
    for (std::size_t index = 0; index < assetRuntime->components.size(); ++index)
      wyrm::examples::emitAssetReloadEvent("committed", assetRuntime->logicalPaths[index], *assetRuntime);
    for (const auto& path : options.reloads) {
      std::string error;
      if (wyrm::examples::reloadSceneComponent(*assetRuntime, scene, renderer, path, &error))
        wyrm::examples::emitAssetReloadEvent("committed", path, *assetRuntime);
      else
        wyrm::examples::emitAssetReloadEvent("retained_previous", path, *assetRuntime, error);
    }
  }
  bool reloadKeyWasDown = false;
  const auto reloadOnRisingEdge = [&] {
    const bool isDown = window.keyDown(Key::R);
    if (isDown && !reloadKeyWasDown && assetRuntime) {
      const auto targets = wyrm::examples::desktopReloadTargets(*assetRuntime, options.reloads);
      for (const auto& path : targets) {
        std::string error;
        if (wyrm::examples::reloadSceneComponent(*assetRuntime, scene, renderer, path, &error))
          wyrm::examples::emitAssetReloadEvent("committed", path, *assetRuntime);
        else
          wyrm::examples::emitAssetReloadEvent("retained_previous", path, *assetRuntime, error);
      }
    }
    reloadKeyWasDown = isDown;
  };
#endif
  const auto draw = [&](bool presentFrame = true) {
    const auto size = window.framebufferExtent();
    if (size.empty()) return false;
    if (!options.benchmark.empty() && (size.width != options.width || size.height != options.height))
      throw std::runtime_error("benchmark framebuffer extent changed during a warmup or measured frame");
    if (size.width != device.extent().width || size.height != device.extent().height) {
      device.resize(size);
      presenter.resize(size);
    }
    if (options.version == "A") {
      device.clear({3, 9, 19, 255});
      renderer.drawBackground(scene);
      renderer.draw(scene);
    } else {
      renderer.renderFrame(scene);
    }
    return presentFrame ? presenter.present() : true;
  };
  const auto update = [&](float dt) { navigate(window, scene.camera, dt); };
  std::uint32_t finalFrame = options.frame;
  if (options.selfTest) {
    desktop::selfTest(window, device, presenter, scene, draw, update);
  } else if (recorder) {
    std::cout << "Benchmarking 120 warmup + 600 sample frames over the fixed 480-frame camera path.\n";
    for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
      window.pollEvents();
      if (window.shouldClose()) throw std::runtime_error("window closed during benchmark");
      finalFrame = frame % manifest.pathFrameCount;
      wyrm::examples::archive::applyScene(scene, wyrm::examples::archive::cameraAt(manifest, "path", finalFrame));
      recorder->beginFrame(frame >= 120);
      const bool presented = draw();
      recorder->endFrame(presented);
      if (!presented) throw std::runtime_error("benchmark frame was not presented (window minimized or swapchain unavailable)");
    }
    recorder->drain();
    presenter.drain();
    const auto extent = device.extent();
    const std::string settingsJson = options.version == "A" ? std::string{} : renderer.settingsJson();
    const std::string graphJson = options.version == "A" ? std::string{} :
        wyrm::examples::archive::renderGraphLabelsJson(renderer.lastGraph());
    recorder->writeJson(options.benchmark, options.version, extent.width, extent.height, 120, 600, 0,
                        settingsJson, graphJson);
#ifdef WYRM_WITH_ASSETS
    if (assetRuntime) {
      const auto identities = wyrm::examples::assetIdentityMetadata(*assetRuntime);
      wyrm::examples::archive::enrichBenchmarkAssetIdentity(
          options.benchmark, identities, wyrm::examples::shaderHashesJson(),
          renderer.settingsJson(), renderer.lastGraph());
    }
#endif
  } else if (options.playPath) {
    std::cout << "Playing the fixed 480-frame camera path at 60 Hz.\n";
    const auto step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / manifest.pathFps));
    auto deadline = std::chrono::steady_clock::now();
    for (std::uint32_t frame = 0; frame < manifest.pathFrameCount && !window.shouldClose(); ++frame) {
      window.pollEvents();
#ifdef WYRM_WITH_ASSETS
      reloadOnRisingEdge();
#endif
      finalFrame = frame;
      wyrm::examples::archive::applyScene(scene, wyrm::examples::archive::cameraAt(manifest, "path", frame));
      if (!draw()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
      deadline += step;
      std::this_thread::sleep_until(deadline);
    }
  } else {
#ifdef WYRM_WITH_ASSETS
    if (assetRuntime) std::cout << "按 R 重新加载启动时配置的 GLB 文件；未配置 --reload 时重载全部当前组件。失败时保留上一有效版本。\n";
#endif
    std::cout << "WASD 移动，Q/E 升降，方向键转动视角，Shift 加速，Esc 退出。\n";
    auto last = std::chrono::steady_clock::now();
    std::uint32_t frame = 0;
    while (!window.shouldClose() && (!options.limitFrames || presenter.presentedFrames() < options.frames)) {
      window.pollEvents();
#ifdef WYRM_WITH_ASSETS
      reloadOnRisingEdge();
#endif
      if (window.keyDown(Key::Escape)) break;
      const auto now = std::chrono::steady_clock::now();
      update(std::min(0.1f, std::chrono::duration<float>(now - last).count()));
      last = now;
      if (!draw()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
      else finalFrame = options.camera == "path" ? options.frame : frame;
      ++frame;
    }
  }
  if (!options.screenshot.empty()) device.savePng(options.screenshot);
  wyrm::examples::archive::emitFinalCaptureEvent(options.screenshot);
  if (!options.metadata.empty()) {
    std::vector<wyrm::examples::archive::AssetIdentityMetadata> assetMetadata;
#ifdef WYRM_WITH_ASSETS
    if (assetRuntime) assetMetadata = wyrm::examples::assetIdentityMetadata(*assetRuntime);
#endif
    const std::span<const wyrm::examples::archive::AssetIdentityMetadata> assets{assetMetadata};
    wyrm::examples::archive::writeMetadata(
        options.metadata, manifest, options.version, wyrm::examples::sourceCommit(),
        wyrm::examples::shaderHashesJson(), wyrm::examples::geometrySourceSha256(),
        options.camera, finalFrame, device.extent().width, device.extent().height, scene, options.screenshot,
        options.version == "A" ? nullptr : &renderer, assets);
  }
  return 0;
} catch (const std::exception& error) {
  std::cerr << "wyrm_desktop: " << error.what() << '\n';
  return 1;
}
