#pragma once

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include <wyrm/platform/window.hpp>
#include <wyrm/render3d.hpp>

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace desktop {

// Compare two actual swapchain-image readbacks at the same resolution, not just camera state.
template<class Draw, class Update>
void selfTest(wyrm::platform::Window& window, wyrm::graphics::Device& device,
              wyrm::platform::VulkanPresenter& presenter, wyrm::Scene& scene, Draw draw, Update update) {
  using namespace std::chrono_literals;
  using wyrm::platform::Key;
  const auto capture = [&] {
    for (int attempt = 0; attempt < 5; ++attempt) {
      window.pollEvents();
      if (draw() && presenter.hasCapturedFrame()) {
        return presenter.capturedFrameHash();
      }
    }
    throw std::runtime_error("desktop test: failed to present and read the swapchain image");
  };
  capture();
  const auto initial = window.framebufferExtent();
  if (!draw(false)) throw std::runtime_error("desktop test: could not render the pre-resize frame");
  window.setSize({960, 540});
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < deadline) {
    window.pollEvents();
    const auto size = window.extent();
    const auto pixels = window.framebufferExtent();
    if (size.width == 960 && size.height == 540 && !pixels.empty() &&
        (pixels.width != initial.width || pixels.height != initial.height)) break;
    std::this_thread::sleep_for(10ms);
  }
  const auto resized = window.framebufferExtent();
  if (window.extent().width != 960 || window.extent().height != 540 || resized.empty() ||
      (initial.width == resized.width && initial.height == resized.height)) {
    throw std::runtime_error("desktop test: GLFW framebuffer did not resize");
  }
  if (presenter.present()) {
    throw std::runtime_error("desktop test: presented a frame whose device target predates the resize");
  }
  const auto first = capture();
  const auto before = scene.camera.position;
  window.setInjectedKeyDown(Key::D, true);
  update(0.25f);
  window.setInjectedKeyDown(Key::D, false);
  const auto second = capture();
  if (glm::all(glm::equal(scene.camera.position, before)) || first == second || device.extent().width != resized.width ||
      device.extent().height != resized.height || presenter.presentedFrames() < 3) {
    throw std::runtime_error("desktop test: resize or camera input did not affect the displayed image");
  }
  std::cout << "desktop: " << initial.width << 'x' << initial.height << " -> " << resized.width << 'x'
            << resized.height << ", presented resize raced safely, camera hashes " << first << " -> " << second
            << ", LVK present fences " << (presenter.usesPresentationFences() ? "enabled" : "unavailable; old chains deferred")
            << '\n';
}

}  // namespace desktop
