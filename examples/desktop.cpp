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

  const float yaw = axis(Key::Right, Key::Left);
  const float pitch = axis(Key::Up, Key::Down);
  if (yaw != 0 || pitch != 0) {
    const float azimuth = std::atan2(forward.x, -forward.z) + yaw * seconds;
    const float elevation = std::clamp(std::asin(forward.y) + pitch * seconds, -1.52f, 1.52f);
    camera.target = camera.position + glm::length(look) * glm::vec3{
        std::sin(azimuth) * std::cos(elevation), std::sin(elevation),
        -std::cos(azimuth) * std::cos(elevation)};
  }
}

}  // namespace

int main(int argc, char** argv) try {
  const auto options = wyrm::examples::parseCommandLine(argc, argv, "3d", true);
  if (options.scene != "3d")
    throw std::invalid_argument("Use the offscreen showcase executable for 3D and mixed scenes");

  const wyrm::core::Extent2D initialExtent{options.width ? options.width : 1600,
                                           options.height ? options.height : 900};
  auto window = wyrm::platform::Window(
      {.extent = initialExtent, .title = "Wyrm — The Sun Archive"});
  InputState input;
  auto framebufferExtent = window.framebufferExtent();
  while (framebufferExtent.empty() && !window.shouldClose()) {
    window.pollEvents(input);
    input.beginStep();
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    framebufferExtent = window.framebufferExtent();
  }
  if (window.shouldClose()) return 0;

  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = framebufferExtent, .enableValidation = options.validation,
                                 .instanceExtensions = extensions, .framesInFlight = 2});
  wyrm::platform::VulkanPresenter presenter(window, device);
  wyrm::render3d::Renderer renderer(device);
  auto scene = observatory::makeScene(renderer, !options.assets.empty());
#ifdef WYRM_WITH_ASSETS
  wyrm::examples::attachAssets(scene, renderer, options.assets);
#endif
  wyrm::examples::applyRenderSettings(renderer, scene);

  std::cout << "WASD move, Q/E raise or lower, arrow keys look around, hold Shift to move faster, Esc quits.\n";
  auto last = std::chrono::steady_clock::now();
  std::uint32_t presentedFrames = 0;
  while (!window.shouldClose() && (!options.framesSpecified || presentedFrames < options.frames)) {
    window.pollEvents(input);
    input.beginStep();
    if (input.keyDown(Key::Escape)) break;

    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::min(0.1f, std::chrono::duration<float>(now - last).count());
    last = now;
    navigate(input, scene.camera, seconds);

    const auto size = window.framebufferExtent();
    if (size.empty()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
      continue;
    }
    if (size.width != device.extent().width || size.height != device.extent().height) {
      device.resize(size);
      presenter.resize(size);
    }
    renderer.renderFrame(scene);
    if (presenter.present()) ++presentedFrames;
  }

  presenter.drain();
  if (!options.screenshot.empty()) device.savePng(options.screenshot);
  return 0;
} catch (const std::exception& error) {
  std::cerr << "wyrm_desktop: " << error.what() << '\n';
  return 1;
}
