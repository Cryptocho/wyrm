#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d/font.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <concepts>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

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

enum class TextureFilter : std::uint8_t {
  Nearest,
  Linear,
};

class Texture final {
 public:
  // Pixels are tightly packed top-to-bottom RGBA8 with straight alpha.
  // The owning Device must outlive this texture and any queued draw referencing it.
  Texture(graphics::Device& device, core::Extent2D extent, std::span<const graphics::Pixel> rgba,
          TextureFilter filter = TextureFilter::Nearest);
  ~Texture();

  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;
  Texture(Texture&&) noexcept;
  Texture& operator=(Texture&&) noexcept;

  [[nodiscard]] static Texture loadFromFile(graphics::Device& device, const std::filesystem::path& path,
                                            TextureFilter filter = TextureFilter::Linear);
  [[nodiscard]] core::Extent2D extent() const noexcept;
  // Replaces a rectangular top-left-origin RGBA8 region. The pixel span must contain
  // exactly regionExtent.width * regionExtent.height straight-alpha pixels.
  void updateRegion(core::Extent2D origin, core::Extent2D regionExtent,
                    std::span<const graphics::Pixel> rgba);

 private:
  void queueAtlasRegion(core::Extent2D origin, core::Extent2D regionExtent,
                        std::span<const graphics::Pixel> pixels);
  struct Impl;
  std::shared_ptr<Impl> impl_;

  friend class Font;
  friend class SpriteBatch;
};

struct Camera2D final {
  glm::vec2 position{0.0f};
  float zoom = 1.0f;
  float rotationRadians = 0.0f;
  // Screen-pixel location at which `position` appears.
  glm::vec2 origin{0.0f};

  [[nodiscard]] glm::vec2 screenToWorld(glm::vec2 screenPosition, core::Extent2D viewport) const;
  [[nodiscard]] glm::vec2 worldToScreen(glm::vec2 worldPosition, core::Extent2D viewport) const;
};

// `origin` is a local pivot measured from destination's top-left corner; rotation
// is in radians around that pivot. An all-zero source selects the whole texture.
struct SpriteDraw final {
  Rect destination{};
  Rect source{};
  glm::vec2 origin{0.0f};
  float rotationRadians = 0.0f;
  Color tint{};
  bool flipX = false;
  bool flipY = false;
};

// Queues ordered draws. `begin()` uses top-left screen-space pixels; `begin(camera)`
// maps world-space coordinates through Camera2D. Do not advance the Device frame
// between begin() and flush(). flush() submits without waiting; textures and arena
// buffers remain retained until their frame slot is safely reused. Advance frames
// with Device::clear() or Renderer::renderFrame() between iterations to recycle arenas.
class SpriteBatch final {
 public:
  explicit SpriteBatch(graphics::Device& device);
  SpriteBatch(graphics::Device& device, const std::filesystem::path& vertexSpirvPath,
              const std::filesystem::path& fragmentSpirvPath);
  ~SpriteBatch();

  SpriteBatch(const SpriteBatch&) = delete;
  SpriteBatch& operator=(const SpriteBatch&) = delete;
  SpriteBatch(SpriteBatch&&) = delete;
  SpriteBatch& operator=(SpriteBatch&&) = delete;

  void begin();
  void begin(const Camera2D& camera);

  void draw(Texture& texture, Rect destination);
  void draw(Texture& texture, Rect destination, Rect source, Color tint = {});
  // Constraining this overload to an explicitly typed SpriteDraw avoids ambiguity
  // with the legacy `draw(texture, {x, y, width, height})` call.
  template <typename Draw>
    requires std::same_as<std::remove_cvref_t<Draw>, SpriteDraw>
  void draw(Texture& texture, Draw&& sprite) {
    drawSprite(texture, std::forward<Draw>(sprite));
  }

  void drawRect(Rect rectangle, Color tint = {});
  void drawRectOutline(Rect rectangle, Color tint = {}, float thickness = 1.0f);
  void drawLine(glm::vec2 from, glm::vec2 to, Color tint = {}, float thickness = 1.0f);
  void drawCircle(glm::vec2 center, float radius, Color tint = {}, std::uint32_t segments = 32);
  void drawCircleOutline(glm::vec2 center, float radius, Color tint = {}, float thickness = 1.0f,
                         std::uint32_t segments = 32);
  void drawTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, Color tint = {});

  // Clip rectangles use screen coordinates and are intersected with any parent clip.
  void pushClipRect(Rect rectangle);
  void popClipRect();

  // `position` is top-left in the current screen or camera-transformed coordinate space.
  void drawText(Font& font, std::string_view utf8, glm::vec2 position, float scale = 1.0f, Color tint = {});
  void flush();

 private:
  void drawSprite(Texture& texture, const SpriteDraw& sprite);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::render2d
