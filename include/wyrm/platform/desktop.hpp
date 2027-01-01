#pragma once

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/window.hpp>

#include <cstdint>
#include <memory>

namespace wyrm::platform {

struct DesktopConfig final {
  WindowConfig window{};
  bool enableValidation = false;
  std::uint32_t framesInFlight = 2;
};

// Owns a Window, graphics Device, and Vulkan presenter in the required lifetime order.
// Create, use, and destroy it on the main thread.
class Desktop final {
 public:
  explicit Desktop(DesktopConfig config = {});
  ~Desktop();

  Desktop(const Desktop&) = delete;
  Desktop& operator=(const Desktop&) = delete;
  Desktop(Desktop&&) = delete;
  Desktop& operator=(Desktop&&) = delete;

  [[nodiscard]] Window& window() noexcept;
  [[nodiscard]] graphics::Device& device() noexcept;

  // Convenient variable-step loop: polls events, waits briefly while minimized,
  // synchronizes the frame, advances input once, and returns false on close.
  [[nodiscard]] bool nextFrame(core::InputState& input);
  // Seconds since the previous successful nextFrame(), capped at 0.1 after pauses.
  [[nodiscard]] float deltaSeconds() const noexcept;

  // Call before rendering. Synchronizes the Device and swapchain to framebuffer pixels;
  // returns false while minimized. Does not poll events or clear the Device.
  [[nodiscard]] bool beginFrame();
  // Presents the current Device target; false means it was not presented (for example,
  // because the window was minimized or the surface became out of date).
  bool present();
  // FIFO is the default. Disabling VSync selects IMMEDIATE when supported; returns false
  // and keeps VSync enabled if the surface does not support an unsynchronized mode.
  [[nodiscard]] bool setVsync(bool enabled);
  [[nodiscard]] bool vsyncEnabled() const noexcept;
  [[nodiscard]] bool supportsVsyncOff() const;
  // Waits for outstanding rendering and presentation work before shutdown.
  void drain();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::platform
