#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <wyrm/graphics/device.hpp>

namespace wyrm::render2d {

struct Rect final {
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
};

struct Color final {
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;
};

class Texture final {
 public:
  // The owning Device must outlive this texture and any queued draw referencing it.
  // Straight-alpha RGBA pixels are tightly packed, top row first; the module premultiplies when compositing.
  Texture(graphics::Device& device, core::Extent2D extent, std::span<const graphics::Pixel> rgba);
  ~Texture();

  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;
  Texture(Texture&&) noexcept;
  Texture& operator=(Texture&&) noexcept;

  [[nodiscard]] core::Extent2D extent() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  friend class SpriteBatch;
};

// Queues screen-space quads and submits ordered, texture-contiguous batches.
// Coordinates use pixels, with (0, 0) at the render target's top-left corner.
// The owning Device must outlive the batch. Queued textures must remain alive and unmoved through flush().
class SpriteBatch final {
 public:
  // Uses this module's Slang shaders.
  explicit SpriteBatch(graphics::Device& device);
  // Custom SPIR-V paths are available for shader experiments.
  SpriteBatch(graphics::Device& device, const std::filesystem::path& vertexSpirvPath,
              const std::filesystem::path& fragmentSpirvPath);
  ~SpriteBatch();

  SpriteBatch(const SpriteBatch&) = delete;
  SpriteBatch& operator=(const SpriteBatch&) = delete;
  SpriteBatch(SpriteBatch&&) = delete;
  SpriteBatch& operator=(SpriteBatch&&) = delete;

  void begin();
  // Draws a full texture without tint. The target size is independent of the source image size.
  void draw(Texture& texture, Rect destination);
  // The source rectangle selects atlas texels; tint modulates sampled RGBA.
  void draw(Texture& texture, Rect destination, Rect source, Color tint = {});
  void flush();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::render2d
