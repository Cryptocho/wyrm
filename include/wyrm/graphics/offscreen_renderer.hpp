#pragma once

#include <wyrm/core/extent.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

namespace wyrm::graphics {

struct Pixel final {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 0;

  friend bool operator==(const Pixel&, const Pixel&) = default;
};

struct OffscreenConfig final {
  core::Extent2D extent{64, 64};
  std::filesystem::path vertexSpirvPath;
  std::filesystem::path fragmentSpirvPath;
  bool enableValidation = false;
};

class OffscreenRenderer final {
  // LVK/Volk dispatch is process-global: only one renderer may be active at a time.
  // LVK 1.4.14 has no safe rollback before VkDevice creation; that failure exits nonzero.
 public:
  explicit OffscreenRenderer(OffscreenConfig config);
  ~OffscreenRenderer();

  OffscreenRenderer(const OffscreenRenderer&) = delete;
  OffscreenRenderer& operator=(const OffscreenRenderer&) = delete;
  OffscreenRenderer(OffscreenRenderer&&) = delete;
  OffscreenRenderer& operator=(OffscreenRenderer&&) = delete;

  void render();
  void savePng(const std::filesystem::path& path) const;

  [[nodiscard]] core::Extent2D extent() const noexcept;
  [[nodiscard]] std::span<const Pixel> pixels() const noexcept;
  [[nodiscard]] Pixel pixelAt(std::uint32_t x, std::uint32_t y) const;

 private:
  struct Impl;

  OffscreenConfig config_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::graphics
