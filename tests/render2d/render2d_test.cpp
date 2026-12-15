#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using wyrm::graphics::Pixel;
using wyrm::render2d::Color;
using wyrm::render2d::Rect;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

bool near(std::uint8_t actual, int expected, int tolerance = 8) {
  return std::abs(static_cast<int>(actual) - expected) <= tolerance;
}

void requireColor(Pixel actual, Pixel expected, std::string_view message, int tolerance = 8) {
  require(near(actual.r, expected.r, tolerance) && near(actual.g, expected.g, tolerance) &&
              near(actual.b, expected.b, tolerance) && near(actual.a, expected.a, tolerance),
          message);
}

Pixel pixelAt(std::span<const Pixel> pixels, wyrm::core::Extent2D extent, std::uint32_t x,
              std::uint32_t y) {
  return pixels[static_cast<std::size_t>(y) * extent.width + x];
}

bool hasChangedPixel(std::span<const Pixel> pixels, wyrm::core::Extent2D extent, Rect area,
                     Pixel background) {
  const auto left = static_cast<std::uint32_t>(std::max(0.0f, std::floor(area.x)));
  const auto top = static_cast<std::uint32_t>(std::max(0.0f, std::floor(area.y)));
  const auto right = static_cast<std::uint32_t>(std::min(static_cast<float>(extent.width),
                                                        std::ceil(area.x + area.width)));
  const auto bottom = static_cast<std::uint32_t>(std::min(static_cast<float>(extent.height),
                                                          std::ceil(area.y + area.height)));
  for (auto y = top; y < bottom; ++y) {
    for (auto x = left; x < right; ++x) {
      if (pixelAt(pixels, extent, x, y) != background) {
        return true;
      }
    }
  }
  return false;
}

using Bytes = std::vector<std::uint8_t>;

void appendU32(Bytes& bytes, std::uint32_t value) {
  bytes.push_back(static_cast<std::uint8_t>(value >> 24U));
  bytes.push_back(static_cast<std::uint8_t>(value >> 16U));
  bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
  bytes.push_back(static_cast<std::uint8_t>(value));
}

std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffU;
  for (const auto byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1U) ^ ((crc & 1U) != 0 ? 0xedb88320U : 0U);
    }
  }
  return ~crc;
}

void appendChunk(Bytes& png, std::string_view type, std::span<const std::uint8_t> data) {
  appendU32(png, static_cast<std::uint32_t>(data.size()));
  const auto crcStart = png.size();
  png.insert(png.end(), type.begin(), type.end());
  png.insert(png.end(), data.begin(), data.end());
  appendU32(png, crc32(std::span<const std::uint8_t>(png).subspan(crcStart)));
}

Bytes makePngFixture() {
  constexpr std::array<std::array<std::uint8_t, 4>, 4> texels{{
      {{255, 0, 0, 255}}, {{0, 255, 0, 255}}, {{0, 0, 255, 255}}, {{255, 255, 0, 255}},
  }};
  Bytes raw{0};
  for (std::size_t x = 0; x < 2; ++x) {
    raw.insert(raw.end(), texels[x].begin(), texels[x].end());
  }
  raw.push_back(0);
  for (std::size_t x = 2; x < 4; ++x) {
    raw.insert(raw.end(), texels[x].begin(), texels[x].end());
  }

  Bytes zlib{0x78, 0x01, 0x01};  // zlib + one final, uncompressed DEFLATE block
  const auto length = static_cast<std::uint16_t>(raw.size());
  const auto inverseLength = static_cast<std::uint16_t>(~length);
  zlib.push_back(static_cast<std::uint8_t>(length));
  zlib.push_back(static_cast<std::uint8_t>(length >> 8U));
  zlib.push_back(static_cast<std::uint8_t>(inverseLength));
  zlib.push_back(static_cast<std::uint8_t>(inverseLength >> 8U));
  zlib.insert(zlib.end(), raw.begin(), raw.end());
  std::uint32_t adlerA = 1;
  std::uint32_t adlerB = 0;
  for (const auto byte : raw) {
    adlerA = (adlerA + byte) % 65521U;
    adlerB = (adlerB + adlerA) % 65521U;
  }
  appendU32(zlib, (adlerB << 16U) | adlerA);

  Bytes png{137, 80, 78, 71, 13, 10, 26, 10};
  constexpr std::array<std::uint8_t, 13> header{{0, 0, 0, 2, 0, 0, 0, 2, 8, 6, 0, 0, 0}};
  appendChunk(png, "IHDR", header);
  appendChunk(png, "IDAT", zlib);
  appendChunk(png, "IEND", {});
  return png;
}

Bytes decodeBase64(std::string_view encoded) {
  constexpr std::string_view alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  Bytes bytes;
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char character : encoded) {
    if (character == '=') {
      break;
    }
    const auto value = alphabet.find(character);
    if (value == std::string_view::npos) {
      continue;
    }
    accumulator = (accumulator << 6U) | static_cast<std::uint32_t>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes.push_back(static_cast<std::uint8_t>(accumulator >> bits));
    }
  }
  return bytes;
}

void writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
  std::ofstream output(path, std::ios::binary);
  require(static_cast<bool>(output), "could not create inline image fixture");
  output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  require(static_cast<bool>(output), "could not write inline image fixture");
}

class TempDirectory final {
 public:
  TempDirectory() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("wyrm-render2d-" + std::to_string(nonce));
    std::filesystem::create_directories(path_);
  }
  ~TempDirectory() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }
  [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

 private:
  std::filesystem::path path_;
};

void requireNear(float actual, float expected, float tolerance, std::string_view message) {
  require(std::abs(actual - expected) <= tolerance, message);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc < 2 || argc > 3) {
      throw std::invalid_argument("usage: wyrm_render2d_test <cjk-font.ttf> [--validation]");
    }
    const std::filesystem::path fontPath = argv[1];
    require(std::filesystem::is_regular_file(fontPath), "CJK font path must name an existing font file");

    bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
    validation = true;
#endif
    if (argc == 3) {
      require(std::string_view(argv[2]) == "--validation", "expected optional --validation argument");
      validation = true;
    }

    constexpr wyrm::core::Extent2D extent{128, 128};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});

    TempDirectory temporary;
    const auto pngPath = temporary.path() / "checker.png";
    const auto jpegPath = temporary.path() / "fixture.jpg";
    const auto pngBytes = makePngFixture();
    writeBytes(pngPath, pngBytes);
    constexpr std::string_view jpegBase64 =
        "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAMCAgICAgMCAgIDAwMDBAYEBAQEBAgGBgUGCQgKCgkICQkKDA8MCgsOCw"
        "kJDRENDg8QEBEQCgwSExIQEw8QEBD/2wBDAQMDAwQDBAgEBAgQCwkLEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQ"
        "EBAQEBAQEBAQEBAQEBAQEBAQEBAQEBD/wAARCAACAAIDAREAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAw"
        "QFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkK"
        "FhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmq"
        "KjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEB"
        "AQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRob"
        "HBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOE"
        "hYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+P"
        "n6/9oADAMBAAIRAxEAPwD6r+Cvh7QL34N+A7y80PT555/DOlyyyy2yM8jtaxlmZiMkkkkk1/D/AIvYmtl/iHn2Dwc3"
        "TpU8bioxjFuMYxjXqKMYxVkopJJJJJJWR6uG4UyDNaMMfj8DRq1qqU5znShKc5yXNKUpSi3KUm25Sbbbbbdz/9k=";
    const auto jpegBytes = decodeBase64(jpegBase64);
    require(jpegBytes.size() == 740, "inline JPEG test fixture must decode completely");
    writeBytes(jpegPath, jpegBytes);

    auto nearest = wyrm::render2d::Texture::loadFromFile(
        device, pngPath, wyrm::render2d::TextureFilter::Nearest);
    auto linear = wyrm::render2d::Texture::loadFromFile(
        device, pngPath, wyrm::render2d::TextureFilter::Linear);
    auto jpeg = wyrm::render2d::Texture::loadFromFile(device, jpegPath);
    require(nearest.extent().width == 2 && nearest.extent().height == 2,
            "PNG loader must preserve its dimensions");
    require(linear.extent().width == 2 && linear.extent().height == 2,
            "linear PNG texture must preserve its dimensions");
    require(jpeg.extent().width == 2 && jpeg.extent().height == 2,
            "JPEG loader must decode the embedded fixture dimensions");

    wyrm::render2d::SpriteBatch batch(device);
    wyrm::render2d::SpriteBatch secondBatch(device);

    // Nearest sampling preserves the four texel centers; linear sampling interpolates
    // across their shared edge without pinning tests to a particular GPU's exact filter value.
    constexpr Pixel background{7, 11, 17, 255};
    device.clear(background);
    batch.begin();
    batch.draw(nearest, {0, 0, 24, 24}, {0, 0, 2, 2});
    batch.flush();
    const auto nearestReadback = device.pixels();
    const std::vector<Pixel> nearestPixels(nearestReadback.begin(), nearestReadback.end());
    requireColor(pixelAt(nearestPixels, extent, 5, 5), {255, 0, 0, 255},
                 "nearest sampling must retain the top-left texel");
    requireColor(pixelAt(nearestPixels, extent, 18, 5), {0, 255, 0, 255},
                 "nearest sampling must retain the top-right texel");
    requireColor(pixelAt(nearestPixels, extent, 5, 18), {0, 0, 255, 255},
                 "nearest sampling must retain the bottom-left texel");
    requireColor(pixelAt(nearestPixels, extent, 18, 18), {255, 255, 0, 255},
                 "nearest sampling must retain the bottom-right texel");

    device.clear(background);
    batch.begin();
    batch.draw(linear, {0, 0, 24, 24}, {0, 0, 2, 2});
    batch.flush();
    const auto linearPixels = device.pixels();
    std::size_t filterDifferences = 0;
    for (std::uint32_t y = 2; y < 22; ++y) {
      for (std::uint32_t x = 2; x < 22; ++x) {
        const auto a = pixelAt(nearestPixels, extent, x, y);
        const auto b = pixelAt(linearPixels, extent, x, y);
        const int delta = std::abs(static_cast<int>(a.r) - b.r) +
                          std::abs(static_cast<int>(a.g) - b.g) +
                          std::abs(static_cast<int>(a.b) - b.b);
        filterDifferences += delta > 30 ? 1U : 0U;
      }
    }
    require(filterDifferences > 20, "linear and nearest filters must produce observably different edge samples");

    // Camera math is tested with rotation and zoom, then the camera's position is drawn
    // at its configured screen-space origin.
    wyrm::render2d::Camera2D camera;
    camera.position = {13.0f, -7.0f};
    camera.origin = {64.0f, 48.0f};
    camera.zoom = 1.75f;
    camera.rotationRadians = 0.37f;
    const glm::vec2 worldPoint{21.5f, 4.0f};
    const auto screenPoint = camera.worldToScreen(worldPoint, extent);
    const auto roundTrip = camera.screenToWorld(screenPoint, extent);
    requireNear(roundTrip.x, worldPoint.x, 0.001f, "Camera2D screen/world X transforms must round-trip");
    requireNear(roundTrip.y, worldPoint.y, 0.001f, "Camera2D screen/world Y transforms must round-trip");
    const auto cameraCenter = camera.worldToScreen(camera.position, extent);
    requireNear(cameraCenter.x, camera.origin.x, 0.001f, "Camera2D position must map to its origin X");
    requireNear(cameraCenter.y, camera.origin.y, 0.001f, "Camera2D position must map to its origin Y");

    device.clear(background);
    batch.begin(camera);
    batch.drawRect({camera.position.x - 2.0f, camera.position.y - 2.0f, 4.0f, 4.0f},
                   {1.0f, 0.2f, 0.1f, 1.0f});
    batch.flush();
    requireColor(pixelAt(device.pixels(), extent, 64, 48), {255, 51, 26, 255},
                 "world-space draw must place the camera position at its origin", 12);

    // Pivot, rotation, and flips are exercised together. Compare arrangements rather
    // than hard-code rasterizer-specific edge coverage around the rotated quad.
    device.clear(background);
    batch.begin();
    wyrm::render2d::SpriteDraw normal;
    normal.destination = {4, 4, 24, 24};
    normal.source = {0, 0, 2, 2};
    normal.origin = {12, 12};
    batch.draw(nearest, normal);
    auto transformed = normal;
    transformed.destination = {36, 4, 24, 24};
    transformed.rotationRadians = std::numbers::pi_v<float> * 0.5f;
    transformed.flipX = true;
    transformed.flipY = true;
    batch.draw(nearest, transformed);
    batch.flush();
    const auto spritePixels = device.pixels();
    std::size_t rotatedDifferences = 0;
    for (std::uint32_t y = 4; y < 28; ++y) {
      for (std::uint32_t x = 0; x < 24; ++x) {
        if (pixelAt(spritePixels, extent, x + 36, y) != pixelAt(spritePixels, extent, x + 4, y)) {
          ++rotatedDifferences;
        }
      }
    }
    require(rotatedDifferences > 40, "pivoted rotation and flips must alter the sprite texel arrangement");
    require(hasChangedPixel(spritePixels, extent, {36, 4, 24, 24}, background),
            "pivoted rotated sprite must render");

    // Clipping is confined to its rectangle, restores after pop, and preserves edge
    // pixels. Other primitives are verified by broad occupied regions, not fragile exact edges.
    device.clear(background);
    batch.begin();
    batch.pushClipRect({16, 16, 8, 8});
    batch.drawRect({12, 12, 16, 16}, {1, 0, 0, 1});
    batch.popClipRect();
    batch.drawRect({32, 16, 8, 8}, {0, 1, 0, 1});
    batch.drawRectOutline({44, 16, 12, 12}, {1, 0, 1, 1}, 2.0f);
    batch.drawLine({60, 18}, {72, 28}, {1, 1, 0, 1}, 2.0f);
    batch.drawCircle({83, 22}, 7.0f, {0, 1, 1, 1}, 24);
    batch.drawCircleOutline({101, 22}, 7.0f, {1, 0.5f, 0, 1}, 2.0f, 24);
    batch.drawTriangle({110, 16}, {124, 16}, {117, 31}, {1, 1, 1, 1});
    batch.flush();
    const auto primitivePixels = device.pixels();
    requireColor(pixelAt(primitivePixels, extent, 23, 23), {255, 0, 0, 255},
                 "scissor must retain the final interior edge pixel");
    requireColor(pixelAt(primitivePixels, extent, 15, 20), background,
                 "scissor must clip pixels immediately left of its edge");
    requireColor(pixelAt(primitivePixels, extent, 24, 20), background,
                 "scissor must clip pixels immediately right of its edge");
    requireColor(pixelAt(primitivePixels, extent, 20, 24), background,
                 "scissor must clip pixels immediately below its edge");
    requireColor(pixelAt(primitivePixels, extent, 34, 18), {0, 255, 0, 255},
                 "popClipRect must restore unclipped drawing");
    requireColor(pixelAt(primitivePixels, extent, 83, 22), {0, 255, 255, 255},
                 "filled circle must cover its center");
    require(hasChangedPixel(primitivePixels, extent, {43, 15, 14, 14}, background),
            "rectangle outline primitive must render");
    require(hasChangedPixel(primitivePixels, extent, {59, 17, 14, 14}, background),
            "line primitive must render");
    require(hasChangedPixel(primitivePixels, extent, {94, 15, 14, 14}, background),
            "circle outline primitive must render");
    require(hasChangedPixel(primitivePixels, extent, {109, 15, 16, 18}, background),
            "triangle primitive must render");

    // Same-slot multiple flushes from separate batches, then alternate the two in-flight
    // target slots for several frames without readback or an explicit wait between flushes.
    for (int frame = 0; frame < 6; ++frame) {
      device.clear({18, 22, 26, 255});
      batch.begin();
      batch.draw(nearest, {0, 0, 12, 12}, {0, 0, 1, 1});
      batch.flush();
      secondBatch.begin();
      secondBatch.draw(nearest, {32, 0, 12, 12}, {1, 0, 1, 1});
      secondBatch.flush();
    }
    const auto alternatingPixels = device.pixels();
    requireColor(pixelAt(alternatingPixels, extent, 6, 6), {255, 0, 0, 255},
                 "first batch must survive repeated slot reuse");
    requireColor(pixelAt(alternatingPixels, extent, 38, 6), {0, 255, 0, 255},
                 "second same-slot batch must survive repeated slot reuse");

    // Both the embedded bitmap font and the FreeType/HarfBuzz path render. The second
    // identical CJK+Latin draw follows first-use atlas population and checks stable reuse.
    auto builtin = wyrm::render2d::Font::builtin(device);
    auto cjkFont = wyrm::render2d::Font::load(device, fontPath, 22.0f);
    const std::string_view english = "Wyrm";
    const std::string_view chinese = "中文";
    const std::string_view mixed = "Wyrm中文";
    require(builtin.hasGlyph(U'A') && builtin.hasGlyph(U'~') && !builtin.hasGlyph(U'中') &&
                !builtin.hasGlyph(U'\n'),
            "built-in font must report only printable ASCII glyph coverage");
    require(cjkFont.hasGlyph(U'中') && cjkFont.hasGlyph(U'文'),
            "argv CJK font must contain both tested Chinese glyphs");
    const auto englishSize = cjkFont.measureText(english);
    const auto chineseSize = cjkFont.measureText(chinese);
    const auto mixedSize = cjkFont.measureText(mixed);
    require(cjkFont.lineHeight() > 0.0f && englishSize.x > 0.0f && chineseSize.x > 0.0f &&
                mixedSize.x + 2.0f >= englishSize.x + chineseSize.x,
            "UTF-8 Latin, Chinese, and mixed-script text must have shaped pixel measurements");
    require(englishSize.y > 0.0f && chineseSize.y > 0.0f && mixedSize.y > 0.0f,
            "text measurements must include positive line height");

    const Pixel textBackground{2, 4, 8, 255};
    device.clear(textBackground);
    batch.begin();
    batch.drawText(builtin, "BUILTIN 2D", {4, 4}, 1.0f, {1, 1, 1, 1});
    batch.drawText(cjkFont, mixed, {4, 42}, 1.0f, {1, 1, 1, 1});
    batch.flush();
    const auto firstTextReadback = device.pixels();
    const std::vector<Pixel> firstTextPixels(firstTextReadback.begin(), firstTextReadback.end());
    require(hasChangedPixel(firstTextPixels, extent, {3, 3, 94, 18}, textBackground),
            "built-in bitmap font must render printable ASCII");
    require(hasChangedPixel(firstTextPixels, extent, {3, 40, 120, 32}, textBackground),
            "CJK font must render mixed Chinese and English text");

    device.clear(textBackground);
    batch.begin();
    batch.drawText(cjkFont, mixed, {4, 42}, 1.0f, {1, 1, 1, 1});
    batch.flush();
    const auto reusedTextPixels = device.pixels();
    require(hasChangedPixel(reusedTextPixels, extent, {3, 40, 120, 32}, textBackground),
            "reused atlas glyphs must still render");
    std::size_t repeatedTextDifferences = 0;
    for (std::uint32_t y = 40; y < 72; ++y) {
      for (std::uint32_t x = 3; x < 123; ++x) {
        repeatedTextDifferences += pixelAt(firstTextPixels, extent, x, y) !=
                                           pixelAt(reusedTextPixels, extent, x, y)
                                       ? 1U
                                       : 0U;
      }
    }
    require(repeatedTextDifferences == 0,
            "first-use and reused CJK atlas draws must produce identical pixels");

    return 0;
  } catch (const std::exception& error) {
    std::cerr << "2D rendering contract: " << error.what() << '\n';
    return 1;
  }
}
