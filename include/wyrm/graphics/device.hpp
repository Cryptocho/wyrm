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
// Counts of live LVK pool entries (not pool capacity); LVK's context-owned fallback
// texture/default sampler are included. Call collectGarbage() before comparing after destruction.
struct ResourceStats final {
  std::uint64_t textures = 0;
  std::uint64_t buffers = 0;
  std::uint64_t samplers = 0;
  // Sum of render, compute, ray-tracing, and data-graph pipeline pool entries.
  std::uint64_t pipelines = 0;

  friend bool operator==(const ResourceStats&, const ResourceStats&) = default;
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

// A single process-wide LVK context is allowed (shared with OffscreenRenderer).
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

  // Number of Device-owned render targets and their estimated allocation size.
  [[nodiscard]] std::uint64_t trackedResourceCount() const noexcept;
  [[nodiscard]] ResourceStats resourceStats() const noexcept;
  // Explicit device-wide wait plus LVK deferred-task processing; do not call per frame.
  void collectGarbage();
  [[nodiscard]] std::uint64_t trackedResourceBytes() const noexcept;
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
