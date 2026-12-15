#pragma once

#include <wyrm/graphics/device.hpp>

#include <memory>

namespace wyrm::examples {

// Small programmable triangle sample; Device remains the generic headless API.
// The Device must outlive the renderer.
class TriangleRenderer final {
 public:
  explicit TriangleRenderer(graphics::Device& device);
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
