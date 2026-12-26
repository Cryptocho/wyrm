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
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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
    auto directoryName = std::filesystem::path("wyrm-render2d-" + std::to_string(nonce));
    directoryName += std::filesystem::path(u8"-图像字体");
    path_ = std::filesystem::temp_directory_path() /
            directoryName;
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

void appendUtf8(std::string& text, std::uint32_t codepoint) {
  if (codepoint <= 0x7FU) {
    text.push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7FFU) {
    text.push_back(static_cast<char>(0xC0U | (codepoint >> 6U)));
    text.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  } else if (codepoint <= 0xFFFFU) {
    text.push_back(static_cast<char>(0xE0U | (codepoint >> 12U)));
    text.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
    text.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  } else {
    text.push_back(static_cast<char>(0xF0U | (codepoint >> 18U)));
    text.push_back(static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU)));
    text.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
    text.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  }
}

}  // namespace

int main(int argc, char** argv) {
  try {
    bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
    validation = true;
#endif
    std::optional<std::filesystem::path> fontPath;
    for (int i = 1; i < argc; ++i) {
      const std::string_view argument(argv[i]);
      if (argument == "--validation") {
        validation = true;
      } else if (argument == "--font") {
        if (++i == argc || fontPath || std::string_view(argv[i]).starts_with("--")) {
          throw std::invalid_argument("--font must be provided once with a font path");
        }
        fontPath = std::filesystem::path(argv[i]);
      } else {
        throw std::invalid_argument("usage: wyrm_render2d_test [--validation] [--font PATH]");
      }
    }
    if (fontPath) {
      require(std::filesystem::is_regular_file(*fontPath), "font path must name an existing font file");
    }

    constexpr wyrm::core::Extent2D extent{128, 128};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = validation, .framesInFlight = 2});

    TempDirectory temporary;
    if (fontPath) {
      const auto unicodeFontPath = temporary.path() / u8"测试字体.otf";
      std::filesystem::copy_file(*fontPath, unicodeFontPath);
      fontPath = unicodeFontPath;
    }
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
    auto mipmappedFile = wyrm::render2d::Texture::loadFromFile(
        device, pngPath, wyrm::render2d::TextureFilter::LinearMipmap);
    auto jpeg = wyrm::render2d::Texture::loadFromFile(device, jpegPath);
    require(nearest.extent().width == 2 && nearest.extent().height == 2,
            "PNG loader must preserve its dimensions");
    require(linear.extent().width == 2 && linear.extent().height == 2,
            "linear PNG texture must preserve its dimensions");
    require(mipmappedFile.extent().width == 2 && mipmappedFile.extent().height == 2,
            "linear-mipmap PNG texture must preserve its dimensions");
    require(jpeg.extent().width == 2 && jpeg.extent().height == 2,
            "JPEG loader must decode the embedded fixture dimensions");

    wyrm::render2d::SpriteBatch batch(device);
    wyrm::render2d::SpriteBatch secondBatch(device);

    std::array<Pixel, 16> sparseTransparentTexels;
    sparseTransparentTexels.fill({0, 0, 255, 0});
    sparseTransparentTexels[0] = {255, 0, 0, 255};
    wyrm::render2d::Texture mipmapped(device, {4, 4}, sparseTransparentTexels,
                                      wyrm::render2d::TextureFilter::LinearMipmap);
    device.clear({0, 0, 0, 0});
    batch.begin();
    batch.draw(mipmapped, {0, 0, 1, 1});
    batch.flush();
    requireColor(pixelAt(device.pixels(), extent, 0, 0), {255, 0, 0, 16},
                 "mipmapped minification must average alpha and avoid transparent RGB bleed", 4);

    const std::array<Pixel, 1> updatedGreen{{{0, 255, 0, 255}}};
    mipmapped.updateRegion({0, 0}, {1, 1}, updatedGreen);
    device.clear({0, 0, 0, 0});
    batch.begin();
    batch.draw(mipmapped, {0, 0, 1, 1});
    batch.flush();
    requireColor(pixelAt(device.pixels(), extent, 0, 0), {0, 255, 0, 16},
                 "partial updates must refresh mip levels to the new straight-alpha color", 4);

    std::array<Pixel, 15> oddMipTexels;
    oddMipTexels.fill({13, 71, 209, 255});
    wyrm::render2d::Texture oddMipmapped(device, {3, 5}, oddMipTexels,
                                         wyrm::render2d::TextureFilter::LinearMipmap);
    device.clear({0, 0, 0, 0});
    batch.begin();
    batch.draw(oddMipmapped, {0, 0, 1, 1});
    batch.flush();
    requireColor(pixelAt(device.pixels(), extent, 0, 0), {13, 71, 209, 255},
                 "odd-sized mip chains must retain their image color through minification");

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

    // Thick borders can consume the full short side. Their overlapping strips
    // must still blend the requested tint only once.
    device.clear({0, 0, 0, 255});
    batch.begin();
    batch.drawRectOutline({2, 64, 60, 20}, {1, 0, 0, 0.5f}, 15.0f);
    batch.drawRectOutline({68, 2, 20, 60}, {0, 1, 0, 0.5f}, 15.0f);
    batch.flush();
    const auto thickOutlinePixels = device.pixels();
    requireColor(pixelAt(thickOutlinePixels, extent, 32, 74), {128, 0, 0, 255},
                 "a wide thick outline must blend its overlapping horizontal strips once", 6);
    requireColor(pixelAt(thickOutlinePixels, extent, 78, 32), {0, 128, 0, 255},
                 "a tall thick outline must blend its overlapping vertical strips once", 6);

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

    // The embedded ASCII face is always available, including fontless test runs.
    auto builtin = wyrm::render2d::Font::builtin(device);
    require(builtin.hasGlyph(U'A') && builtin.hasGlyph(U'~') && !builtin.hasGlyph(U'中') &&
                !builtin.hasGlyph(U'\n'),
            "built-in font must report only printable ASCII glyph coverage");

    wyrm::core::ImageData cpuTextImage;
    cpuTextImage.width = 24;
    cpuTextImage.height = 32;
    cpuTextImage.rgba8.resize(static_cast<std::size_t>(cpuTextImage.width) * cpuTextImage.height * 4U);
    for (std::size_t i = 0; i < cpuTextImage.rgba8.size(); i += 4) {
      cpuTextImage.rgba8[i] = 0;
      cpuTextImage.rgba8[i + 1U] = 0;
      cpuTextImage.rgba8[i + 2U] = 255;
      cpuTextImage.rgba8[i + 3U] = 128;
    }
    builtin.drawText(cpuTextImage, "A\r\nA", {16, 16}, {1, 0, 0, 0.5f});
    const auto cpuPixel = [&cpuTextImage](std::uint32_t x, std::uint32_t y) {
      const std::size_t offset = (static_cast<std::size_t>(y) * cpuTextImage.width + x) * 4U;
      return std::array<std::uint8_t, 4>{cpuTextImage.rgba8[offset], cpuTextImage.rgba8[offset + 1U],
                                         cpuTextImage.rgba8[offset + 2U], cpuTextImage.rgba8[offset + 3U]};
    };
    const auto compositedGlyph = cpuPixel(18, 16);
    require(near(compositedGlyph[0], 170, 1) && compositedGlyph[1] == 0 &&
                near(compositedGlyph[2], 85, 1) && near(compositedGlyph[3], 192, 1),
            "CPU text drawing must composite straight-alpha glyph coverage over existing RGBA pixels");
    require(cpuPixel(16, 16) == std::array<std::uint8_t, 4>{0, 0, 255, 128},
            "CPU text drawing must leave transparent glyph texels unchanged");
    require(cpuPixel(18, 24)[0] > 0,
            "CPU text drawing must preserve multiline layout and CRLF handling");

    wyrm::core::ImageData clippedTextImage{4, 8, std::vector<std::uint8_t>(4U * 8U * 4U, 0)};
    builtin.drawText(clippedTextImage, "A", {-4, 0}, {0, 1, 0, 1});
    const std::size_t clippedPixelOffset = (3U * clippedTextImage.width) * 4U;
    const std::size_t clippedBlankPixelOffset = clippedTextImage.width * 4U + 3U;
    require(clippedTextImage.rgba8[clippedPixelOffset + 1U] == 255 &&
                clippedTextImage.rgba8[clippedPixelOffset + 3U] == 255 &&
                clippedTextImage.rgba8[clippedBlankPixelOffset] == 0,
            "CPU text drawing must clip glyphs to image bounds");

    wyrm::core::ImageData malformedTextImage{2, 2, std::vector<std::uint8_t>(15)};
    bool malformedImageRejected = false;
    try {
      builtin.drawText(malformedTextImage, "A", {0, 0}, {1, 1, 1, 1});
    } catch (const std::invalid_argument&) {
      malformedImageRejected = true;
    }
    require(malformedImageRejected, "CPU text drawing must reject malformed RGBA8 image buffers");

    const std::array<std::pair<std::string, std::string>, 4> truncatedUtf8{{
        {std::string("\xC2", 1), std::string("\xEF\xBF\xBD", 3)},
        {std::string("\xE2\x82", 2), std::string("\xEF\xBF\xBD", 3)},
        {std::string("\xF0\x9F\x92", 3), std::string("\xEF\xBF\xBD", 3)},
        {std::string("\xE4\xB8" "A", 3), std::string("\xEF\xBF\xBD" "A", 4)},
    }};
    for (const auto& [truncated, replacements] : truncatedUtf8) {
      const auto truncatedSize = builtin.measureText(truncated);
      const auto replacementSize = builtin.measureText(replacements);
      requireNear(truncatedSize.x, replacementSize.x, 0.001f,
                  "truncated UTF-8 at EOF must shape as one U+FFFD per incomplete sequence");
      requireNear(truncatedSize.y, replacementSize.y, 0.001f,
                  "truncated UTF-8 must preserve the replacement text line height");
    }
    const Pixel textBackground{2, 4, 8, 255};
    device.clear(textBackground);
    batch.begin();
    batch.drawText(builtin, "BUILTIN 2D", {4, 4}, 1.0f, {1, 1, 1, 1});
    batch.flush();
    const auto builtinPixels = device.pixels();
    require(hasChangedPixel(builtinPixels, extent, {3, 3, 94, 18}, textBackground),
            "built-in bitmap font must render printable ASCII");

    const std::string asciiWithZeroWidthSpace = std::string("A") + "\xE2\x80\x8B";
    requireNear(builtin.measureText(asciiWithZeroWidthSpace).x, builtin.measureText("A").x, 0.001f,
                "a zero-width format control must not add a built-in replacement glyph or advance");
    device.clear(textBackground);
    batch.begin();
    batch.drawText(builtin, "A", {4, 42}, 1.0f, {1, 1, 1, 1});
    batch.flush();
    const auto asciiPixels = device.pixels();
    const std::vector<Pixel> asciiFrame(asciiPixels.begin(), asciiPixels.end());
    device.clear(textBackground);
    batch.begin();
    batch.drawText(builtin, asciiWithZeroWidthSpace, {4, 42}, 1.0f, {1, 1, 1, 1});
    batch.flush();
    const auto formatPixels = device.pixels();
    std::size_t formatControlDifferences = 0;
    for (std::size_t i = 0; i < formatPixels.size(); ++i) {
      formatControlDifferences += asciiFrame[i] != formatPixels[i] ? 1U : 0U;
    }
    require(formatControlDifferences == 0,
            "a zero-width format control must not draw a visible built-in replacement glyph");

    if (fontPath) {
      auto builtinWithCjkFallback = wyrm::render2d::Font::builtin(device);
      require(!builtinWithCjkFallback.hasGlyph(U'中'),
              "the built-in face must not claim a CJK glyph before fallback is added");
      builtinWithCjkFallback.addFallback(*fontPath);
      if (builtinWithCjkFallback.hasGlyph(U'中') && builtinWithCjkFallback.hasGlyph(U'文')) {
        auto builtinWithoutFallback = wyrm::render2d::Font::builtin(device);
        device.clear(textBackground);
        batch.begin();
        batch.drawText(builtinWithoutFallback, "中", {4, 42}, 1.0f, {1, 1, 1, 1});
        batch.flush();
        const auto missingGlyphPixels = device.pixels();
        const std::vector<Pixel> missingGlyphFrame(missingGlyphPixels.begin(), missingGlyphPixels.end());

        device.clear(textBackground);
        batch.begin();
        batch.drawText(builtinWithCjkFallback, "中", {4, 42}, 1.0f, {1, 1, 1, 1});
        batch.flush();
        const auto fallbackGlyphPixels = device.pixels();
        std::size_t fallbackGlyphDifferences = 0;
        for (std::uint32_t y = 40; y < 54; ++y) {
          for (std::uint32_t x = 2; x < 22; ++x) {
            fallbackGlyphDifferences += pixelAt(missingGlyphFrame, extent, x, y) !=
                                                pixelAt(fallbackGlyphPixels, extent, x, y)
                                            ? 1U
                                            : 0U;
          }
        }
        require(fallbackGlyphDifferences > 0,
                "a CJK fallback face must render its glyph instead of the built-in missing-glyph marker");
        const auto mixedFallbackSize = builtinWithCjkFallback.measureText("A中");
        require(mixedFallbackSize.x > 0.0f && mixedFallbackSize.y > 0.0f,
                "mixed built-in and CJK fallback text must have consistent shaped measurements");
        const std::string mixedWithZeroWidthSpace = std::string("A") + "\xE2\x80\x8B" + "中";
        requireNear(builtinWithCjkFallback.measureText(mixedWithZeroWidthSpace).x,
                    mixedFallbackSize.x, 0.001f,
                    "a format control must not merge adjacent primary and CJK fallback clusters");
      }

      // CJK coverage is conditional because configured fallback faces may only support
      // Latin; texture, primitive, and embedded-font coverage above needs no font file.
      auto freetypeFont = wyrm::render2d::Font::load(device, *fontPath, 22.0f);
      const std::string_view english = "Wyrm";
      const std::string_view chinese = "中文";
      const std::string_view mixed = "Wyrm中文";
      const auto englishSize = freetypeFont.measureText(english);
      require(freetypeFont.lineHeight() > 0.0f && englishSize.x > 0.0f && englishSize.y > 0.0f,
              "FreeType text must have shaped pixel measurements and positive line height");

      device.clear(textBackground);
      batch.begin();
      batch.drawText(freetypeFont, english, {4, 42}, 1.0f, {1, 1, 1, 1});
      batch.flush();
      require(hasChangedPixel(device.pixels(), extent, {3, 40, 120, 32}, textBackground),
              "FreeType font must render printable Latin text");

      const bool hasChinese = freetypeFont.hasGlyph(U'中') && freetypeFont.hasGlyph(U'文');
      if (hasChinese) {
        const auto chineseSize = freetypeFont.measureText(chinese);
        const auto mixedSize = freetypeFont.measureText(mixed);
        require(chineseSize.x > 0.0f && mixedSize.x + 2.0f >= englishSize.x + chineseSize.x,
                "UTF-8 Latin, Chinese, and mixed-script text must have shaped pixel measurements");
        require(chineseSize.y > 0.0f && mixedSize.y > 0.0f,
                "Chinese text measurements must include positive line height");

        device.clear(textBackground);
        batch.begin();
        batch.drawText(freetypeFont, mixed, {4, 42}, 1.0f, {1, 1, 1, 1});
        batch.flush();
        const auto firstTextReadback = device.pixels();
        const std::vector<Pixel> firstTextPixels(firstTextReadback.begin(), firstTextReadback.end());
        require(hasChangedPixel(firstTextPixels, extent, {3, 40, 120, 32}, textBackground),
                "Chinese and English glyph coverage must render when present");

        device.clear(textBackground);
        batch.begin();
        batch.drawText(freetypeFont, mixed, {4, 42}, 1.0f, {1, 1, 1, 1});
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
      }

      wyrm::render2d::Font stressFont = wyrm::render2d::Font::load(device, *fontPath, 24.0f);
      std::vector<std::string> smallGlyphCalls;
      for (std::uint32_t codepoint = 0x4E00; codepoint <= 0x9FFF && smallGlyphCalls.size() < 70; ++codepoint) {
        if (stressFont.hasGlyph(static_cast<char32_t>(codepoint))) {
          std::string glyph;
          appendUtf8(glyph, codepoint);
          smallGlyphCalls.push_back(std::move(glyph));
        }
      }
      if (smallGlyphCalls.size() < 70) {
        smallGlyphCalls.clear();
        for (std::uint32_t codepoint = 33; codepoint <= 126 && smallGlyphCalls.size() < 70; ++codepoint) {
          if (stressFont.hasGlyph(static_cast<char32_t>(codepoint))) {
            smallGlyphCalls.emplace_back(1, static_cast<char>(codepoint));
          }
        }
      }
      require(smallGlyphCalls.size() > 64, "stress face must provide at least 65 distinct glyphs");
      std::string longText;
      for (const std::string& glyph : smallGlyphCalls) {
        longText += glyph;
      }
      wyrm::render2d::Font smallCallFont = wyrm::render2d::Font::load(device, *fontPath, 24.0f);

      device.clear(textBackground);
      batch.begin();
      batch.drawText(stressFont, longText, {-1000, 4}, 0.4f, {1, 1, 1, 1});
      for (std::size_t i = 0; i < smallGlyphCalls.size(); ++i) {
        const float x = 4.0f + static_cast<float>(i % 8U) * 15.0f;
        const float y = 4.0f + static_cast<float>(i / 8U) * 13.0f;
        batch.drawText(smallCallFont, smallGlyphCalls[i], {x, y}, 0.4f, {1, 1, 1, 1});
      }
      batch.flush();
      require(hasChangedPixel(device.pixels(), extent, {4, 4, 120, 118}, textBackground),
              "one long text and many small drawText calls must render over 64 new glyphs in one batch");

      std::string rtlText;
      for (std::uint32_t codepoint = 0x05D0; codepoint <= 0x05EA && rtlText.size() < 8; ++codepoint) {
        if (freetypeFont.hasGlyph(static_cast<char32_t>(codepoint))) {
          appendUtf8(rtlText, codepoint);
        }
      }
      if (rtlText.size() >= 8) {
        const float rtlWidth = freetypeFont.measureText(rtlText, 0.6f).x;
        require(rtlWidth > 0.0f, "covered Hebrew text must have a measurable RTL run");
        device.clear(textBackground);
        batch.begin();
        batch.drawText(freetypeFont, rtlText, {4, 100}, 0.6f, {1, 1, 1, 1});
        batch.flush();
        const Rect leftRun{4, 96, std::max(1.0f, rtlWidth * 0.35f), 30};
        require(hasChangedPixel(device.pixels(), extent, leftRun, textBackground),
                "RTL HarfBuzz glyphs must start near the measured run's left edge");
      }
    }

    batch.begin();
    batch.drawRect({4, 4, 12, 12}, {1, 1, 1, 1});
    device.resize({extent.width - 1U, extent.height});
    bool resizeRejected = false;
    try {
      batch.flush();
    } catch (const std::logic_error&) {
      resizeRejected = true;
    }
    require(resizeRejected, "SpriteBatch must reject a Device resize while recording a batch");

    return 0;
  } catch (const std::exception& error) {
    std::cerr << "2D rendering contract: " << error.what() << '\n';
    return 1;
  }
}
