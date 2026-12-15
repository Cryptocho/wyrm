#include "camera_path.hpp"
#include "cli.hpp"
#include "observatory.hpp"
#include "render_settings.hpp"
#ifdef WYRM_WITH_ASSETS
#include "scene_assets.hpp"
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/window.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using wyrm::core::InputState;
using wyrm::core::Key;

void navigate(const InputState& input, wyrm::render3d::Camera& camera, float seconds) {
  const auto axis = [&](Key positive, Key negative) {
    return float(input.keyDown(positive)) - float(input.keyDown(negative));
  };
  const glm::vec3 look = camera.target - camera.position;
  const auto forward = glm::normalize(look);
  const auto right = glm::normalize(glm::cross(forward, camera.up));
  const auto velocity = axis(Key::W, Key::S) * forward + axis(Key::D, Key::A) * right +
                        axis(Key::E, Key::Q) * camera.up;
  const auto fast = input.keyDown(Key::LeftShift) || input.keyDown(Key::RightShift);
  const auto delta = velocity * seconds * (fast ? 8.f : 3.f);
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
  auto options = wyrm::examples::parseCommandLine(argc, argv, "3d", true);
  if (options.headless || options.scene != "3d")
    throw std::invalid_argument("Use wyrm_showcase_3d for offscreen rendering");

  const bool fixedCamera = options.cameraExplicit || options.playPath;
  if (options.width == 0)
    options.width = fixedCamera ? wyrm::examples::kDefaultRenderWidth : 1600;
  if (options.height == 0)
    options.height = fixedCamera ? wyrm::examples::kDefaultRenderHeight : 900;

#ifdef WYRM_WITH_ASSETS
  auto setup = wyrm::examples::makeSceneWithAssets(options.assets, options.component);
  auto& scene = setup.scene;
#else
  auto scene = observatory::makeScene();
#endif
  if (options.cameraExplicit || options.playPath)
    wyrm::examples::applyCamera(scene, wyrm::examples::cameraAt(options.camera, options.frame));

  auto window = wyrm::platform::Window(
      {.extent = {options.width, options.height}, .title = "Wyrm — The Sun Archive"});
  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = window.framebufferExtent(), .enableValidation = options.validation,
                                 .instanceExtensions = extensions, .framesInFlight = 2,
                                 .enableValidationSync = options.validationSync});
  wyrm::platform::VulkanPresenter presenter(window, device);
  wyrm::render3d::Renderer renderer(device);
#ifdef WYRM_WITH_ASSETS
  wyrm::examples::prepareSceneObjects(setup, renderer);
  wyrm::examples::reloadSceneComponentsAndReport(setup, renderer, options.reloads);
  bool reloadKeyWasDown = false;
#endif
  wyrm::examples::applyRenderSettings(renderer, options);
  const auto draw = [&] {
    const auto size = window.framebufferExtent();
    if (size.empty()) return false;
    if (size.width != device.extent().width || size.height != device.extent().height) {
      device.resize(size);
      presenter.resize(size);
    }
    renderer.renderFrame(scene);
    return presenter.present();
  };

#ifdef WYRM_WITH_ASSETS
  if (setup.assets) std::cout << "按 R 重新加载 GLB 组件；失败时保留上一有效版本。\n";
#endif
  if (!options.playPath)
    std::cout << "WASD 移动，Q/E 升降，方向键转动视角，Shift 加速，Esc 退出。\n";
  auto last = options.playPath ? std::chrono::steady_clock::time_point{}
                               : std::chrono::steady_clock::now();
  auto deadline = options.playPath ? std::chrono::steady_clock::now() : last;
  const auto step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(1.0 / wyrm::examples::kCameraPathFps));
  const auto statsStart = options.stats ? std::chrono::steady_clock::now()
                                        : std::chrono::steady_clock::time_point{};
  std::uint32_t pathFrame = 0;
  std::uint32_t presentedFrames = 0;
  const bool frameLimited = options.framesSpecified || options.playPath;
  InputState input;
  while (!window.shouldClose() &&
         (!frameLimited || presentedFrames < options.frames) &&
         (!options.playPath || pathFrame < wyrm::examples::kCameraPathFrameCount)) {
    window.pollEvents(input);
    input.beginStep();
#ifdef WYRM_WITH_ASSETS
    const bool reloadKeyIsDown = input.keyDown(Key::R);
    const bool reloadRisingEdge = reloadKeyIsDown && !reloadKeyWasDown;
    reloadKeyWasDown = reloadKeyIsDown;
    if (reloadRisingEdge && setup.assets)
      wyrm::examples::reloadDesktopComponentsAndReport(setup, renderer, options.reloads);
#endif
    if (input.keyDown(Key::Escape)) break;
    if (options.playPath) {
      wyrm::examples::applyCamera(scene, wyrm::examples::cameraAt("path", pathFrame++));
    } else {
      const auto now = std::chrono::steady_clock::now();
      navigate(input, scene.camera, std::min(0.1f, std::chrono::duration<float>(now - last).count()));
      last = now;
    }
    if (draw()) ++presentedFrames;
    else if (!options.playPath) std::this_thread::sleep_for(std::chrono::milliseconds(16));
    if (options.playPath) {
      deadline += step;
      std::this_thread::sleep_until(deadline);
    }
  }

  if (!options.screenshot.empty()) device.savePng(options.screenshot);
  if (options.stats && presentedFrames != 0) {
    const double wallMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - statsStart).count();
    std::cout << "Frame timing: " << presentedFrames << " frames, mean wall time "
              << wallMilliseconds / double(presentedFrames)
              << " ms/frame (including present, readback, and playback cap).\n";
    wyrm::examples::printGpuTimings(renderer);
  }
  return 0;
} catch (const std::exception& error) {
  std::cerr << "wyrm_desktop: " << error.what() << '\n';
  return 1;
}
