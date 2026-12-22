#pragma once

#include <wyrm/core/image.hpp>
#include <wyrm/render2d/types.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

#include <glm/vec2.hpp>

namespace wyrm::graphics {
class Device;
}

namespace wyrm::render2d {

class SpriteBatch;
class TextLayout;

enum class TextAlignment : std::uint8_t {
  Left,
  Center,
  Right,
};

struct TextLayoutOptions final {
  // Zero disables wrapping; otherwise this is the paragraph's alignment width in drawing units.
  // A shaping cluster wider than this limit still occupies a line by itself.
  float maxWidth = 0.0f;
  float scale = 1.0f;
  // Short lines align inside maxWidth, or inside the widest line when maxWidth is zero.
  TextAlignment alignment = TextAlignment::Left;
  // Line pitch is the font line height multiplied by this value.
  float lineSpacing = 1.0f;
};

class Font final {
 public:
  // Creates a self-contained 8x8 bitmap font for printable ASCII. The Device must
  // outlive this font.
  [[nodiscard]] static Font builtin(graphics::Device& device);
  // Loads a FreeType face and shapes UTF-8 text with HarfBuzz. collectionIndex
  // selects a face in a TTC/OTC collection (zero for ordinary font files).
  [[nodiscard]] static Font load(graphics::Device& device, const std::filesystem::path& path,
                                 float pixelHeight, long collectionIndex = 0);

  ~Font();

  Font(const Font&) = delete;
  Font& operator=(const Font&) = delete;
  Font(Font&&) noexcept;
  Font& operator=(Font&&) noexcept;

  // Returns the maximum line width and total line height in pixels at the requested scale.
  [[nodiscard]] glm::vec2 measureText(std::string_view utf8, float scale = 1.0f) const;
  // Shapes once and stores the exact wrapped lines and glyph placements for later measurement
  // and drawing. A layout keeps its font resources alive; the Device must outlive both.
  [[nodiscard]] TextLayout layoutText(std::string_view utf8, TextLayoutOptions options = {}) const;
  [[nodiscard]] float lineHeight() const noexcept;
  [[nodiscard]] bool hasGlyph(char32_t codepoint) const noexcept;

  // Draws shaped text directly into tightly packed, top-to-bottom straight-alpha RGBA8 pixels.
  // Glyphs outside the image are clipped; tint blending uses stored RGBA8 values without
  // color-space conversion or GPU texture uploads.
  void drawText(core::ImageData& image, std::string_view utf8, glm::vec2 position,
                Color tint = {}, float scale = 1.0f);
  // `anchorPosition` remains fixed while the normalized anchor moves from the layout's top-left
  // at (0, 0) to bottom-right at (1, 1).
  void drawText(core::ImageData& image, const TextLayout& layout, glm::vec2 anchorPosition,
                glm::vec2 anchor = {}, Color tint = {}) const;

  // Appends a fallback face. Faces are tried in insertion order per Unicode
  // cluster, at this font's pixel height, for both measurement and drawing.
  // Paths may refer to bundled or system-installed fonts.
  void addFallback(const std::filesystem::path& path, long collectionIndex = 0);

 private:
  struct Impl;
  explicit Font(std::shared_ptr<Impl> impl) noexcept;
  std::shared_ptr<Impl> impl_;

  friend class SpriteBatch;
};

class TextLayout final {
 public:
  TextLayout(const TextLayout&) noexcept = default;
  TextLayout& operator=(const TextLayout&) noexcept = default;
  TextLayout(TextLayout&&) noexcept = default;
  TextLayout& operator=(TextLayout&&) noexcept = default;

  // Measured bounds in drawing units, including the paragraph alignment width.
  [[nodiscard]] glm::vec2 size() const noexcept;
  [[nodiscard]] std::size_t lineCount() const noexcept;

 private:
  struct Impl;
  explicit TextLayout(std::shared_ptr<Impl> impl) noexcept;
  std::shared_ptr<Impl> impl_;

  friend class Font;
  friend class SpriteBatch;
};

}  // namespace wyrm::render2d
