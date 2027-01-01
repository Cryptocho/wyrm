#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/vulkan_presenter.hpp>
#include <wyrm/platform/window.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/primitives.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

using wyrm::core::Extent2D;
using wyrm::core::InputState;
using wyrm::core::Key;
using wyrm::core::MouseButton;
using namespace std::chrono_literals;

wyrm::Scene makeScene(wyrm::render3d::Renderer& renderer) {
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 3}, .target = {0, 0, 0},
                  .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.enabled = false;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  wyrm::render3d::MaterialDesc desc;
  desc.baseColor = {0.0f, 0.0f, 0.0f, 1.0f};
  desc.emissive = {1.5f, 0.05f, 0.02f};
  const auto mesh = renderer.createMesh(wyrm::render3d::primitives::box({1.4f, 1.4f, 0.1f}));
  const auto material = renderer.createMaterial(desc);
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1.0f), {0, 0, -2})});
  return scene;
}

void poll(wyrm::platform::Window& window, InputState& input) {
  window.pollEvents(input);
  input.beginStep();
}

bool waitForSize(wyrm::platform::Window& window, InputState& input, Extent2D expected,
                 Extent2D previous, bool requireResize, std::string_view phase) {
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < deadline) {
    poll(window, input);
    const auto logical = window.extent();
    if (!window.framebufferExtent().empty()) {
      const bool matchesRequest = logical.width == expected.width && logical.height == expected.height;
      const bool changed = logical.width != previous.width || logical.height != previous.height;
      if (matchesRequest || changed) return changed;
    }
    std::this_thread::sleep_for(10ms);
  }
  const auto logical = window.extent();
  const auto pixels = window.framebufferExtent();
  if (!requireResize && !pixels.empty()) return false;
  throw std::runtime_error("desktop test: " + std::string(phase) +
                           " window manager did not resize for request " +
                           std::to_string(expected.width) + "x" + std::to_string(expected.height) +
                           "; got " + std::to_string(logical.width) + "x" + std::to_string(logical.height) +
                           " window / " + std::to_string(pixels.width) + "x" +
                           std::to_string(pixels.height) + " framebuffer");
}

void checkInputSanity(const InputState& input, const wyrm::platform::Window& window, bool expectIdle = false) {
  const auto position = input.mousePosition();
  const auto delta = input.mouseDelta();
  const auto scroll = input.scrollDelta();
  const auto framebufferScale = window.framebufferScale();
  const auto contentScale = window.contentScale();
  if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
      !std::isfinite(delta.x) || !std::isfinite(delta.y) ||
      !std::isfinite(scroll.x) || !std::isfinite(scroll.y) ||
      !std::isfinite(framebufferScale.x) || !std::isfinite(framebufferScale.y) ||
      !std::isfinite(contentScale.x) || !std::isfinite(contentScale.y) ||
      framebufferScale.x <= 0.0f || framebufferScale.y <= 0.0f ||
      contentScale.x <= 0.0f || contentScale.y <= 0.0f) {
    throw std::runtime_error("desktop test: input or HiDPI coordinates are not finite and usable");
  }
  if (expectIdle && (input.keyDown(Key::W) || input.keyDown(Key::Escape) ||
                     input.mouseDown(MouseButton::Left) || !input.textInput().empty())) {
    throw std::runtime_error("desktop test: initial window input state was unexpectedly active");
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

  {
    wyrm::platform::Window startupWindow(
        {.extent = {320, 240}, .title = "Wyrm maximized startup test",
         .maximized = true});
    InputState startupInput;
    auto startupExtent = startupWindow.extent();
    const auto startupDeadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < startupDeadline &&
           (!startupWindow.isMaximized() ||
            (startupExtent.width == 320 && startupExtent.height == 240))) {
      startupWindow.pollEvents(startupInput);
      std::this_thread::sleep_for(10ms);
      startupExtent = startupWindow.extent();
    }
    if (!startupWindow.isMaximized() || startupExtent.empty() ||
        (startupExtent.width == 320 && startupExtent.height == 240)) {
      throw std::runtime_error("desktop test: maximized startup did not use the available desktop size");
    }
  }

  wyrm::platform::Window window({.extent = {640, 360}, .title = "Wyrm desktop WSI test"});
  InputState input;
  poll(window, input);
  checkInputSanity(input, window, true);

  auto initialExtent = window.framebufferExtent();
  const auto framebufferDeadline = std::chrono::steady_clock::now() + 3s;
  while (initialExtent.empty() && !window.shouldClose() &&
         std::chrono::steady_clock::now() < framebufferDeadline) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
    initialExtent = window.framebufferExtent();
  }
  if (initialExtent.empty()) throw std::runtime_error("desktop test: window has a zero framebuffer extent");
  const auto extensions = window.requiredVulkanInstanceExtensions();
  wyrm::graphics::Device device({.extent = initialExtent,
                                 .enableValidation = validation,
                                 .instanceExtensions = extensions,
                                 .framesInFlight = 2,
                                 .enableValidationSync = validationSync});
  wyrm::platform::VulkanPresenter presenter(window, device);
  wyrm::render3d::Renderer renderer(device);
  auto scene = makeScene(renderer);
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
      poll(window, input);
      checkInputSanity(input, window);
      if (!renderAndPresent()) throw std::runtime_error("desktop test: expected frame was not presented");
    }
  };

  renderFrames(2);
  if (presenter.presentedFrames() != 2) {
    throw std::runtime_error("desktop test: public frame count did not track successful presents");
  }
  if (!presenter.vsyncEnabled()) {
    throw std::runtime_error("desktop test: the swapchain must start in FIFO VSync mode");
  }
  const bool immediateAvailable = presenter.supportsVsyncOff();
  if (presenter.setVsync(false) != immediateAvailable ||
      presenter.vsyncEnabled() == immediateAvailable) {
    throw std::runtime_error("desktop test: unsupported IMMEDIATE mode must leave VSync enabled");
  }
  renderFrames(1);
  if (immediateAvailable && presenter.vsyncEnabled()) {
    throw std::runtime_error("desktop test: disabling VSync must select an off mode");
  }

  // Compositors may clamp the final shrink; require genuine resizes before accepting that clamp.
  constexpr std::array resizeCycle{Extent2D{800, 450}, Extent2D{960, 540}, Extent2D{640, 360}};
  for (std::size_t cycle = 0; cycle < resizeCycle.size(); ++cycle) {
    const auto previousTarget = device.extent();
    const auto previousWindowSize = window.extent();
    window.setSize(resizeCycle[cycle]);
    const bool resized = waitForSize(window, input, resizeCycle[cycle], previousWindowSize,
                                     cycle + 1 < resizeCycle.size(), "resize cycle");
    const auto pixels = window.framebufferExtent();
    if (cycle == 0 && pixels.width == initialExtent.width && pixels.height == initialExtent.height) {
      throw std::runtime_error("desktop test: GLFW framebuffer did not resize");
    }
    if (!resized) {
      std::cout << "desktop: compositor retained " << window.extent().width
                << "x" << window.extent().height << " for the final shrink request\n";
    }
    if ((pixels.width != previousTarget.width || pixels.height != previousTarget.height) && presenter.present()) {
      throw std::runtime_error("desktop test: presented a target that predates the framebuffer resize");
    }
    if (pixels.width != previousTarget.width || pixels.height != previousTarget.height) {
      device.resize(pixels);
      presenter.resize(pixels);
    }
    const auto before = presenter.presentedFrames();
    renderFrames(3);
    if (presenter.presentedFrames() < before + 3) {
      throw std::runtime_error("desktop test: resize cycle failed to advance public frame count");
    }
    if (presenter.vsyncEnabled() == immediateAvailable) {
      throw std::runtime_error("desktop test: swapchain recreation changed the requested VSync state");
    }
  }
  if (!presenter.setVsync(true) || !presenter.vsyncEnabled()) {
    throw std::runtime_error("desktop test: VSync must be re-enabled as FIFO after mode changes");
  }
  renderFrames(1);

  const auto sizeBeforeWindowModes = window.extent();
  window.setMaximized(true);
  const auto maximizeDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < maximizeDeadline &&
         !window.isMaximized()) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
  }
  if (!window.isMaximized() || window.extent().empty()) {
    throw std::runtime_error("desktop test: maximize request did not produce a usable window");
  }
  window.setFullscreen(true);
  if (!window.isFullscreen()) {
    throw std::runtime_error("desktop test: borderless fullscreen request was not recorded");
  }
  poll(window, input);
  const auto fullscreenDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < fullscreenDeadline &&
         window.framebufferExtent().empty()) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
  }
  if (window.framebufferExtent().empty()) {
    throw std::runtime_error("desktop test: fullscreen window has an empty framebuffer");
  }
  window.setFullscreen(false);
  poll(window, input);
  const auto maxRestoreDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < maxRestoreDeadline &&
         (!window.isMaximized() || window.framebufferExtent().empty())) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
  }
  if (!window.isMaximized() || window.framebufferExtent().empty()) {
    throw std::runtime_error("desktop test: fullscreen exit did not restore maximized state");
  }
  window.setMaximized(false);
  const auto normalRestoreDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < normalRestoreDeadline &&
         (window.isMaximized() || window.extent().width != sizeBeforeWindowModes.width ||
          window.extent().height != sizeBeforeWindowModes.height)) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
  }
  if (window.isMaximized() || window.extent().width != sizeBeforeWindowModes.width ||
      window.extent().height != sizeBeforeWindowModes.height) {
    throw std::runtime_error("desktop test: unmaximize did not restore the prior windowed size");
  }
  window.setFullscreen(true);
  if (!window.isFullscreen()) {
    throw std::runtime_error("desktop test: windowed fullscreen request was not recorded");
  }
  poll(window, input);
  window.setFullscreen(false);
  poll(window, input);
  const auto fullscreenRestoreDeadline = std::chrono::steady_clock::now() + 3s;
  while (std::chrono::steady_clock::now() < fullscreenRestoreDeadline &&
         (window.extent().width != sizeBeforeWindowModes.width ||
          window.extent().height != sizeBeforeWindowModes.height)) {
    poll(window, input);
    std::this_thread::sleep_for(10ms);
  }
  if (window.extent().width != sizeBeforeWindowModes.width ||
      window.extent().height != sizeBeforeWindowModes.height) {
    throw std::runtime_error("desktop test: fullscreen exit did not restore windowed size");
  }

  const auto sizeBeforeMinimize = window.extent();
  window.minimize();
  const auto minimizeDeadline = std::chrono::steady_clock::now() + 600ms;
  bool minimized = false;
  while (std::chrono::steady_clock::now() < minimizeDeadline) {
    poll(window, input);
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
    poll(window, input);
    if (!window.isIconified() && !window.framebufferExtent().empty()) break;
    std::this_thread::sleep_for(10ms);
  }
  if (window.isIconified() || window.framebufferExtent().empty()) {
    throw std::runtime_error("desktop test: window did not restore to a nonempty framebuffer");
  }
  if (window.extent().width != sizeBeforeMinimize.width || window.extent().height != sizeBeforeMinimize.height) {
    const auto previousSize = window.extent();
    window.setSize(sizeBeforeMinimize);
    (void)waitForSize(window, input, sizeBeforeMinimize, previousSize, false, "restore");
  }
  const auto beforeRestoreFrames = presenter.presentedFrames();
  renderFrames(3);
  if (presenter.presentedFrames() < beforeRestoreFrames + 3) {
    throw std::runtime_error("desktop test: restored window failed to resume presentation");
  }
  for (const auto mode : {wyrm::platform::CursorMode::Hidden, wyrm::platform::CursorMode::Locked,
                          wyrm::platform::CursorMode::Normal}) {
    window.setCursorMode(mode);
    poll(window, input);
    checkInputSanity(input, window);
    if (std::abs(input.mouseDelta().x) > 1.0f || std::abs(input.mouseDelta().y) > 1.0f) {
      throw std::runtime_error("desktop test: changing cursor mode caused an unexpected pointer jump");
    }
  }
  presenter.drain();
  const auto beforePostDrainPresent = presenter.presentedFrames();
  if (!renderAndPresent() || presenter.presentedFrames() != beforePostDrainPresent + 1) {
    throw std::runtime_error("desktop test: presenter was not reusable after drain");
  }
  std::cout << "desktop: public WSI resize/minimize/restore cycle completed; presented "
            << presenter.presentedFrames() << " frames\n";
  return 0;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
