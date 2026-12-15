#pragma once

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include <wyrm/platform/window.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace desktop {

// Compare actual swapchain-image readbacks while exercising WSI retirement and restore paths.
template<class Draw, class Update>
void selfTest(wyrm::platform::Window& window, wyrm::graphics::Device& device,
              wyrm::platform::VulkanPresenter& presenter, wyrm::Scene& scene, Draw draw, Update update) {
  using namespace std::chrono_literals;
  using wyrm::core::Extent2D;
  using wyrm::platform::Key;
  const auto capture = [&] {
    for (int attempt = 0; attempt < 8; ++attempt) {
      window.pollEvents();
      if (draw() && presenter.hasCapturedFrame()) return presenter.capturedFrameHash();
    }
    throw std::runtime_error("desktop test: failed to present and read the swapchain image");
  };
  const auto waitForLogicalSize = [&](Extent2D expected) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
      window.pollEvents();
      const auto logical = window.extent();
      if (logical.width == expected.width && logical.height == expected.height &&
          !window.framebufferExtent().empty()) return;
      std::this_thread::sleep_for(10ms);
    }
    throw std::runtime_error("desktop test: compositor did not apply the requested window size");
  };
  capture();
  const auto initial = window.framebufferExtent();
  if (initial.empty()) throw std::runtime_error("desktop test: window started with a zero framebuffer extent");
  constexpr wyrm::graphics::Pixel knownColor{37, 91, 173, 255};
  const auto unormColor = presenter.testSolidColor(
      wyrm::platform::SurfaceFormatPreference::UNorm, knownColor);
  const auto srgbColor = presenter.testSolidColor(
      wyrm::platform::SurfaceFormatPreference::SRgb, knownColor);
  if (unormColor == wyrm::platform::ColorOutputTestResult::Mismatch ||
      srgbColor == wyrm::platform::ColorOutputTestResult::Mismatch) {
    throw std::runtime_error("desktop test: normalized RGBA/BGRA surface pixel differs from the exact clear color");
  }
  const auto colorResultName = [](wyrm::platform::ColorOutputTestResult result) {
    return result == wyrm::platform::ColorOutputTestResult::Match ? "match" : "unsupported";
  };
  std::cout << "desktop: exact center color RGBA(37,91,173,255), UNORM="
            << colorResultName(unormColor) << ", sRGB=" << colorResultName(srgbColor) << '\n';
  for (int frame = 0; frame < 12 && presenter.retiredSwapchainCount() != 0; ++frame) capture();
  if (presenter.retiredSwapchainCount() != 0) {
    throw std::runtime_error("desktop test: format probes left retired swapchains pending");
  }
  if (!draw(false)) throw std::runtime_error("desktop test: could not render the pre-resize frame");
  (void)capture();
  device.collectGarbage();
  const wyrm::graphics::ResourceStats resourceBaseline = device.resourceStats();
  auto peakResources = resourceBaseline;
  const auto observeResources = [&](const wyrm::graphics::ResourceStats& current) {
    peakResources.textures = std::max(peakResources.textures, current.textures);
    peakResources.buffers = std::max(peakResources.buffers, current.buffers);
    peakResources.samplers = std::max(peakResources.samplers, current.samplers);
    peakResources.pipelines = std::max(peakResources.pipelines, current.pipelines);
  };
  const auto sameLiveCounts = [](const wyrm::graphics::ResourceStats& lhs,
                                const wyrm::graphics::ResourceStats& rhs) {
    return lhs.textures == rhs.textures && lhs.buffers == rhs.buffers &&
           lhs.samplers == rhs.samplers && lhs.pipelines == rhs.pipelines;
  };
  const auto requireStableResources = [&](const wyrm::graphics::ResourceStats& actual, const char* phase) {
    if (!sameLiveCounts(actual, resourceBaseline)) {
      throw std::runtime_error(std::string("desktop test: live device resource counts grew after ") + phase);
    }
  };

  constexpr std::array<Extent2D, 5> resizeCycle{{{960, 540}, {800, 450}, {1024, 576}, {864, 486}, {960, 540}}};
  std::uint32_t peakRetired = 0;
  std::uint64_t firstCameraHash = 0;
  std::uint64_t movedCameraHash = 0;
  for (std::size_t cycle = 0; cycle < resizeCycle.size(); ++cycle) {
    window.setSize(resizeCycle[cycle]);
    waitForLogicalSize(resizeCycle[cycle]);
    const auto pixels = window.framebufferExtent();
    if (cycle == 0) {
      if (pixels.width == initial.width && pixels.height == initial.height) {
        throw std::runtime_error("desktop test: GLFW framebuffer did not resize");
      }
      if (presenter.present()) {
        throw std::runtime_error("desktop test: presented a frame whose device target predates the resize");
      }
    }
    for (int frame = 0; frame < 6; ++frame) {
      const auto hash = capture();
      observeResources(device.resourceStats());
      if (cycle == 0 && frame == 0) firstCameraHash = hash;
      const auto retired = presenter.retiredSwapchainCount();
      peakRetired = std::max(peakRetired, retired);
      if (retired > 1) {
        throw std::runtime_error("desktop test: retired swapchain generations grew beyond one during resize cycles");
      }
    }
    if (device.extent().width != pixels.width || device.extent().height != pixels.height) {
      throw std::runtime_error("desktop test: device extent did not follow the resized framebuffer");
    }
    device.collectGarbage();
    const auto stableResources = device.resourceStats();
    observeResources(stableResources);
    requireStableResources(stableResources, "a complete resize cycle");
    if (cycle == 0) {
      const auto before = scene.camera.position;
      window.setInjectedKeyDown(Key::D, true);
      update(0.25f);
      window.setInjectedKeyDown(Key::D, false);
      movedCameraHash = capture();
      observeResources(device.resourceStats());
      if (glm::all(glm::equal(scene.camera.position, before)) || firstCameraHash == movedCameraHash) {
        throw std::runtime_error("desktop test: camera input did not change the displayed image");
      }
    }
  }

  const auto beforeZeroResize = presenter.retiredSwapchainCount();
  presenter.resize({});
  if (presenter.retiredSwapchainCount() != beforeZeroResize || !presenter.present()) {
    throw std::runtime_error("desktop test: zero-size presenter resize changed resources or stopped a valid surface");
  }

  const auto logicalBeforeMinimize = window.extent();
  window.minimize();
  const auto minimizeDeadline = std::chrono::steady_clock::now() + 600ms;
  bool observedMinimized = false;
  while (std::chrono::steady_clock::now() < minimizeDeadline) {
    window.pollEvents();
    if (window.isIconified()) {
      observedMinimized = true;
      break;
    }
    std::this_thread::sleep_for(10ms);
  }
  if (observedMinimized) {
    presenter.resize({});
  } else {
    const auto pixels = window.framebufferExtent();
    std::cerr << "desktop: minimize capability unavailable under this isolated WM/compositor; "
              << "GLFW_ICONIFIED stayed false after request (framebuffer=" << pixels.width << 'x'
              << pixels.height << ", timeout=600ms)\n";
  }
  window.restore();
  const auto restoreDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < restoreDeadline) {
    window.pollEvents();
    if (!window.isIconified() && !window.framebufferExtent().empty()) break;
    std::this_thread::sleep_for(10ms);
  }
  if (window.isIconified()) {
    throw std::runtime_error("desktop test: window manager did not clear GLFW_ICONIFIED after restore");
  }
  if (window.framebufferExtent().empty()) {
    throw std::runtime_error("desktop test: restored window still has a zero framebuffer extent");
  }
  if (window.extent().width != logicalBeforeMinimize.width ||
      window.extent().height != logicalBeforeMinimize.height) {
    window.setSize(logicalBeforeMinimize);
    waitForLogicalSize(logicalBeforeMinimize);
  }
  const auto beforeRestoreFrame = presenter.presentedFrames();
  (void)capture();
  observeResources(device.resourceStats());
  if (presenter.presentedFrames() == beforeRestoreFrame) {
    throw std::runtime_error("desktop test: restore did not produce a successful captured frame");
  }
  for (int frame = 0; frame < 12 && presenter.retiredSwapchainCount() != 0; ++frame) {
    (void)capture();
    observeResources(device.resourceStats());
  }
  if (presenter.retiredSwapchainCount() != 0) {
    throw std::runtime_error("desktop test: retired swapchain resources did not drain after reacquisition");
  }
  device.collectGarbage();
  const auto afterRestoreResources = device.resourceStats();
  observeResources(afterRestoreResources);
  requireStableResources(afterRestoreResources, "window restoration");
  if (presenter.presentedFrames() < 20) {
    throw std::runtime_error("desktop test: resize/minimize regression did not present enough frames");
  }
  std::cout << "desktop: " << initial.width << 'x' << initial.height << " -> "
            << device.extent().width << 'x' << device.extent().height
            << ", resize cycles=" << resizeCycle.size() << ", camera hashes "
            << firstCameraHash << " -> " << movedCameraHash << ", peak retired generations="
            << peakRetired << ", drained=" << presenter.retiredSwapchainCount()
            << ", resource baseline T/B/S/P=" << resourceBaseline.textures << '/'
            << resourceBaseline.buffers << '/' << resourceBaseline.samplers << '/' << resourceBaseline.pipelines
            << ", peak=" << peakResources.textures << '/' << peakResources.buffers << '/'
            << peakResources.samplers << '/' << peakResources.pipelines
            << ", after restore=" << afterRestoreResources.textures << '/'
            << afterRestoreResources.buffers << '/' << afterRestoreResources.samplers << '/'
            << afterRestoreResources.pipelines
            << ", minimize=" << (observedMinimized ? "acknowledged" : "unsupported by WM/compositor")
            << ", LVK present fences="
            << (presenter.usesPresentationFences() ? "enabled" : "unavailable; actual reacquisition retirement")
            << '\n';
}

}  // namespace desktop
