#include <wyrm/platform/desktop.hpp>

#include <wyrm/platform/vulkan_presenter.hpp>

#include <algorithm>
#include <chrono>
#include <thread>

namespace wyrm::platform {
namespace {

core::Extent2D initialExtent(const Window& window, core::Extent2D fallback) noexcept {
  const auto framebuffer = window.framebufferExtent();
  return framebuffer.empty() ? fallback : framebuffer;
}

}  // namespace

struct Desktop::Impl final {
  Window window;
  graphics::Device device;
  VulkanPresenter presenter;
  bool synchronized = false;
  std::chrono::steady_clock::time_point previousFrame = std::chrono::steady_clock::now();
  float frameDelta = 0.0f;

  explicit Impl(DesktopConfig config)
      : window(config.window),
        device({.extent = initialExtent(window, config.window.extent),
                .enableValidation = config.enableValidation,
                .instanceExtensions = window.requiredVulkanInstanceExtensions(),
                .framesInFlight = config.framesInFlight}),
        presenter(window, device),
        synchronized(!window.framebufferExtent().empty()) {}
};

Desktop::Desktop(DesktopConfig config) : impl_(std::make_unique<Impl>(config)) {}
Desktop::~Desktop() = default;

Window& Desktop::window() noexcept { return impl_->window; }
graphics::Device& Desktop::device() noexcept { return impl_->device; }

bool Desktop::nextFrame(core::InputState& input) {
  while (!impl_->window.shouldClose()) {
    impl_->window.pollEvents(input);
    if (impl_->window.shouldClose()) return false;
    if (beginFrame()) {
      input.beginStep();
      const auto now = std::chrono::steady_clock::now();
      impl_->frameDelta = std::min(0.1f, std::chrono::duration<float>(now - impl_->previousFrame).count());
      impl_->previousFrame = now;
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  return false;
}

float Desktop::deltaSeconds() const noexcept { return impl_->frameDelta; }

bool Desktop::beginFrame() {
  const auto framebuffer = impl_->window.framebufferExtent();
  if (framebuffer.empty()) return false;

  const auto deviceExtent = impl_->device.extent();
  const bool deviceChanged = deviceExtent.width != framebuffer.width ||
                             deviceExtent.height != framebuffer.height;
  if (deviceChanged) impl_->device.resize(framebuffer);
  if (!impl_->synchronized || deviceChanged) {
    impl_->presenter.resize(framebuffer);
    impl_->synchronized = true;
  }
  return true;
}

bool Desktop::present() { return impl_->presenter.present(); }
bool Desktop::setVsync(bool enabled) { return impl_->presenter.setVsync(enabled); }
bool Desktop::vsyncEnabled() const noexcept { return impl_->presenter.vsyncEnabled(); }
bool Desktop::supportsVsyncOff() const { return impl_->presenter.supportsVsyncOff(); }
void Desktop::drain() { impl_->presenter.drain(); }

}  // namespace wyrm::platform
