#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>

#include <wyrm/render2d.hpp>

namespace wyrm::render2d {
namespace {

constexpr std::uint32_t kAtlasExtent = 1024;
constexpr std::uint32_t kBuiltinColumns = 16;
constexpr std::uint32_t kBuiltinRows = 6;
constexpr std::uint32_t kBuiltinFirst = 32;
constexpr std::uint32_t kBuiltinLast = 126;

// Seven 5-bit rows per printable ASCII glyph, authored for this built-in 5x7 face.
constexpr std::array<std::string_view, kBuiltinLast - kBuiltinFirst + 1> kBuiltinGlyphs{{
    "00000000000000", "04040404040004", "0A0A0A00000000", "0A0A1F0A1F0A0A",
    "0E15050E14150E", "19190204081313", "0C12140815120D", "04040200000000",
    "02040808080402", "08040202020408", "00150E1F0E1500", "0004041F040400",
    "00000000040408", "0000001F000000", "00000000000404", "01020204080810",
    "0E11131519110E", "040C040404040E", "0E11010204081F", "1E01010E01011E",
    "02060A121F0202", "1F10101E01011E", "0608101E11110E", "1F010204080808",
    "0E11110E11110E", "0E11110F01020C", "00040400040400", "00040400040408",
    "02040810080402", "001F001F000000", "08040201020408", "0E110102040004",
    "0E11171517100F", "0E11111F111111", "1E11111E11111E", "0E11101010110E",
    "1E11111111111E", "1F10101E10101F", "1F10101E101010", "0E11101711110F",
    "1111111F111111", "0E04040404040E", "0702020212120C", "11121418141211",
    "1010101010101F", "111B1515111111", "11191915131111", "0E11111111110E",
    "1E11111E101010", "0E11111115120D", "1E11111E141211", "0F10100E01011E",
    "1F040404040404", "1111111111110E", "111111110A0A04", "1111111515150A",
    "11110A040A1111", "11110A04040404", "1F01020408101F", "0E08080808080E",
    "10100804020201", "0E02020202020E", "040A1100000000", "0000000000001F",
    "08040200000000", "000E011F11110F", "10101E1111111E", "000E101010100E",
    "01010F1111110F", "000E111F10100E", "06081C08080808", "000F11110F010E",
    "10101E11111111", "04000C0404040E", "0200060202120C", "10101214181412",
    "0C04040404040E", "001A1515151515", "001E1111111111", "000E111111110E",
    "001E11111E1010", "000F11110F0101", "00161010101010", "000F100E01011E",
    "081C0808080906", "0011111111130D", "001111110A0A04", "0011111515150A",
    "00110A040A1100", "0011110F01010E", "001F020408101F", "02040408040402",
    "04040404040404", "08040402040408", "00000916000000",
}};

struct ShapeGlyph final {
  std::uint32_t id;
  float x;
  float yOffset;
};

struct ShapedLine final {
  std::vector<ShapeGlyph> glyphs;
  float width = 0.0f;
};

struct Glyph final {
  Texture* texture = nullptr;
  Rect source{};
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  int bearingLeft = 0;
  int bearingTop = 0;
};

std::vector<std::uint32_t> decodeUtf8(std::string_view text) {
  std::vector<std::uint32_t> result;
  result.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    const std::size_t begin = i;
    const auto first = static_cast<unsigned char>(text[i]);
    std::uint32_t value = 0xFFFD;
    std::size_t length = 1;
    if (first < 0x80U) {
      value = first;
    } else {
      std::size_t expected = 0;
      std::uint32_t minimum = 0;
      if ((first & 0xE0U) == 0xC0U) {
        expected = 2;
        value = first & 0x1FU;
        minimum = 0x80U;
      } else if ((first & 0xF0U) == 0xE0U) {
        expected = 3;
        value = first & 0x0FU;
        minimum = 0x800U;
      } else if ((first & 0xF8U) == 0xF0U) {
        expected = 4;
        value = first & 0x07U;
        minimum = 0x10000U;
      }
      if (expected != 0) {
        const std::size_t available = text.size() - begin;
        bool valid = true;
        std::size_t validPrefixLength = 1;
        for (std::size_t j = 1; j < expected && j < available; ++j) {
          const auto next = static_cast<unsigned char>(text[begin + j]);
          if ((next & 0xC0U) != 0x80U) {
            valid = false;
            break;
          }
          value = (value << 6U) | (next & 0x3FU);
          ++validPrefixLength;
        }
        if (!valid || available < expected) {
          value = 0xFFFDU;
          length = validPrefixLength;
        } else if (value >= minimum && value <= 0x10FFFFU &&
                   !(value >= 0xD800U && value <= 0xDFFFU)) {
          length = expected;
        } else {
          value = 0xFFFDU;
        }
      }
    }
    i += length;
    result.push_back(value);
  }
  return result;
}

bool isNeutralScript(hb_script_t script) {
  return script == HB_SCRIPT_COMMON || script == HB_SCRIPT_INHERITED || script == HB_SCRIPT_UNKNOWN;
}

void validateScale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f) {
    throw std::invalid_argument("font scale must be finite and positive");
  }
}

void validatePixelHeight(float pixelHeight) {
  if (!std::isfinite(pixelHeight) || pixelHeight <= 0.0f) {
    throw std::invalid_argument("font pixel height must be finite and positive");
  }
}

}  // namespace

struct Font::Impl final {
  struct AtlasPage final {
    std::unique_ptr<Texture> texture;
    std::uint32_t cursorX = 1;
    std::uint32_t cursorY = 1;
    std::uint32_t rowHeight = 0;
  };

  explicit Impl(graphics::Device& renderDevice) : device(&renderDevice) {}

  ~Impl() {
    if (harfBuzzFont) {
      hb_font_destroy(harfBuzzFont);
    }
    if (face) {
      FT_Done_Face(face);
    }
    if (library) {
      FT_Done_FreeType(library);
    }
  }

  void initializeFace(const std::filesystem::path& path, float pixelHeight) {
    validatePixelHeight(pixelHeight);
    if (pixelHeight > static_cast<float>(std::numeric_limits<FT_UInt>::max())) {
      throw std::invalid_argument("font pixel height is too large");
    }
    if (path.empty()) {
      throw std::invalid_argument("font path must not be empty");
    }
    if (FT_Init_FreeType(&library) != 0) {
      throw std::runtime_error("FreeType initialization failed");
    }
    const std::string nativePath = path.string();
    if (FT_New_Face(library, nativePath.c_str(), 0, &face) != 0) {
      throw std::runtime_error("FreeType could not open font file: " + nativePath);
    }
    if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(std::ceil(pixelHeight))) != 0) {
      throw std::runtime_error("FreeType could not set font pixel height");
    }
    harfBuzzFont = hb_ft_font_create_referenced(face);
    if (!harfBuzzFont) {
      throw std::runtime_error("HarfBuzz could not create a FreeType font");
    }
    ascender = static_cast<float>(face->size->metrics.ascender) / 64.0f;
    lineHeightPixels = static_cast<float>(face->size->metrics.height) / 64.0f;
    if (!(lineHeightPixels > 0.0f)) {
      lineHeightPixels = pixelHeight;
    }
  }

  void initializeBuiltin() {
    lineHeightPixels = 8.0f;
    ascender = 7.0f;
    const core::Extent2D extent{kBuiltinColumns * 8U, kBuiltinRows * 8U};
    std::vector<graphics::Pixel> pixels(static_cast<std::size_t>(extent.width) * extent.height,
                                        graphics::Pixel{255, 255, 255, 0});
    for (std::uint32_t codepoint = kBuiltinFirst; codepoint <= kBuiltinLast; ++codepoint) {
      const std::size_t index = codepoint - kBuiltinFirst;
      const std::uint32_t cellX = static_cast<std::uint32_t>(index % kBuiltinColumns) * 8U;
      const std::uint32_t cellY = static_cast<std::uint32_t>(index / kBuiltinColumns) * 8U;
      const std::string_view packedRows = kBuiltinGlyphs[index];
      if (packedRows.size() != 14) {
        throw std::logic_error("built-in font glyph table is malformed");
      }
      for (std::uint32_t y = 0; y < 7U; ++y) {
        const auto digit = [](char ch) -> std::uint8_t {
          if (ch >= '0' && ch <= '9') {
            return static_cast<std::uint8_t>(ch - '0');
          }
          return static_cast<std::uint8_t>(ch - 'A' + 10);
        };
        const std::uint8_t row = static_cast<std::uint8_t>((digit(packedRows[y * 2U]) << 4U) |
                                                            digit(packedRows[y * 2U + 1U]));
        for (std::uint32_t x = 0; x < 5U; ++x) {
          if ((row & (1U << (4U - x))) != 0) {
            const std::size_t pixelIndex = static_cast<std::size_t>(cellY + y) * extent.width + cellX + x + 1U;
            pixels[pixelIndex].a = 255;
          }
        }
      }
      const Rect source{static_cast<float>(cellX), static_cast<float>(cellY), 8.0f, 8.0f};
      glyphs.emplace(codepoint, Glyph{nullptr, source, 8U, 8U, 0, 7});
    }
    AtlasPage page;
    page.texture = std::make_unique<Texture>(*device, extent, pixels, TextureFilter::Nearest);
    pages.push_back(std::move(page));
    for (auto& [codepoint, glyph] : glyphs) {
      (void)codepoint;
      glyph.texture = pages.front().texture.get();
    }
  }

  std::vector<std::uint32_t> decodeLine(std::string_view line) const { return decodeUtf8(line); }

  ShapedLine shapeBuiltin(std::string_view line) const {
    ShapedLine shaped;
    const auto codepoints = decodeLine(line);
    shaped.glyphs.reserve(codepoints.size());
    for (const std::uint32_t codepoint : codepoints) {
      const std::uint32_t glyphId =
          codepoint >= kBuiltinFirst && codepoint <= kBuiltinLast ? codepoint : '?';
      shaped.glyphs.push_back({glyphId, shaped.width, 0.0f});
      shaped.width += 8.0f;
    }
    return shaped;
  }

  ShapedLine shapeFreeType(std::string_view line) const {
    ShapedLine shaped;
    if (line.empty()) {
      return shaped;
    }
    if (line.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
      throw std::length_error("font text line is too long to shape");
    }

    const auto codepoints = decodeLine(line);
    std::vector<hb_script_t> scripts;
    scripts.reserve(codepoints.size());
    hb_unicode_funcs_t* unicode = hb_unicode_funcs_get_default();
    for (const std::uint32_t codepoint : codepoints) {
      scripts.push_back(hb_unicode_script(unicode, codepoint));
    }
    for (std::size_t i = 0; i < scripts.size(); ++i) {
      if (!isNeutralScript(scripts[i])) {
        continue;
      }
      hb_script_t inherited = HB_SCRIPT_UNKNOWN;
      for (std::size_t j = i; j > 0; --j) {
        if (!isNeutralScript(scripts[j - 1])) {
          inherited = scripts[j - 1];
          break;
        }
      }
      if (isNeutralScript(inherited)) {
        for (std::size_t j = i + 1; j < scripts.size(); ++j) {
          if (!isNeutralScript(scripts[j])) {
            inherited = scripts[j];
            break;
          }
        }
      }
      scripts[i] = isNeutralScript(inherited) ? HB_SCRIPT_LATIN : inherited;
    }

    std::size_t first = 0;
    float linePen = 0.0f;
    while (first < codepoints.size()) {
      std::size_t last = first + 1;
      while (last < codepoints.size() && scripts[last] == scripts[first]) {
        ++last;
      }
      std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)> buffer{hb_buffer_create(), &hb_buffer_destroy};
      if (!buffer) {
        throw std::runtime_error("HarfBuzz could not allocate a shaping buffer");
      }
      hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
      hb_buffer_add_codepoints(buffer.get(), codepoints.data(), static_cast<int>(codepoints.size()),
                               static_cast<unsigned int>(first), static_cast<int>(last - first));
      hb_buffer_set_script(buffer.get(), scripts[first]);
      hb_buffer_set_language(buffer.get(), hb_language_get_default());
      hb_buffer_set_direction(buffer.get(), hb_script_get_horizontal_direction(scripts[first]));
      hb_shape(harfBuzzFont, buffer.get(), nullptr, 0);

      unsigned int glyphCount = 0;
      const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer.get(), &glyphCount);
      const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer.get(), &glyphCount);
      float runAdvance = 0.0f;
      for (unsigned int i = 0; i < glyphCount; ++i) {
        runAdvance += static_cast<float>(positions[i].x_advance) / 64.0f;
      }
      const bool rightToLeft = hb_buffer_get_direction(buffer.get()) == HB_DIRECTION_RTL;
      float runPen = 0.0f;
      const float runOffset = rightToLeft && runAdvance < 0.0f ? -runAdvance : 0.0f;
      const float runOrigin = linePen;
      for (unsigned int i = 0; i < glyphCount; ++i) {
        const hb_glyph_position_t& position = positions[i];
        shaped.glyphs.push_back(
            {infos[i].codepoint,
             runOrigin + runOffset + runPen + static_cast<float>(position.x_offset) / 64.0f,
             static_cast<float>(position.y_offset) / 64.0f});
        runPen += static_cast<float>(position.x_advance) / 64.0f;
      }
      linePen += std::abs(runAdvance);
      first = last;
    }
    shaped.width = linePen;
    return shaped;
  }

  ShapedLine shapeLine(std::string_view line) const {
    return harfBuzzFont ? shapeFreeType(line) : shapeBuiltin(line);
  }

  Texture& newAtlasPage() {
    const core::Extent2D extent{kAtlasExtent, kAtlasExtent};
    const std::vector<graphics::Pixel> pixels(static_cast<std::size_t>(extent.width) * extent.height,
                                              graphics::Pixel{255, 255, 255, 0});
    AtlasPage page;
    page.texture = std::make_unique<Texture>(*device, extent, pixels, TextureFilter::Linear);
    page.cursorX = 1;
    page.cursorY = 1;
    pages.push_back(std::move(page));
    return *pages.back().texture;
  }

  Glyph rasterize(std::uint32_t glyphId) {
    if (FT_Load_Glyph(face, static_cast<FT_UInt>(glyphId), FT_LOAD_DEFAULT | FT_LOAD_COLOR) != 0) {
      throw std::runtime_error("FreeType could not load a shaped glyph");
    }
    if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
      throw std::runtime_error("FreeType could not rasterize a shaped glyph");
    }
    const FT_Bitmap& bitmap = face->glyph->bitmap;
    const std::uint32_t width = bitmap.width;
    const std::uint32_t height = bitmap.rows;
    Glyph glyph{nullptr, {}, width, height, face->glyph->bitmap_left, face->glyph->bitmap_top};
    if (width == 0 || height == 0) {
      return glyph;
    }
    if (width + 2U >= kAtlasExtent || height + 2U >= kAtlasExtent) {
      throw std::runtime_error("font glyph is too large for the glyph atlas");
    }

    std::vector<graphics::Pixel> pixels(static_cast<std::size_t>(width) * height,
                                        graphics::Pixel{255, 255, 255, 0});
    const int pitch = bitmap.pitch;
    const std::size_t rowPitch = static_cast<std::size_t>(pitch < 0 ? -pitch : pitch);
    for (std::uint32_t y = 0; y < height; ++y) {
      const std::uint8_t* row = bitmap.buffer + (pitch >= 0 ? static_cast<std::size_t>(y) * rowPitch
                                                            : static_cast<std::size_t>(height - 1U - y) * rowPitch);
      for (std::uint32_t x = 0; x < width; ++x) {
        std::uint8_t coverage = 0;
        switch (bitmap.pixel_mode) {
          case FT_PIXEL_MODE_GRAY:
            coverage = row[x];
            if (bitmap.num_grays > 1 && bitmap.num_grays != 256) {
              coverage = static_cast<std::uint8_t>(static_cast<unsigned int>(coverage) * 255U /
                                                   static_cast<unsigned int>(bitmap.num_grays - 1));
            }
            break;
          case FT_PIXEL_MODE_MONO:
            coverage = (row[x >> 3U] & (0x80U >> (x & 7U))) != 0 ? 255 : 0;
            break;
          case FT_PIXEL_MODE_BGRA:
            coverage = row[static_cast<std::size_t>(x) * 4U + 3U];
            break;
          default:
            throw std::runtime_error("FreeType returned an unsupported glyph bitmap format");
        }
        pixels[static_cast<std::size_t>(y) * width + x].a = coverage;
      }
    }

    AtlasPage* page = pages.empty() ? nullptr : &pages.back();
    const std::uint32_t paddedWidth = width + 2U;
    const std::uint32_t paddedHeight = height + 2U;
    if (page && page->cursorX + paddedWidth > kAtlasExtent) {
      page->cursorX = 1;
      page->cursorY += page->rowHeight;
      page->rowHeight = 0;
    }
    if (!page || page->cursorY + paddedHeight > kAtlasExtent) {
      newAtlasPage();
      page = &pages.back();
    }
    const std::uint32_t x = page->cursorX + 1U;
    const std::uint32_t y = page->cursorY + 1U;
    glyph.texture = page->texture.get();
    glyph.source = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                    static_cast<float>(height)};
    page->cursorX += paddedWidth;
    page->rowHeight = std::max(page->rowHeight, paddedHeight);
    page->texture->queueAtlasRegion({x, y}, {width, height}, pixels);
    return glyph;
  }

  Glyph& glyph(std::uint32_t glyphId) {
    auto it = glyphs.find(glyphId);
    if (it == glyphs.end()) {
      Glyph glyphInfo = harfBuzzFont ? rasterize(glyphId) : glyphs.at('?');
      it = glyphs.emplace(glyphId, glyphInfo).first;
    }
    return it->second;
  }

  graphics::Device* device;
  FT_Library library = nullptr;
  FT_Face face = nullptr;
  hb_font_t* harfBuzzFont = nullptr;
  float ascender = 0.0f;
  float lineHeightPixels = 0.0f;
  std::unordered_map<std::uint32_t, Glyph> glyphs;
  std::vector<AtlasPage> pages;
};

Font::Font(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Font::~Font() = default;
Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;

Font Font::builtin(graphics::Device& device) {
  auto impl = std::make_unique<Impl>(device);
  impl->initializeBuiltin();
  return Font(std::move(impl));
}

Font Font::load(graphics::Device& device, const std::filesystem::path& path, float pixelHeight) {
  auto impl = std::make_unique<Impl>(device);
  impl->initializeFace(path, pixelHeight);
  return Font(std::move(impl));
}

glm::vec2 Font::measureText(std::string_view utf8, float scale) const {
  if (!impl_) {
    throw std::logic_error("cannot measure text with a moved-from font");
  }
  validateScale(scale);

  float maxWidth = 0.0f;
  std::size_t lineCount = 0;
  std::size_t lineStart = 0;
  for (std::size_t i = 0; i < utf8.size(); ++i) {
    if (utf8[i] != '\n' && utf8[i] != '\r') {
      continue;
    }
    maxWidth = std::max(maxWidth, impl_->shapeLine(utf8.substr(lineStart, i - lineStart)).width);
    ++lineCount;
    if (utf8[i] == '\r' && i + 1 < utf8.size() && utf8[i + 1] == '\n') {
      ++i;
    }
    lineStart = i + 1;
  }
  maxWidth = std::max(maxWidth, impl_->shapeLine(utf8.substr(lineStart)).width);
  ++lineCount;
  return {maxWidth * scale, static_cast<float>(lineCount) * impl_->lineHeightPixels * scale};
}

float Font::lineHeight() const noexcept { return impl_ ? impl_->lineHeightPixels : 0.0f; }

bool Font::hasGlyph(char32_t codepoint) const noexcept {
  if (!impl_ || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
    return false;
  }
  if (!impl_->face) {
    return codepoint >= kBuiltinFirst && codepoint <= kBuiltinLast;
  }
  return FT_Get_Char_Index(impl_->face, static_cast<FT_ULong>(codepoint)) != 0;
}

void SpriteBatch::drawText(Font& font, std::string_view utf8, glm::vec2 position, float scale, Color tint) {
  if (!font.impl_) {
    throw std::logic_error("cannot draw text with a moved-from font");
  }
  validateScale(scale);

  const float baselineOffset = font.impl_->ascender * scale;
  float lineOffset = 0.0f;
  std::size_t lineStart = 0;
  for (std::size_t i = 0; i <= utf8.size(); ++i) {
    if (i < utf8.size() && utf8[i] != '\n' && utf8[i] != '\r') {
      continue;
    }
    const ShapedLine line = font.impl_->shapeLine(utf8.substr(lineStart, i - lineStart));
    for (const ShapeGlyph& shapedGlyph : line.glyphs) {
      Glyph& glyph = font.impl_->glyph(shapedGlyph.id);
      if (!glyph.texture || glyph.width == 0 || glyph.height == 0) {
        continue;
      }
      const float x = position.x + (shapedGlyph.x + static_cast<float>(glyph.bearingLeft)) * scale;
      const float y = position.y + lineOffset + baselineOffset -
                      (shapedGlyph.yOffset + static_cast<float>(glyph.bearingTop)) * scale;
      draw(*glyph.texture,
           {x, y, static_cast<float>(glyph.width) * scale, static_cast<float>(glyph.height) * scale},
           glyph.source, tint);
    }
    lineOffset += font.impl_->lineHeightPixels * scale;
    if (i == utf8.size()) {
      break;
    }
    if (utf8[i] == '\r' && i + 1 < utf8.size() && utf8[i + 1] == '\n') {
      ++i;
    }
    lineStart = i + 1;
  }
}

}  // namespace wyrm::render2d
