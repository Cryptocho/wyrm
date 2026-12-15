#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include <wyrm/platform/window.hpp>
#include <wyrm/render3d.hpp>

#include "vulkan_presenter_private.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using wyrm::core::Extent2D;
using wyrm::graphics::Pixel;
using wyrm::platform::detail::TestSurfaceFormat;
using wyrm::platform::detail::VulkanPresenterTestAccess;
using namespace std::chrono_literals;

wyrm::Scene makeScene() {
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 3}, .target = {0, 0, 0},
                  .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  scene.lighting.directional.shadowMapSize = 128;

  auto mesh = std::make_shared<wyrm::render3d::MeshData>();
  mesh->vertices = {{{-0.7f, -0.7f, 0.0f}, {0, 0, 1}, {0, 0}},
                    {{0.7f, -0.7f, 0.0f}, {0, 0, 1}, {1, 0}},
                    {{0.7f, 0.7f, 0.0f}, {0, 0, 1}, {1, 1}},
                    {{-0.7f, 0.7f, 0.0f}, {0, 0, 1}, {0, 1}}};
  mesh->indices = {0, 1, 2, 0, 2, 3};
  auto material = std::make_shared<wyrm::render3d::Material>();
  material->baseColor = {0, 0, 0, 1};
  material->emissive = {1.5f, 0.05f, 0.02f};
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  return scene;
}

void waitForSize(wyrm::platform::Window& window, Extent2D expected) {
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < deadline) {
    window.pollEvents();
    const auto logical = window.extent();
    if (logical.width == expected.width && logical.height == expected.height &&
        !window.framebufferExtent().empty()) {
      return;
    }
    std::this_thread::sleep_for(10ms);
  }
  throw std::runtime_error("desktop test: window manager did not apply the requested size");
}

void checkSurfaceColors(wyrm::platform::VulkanPresenter& presenter, Pixel expected, const char* phase) {
  for (const auto [format, name] :
       std::array<std::pair<TestSurfaceFormat, const char*>, 2>{{
           {TestSurfaceFormat::UNorm, "UNORM"}, {TestSurfaceFormat::SRgb, "sRGB"}}}) {
    const auto actual = VulkanPresenterTestAccess::presentCenterColor(presenter, format, expected);
    if (!actual) {
      std::cout << "desktop: " << phase << ' ' << name << " surface format unsupported\n";
      continue;
    }
    if (*actual != expected) {
      throw std::runtime_error(std::string("desktop test: ") + name +
                               " output pixel differs from the exact clear color " + phase);
    }
    std::cout << "desktop: " << phase << ' ' << name << " pixel verified\n";
  }
}

}  // namespace

int main(int argc, char** argv) try {
  bool validation = false;
  bool validationSync = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (argument == "--validation") {
      validation = true;
    } else if (argument == "--validation-sync") {
      validation = true;
      validationSync = true;
    } else {
      throw std::invalid_argument("usage: desktop_test [--validation] [--validation-sync]");
    }
  }

  wyrm::platform::Window window({.extent = {640, 360}, .title = "Wyrm desktop WSI test"});
  const auto initialExtent = window.framebufferExtent();
  if (initialExtent.empty()) throw std::runtime_error("desktop test: window has a zero framebuffer extent");
  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = initialExtent,
                                 .enableValidation = validation,
                                 .instanceExtensions = extensions,
                                 .framesInFlight = 2,
                                 .enableValidationSync = validationSync});
  wyrm::platform::VulkanPresenter presenter(window, device);
  auto scene = makeScene();
  wyrm::render3d::Renderer renderer(device);
  auto settings = renderer.settings();
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  renderer.setSettings(settings);

  const auto renderAndPresent = [&] {
    const auto extent = window.framebufferExtent();
    if (extent.empty()) return false;
    if (extent.width != device.extent().width || extent.height != device.extent().height) {
      device.resize(extent);
      presenter.resize(extent);
    }
    renderer.renderFrame(scene);
    return presenter.present();
  };
  const auto renderFrames = [&](int count) {
    for (int i = 0; i < count; ++i) {
      window.pollEvents();
      if (!renderAndPresent()) throw std::runtime_error("desktop test: expected frame was not presented");
    }
  };

  renderFrames(2);
  checkSurfaceColors(presenter, {37, 91, 173, 255}, "before resize");
  renderer.collectGarbage();
  device.collectGarbage();
  const auto resourceBaseline = device.resourceStats();

  constexpr std::array resizeCycle{Extent2D{800, 450}, Extent2D{960, 540}, Extent2D{640, 360}};
  for (std::size_t cycle = 0; cycle < resizeCycle.size(); ++cycle) {
    window.setSize(resizeCycle[cycle]);
    waitForSize(window, resizeCycle[cycle]);
    const auto pixels = window.framebufferExtent();
    if (cycle == 0 && pixels.width == initialExtent.width && pixels.height == initialExtent.height) {
      throw std::runtime_error("desktop test: GLFW framebuffer did not resize");
    }
    if (presenter.present()) {
      throw std::runtime_error("desktop test: presented a target that predates the framebuffer resize");
    }
    device.resize(pixels);
    presenter.resize(pixels);
    renderFrames(3);
    checkSurfaceColors(presenter, {37, 91, 173, 255}, "after resize");
    renderFrames(1);
  }

  const auto sizeBeforeMinimize = window.extent();
  window.minimize();
  const auto minimizeDeadline = std::chrono::steady_clock::now() + 600ms;
  bool minimized = false;
  while (std::chrono::steady_clock::now() < minimizeDeadline) {
    window.pollEvents();
    if (window.isIconified()) {
      minimized = true;
      break;
    }
    std::this_thread::sleep_for(10ms);
  }
  if (minimized) {
    presenter.resize({});
    if (window.framebufferExtent().empty() && presenter.present()) {
      throw std::runtime_error("desktop test: minimized window accepted a presentation");
    }
  } else {
    std::cerr << "desktop: minimize request ignored by the isolated window manager\n";
  }

  window.restore();
  const auto restoreDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < restoreDeadline) {
    window.pollEvents();
    if (!window.isIconified() && !window.framebufferExtent().empty()) break;
    std::this_thread::sleep_for(10ms);
  }
  if (window.isIconified() || window.framebufferExtent().empty()) {
    throw std::runtime_error("desktop test: window did not restore to a nonempty framebuffer");
  }
  if (window.extent().width != sizeBeforeMinimize.width ||
      window.extent().height != sizeBeforeMinimize.height) {
    window.setSize(sizeBeforeMinimize);
    waitForSize(window, sizeBeforeMinimize);
  }
  renderFrames(3);
  checkSurfaceColors(presenter, {37, 91, 173, 255}, "after minimize/restore");
  renderFrames(1);

  renderer.collectGarbage();
  presenter.drain();
  device.collectGarbage();
  if (!(device.resourceStats() == resourceBaseline)) {
    throw std::runtime_error("desktop test: WSI resize/minimize cycle leaked live device resources");
  }
  std::cout << "desktop: WSI resize/minimize cycle completed; presented "
            << presenter.presentedFrames() << " frames\n";
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
