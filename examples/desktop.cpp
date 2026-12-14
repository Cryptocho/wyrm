#include "cli.hpp"
#include "observatory.hpp"
#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include "desktop/self_test.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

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
  const auto options = wyrm::examples::parseCommandLine(argc, argv, "3d");
  if (options.headless || options.scene != "3d") throw std::invalid_argument("Use wyrm_showcase_3d for offscreen rendering");

  wyrm::platform::Window window;
  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = window.framebufferExtent(), .enableValidation = options.validation,
                                 .instanceExtensions = extensions});
  wyrm::platform::VulkanPresenter presenter(window, device, options.selfTest);
  auto scene = observatory::makeScene();
  wyrm::render3d::Renderer renderer(device);
  const auto draw = [&](bool presentFrame = true) {
    const auto size = window.framebufferExtent();
    if (size.empty()) return false;
    if (size.width != device.extent().width || size.height != device.extent().height) {
      device.resize(size);
      presenter.resize(size);
    }
    device.clear({3, 9, 19, 255});
    renderer.drawBackground(scene);
    renderer.draw(scene);
    return presentFrame ? presenter.present() : true;
  };
  const auto update = [&](float dt) { navigate(window, scene.camera, dt); };
  if (options.selfTest) {
    desktop::selfTest(window, device, presenter, scene, draw, update);
  } else {
    std::cout << "WASD 移动，Q/E 升降，方向键转动视角，Shift 加速，Esc 退出。\n";
    auto last = std::chrono::steady_clock::now();
    while (!window.shouldClose() && (!options.limitFrames || presenter.presentedFrames() < options.frames)) {
      window.pollEvents();
      if (window.keyDown(Key::Escape)) break;
      const auto now = std::chrono::steady_clock::now();
      update(std::min(0.1f, std::chrono::duration<float>(now - last).count()));
      last = now;
      if (!draw()) std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  }
  if (!options.screenshot.empty()) device.savePng(options.screenshot);
  return 0;
} catch (const std::exception& error) {
  std::cerr << "wyrm_desktop: " << error.what() << '\n';
  return 1;
}
