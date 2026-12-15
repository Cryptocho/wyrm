#pragma once

#include <wyrm/core/extent.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

namespace wyrm::graphics {

// RGBA8 UNORM channels; alpha is straight (0 transparent, 255 opaque).
struct Pixel final {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 0;

  friend bool operator==(const Pixel&, const Pixel&) = default;
};
struct DeviceConfig final {
  core::Extent2D extent{64, 64};
  bool enableValidation = false;
  // Additional extension names (LVK manages surface/swapchain); borrowed only during construction.
  std::span<const char* const> instanceExtensions{};
  // Independently rendered target slots; one by default, two for desktop rendering.
  std::uint32_t framesInFlight = 1;
  // Enable synchronization validation; requires enableValidation.
  bool enableValidationSync = false;
};

namespace detail {
struct DeviceAccess;
}

// A single process-wide LVK context is allowed.
// Device methods are not thread-safe; create/use/destroy it on one thread, and
// destroy all LVK resources created from it before destroying the Device.
class Device final {
 public:
  explicit Device(DeviceConfig config = {});
  ~Device();

  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  Device(Device&&) = delete;
  Device& operator=(Device&&) = delete;

  [[nodiscard]] core::Extent2D extent() const noexcept;
  void resize(core::Extent2D extent);
  // Pixel colors are straight-alpha; Device stores them premultiplied internally.
  void clear(Pixel color);

  // Downloads the current target on demand and returns straight-alpha pixels.
  // The view remains valid until the next readback or resize.
  [[nodiscard]] std::span<const Pixel> pixels() const;
  void savePng(const std::filesystem::path& path) const;

 private:
  friend struct detail::DeviceAccess;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::graphics
