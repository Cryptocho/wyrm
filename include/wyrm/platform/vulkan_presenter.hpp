#pragma once

#include <wyrm/graphics/device.hpp>

#include <cstdint>
#include <memory>

namespace wyrm::graphics {
class Device;
}

namespace wyrm::platform {
class Window;

// Desktop-only Vulkan WSI bridge. The Window and Device must outlive this presenter;
// destroy the presenter first so its surface, swapchain, and queue resources stay valid.
class VulkanPresenter final {
 public:
  VulkanPresenter(Window& window, graphics::Device& device);
  ~VulkanPresenter();

  VulkanPresenter(const VulkanPresenter&) = delete;
  VulkanPresenter& operator=(const VulkanPresenter&) = delete;
  VulkanPresenter(VulkanPresenter&&) = delete;
  VulkanPresenter& operator=(VulkanPresenter&&) = delete;

  // Call after Device::resize when the framebuffer size changes. Empty extents (minimized)
  // are ignored; the next present after restoration recreates the swapchain as needed.
  void resize(core::Extent2D framebufferExtent);
  // Presents the current Device color target. Returns false while minimized or when the
  // surface becomes out of date; the caller should continue its event/render loop.
  [[nodiscard]] bool present();
  // FIFO is the default. Disabling VSync selects IMMEDIATE when the surface supports it;
  // returns false and keeps VSync enabled when an unsynchronized mode is unavailable.
  [[nodiscard]] bool setVsync(bool enabled);
  [[nodiscard]] bool vsyncEnabled() const noexcept;
  [[nodiscard]] bool supportsVsyncOff() const;
  // Waits for outstanding slot blits and maintenance1 presentation fences. The presenter remains
  // reusable; work submitted afterward is drained by a later call or by destruction.
  // If presentation fences are unavailable, destruction performs the required device-idle wait.
  void drain();
  [[nodiscard]] std::uint64_t presentedFrames() const noexcept;

 private:
  static void* nativeWindowHandle(Window& window) noexcept;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::platform
