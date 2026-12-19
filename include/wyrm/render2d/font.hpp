#pragma once

#include <wyrm/core/image.hpp>

#include <filesystem>
#include <memory>
#include <string_view>

#include <glm/vec2.hpp>

namespace wyrm::graphics {
class Device;
}

namespace wyrm::render2d {

class SpriteBatch;

struct Color final {
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;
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
  [[nodiscard]] float lineHeight() const noexcept;
  [[nodiscard]] bool hasGlyph(char32_t codepoint) const noexcept;

  // Draws shaped text directly into tightly packed, top-to-bottom straight-alpha RGBA8 pixels.
  // Glyphs outside the image are clipped; tint blending uses stored RGBA8 values without
  // color-space conversion or GPU texture uploads.
  void drawText(core::ImageData& image, std::string_view utf8, glm::vec2 position,
                Color tint = {}, float scale = 1.0f);

  // Appends a fallback face. Faces are tried in insertion order per Unicode
  // cluster, at this font's pixel height, for both measurement and drawing.
  // Paths may refer to bundled or system-installed fonts.
  void addFallback(const std::filesystem::path& path, long collectionIndex = 0);

 private:
  struct Impl;
  explicit Font(std::unique_ptr<Impl> impl) noexcept;
  std::unique_ptr<Impl> impl_;

  friend class SpriteBatch;
};

}  // namespace wyrm::render2d
