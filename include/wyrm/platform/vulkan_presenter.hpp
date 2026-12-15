#pragma once

#include <wyrm/graphics/device.hpp>

#include <cstdint>
#include <memory>

namespace wyrm::graphics {
class Device;
}

namespace wyrm::platform {
class Window;

enum class SurfaceFormatPreference : std::uint8_t { Automatic, UNorm, SRgb };
enum class ColorOutputTestResult : std::uint8_t { Match, Mismatch, Unsupported };

// Desktop-only Vulkan WSI bridge. The Window and Device must outlive this presenter;
// destroy the presenter first so its surface, swapchain, and queue resources stay valid.
class VulkanPresenter final {
 public:
  // Set capturePresentedFrames only for deterministic tests; it reads back the swapchain image.
  VulkanPresenter(Window& window, graphics::Device& device, bool capturePresentedFrames = false);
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
  // Explicit end-of-run drain. After Recorder::drain(), waits outstanding slot blits
  // and maintenance1 presentation fences, then finalizes frame-token queries; no idle call.
  void drain();
  // Optional deterministic output test; unsupported means the requested surface class is absent.
  [[nodiscard]] ColorOutputTestResult testSolidColor(SurfaceFormatPreference format,
                                                     graphics::Pixel color);
  [[nodiscard]] std::uint64_t presentedFrames() const noexcept;
  // Reports whether LVK enabled VK_KHR/EXT_swapchain_maintenance1 for safe present-resource retirement.
  [[nodiscard]] bool usesPresentationFences() const noexcept;

  [[nodiscard]] bool hasCapturedFrame() const noexcept;
  [[nodiscard]] std::uint64_t capturedFrameHash() const noexcept;
  // Number of swapchain generations retained for presentation completion; useful
  // for the isolated resize regression test.
  [[nodiscard]] std::uint32_t retiredSwapchainCount() const noexcept;

 private:
  static void* nativeWindowHandle(Window& window) noexcept;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::platform
