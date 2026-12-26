#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
  std::size_t face = 0;
  std::uint32_t id = 0;
  float x = 0.0f;
  float yOffset = 0.0f;
};

struct ShapingCluster final {
  std::size_t first = 0;
  std::size_t last = 0;
  hb_script_t script = HB_SCRIPT_UNKNOWN;
  float width = 0.0f;
};

struct ShapedLine final {
  std::vector<ShapeGlyph> glyphs;
  std::vector<ShapingCluster> clusters;
  float width = 0.0f;
};

struct Glyph final {
  Texture* texture = nullptr;
  Rect source{};
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  int bearingLeft = 0;
  int bearingTop = 0;
  std::vector<std::uint8_t> coverage;
};

struct Cluster final {
  std::size_t first = 0;
  std::size_t last = 0;
  hb_script_t script = HB_SCRIPT_UNKNOWN;
  std::size_t face = 0;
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

bool isCjkScript(hb_script_t script) {
  return script == HB_SCRIPT_HAN || script == HB_SCRIPT_HIRAGANA || script == HB_SCRIPT_KATAKANA ||
         script == HB_SCRIPT_HANGUL || script == HB_SCRIPT_BOPOMOFO;
}

bool isCjkOpeningPunctuation(std::uint32_t codepoint) {
  switch (codepoint) {
    case 0x3008U:  // 〈
    case 0x300AU:  // 《
    case 0x300CU:  // 「
    case 0x300EU:  // 『
    case 0x3010U:  // 【
    case 0x3014U:  // 〔
    case 0x3016U:  // 〖
    case 0x3018U:  // 〘
    case 0x301AU:  // 〚
    case 0x301DU:  // 〝
    case 0xFF08U:  // （
    case 0xFF3BU:  // ［
    case 0xFF5BU:  // ｛
    case 0xFF5FU:  // ｟
    case 0xFF62U:  // ｢
      return true;
    default:
      return false;
  }
}

bool isCjkClosingPunctuation(std::uint32_t codepoint) {
  switch (codepoint) {
    case 0x3001U:  // 、
    case 0x3002U:  // 。
    case 0x3009U:  // 〉
    case 0x300BU:  // 》
    case 0x300DU:  // 」
    case 0x300FU:  // 』
    case 0x3011U:  // 】
    case 0x3015U:  // 〕
    case 0x3017U:  // 〗
    case 0x3019U:  // 〙
    case 0x301BU:  // 〛
    case 0x301EU:  // 〞
    case 0x301FU:  // 〟
    case 0xFF01U:  // ！
    case 0xFF09U:  // ）
    case 0xFF0CU:  // ，
    case 0xFF0EU:  // ．
    case 0xFF1AU:  // ：
    case 0xFF1BU:  // ；
    case 0xFF1FU:  // ？
    case 0xFF3DU:  // ］
    case 0xFF5DU:  // ｝
    case 0xFF60U:  // ｠
    case 0xFF63U:  // ｣
      return true;
    default:
      return false;
  }
}

bool isWhitespace(std::uint32_t codepoint) {
  if (codepoint == '\t' || codepoint == '\v' || codepoint == '\f') {
    return true;
  }
  const auto category =
      hb_unicode_general_category(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(codepoint));
  return category == HB_UNICODE_GENERAL_CATEGORY_SPACE_SEPARATOR ||
         category == HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR ||
         category == HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR;
}

bool isWhitespaceCluster(const std::vector<std::uint32_t>& codepoints,
                         const ShapingCluster& cluster) {
  return cluster.first < cluster.last && cluster.last <= codepoints.size() &&
         isWhitespace(codepoints[cluster.last - 1]);
}

bool canBreakAfter(const std::vector<std::uint32_t>& codepoints, const ShapingCluster& cluster,
                   const ShapingCluster* nextCluster) {
  if (cluster.first >= cluster.last || cluster.last > codepoints.size()) {
    return false;
  }
  if (isCjkOpeningPunctuation(codepoints[cluster.first]) ||
      (nextCluster && nextCluster->first < nextCluster->last &&
       nextCluster->last <= codepoints.size() &&
       isCjkClosingPunctuation(codepoints[nextCluster->first]))) {
    return false;
  }
  if (isCjkScript(cluster.script)) {
    return true;
  }
  if (!isWhitespaceCluster(codepoints, cluster)) {
    const std::uint32_t last = codepoints[cluster.last - 1];
    return last == '-' || last == '/' || last == 0x2010U || last == 0x2012U ||
           last == 0x2013U || last == 0x2014U;
  }
  return true;
}

std::vector<std::pair<std::size_t, std::size_t>> wrapLine(
    const std::vector<std::uint32_t>& codepoints, const ShapedLine& shaped, std::size_t first,
    std::size_t last, float maxWidth, float scale) {
  if (maxWidth <= 0.0f || shaped.clusters.empty()) {
    return {{first, last}};
  }

  std::vector<std::pair<std::size_t, std::size_t>> ranges;
  std::size_t firstCluster = 0;
  std::size_t rangeFirst = first;
  while (firstCluster < shaped.clusters.size()) {
    std::size_t cursor = firstCluster;
    std::size_t preferredBreak = firstCluster;
    double width = 0.0;
    while (cursor < shaped.clusters.size()) {
      const ShapingCluster& cluster = shaped.clusters[cursor];
      const double clusterWidth = static_cast<double>(cluster.width) * scale;
      if (cursor > firstCluster && width + clusterWidth > maxWidth) {
        break;
      }
      width += clusterWidth;
      ++cursor;
      const ShapingCluster* nextCluster =
          cursor < shaped.clusters.size() ? &shaped.clusters[cursor] : nullptr;
      if (canBreakAfter(codepoints, cluster, nextCluster)) {
        preferredBreak = cursor;
      }
    }

    if (cursor < shaped.clusters.size() &&
        isWhitespaceCluster(codepoints, shaped.clusters[cursor]) &&
        preferredBreak == firstCluster) {
      const std::size_t rangeLast = shaped.clusters[cursor].first;
      if (rangeFirst < rangeLast) {
        ranges.emplace_back(rangeFirst, rangeLast);
      }
      while (cursor < shaped.clusters.size() &&
             isWhitespaceCluster(codepoints, shaped.clusters[cursor])) {
        ++cursor;
      }
      firstCluster = cursor;
      rangeFirst =
          firstCluster == shaped.clusters.size() ? last : shaped.clusters[firstCluster].first;
      continue;
    }

    std::size_t lastCluster = cursor;
    if (cursor < shaped.clusters.size() && preferredBreak > firstCluster) {
      lastCluster = preferredBreak;
    }
    if (lastCluster == firstCluster) {
      lastCluster = firstCluster + 1;
    }
    const std::size_t rangeLast =
        lastCluster == shaped.clusters.size() ? last : shaped.clusters[lastCluster].first;
    ranges.emplace_back(rangeFirst, rangeLast);
    firstCluster = lastCluster;
    rangeFirst = rangeLast;
    while (firstCluster < shaped.clusters.size() &&
           isWhitespaceCluster(codepoints, shaped.clusters[firstCluster])) {
      ++firstCluster;
    }
    if (firstCluster < shaped.clusters.size()) {
      rangeFirst = shaped.clusters[firstCluster].first;
    } else {
      rangeFirst = last;
    }
  }
  return ranges;
}

bool isVariationSelector(std::uint32_t cp) {
  const auto category =
      hb_unicode_general_category(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(cp));
  return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK &&
         ((cp >= 0x180BU && cp <= 0x180DU) || cp == 0x180FU ||
          (cp >= 0xFE00U && cp <= 0xFE0FU) || (cp >= 0xE0100U && cp <= 0xE01EFU));
}

bool isFormat(std::uint32_t cp) {
  return hb_unicode_general_category(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(cp)) ==
         HB_UNICODE_GENERAL_CATEGORY_FORMAT;
}

bool isJoiner(std::uint32_t cp) { return cp == 0x200DU; }

bool isMark(std::uint32_t cp) {
  const auto category =
      hb_unicode_general_category(hb_unicode_funcs_get_default(), static_cast<hb_codepoint_t>(cp));
  return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
         category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
         category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK;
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

void validateImage(const core::ImageData& image) {
  const std::size_t width = image.width;
  const std::size_t height = image.height;
  if (width == 0 || height == 0 || width > std::numeric_limits<std::size_t>::max() / 4U) {
    throw std::invalid_argument("text image dimensions must be non-zero and fit an RGBA8 buffer");
  }
  const std::size_t rowBytes = width * 4U;
  if (height > std::numeric_limits<std::size_t>::max() / rowBytes ||
      image.rgba8.size() != rowBytes * height) {
    throw std::invalid_argument("text image must contain exactly width * height * 4 RGBA8 bytes");
  }
}

float sampleCoverage(const Glyph& glyph, double u, double v, bool linear) {
  const double sourceX = u * glyph.width;
  const double sourceY = v * glyph.height;
  if (!linear) {
    const auto x =
        static_cast<std::uint32_t>(std::min(sourceX, static_cast<double>(glyph.width - 1U)));
    const auto y =
        static_cast<std::uint32_t>(std::min(sourceY, static_cast<double>(glyph.height - 1U)));
    return glyph.coverage[static_cast<std::size_t>(y) * glyph.width + x];
  }

  const double x = sourceX - 0.5;
  const double y = sourceY - 0.5;
  const auto x0 = static_cast<std::int64_t>(std::floor(x));
  const auto y0 = static_cast<std::int64_t>(std::floor(y));
  const double tx = x - static_cast<double>(x0);
  const double ty = y - static_cast<double>(y0);
  const auto at = [&glyph](std::int64_t sx, std::int64_t sy) -> double {
    if (sx < 0 || sy < 0 || sx >= glyph.width || sy >= glyph.height) {
      return 0.0;
    }
    return glyph.coverage[static_cast<std::size_t>(sy) * glyph.width +
                          static_cast<std::size_t>(sx)];
  };
  const double top = at(x0, y0) * (1.0 - tx) + at(x0 + 1, y0) * tx;
  const double bottom = at(x0, y0 + 1) * (1.0 - tx) + at(x0 + 1, y0 + 1) * tx;
  return static_cast<float>(top * (1.0 - ty) + bottom * ty);
}

std::uint8_t toByte(double value) {
  return static_cast<std::uint8_t>(std::clamp(std::lround(value * 255.0), 0L, 255L));
}

void drawGlyphToImage(core::ImageData& image, const Glyph& glyph, double x, double y, float scale,
                      const std::array<double, 4>& tint, bool linearSampling) {
  if (glyph.width == 0 || glyph.height == 0 || tint[3] <= 0.0 ||
      !std::isfinite(x) || !std::isfinite(y)) {
    return;
  }
  const std::size_t expectedCoverage = static_cast<std::size_t>(glyph.width) * glyph.height;
  if (glyph.coverage.size() != expectedCoverage) {
    throw std::logic_error("font glyph coverage buffer is malformed");
  }
  const double width = static_cast<double>(glyph.width) * scale;
  const double height = static_cast<double>(glyph.height) * scale;
  const double right = x + width;
  const double bottom = y + height;
  if (!std::isfinite(right) || !std::isfinite(bottom)) {
    return;
  }
  const double leftClip = std::max(0.0, x);
  const double topClip = std::max(0.0, y);
  const double rightClip = std::min(static_cast<double>(image.width), right);
  const double bottomClip = std::min(static_cast<double>(image.height), bottom);
  if (leftClip >= rightClip || topClip >= bottomClip) {
    return;
  }
  const auto firstX = static_cast<std::uint32_t>(
      std::clamp(std::ceil(leftClip - 0.5), 0.0, static_cast<double>(image.width)));
  const auto lastX = static_cast<std::uint32_t>(
      std::clamp(std::ceil(rightClip - 0.5), 0.0, static_cast<double>(image.width)));
  const auto firstY = static_cast<std::uint32_t>(
      std::clamp(std::ceil(topClip - 0.5), 0.0, static_cast<double>(image.height)));
  const auto lastY = static_cast<std::uint32_t>(
      std::clamp(std::ceil(bottomClip - 0.5), 0.0, static_cast<double>(image.height)));

  for (std::uint32_t py = firstY; py < lastY; ++py) {
    const double v = (static_cast<double>(py) + 0.5 - y) / height;
    for (std::uint32_t px = firstX; px < lastX; ++px) {
      const double u = (static_cast<double>(px) + 0.5 - x) / width;
      const double sourceAlpha = static_cast<double>(sampleCoverage(glyph, u, v, linearSampling)) /
                                 255.0 * tint[3];
      if (sourceAlpha <= 0.0) {
        continue;
      }
      const std::size_t offset = (static_cast<std::size_t>(py) * image.width + px) * 4U;
      const double destinationAlpha = static_cast<double>(image.rgba8[offset + 3U]) / 255.0;
      const double inverseSourceAlpha = 1.0 - sourceAlpha;
      const double outputAlpha = sourceAlpha + destinationAlpha * inverseSourceAlpha;
      if (outputAlpha > 0.0) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
          const double destination = static_cast<double>(image.rgba8[offset + channel]) / 255.0;
          const double premultiplied =
              tint[channel] * sourceAlpha + destination * destinationAlpha * inverseSourceAlpha;
          image.rgba8[offset + channel] = toByte(premultiplied / outputAlpha);
        }
      }
      image.rgba8[offset + 3U] = toByte(outputAlpha);
    }
  }
}

std::string pathToUtf8(const std::filesystem::path& path) {
  const auto value = path.u8string();
  return {reinterpret_cast<const char*>(value.data()), value.size()};
}

}  // namespace

struct Font::Impl final {
  struct AtlasPage final {
    std::unique_ptr<Texture> texture;
    std::uint32_t cursorX = 1;
    std::uint32_t cursorY = 1;
    std::uint32_t rowHeight = 0;
  };

  struct Face final {
    ~Face() {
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

    void initializeFreeType(const std::filesystem::path& path, float pixelHeight, long collectionIndex) {
      if (collectionIndex < 0) {
        throw std::invalid_argument("font collection index must not be negative");
      }
      if (path.empty()) {
        throw std::invalid_argument("font path must not be empty");
      }
      const std::string displayPath = pathToUtf8(path);
      if (FT_Init_FreeType(&library) != 0) {
        throw std::runtime_error("FreeType initialization failed");
      }
#ifdef _WIN32
      std::ifstream input(path, std::ios::binary | std::ios::ate);
      const auto fileSize = static_cast<std::streamoff>(input.tellg());
      if (!input || fileSize <= 0 ||
          static_cast<std::uintmax_t>(fileSize) >
              static_cast<std::uintmax_t>(std::numeric_limits<FT_Long>::max())) {
        throw std::runtime_error("FreeType could not read font file: " + displayPath);
      }
      fontData.resize(static_cast<std::size_t>(fileSize));
      input.seekg(0);
      if (!input.read(reinterpret_cast<char*>(fontData.data()),
                      static_cast<std::streamsize>(fontData.size()))) {
        throw std::runtime_error("FreeType could not read font file: " + displayPath);
      }
      const auto faceError =
          FT_New_Memory_Face(library, fontData.data(), static_cast<FT_Long>(fontData.size()),
                             static_cast<FT_Long>(collectionIndex), &face);
#else
      const std::string nativePath = path.string();
      const auto faceError =
          FT_New_Face(library, nativePath.c_str(), static_cast<FT_Long>(collectionIndex), &face);
#endif
      if (faceError != 0) {
        throw std::runtime_error("FreeType could not open font face " + std::to_string(collectionIndex) +
                                 " in: " + displayPath);
      }
      if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(std::ceil(pixelHeight))) != 0) {
        throw std::runtime_error("FreeType could not set font pixel height for: " + displayPath);
      }
      harfBuzzFont = hb_ft_font_create_referenced(face);
      if (!harfBuzzFont) {
        throw std::runtime_error("HarfBuzz could not create a FreeType font for: " + displayPath);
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
      for (std::uint32_t codepoint = kBuiltinFirst; codepoint <= kBuiltinLast; ++codepoint) {
        const std::size_t index = codepoint - kBuiltinFirst;
        const std::string_view packedRows = kBuiltinGlyphs[index];
        if (packedRows.size() != 14) {
          throw std::logic_error("built-in font glyph table is malformed");
        }
        Glyph glyph;
        glyph.width = 8U;
        glyph.height = 8U;
        glyph.bearingTop = 7;
        glyph.coverage.resize(64U);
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
              glyph.coverage[static_cast<std::size_t>(y) * glyph.width + x + 1U] = 255;
            }
          }
        }
        glyphs.emplace(codepoint, std::move(glyph));
      }
    }

    void initializeBuiltinAtlas(graphics::Device& device) {
      const core::Extent2D extent{kBuiltinColumns * 8U, kBuiltinRows * 8U};
      std::vector<graphics::Pixel> pixels(static_cast<std::size_t>(extent.width) * extent.height,
                                          graphics::Pixel{255, 255, 255, 0});
      for (std::uint32_t codepoint = kBuiltinFirst; codepoint <= kBuiltinLast; ++codepoint) {
        const std::size_t index = codepoint - kBuiltinFirst;
        const std::uint32_t cellX = static_cast<std::uint32_t>(index % kBuiltinColumns) * 8U;
        const std::uint32_t cellY = static_cast<std::uint32_t>(index / kBuiltinColumns) * 8U;
        const Glyph& glyph = glyphs.at(codepoint);
        for (std::uint32_t y = 0; y < glyph.height; ++y) {
          for (std::uint32_t x = 0; x < glyph.width; ++x) {
            pixels[static_cast<std::size_t>(cellY + y) * extent.width + cellX + x].a =
                glyph.coverage[static_cast<std::size_t>(y) * glyph.width + x];
          }
        }
      }
      AtlasPage page;
      page.texture = std::make_unique<Texture>(device, extent, pixels, TextureFilter::Nearest);
      pages.push_back(std::move(page));
      for (std::uint32_t codepoint = kBuiltinFirst; codepoint <= kBuiltinLast; ++codepoint) {
        const std::size_t index = codepoint - kBuiltinFirst;
        Glyph& glyph = glyphs.at(codepoint);
        glyph.texture = pages.front().texture.get();
        glyph.source = {static_cast<float>((index % kBuiltinColumns) * 8U),
                        static_cast<float>((index / kBuiltinColumns) * 8U), 8.0f, 8.0f};
      }
    }

    [[nodiscard]] bool hasCodepoint(std::uint32_t codepoint) const noexcept {
      if (!face) {
        return codepoint >= kBuiltinFirst && codepoint <= kBuiltinLast;
      }
      return FT_Get_Char_Index(face, static_cast<FT_ULong>(codepoint)) != 0;
    }

    void newAtlasPage(graphics::Device& device) {
      const core::Extent2D extent{kAtlasExtent, kAtlasExtent};
      const std::vector<graphics::Pixel> pixels(static_cast<std::size_t>(extent.width) * extent.height,
                                                graphics::Pixel{255, 255, 255, 0});
      AtlasPage page;
      page.texture = std::make_unique<Texture>(device, extent, pixels, TextureFilter::Linear);
      pages.push_back(std::move(page));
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
      Glyph glyph;
      glyph.width = width;
      glyph.height = height;
      glyph.bearingLeft = face->glyph->bitmap_left;
      glyph.bearingTop = face->glyph->bitmap_top;
      if (width == 0 || height == 0) {
        return glyph;
      }
      if (width >= kAtlasExtent - 2U || height >= kAtlasExtent - 2U) {
        throw std::runtime_error("font glyph is too large for the glyph atlas");
      }
      if (static_cast<std::size_t>(height) >
          std::numeric_limits<std::size_t>::max() / static_cast<std::size_t>(width)) {
        throw std::length_error("font glyph bitmap is too large");
      }

      glyph.coverage.resize(static_cast<std::size_t>(width) * height);
      const int pitch = bitmap.pitch;
      const std::size_t rowPitch = static_cast<std::size_t>(pitch < 0 ? -pitch : pitch);
      for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint8_t* row = bitmap.buffer +
                                  (pitch >= 0 ? static_cast<std::size_t>(y) * rowPitch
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
          glyph.coverage[static_cast<std::size_t>(y) * width + x] = coverage;
        }
      }
      return glyph;
    }

    void uploadGlyph(graphics::Device& device, Glyph& glyph) {
      if (glyph.texture || glyph.width == 0 || glyph.height == 0) {
        return;
      }
      if (glyph.coverage.size() != static_cast<std::size_t>(glyph.width) * glyph.height) {
        throw std::logic_error("font glyph coverage buffer is malformed");
      }
      AtlasPage* page = pages.empty() ? nullptr : &pages.back();
      const std::uint32_t paddedWidth = glyph.width + 2U;
      const std::uint32_t paddedHeight = glyph.height + 2U;
      if (page && page->cursorX + paddedWidth > kAtlasExtent) {
        page->cursorX = 1;
        page->cursorY += page->rowHeight;
        page->rowHeight = 0;
      }
      if (!page || page->cursorY + paddedHeight > kAtlasExtent) {
        newAtlasPage(device);
        page = &pages.back();
      }
      const std::uint32_t x = page->cursorX + 1U;
      const std::uint32_t y = page->cursorY + 1U;
      std::vector<graphics::Pixel> pixels(glyph.coverage.size(), graphics::Pixel{255, 255, 255, 0});
      for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i].a = glyph.coverage[i];
      }
      glyph.texture = page->texture.get();
      glyph.source = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(glyph.width),
                      static_cast<float>(glyph.height)};
      page->cursorX += paddedWidth;
      page->rowHeight = std::max(page->rowHeight, paddedHeight);
      page->texture->queueAtlasRegion({x, y}, {glyph.width, glyph.height}, pixels);
    }

    Glyph& glyph(std::uint32_t glyphId) {
      auto it = glyphs.find(glyphId);
      if (it == glyphs.end()) {
        if (!face) {
          return glyphs.at('?');
        }
        it = glyphs.emplace(glyphId, rasterize(glyphId)).first;
      }
      return it->second;
    }

    void prepareGlyphForGpu(graphics::Device& device, Glyph& glyph) {
      if (!face && pages.empty()) {
        initializeBuiltinAtlas(device);
      }
      uploadGlyph(device, glyph);
    }

#ifdef _WIN32
    std::vector<FT_Byte> fontData;
#endif
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    hb_font_t* harfBuzzFont = nullptr;
    float ascender = 0.0f;
    float lineHeightPixels = 0.0f;
    std::unordered_map<std::uint32_t, Glyph> glyphs;
    std::vector<AtlasPage> pages;
  };

  explicit Impl(graphics::Device& renderDevice) : device(&renderDevice) {}

  [[nodiscard]] std::size_t selectFace(const std::vector<std::uint32_t>& codepoints,
                                       std::size_t first, std::size_t last) const {
    if (faces.size() == 1) {
      return 0;
    }
    std::size_t bestFace = 0;
    std::size_t bestCoverage = 0;
    for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
      std::size_t covered = 0;
      std::size_t required = 0;
      for (std::size_t i = first; i < last; ++i) {
        const std::uint32_t cp = codepoints[i];
        if (isFormat(cp) || isVariationSelector(cp)) {
          continue;
        }
        ++required;
        covered += faces[faceIndex]->hasCodepoint(cp) ? 1U : 0U;
      }
      if (covered == required) {
        return faceIndex;
      }
      if (covered > bestCoverage) {
        bestCoverage = covered;
        bestFace = faceIndex;
      }
    }
    return bestFace;
  }

  ShapedLine shapeLine(const std::vector<std::uint32_t>& codepoints, std::size_t first,
                       std::size_t last, bool collectClusters) const {
    ShapedLine shaped;
    if (first == last) {
      return shaped;
    }
    if (codepoints.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
        last > codepoints.size() || first > last) {
      throw std::length_error("font text line is too long to shape");
    }

    hb_unicode_funcs_t* unicode = hb_unicode_funcs_get_default();
    std::vector<Cluster> clusters;
    clusters.reserve(last - first);
    for (std::size_t clusterFirst = first; clusterFirst < last;) {
      std::size_t clusterLast = clusterFirst + 1;
      while (clusterLast < last) {
        const std::uint32_t previous = codepoints[clusterLast - 1];
        const std::uint32_t current = codepoints[clusterLast];
        if (!isMark(current) && !isVariationSelector(current) && !isJoiner(current) &&
            !isJoiner(previous)) {
          break;
        }
        ++clusterLast;
      }

      hb_script_t script = HB_SCRIPT_UNKNOWN;
      for (std::size_t i = clusterFirst; i < clusterLast; ++i) {
        const hb_script_t candidate = hb_unicode_script(unicode, codepoints[i]);
        if (!isNeutralScript(candidate)) {
          script = candidate;
          break;
        }
      }
      clusters.push_back(
          {clusterFirst, clusterLast, script, selectFace(codepoints, clusterFirst, clusterLast)});
      clusterFirst = clusterLast;
    }

    for (std::size_t i = 0; i < clusters.size(); ++i) {
      if (!isNeutralScript(clusters[i].script)) {
        continue;
      }
      hb_script_t inherited = HB_SCRIPT_UNKNOWN;
      for (std::size_t j = i; j > 0; --j) {
        if (!isNeutralScript(clusters[j - 1].script)) {
          inherited = clusters[j - 1].script;
          break;
        }
      }
      if (isNeutralScript(inherited)) {
        for (std::size_t j = i + 1; j < clusters.size(); ++j) {
          if (!isNeutralScript(clusters[j].script)) {
            inherited = clusters[j].script;
            break;
          }
        }
      }
      clusters[i].script = isNeutralScript(inherited) ? HB_SCRIPT_LATIN : inherited;
    }

    float linePen = 0.0f;
    for (std::size_t firstCluster = 0; firstCluster < clusters.size();) {
      std::size_t lastCluster = firstCluster + 1;
      while (lastCluster < clusters.size() && clusters[lastCluster].script == clusters[firstCluster].script &&
             clusters[lastCluster].face == clusters[firstCluster].face) {
        ++lastCluster;
      }
      const std::size_t first = clusters[firstCluster].first;
      const std::size_t last = clusters[lastCluster - 1].last;
      const std::size_t faceIndex = clusters[firstCluster].face;
      Face& face = *faces[faceIndex];
      if (!face.harfBuzzFont) {
        for (std::size_t clusterIndex = firstCluster; clusterIndex < lastCluster; ++clusterIndex) {
          float clusterWidth = 0.0f;
          for (std::size_t i = clusters[clusterIndex].first; i < clusters[clusterIndex].last; ++i) {
            const std::uint32_t cp = codepoints[i];
            if (isFormat(cp) || isVariationSelector(cp)) {
              continue;
            }
            const std::uint32_t glyphId =
                face.hasCodepoint(cp) ? cp : static_cast<std::uint32_t>('?');
            shaped.glyphs.push_back({faceIndex, glyphId, linePen, 0.0f});
            linePen += 8.0f;
            clusterWidth += 8.0f;
          }
          if (collectClusters) {
            shaped.clusters.push_back(
                {clusters[clusterIndex].first, clusters[clusterIndex].last,
                 clusters[clusterIndex].script, clusterWidth});
          }
        }
      } else {
        std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)> buffer{hb_buffer_create(),
                                                                           &hb_buffer_destroy};
        if (!buffer) {
          throw std::runtime_error("HarfBuzz could not allocate a shaping buffer");
        }
        hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
        hb_buffer_add_codepoints(buffer.get(), codepoints.data(), static_cast<int>(codepoints.size()),
                                 static_cast<unsigned int>(first), static_cast<int>(last - first));
        hb_buffer_set_script(buffer.get(), clusters[firstCluster].script);
        hb_buffer_set_language(buffer.get(), hb_language_get_default());
        hb_buffer_set_direction(buffer.get(), hb_script_get_horizontal_direction(clusters[firstCluster].script));
        hb_shape(face.harfBuzzFont, buffer.get(), nullptr, 0);

        unsigned int glyphCount = 0;
        const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer.get(), &glyphCount);
        const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer.get(), &glyphCount);
        float runAdvance = 0.0f;
        std::vector<std::uint32_t> clusterStarts;
        std::vector<float> clusterAdvances;
        for (unsigned int i = 0; i < glyphCount; ++i) {
          runAdvance += static_cast<float>(positions[i].x_advance) / 64.0f;
        }
        if (collectClusters) {
          clusterStarts.reserve(glyphCount);
          for (unsigned int i = 0; i < glyphCount; ++i) {
            clusterStarts.push_back(infos[i].cluster);
          }
          std::sort(clusterStarts.begin(), clusterStarts.end());
          clusterStarts.erase(std::unique(clusterStarts.begin(), clusterStarts.end()),
                              clusterStarts.end());
          clusterAdvances.resize(clusterStarts.size(), 0.0f);
        }
        const bool rightToLeft = hb_buffer_get_direction(buffer.get()) == HB_DIRECTION_RTL;
        float runPen = 0.0f;
        const float runOffset = rightToLeft && runAdvance < 0.0f ? -runAdvance : 0.0f;
        const float runOrigin = linePen;
        for (unsigned int i = 0; i < glyphCount; ++i) {
          const hb_glyph_position_t& position = positions[i];
          const float advance = static_cast<float>(position.x_advance) / 64.0f;
          if (collectClusters) {
            const auto clusterIt =
                std::lower_bound(clusterStarts.begin(), clusterStarts.end(), infos[i].cluster);
            if (clusterIt != clusterStarts.end() && *clusterIt == infos[i].cluster) {
              clusterAdvances[static_cast<std::size_t>(clusterIt - clusterStarts.begin())] += advance;
            }
          }
          shaped.glyphs.push_back({faceIndex, infos[i].codepoint,
                                   runOrigin + runOffset + runPen + static_cast<float>(position.x_offset) / 64.0f,
                                   static_cast<float>(position.y_offset) / 64.0f});
          runPen += advance;
        }
        if (collectClusters) {
          for (std::size_t i = 0; i < clusterStarts.size(); ++i) {
            const std::size_t clusterFirst = clusterStarts[i];
            const std::size_t clusterLast =
                i + 1 < clusterStarts.size() ? clusterStarts[i + 1] : last;
            if (clusterFirst < first || clusterFirst >= last || clusterLast <= clusterFirst) {
              continue;
            }
            shaped.clusters.push_back({clusterFirst, clusterLast, clusters[firstCluster].script,
                                       std::abs(clusterAdvances[i])});
          }
        }
        linePen += std::abs(runAdvance);
      }
      firstCluster = lastCluster;
    }
    shaped.width = linePen;
    return shaped;
  }

  graphics::Device* device;
  float pixelHeight = 0.0f;
  std::vector<std::unique_ptr<Face>> faces;
};

struct TextLayout::Impl final {
  struct Line final {
    ShapedLine shaped;
    float xOffset = 0.0f;
  };

  std::shared_ptr<void> fontOwner;
  std::vector<Line> lines;
  glm::vec2 measuredSize{0.0f};
  float scale = 1.0f;
  float linePitch = 0.0f;
};

Font::Font(std::shared_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Font::~Font() = default;
Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;

TextLayout::TextLayout(std::shared_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

glm::vec2 TextLayout::size() const noexcept {
  return impl_ ? impl_->measuredSize : glm::vec2{0.0f};
}

std::size_t TextLayout::lineCount() const noexcept {
  return impl_ ? impl_->lines.size() : 0;
}

Font Font::builtin(graphics::Device& device) {
  auto impl = std::make_shared<Impl>(device);
  impl->pixelHeight = 8.0f;
  auto face = std::make_unique<Impl::Face>();
  face->initializeBuiltin();
  impl->faces.push_back(std::move(face));
  return Font(std::move(impl));
}

Font Font::load(graphics::Device& device, const std::filesystem::path& path, float pixelHeight,
                long collectionIndex) {
  validatePixelHeight(pixelHeight);
  if (pixelHeight > static_cast<float>(std::numeric_limits<FT_UInt>::max())) {
    throw std::invalid_argument("font pixel height is too large");
  }
  auto impl = std::make_shared<Impl>(device);
  impl->pixelHeight = pixelHeight;
  auto face = std::make_unique<Impl::Face>();
  face->initializeFreeType(path, pixelHeight, collectionIndex);
  impl->faces.push_back(std::move(face));
  return Font(std::move(impl));
}

void Font::addFallback(const std::filesystem::path& path, long collectionIndex) {
  if (!impl_) {
    throw std::logic_error("cannot add a fallback to a moved-from font");
  }
  auto fallback = std::make_unique<Impl::Face>();
  fallback->initializeFreeType(path, impl_->pixelHeight, collectionIndex);
  impl_->faces.push_back(std::move(fallback));
}

glm::vec2 Font::measureText(std::string_view utf8, float scale) const {
  TextLayoutOptions options;
  options.scale = scale;
  return layoutText(utf8, options).size();
}

TextLayout Font::layoutText(std::string_view utf8, TextLayoutOptions options) const {
  if (!impl_) {
    throw std::logic_error("cannot lay out text with a moved-from font");
  }
  validateScale(options.scale);
  if (!std::isfinite(options.maxWidth) || options.maxWidth < 0.0f) {
    throw std::invalid_argument("text maximum width must be finite and non-negative");
  }
  if (!std::isfinite(options.lineSpacing) || options.lineSpacing <= 0.0f) {
    throw std::invalid_argument("text line spacing must be finite and positive");
  }
  if (options.alignment != TextAlignment::Left && options.alignment != TextAlignment::Center &&
      options.alignment != TextAlignment::Right) {
    throw std::invalid_argument("text alignment is invalid");
  }

  const std::vector<std::uint32_t> codepoints = decodeUtf8(utf8);
  if (codepoints.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    throw std::length_error("font text is too long to shape");
  }
  std::vector<ShapedLine> lines;
  const bool wrap = options.maxWidth > 0.0f;
  const auto appendWrapped = [&](auto&& self, std::size_t first, std::size_t last) -> void {
    ShapedLine shaped = impl_->shapeLine(codepoints, first, last, wrap);
    const auto ranges =
        wrapLine(codepoints, shaped, first, last, options.maxWidth, options.scale);
    if (ranges.size() > 1) {
      for (const auto& [wrappedFirst, wrappedLast] : ranges) {
        self(self, wrappedFirst, wrappedLast);
      }
      return;
    }
    lines.push_back(std::move(shaped));
  };

  std::size_t lineStart = 0;
  for (std::size_t i = 0; i < codepoints.size(); ++i) {
    const std::uint32_t codepoint = codepoints[i];
    if (codepoint != '\n' && codepoint != '\r') {
      continue;
    }
    appendWrapped(appendWrapped, lineStart, i);
    if (codepoint == '\r' && i + 1 < codepoints.size() && codepoints[i + 1] == '\n') {
      ++i;
    }
    lineStart = i + 1;
  }
  appendWrapped(appendWrapped, lineStart, codepoints.size());

  auto layout = std::make_shared<TextLayout::Impl>();
  layout->fontOwner = impl_;
  layout->scale = options.scale;
  const float naturalLineHeight = impl_->faces.front()->lineHeightPixels * options.scale;
  layout->linePitch = naturalLineHeight * options.lineSpacing;
  if (!std::isfinite(naturalLineHeight) || !std::isfinite(layout->linePitch)) {
    throw std::invalid_argument("scaled text line height is too large");
  }

  float measuredWidth = 0.0f;
  for (const ShapedLine& line : lines) {
    measuredWidth = std::max(measuredWidth, line.width * options.scale);
  }
  const float alignmentWidth = options.maxWidth > 0.0f ? options.maxWidth : measuredWidth;
  const float boxWidth = std::max(alignmentWidth, measuredWidth);
  for (ShapedLine& line : lines) {
    const float lineWidth = line.width * options.scale;
    float xOffset = 0.0f;
    if (lineWidth <= alignmentWidth) {
      if (options.alignment == TextAlignment::Center) {
        xOffset = (alignmentWidth - lineWidth) * 0.5f;
      } else if (options.alignment == TextAlignment::Right) {
        xOffset = alignmentWidth - lineWidth;
      }
    }
    layout->lines.push_back({std::move(line), xOffset});
  }
  layout->measuredSize.x = boxWidth;
  layout->measuredSize.y =
      naturalLineHeight + static_cast<float>(layout->lines.size() - 1U) * layout->linePitch;
  if (!std::isfinite(layout->measuredSize.x) || !std::isfinite(layout->measuredSize.y)) {
    throw std::invalid_argument("text layout dimensions are too large");
  }
  return TextLayout(std::move(layout));
}

float Font::lineHeight() const noexcept {
  return impl_ ? impl_->faces.front()->lineHeightPixels : 0.0f;
}

bool Font::hasGlyph(char32_t codepoint) const noexcept {
  if (!impl_ || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
    return false;
  }
  for (const auto& face : impl_->faces) {
    if (face->hasCodepoint(static_cast<std::uint32_t>(codepoint))) {
      return true;
    }
  }
  return false;
}

void Font::drawText(core::ImageData& image, std::string_view utf8, glm::vec2 position, Color tint,
                    float scale) {
  TextLayoutOptions options;
  options.scale = scale;
  drawText(image, layoutText(utf8, options), position, {}, tint);
}

void Font::drawText(core::ImageData& image, const TextLayout& layout, glm::vec2 anchorPosition,
                    glm::vec2 anchor, Color tint) const {
  if (!impl_) {
    throw std::logic_error("cannot draw text with a moved-from font");
  }
  if (!layout.impl_ || layout.impl_->fontOwner.get() != impl_.get()) {
    throw std::invalid_argument("text layout belongs to a different font");
  }
  validateImage(image);
  if (!std::isfinite(anchorPosition.x) || !std::isfinite(anchorPosition.y)) {
    throw std::invalid_argument("font text position must be finite");
  }
  if (!std::isfinite(anchor.x) || !std::isfinite(anchor.y) || anchor.x < 0.0f ||
      anchor.x > 1.0f || anchor.y < 0.0f || anchor.y > 1.0f) {
    throw std::invalid_argument("text anchor components must be finite and in the range [0, 1]");
  }

  std::array<double, 4> tintChannels{tint.r, tint.g, tint.b, tint.a};
  for (double& channel : tintChannels) {
    if (!std::isfinite(channel)) {
      throw std::invalid_argument("font text color components must be finite");
    }
    channel = std::clamp(channel, 0.0, 1.0);
  }
  if (tintChannels[3] == 0.0) {
    return;
  }

  const auto font = std::static_pointer_cast<Impl>(layout.impl_->fontOwner);
  const float scale = layout.impl_->scale;
  const glm::vec2 origin = anchorPosition - layout.impl_->measuredSize * anchor;
  const float baselineOffset = font->faces.front()->ascender * scale;
  for (std::size_t lineIndex = 0; lineIndex < layout.impl_->lines.size(); ++lineIndex) {
    const TextLayout::Impl::Line& line = layout.impl_->lines[lineIndex];
    for (const ShapeGlyph& shapedGlyph : line.shaped.glyphs) {
      auto& face = *font->faces[shapedGlyph.face];
      Glyph& glyph = face.glyph(shapedGlyph.id);
      const float x = origin.x + line.xOffset +
                      (shapedGlyph.x + static_cast<float>(glyph.bearingLeft)) * scale;
      const float y = origin.y + static_cast<float>(lineIndex) * layout.impl_->linePitch +
                      baselineOffset -
                      (shapedGlyph.yOffset + static_cast<float>(glyph.bearingTop)) * scale;
      drawGlyphToImage(image, glyph, x, y, scale, tintChannels, face.face != nullptr);
    }
  }
}

void SpriteBatch::drawText(Font& font, std::string_view utf8, glm::vec2 position, float scale, Color tint) {
  if (!font.impl_) {
    throw std::logic_error("cannot draw text with a moved-from font");
  }
  TextLayoutOptions options;
  options.scale = scale;
  drawText(font.layoutText(utf8, options), position, {}, tint);
}

void SpriteBatch::drawText(const TextLayout& layout, glm::vec2 anchorPosition, glm::vec2 anchor,
                           Color tint) {
  if (!layout.impl_) {
    throw std::logic_error("cannot draw a moved-from text layout");
  }
  const auto font = std::static_pointer_cast<Font::Impl>(layout.impl_->fontOwner);
  if (!usesDevice(*font->device)) {
    throw std::invalid_argument("text layout and sprite batch use different Devices");
  }
  if (!std::isfinite(anchorPosition.x) || !std::isfinite(anchorPosition.y)) {
    throw std::invalid_argument("font text position must be finite");
  }
  if (!std::isfinite(anchor.x) || !std::isfinite(anchor.y) || anchor.x < 0.0f ||
      anchor.x > 1.0f || anchor.y < 0.0f || anchor.y > 1.0f) {
    throw std::invalid_argument("text anchor components must be finite and in the range [0, 1]");
  }

  const float scale = layout.impl_->scale;
  const glm::vec2 origin = anchorPosition - layout.impl_->measuredSize * anchor;
  const float baselineOffset = font->faces.front()->ascender * scale;
  for (std::size_t lineIndex = 0; lineIndex < layout.impl_->lines.size(); ++lineIndex) {
    const TextLayout::Impl::Line& line = layout.impl_->lines[lineIndex];
    for (const ShapeGlyph& shapedGlyph : line.shaped.glyphs) {
      auto& face = *font->faces[shapedGlyph.face];
      Glyph& glyph = face.glyph(shapedGlyph.id);
      face.prepareGlyphForGpu(*font->device, glyph);
      if (!glyph.texture || glyph.width == 0 || glyph.height == 0) {
        continue;
      }
      const float x = origin.x + line.xOffset +
                      (shapedGlyph.x + static_cast<float>(glyph.bearingLeft)) * scale;
      const float y = origin.y + static_cast<float>(lineIndex) * layout.impl_->linePitch +
                      baselineOffset -
                      (shapedGlyph.yOffset + static_cast<float>(glyph.bearingTop)) * scale;
      draw(*glyph.texture,
           {x, y, static_cast<float>(glyph.width) * scale, static_cast<float>(glyph.height) * scale},
           glyph.source, tint);
    }
  }
}

}  // namespace wyrm::render2d
