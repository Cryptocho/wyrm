#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d/font.hpp>
#include <wyrm/render2d/logical_viewport.hpp>
#include <wyrm/render2d/particles.hpp>
#include <wyrm/render2d/sprite_animation.hpp>
#include <wyrm/render2d/types.hpp>

#include <glm/glm.hpp>

#include <concepts>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace wyrm::render2d {

class Effect;
class SpriteBatch;
class Texture;

enum class TextureFilter : std::uint8_t {
  Nearest,
  Linear,
  LinearMipmap,  // Linear min/mag filtering with interpolated mip levels when minified.
};

enum class CanvasLoadOp : std::uint8_t {
  Clear,     // Clear the canvas to transparent at begin().
  Preserve,  // Keep the canvas contents from its previous use.
};

// Blends premultiplied source (S) with destination (D), source alpha a, destination alpha b.
enum class BlendMode : std::uint8_t {
  Alpha,     // S + D * (1 - a); a + b * (1 - a). Default.
  Add,       // S + D; keeps destination alpha b.
  Multiply,  // D * (1 - a + S); keeps destination alpha b.
  Replace,   // Replaces destination with S, including transparent source pixels.
};

// Reusable GPU drawing target. Its Device must outlive this Canvas and queued draws.
class Canvas final {
 public:
  // `sampling` controls how this canvas is filtered when sampled by a later draw.
  explicit Canvas(graphics::Device& device, core::Extent2D extent,
                  TextureFilter sampling = TextureFilter::Nearest);
  ~Canvas();

  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;
  Canvas(Canvas&&) noexcept;
  Canvas& operator=(Canvas&&) noexcept;

  [[nodiscard]] core::Extent2D extent() const noexcept;

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  friend class Effect;
  friend class SpriteBatch;
};

// Build fragmentSpirv with `wyrm_compile_slang_shader(... fragmentMain fragment ...)` and
// include `render2d/effect.slang` for its input type and sampling/parameter helpers. Names in
// floatParameters map to `wyrmRender2dParameter(index)` in declaration order.
// Its Device must outlive this effect and any queued draw that retains it.
class Effect final {
 public:
  explicit Effect(graphics::Device& device, std::span<const std::uint32_t> fragmentSpirv,
                  std::initializer_list<std::string_view> floatParameters = {});
  ~Effect();

  Effect(const Effect&) = delete;
  Effect& operator=(const Effect&) = delete;
  Effect(Effect&&) noexcept;
  Effect& operator=(Effect&&) noexcept;

  void setParameter(std::string_view name, float value);
  void setTexture(Texture& texture);
  void setTexture(Canvas& canvas);
  void clearTexture();

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  friend class SpriteBatch;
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
  friend class Effect;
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

struct SpritePlacement final {
  // An all-zero source selects the whole texture.
  Rect source{};
  // Defaults to the selected source region's pixel size.
  std::optional<glm::vec2> size{};
  // Normalized anchor in the destination; this point remains at drawAt's position.
  glm::vec2 anchor{0.0f};
  float rotationRadians = 0.0f;
  Color tint{};
  bool flipX = false;
  bool flipY = false;
};

// Queues ordered draws. `begin()` uses top-left screen-space pixels; `begin(camera)`
// maps world-space coordinates through Camera2D. Do not advance the Device frame
// between begin() and flush(). flush() submits without waiting; textures, canvases,
// effects, and arena buffers remain retained until their frame slot is safely reused.
// Advance frames with Device::clear() or Renderer::renderFrame() between iterations
// to recycle arenas.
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
  // Clear starts transparent; Preserve keeps previous canvas contents.
  void begin(Canvas& target, CanvasLoadOp loadOp = CanvasLoadOp::Clear);

  void draw(Texture& texture, Rect destination);
  void draw(Texture& texture, Rect destination, Rect source, Color tint = {});
  void draw(Canvas& canvas, Rect destination);
  // Constraining this overload to an explicitly typed SpriteDraw avoids ambiguity
  // with the legacy `draw(texture, {x, y, width, height})` call.
  template <typename Draw>
    requires std::same_as<std::remove_cvref_t<Draw>, SpriteDraw>
  void draw(Texture& texture, Draw&& sprite) {
    drawSprite(texture, std::forward<Draw>(sprite));
  }
  // `position` is the anchor point in the current screen or camera-transformed coordinates.
  void drawAt(Texture& texture, glm::vec2 position, const SpritePlacement& placement = {});
  void drawAt(Canvas& canvas, glm::vec2 position, const SpritePlacement& placement = {});

  void drawRect(Rect rectangle, Color tint = {});
  void drawRectOutline(Rect rectangle, Color tint = {}, float thickness = 1.0f);
  void drawLine(glm::vec2 from, glm::vec2 to, Color tint = {}, float thickness = 1.0f);
  void drawCircle(glm::vec2 center, float radius, Color tint = {}, std::uint32_t segments = 32);
  void drawCircleOutline(glm::vec2 center, float radius, Color tint = {}, float thickness = 1.0f,
                         std::uint32_t segments = 32);
  void drawTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, Color tint = {});
  void drawRoundedRect(Rect rectangle, float radius, Color tint = {},
                       std::uint32_t segmentsPerCorner = 6);
  void drawRoundedRectOutline(Rect rectangle, float radius, Color tint = {},
                              float thickness = 1.0f, std::uint32_t segmentsPerCorner = 6);
  void drawEllipse(glm::vec2 center, glm::vec2 radii, Color tint = {}, std::uint32_t segments = 32);
  void drawEllipseOutline(glm::vec2 center, glm::vec2 radii, Color tint = {}, float thickness = 1.0f,
                          std::uint32_t segments = 32);
  // Polygon points must be ordered around a convex boundary.
  void drawPolygon(std::span<const glm::vec2> points, Color tint = {});
  void drawPolygonOutline(std::span<const glm::vec2> points, Color tint = {}, float thickness = 1.0f);
  // Arc and sector angles are in radians; sweep sign selects direction.
  void drawArc(glm::vec2 center, float radius, float startRadians, float sweepRadians,
               Color tint = {}, float thickness = 1.0f, std::uint32_t segments = 32);
  void drawSector(glm::vec2 center, float radius, float startRadians, float sweepRadians,
                  Color tint = {}, std::uint32_t segments = 32);
  void drawPolyline(std::span<const glm::vec2> points, Color tint = {}, float thickness = 1.0f);

  // Each push composes parent * T * R * S (points apply S, R, T); the camera follows
  // the local transform. Pop restores the parent.
  void pushTransform(glm::vec2 translation = {}, float rotationRadians = 0.0f,
                     glm::vec2 scale = glm::vec2{1.0f});
  void popTransform();

  void setBlendMode(BlendMode mode);
  void setEffect(Effect& effect);
  void clearEffect();

  // Clip rectangles use screen coordinates and are intersected with any parent clip.
  void pushClipRect(Rect rectangle);
  void popClipRect();

  // `position` is top-left in the current screen or camera-transformed coordinate space.
  void drawText(Font& font, std::string_view utf8, glm::vec2 position, float scale = 1.0f, Color tint = {});
  // Places a pre-shaped layout by a normalized anchor on its measured bounds.
  void drawText(const TextLayout& layout, glm::vec2 anchorPosition, glm::vec2 anchor = {},
                Color tint = {});
  void flush();

 private:
  [[nodiscard]] bool usesDevice(const graphics::Device& device) const noexcept;
  void drawSprite(Texture& texture, const SpriteDraw& sprite);
  struct Impl;
  std::unique_ptr<Impl> impl_;

  friend class Font;
};

}  // namespace wyrm::render2d
