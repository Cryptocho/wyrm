#pragma once

#include <wyrm/graphics/device.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace wyrm::examples {

// Small programmable triangle sample; Device remains the generic headless API.
// The Device must outlive the renderer. SPIR-V spans are read during construction.
class TriangleRenderer final {
 public:
  TriangleRenderer(graphics::Device& device, std::span<const std::uint32_t> vertexSpirv,
                   std::span<const std::uint32_t> fragmentSpirv);
  ~TriangleRenderer();

  TriangleRenderer(const TriangleRenderer&) = delete;
  TriangleRenderer& operator=(const TriangleRenderer&) = delete;
  TriangleRenderer(TriangleRenderer&&) = delete;
  TriangleRenderer& operator=(TriangleRenderer&&) = delete;

  void render();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::examples
