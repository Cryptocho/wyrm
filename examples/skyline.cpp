#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include "cli.hpp"

namespace {

constexpr wyrm::core::Extent2D kCanvasExtent{320, 180};
constexpr wyrm::core::Extent2D kOutputExtent{960, 540};
constexpr wyrm::core::Extent2D kAtlasExtent{64, 48};
constexpr wyrm::render2d::Rect kMoonSource{0.0f, 0.0f, 48.0f, 48.0f};
constexpr wyrm::render2d::Rect kStarSource{48.0f, 0.0f, 8.0f, 8.0f};
constexpr wyrm::render2d::Rect kTwinkleSource{56.0f, 0.0f, 8.0f, 8.0f};

using Pixel = wyrm::graphics::Pixel;

struct Building final {
  int x;
  int top;
  int width;
  int height;
  Pixel fill;
  Pixel edge;
  Pixel window;
  int seed;
};

void put(std::vector<Pixel>& image, int x, int y, Pixel color) {
  if (x < 0 || y < 0 || x >= static_cast<int>(kCanvasExtent.width) || y >= static_cast<int>(kCanvasExtent.height)) {
    return;
  }
  image[static_cast<std::size_t>(y) * kCanvasExtent.width + static_cast<std::size_t>(x)] = color;
}

void fill(std::vector<Pixel>& image, int x, int y, int width, int height, Pixel color) {
  const int right = std::min(x + width, static_cast<int>(kCanvasExtent.width));
  const int bottom = std::min(y + height, static_cast<int>(kCanvasExtent.height));
  for (int py = std::max(0, y); py < bottom; ++py) {
    for (int px = std::max(0, x); px < right; ++px) {
      put(image, px, py, color);
    }
  }
}

void line(std::vector<Pixel>& image, int x0, int y0, int x1, int y1, Pixel color) {
  if (x0 == x1) {
    fill(image, x0, std::min(y0, y1), 1, std::abs(y1 - y0) + 1, color);
    return;
  }
  if (y0 == y1) {
    fill(image, std::min(x0, x1), y0, std::abs(x1 - x0) + 1, 1, color);
    return;
  }
  const int dx = std::abs(x1 - x0);
  const int sx = x0 < x1 ? 1 : -1;
  const int dy = -std::abs(y1 - y0);
  const int sy = y0 < y1 ? 1 : -1;
  int error = dx + dy;
  for (;;) {
    put(image, x0, y0, color);
    if (x0 == x1 && y0 == y1) {
      break;
    }
    const int twice = 2 * error;
    if (twice >= dy) {
      error += dy;
      x0 += sx;
    }
    if (twice <= dx) {
      error += dx;
      y0 += sy;
    }
  }
}

void building(std::vector<Pixel>& image, const Building& tower) {
  fill(image, tower.x, tower.top, tower.width, tower.height, tower.fill);
  fill(image, tower.x, tower.top, 2, tower.height, tower.edge);
  fill(image, tower.x, tower.top, tower.width, 2, tower.edge);
  if (tower.height > 20 && tower.width > 16) {
    fill(image, tower.x + tower.width / 2 - 4, tower.top - 4, 8, 4, tower.edge);
    fill(image, tower.x + tower.width / 2 - 1, tower.top - 11, 2, 7, tower.edge);
    put(image, tower.x + tower.width / 2, tower.top - 13, {245, 192, 115, 255});
  }
  for (int y = tower.top + 6; y < tower.top + tower.height - 4; y += 7) {
    for (int x = tower.x + 5; x < tower.x + tower.width - 3; x += 6) {
      const int pattern = ((x * 17 + y * 13 + tower.seed * 7) % 11 + 11) % 11;
      if (pattern < 5) {
        const Pixel light = (pattern == 0) ? Pixel{255, 202, 125, 255} : tower.window;
        fill(image, x, y, 2, 3, light);
      }
    }
  }
}

void paintSky(std::vector<Pixel>& image) {
  std::uint32_t random = 0x5a17c9e3U;
  for (int y = 0; y < static_cast<int>(kCanvasExtent.height); ++y) {
    const int horizon = std::max(0, 104 - std::abs(y - 104));
    for (int x = 0; x < static_cast<int>(kCanvasExtent.width); ++x) {
      const int noise = static_cast<int>((static_cast<std::uint32_t>(x * 41 + y * 23) % 5U)) - 2;
      const int red = 8 + horizon / 5 + noise;
      const int green = 14 + horizon * 3 / 4 + noise;
      const int blue = 39 + horizon * 2 / 3 + noise;
      put(image, x, y,
          {static_cast<std::uint8_t>(red), static_cast<std::uint8_t>(green), static_cast<std::uint8_t>(blue), 255});
    }
  }

  for (int index = 0; index < 116; ++index) {
    random = random * 1664525U + 1013904223U;
    const int x = static_cast<int>((random >> 9U) % kCanvasExtent.width);
    random = random * 1664525U + 1013904223U;
    const int y = static_cast<int>((random >> 11U) % 99U);
    const std::uint8_t brightness = static_cast<std::uint8_t>(115U + (random >> 24U) % 110U);
    const Pixel color = (index % 7 == 0) ? Pixel{brightness, 183, 186, 255} : Pixel{brightness, brightness, 220, 255};
    put(image, x, y, color);
    if (index % 13 == 0) {
      put(image, x + 1, y, color);
    }
  }

  // A shooting star behind the observatory.
  line(image, 66, 46, 102, 28, {49, 88, 116, 255});
  line(image, 66, 46, 80, 39, {106, 167, 177, 255});
  line(image, 66, 46, 69, 45, {239, 247, 217, 255});
}

void paintObservatory(std::vector<Pixel>& image, int x, int y, int radius) {
  constexpr Pixel brass{204, 131, 73, 255};
  constexpr Pixel glow{255, 221, 138, 255};
  constexpr Pixel stone{12, 35, 50, 255};
  constexpr Pixel patina{57, 131, 130, 255};
  fill(image, x - radius, y, 2 * radius, 133 - y, stone);
  for (int dy = 0; dy <= radius; ++dy) {
    const int half = static_cast<int>(std::sqrt(radius * radius - dy * dy));
    fill(image, x - half, y - dy, 2 * half + 1, 1, {21, 69, 83, 255});
    fill(image, x, y - dy, half, 1, {34, 101, 106, 255});
    for (int rib : {-half, -half / 2, half / 2, half}) {
      put(image, x + rib, y - dy, rib > 0 ? patina : stone);
    }
    put(image, x + half, y - dy, brass);
  }
  fill(image, x - radius - 2, y, 2 * radius + 5, 3, brass);
  fill(image, x - radius, y + 1, 2 * radius, 1, glow);
  line(image, x, y - radius - 10, x, y - radius, brass);
  line(image, x - 2, y - radius - 7, x + 2, y - radius - 7, glow);
  for (int i = x - radius + 3; i < x + radius - 1; i += 5) {
    fill(image, i, y + 6, 2, 7, brass);
    fill(image, i, y + 7, 2, 4, glow);
  }
  const int dial = radius / 2;
  const int cy = y + 16 + dial;
  for (int j = -dial; j <= dial; ++j) {
    for (int i = -dial; i <= dial; ++i) {
      const int r2 = i * i + j * j;
      if (r2 <= dial * dial) {
        put(image, x + i, cy + j, r2 >= (dial - 1) * (dial - 1) ? brass : glow);
      }
    }
  }
  line(image, x, cy, x + dial / 2, cy - dial / 2, stone);
  line(image, x, cy, x - dial / 2, cy - 1, stone);
}

void paintCity(std::vector<Pixel>& image) {
  constexpr Pixel farFill{14, 35, 48, 255};
  constexpr Pixel farEdge{28, 61, 71, 255};
  constexpr Pixel farWindow{89, 137, 133, 255};
  constexpr std::array<Building, 11> far{{
      {0, 111, 24, 28, farFill, farEdge, farWindow, 1},
      {25, 97, 20, 42, farFill, farEdge, farWindow, 2},
      {47, 105, 31, 34, farFill, farEdge, farWindow, 3},
      {81, 88, 18, 51, farFill, farEdge, farWindow, 4},
      {102, 103, 29, 36, farFill, farEdge, farWindow, 5},
      {133, 95, 25, 44, farFill, farEdge, farWindow, 6},
      {161, 109, 23, 30, farFill, farEdge, farWindow, 7},
      {187, 92, 26, 47, farFill, farEdge, farWindow, 8},
      {216, 101, 34, 38, farFill, farEdge, farWindow, 9},
      {253, 84, 23, 55, farFill, farEdge, farWindow, 10},
      {279, 103, 41, 36, farFill, farEdge, farWindow, 11},
  }};
  for (const Building& tower : far) {
    building(image, tower);
  }
  paintObservatory(image, 98, 64, 18);
  paintObservatory(image, 197, 86, 10);

  constexpr Pixel midFill{9, 29, 40, 255};
  constexpr Pixel midEdge{22, 53, 63, 255};
  constexpr Pixel warmWindow{227, 158, 91, 255};
  constexpr Pixel tealWindow{105, 184, 165, 255};
  constexpr std::array<Building, 10> middle{{
      {0, 120, 35, 40, midFill, midEdge, warmWindow, 12},
      {36, 128, 30, 32, midFill, midEdge, tealWindow, 13},
      {68, 113, 38, 47, midFill, midEdge, warmWindow, 14},
      {108, 123, 28, 37, midFill, midEdge, tealWindow, 15},
      {138, 116, 35, 44, midFill, midEdge, warmWindow, 16},
      {174, 127, 29, 33, midFill, midEdge, tealWindow, 17},
      {205, 110, 37, 50, midFill, midEdge, warmWindow, 18},
      {244, 121, 33, 39, midFill, midEdge, tealWindow, 19},
      {279, 113, 41, 47, midFill, midEdge, warmWindow, 20},
      {118, 100, 13, 24, farFill, farEdge, farWindow, 21},
  }};
  for (const Building& tower : middle) {
    building(image, tower);
  }

  // Broken reflections in the harbour, with the clock's light in the water.
  fill(image, 0, 158, 320, 22, {7, 25, 40, 255});
  for (int y = 158; y < 180; ++y) {
    for (int x = (y * 23) % 13; x < 320; x += 13) {
      const bool lit = std::abs(x - 98) < 8 || std::abs(x - 256) < 10;
      fill(image, x, y, 1 + (x * y) % 7, 1, lit ? Pixel{212, 146, 84, 255} : Pixel{19, 63, 78, 255});
    }
  }
  fill(image, 132, 145, 58, 35, {8, 25, 42, 255});
  fill(image, 132, 145, 58, 2, {41, 78, 83, 255});
  fill(image, 121, 148, 80, 2, {47, 73, 76, 255});
  fill(image, 126, 150, 70, 1, {236, 168, 100, 255});
  fill(image, 129, 151, 64, 2, {26, 55, 62, 255});
  line(image, 121, 148, 125, 153, {78, 112, 106, 255});
  line(image, 200, 148, 196, 153, {78, 112, 106, 255});
  for (int y = 155; y < 180; ++y) {
    for (int x = 132; x < 190; ++x) {
      const int rhythm = (x * 11 + y * 7) % 17;
      if (rhythm < 2 && y % 3 != 0) {
        const Pixel reflection = (x > 154 && x < 168) ? Pixel{189, 140, 90, 255} : Pixel{54, 107, 113, 255};
        put(image, x, y, reflection);
        if (rhythm == 0) {
          put(image, x + 1, y, reflection);
        }
      }
    }
  }

  // Foreground roofs frame the canal and add a few crisp brass-lit windows.
  fill(image, 0, 151, 13, 29, {5, 17, 27, 255});
  fill(image, 0, 149, 18, 3, {21, 47, 55, 255});
  fill(image, 18, 159, 11, 21, {6, 18, 28, 255});
  fill(image, 195, 157, 19, 23, {6, 18, 27, 255});
  fill(image, 196, 154, 18, 3, {24, 48, 55, 255});
  fill(image, 300, 151, 20, 29, {5, 16, 26, 255});
  fill(image, 296, 148, 24, 4, {23, 45, 53, 255});
  fill(image, 8, 155, 2, 4, {244, 177, 103, 255});
  fill(image, 304, 156, 2, 4, {249, 193, 119, 255});
  for (int y = 162; y < 178; y += 6) {
    put(image, 123, y, {75, 118, 114, 255});
    put(image, 199, y + 1, {75, 118, 114, 255});
  }

  // Narrow boats tied along the quay.
  for (int x : {35, 232, 269}) {
    fill(image, x, 168, 24, 2, {4, 13, 25, 255});
    fill(image, x + 2, 170, 20, 2, {4, 13, 25, 255});
    line(image, x + 9, 145, x + 9, 168, {4, 13, 25, 255});
    line(image, x + 9, 146, x + 21, 167, {12, 30, 42, 255});
    fill(image, x + 9, 146, 4, 2, {184, 92, 67, 255});
    put(image, x + 17, 167, {255, 215, 136, 255});
  }
}

std::vector<Pixel> makeSkylineCanvas() {
  std::vector<Pixel> image(static_cast<std::size_t>(kCanvasExtent.width) * kCanvasExtent.height);
  paintSky(image);
  paintCity(image);
  return image;
}

void atlasPixel(std::vector<Pixel>& atlas, int x, int y, Pixel color) {
  if (x < 0 || y < 0 || x >= static_cast<int>(kAtlasExtent.width) || y >= static_cast<int>(kAtlasExtent.height)) {
    return;
  }
  atlas[static_cast<std::size_t>(y) * kAtlasExtent.width + static_cast<std::size_t>(x)] = color;
}

std::vector<Pixel> makeSpriteAtlas() {
  std::vector<Pixel> atlas(static_cast<std::size_t>(kAtlasExtent.width) * kAtlasExtent.height);
  constexpr int moonX = 23;
  constexpr int moonY = 22;
  for (int y = 0; y < 48; ++y) {
    for (int x = 0; x < 48; ++x) {
      const int dx = x - moonX;
      const int dy = y - moonY;
      const int radiusSquared = dx * dx + dy * dy;
      if (radiusSquared <= 22 * 22) {
        const int alpha = std::max(0, 82 - static_cast<int>(std::sqrt(static_cast<double>(radiusSquared))) * 3);
        atlasPixel(atlas, x, y, {255, 177, 104, static_cast<std::uint8_t>(alpha)});
      }
      if (radiusSquared <= 9 * 9) {
        const Pixel disk = (radiusSquared < 5) ? Pixel{255, 240, 192, 255} : Pixel{248, 205, 132, 255};
        atlasPixel(atlas, x, y, disk);
      }
      const int shadowX = x - 30;
      const int shadowY = y - 15;
      if (shadowX * shadowX + shadowY * shadowY <= 8 * 8 && radiusSquared <= 9 * 9) {
        atlasPixel(atlas, x, y, {173, 111, 82, 255});
      }
    }
  }
  atlasPixel(atlas, 22, 22, {255, 248, 215, 255});
  atlasPixel(atlas, 20, 19, {255, 231, 174, 255});
  atlasPixel(atlas, 24, 24, {229, 176, 111, 255});

  constexpr Pixel star{231, 246, 248, 255};
  for (int offset = -3; offset <= 3; ++offset) {
    atlasPixel(atlas, 51, 3 + offset, star);
    atlasPixel(atlas, 51 + offset, 3, star);
  }
  atlasPixel(atlas, 51, 3, {255, 255, 232, 255});
  atlasPixel(atlas, 59, 3, {186, 224, 234, 255});
  atlasPixel(atlas, 59, 2, {186, 224, 234, 255});
  atlasPixel(atlas, 58, 3, {186, 224, 234, 255});
  atlasPixel(atlas, 60, 3, {186, 224, 234, 255});
  atlasPixel(atlas, 59, 4, {186, 224, 234, 255});
  return atlas;
}

bool closeColor(Pixel actual, Pixel expected, int tolerance = 2) {
  const auto close = [tolerance](std::uint8_t a, std::uint8_t b) {
    return std::abs(static_cast<int>(a) - static_cast<int>(b)) <= tolerance;
  };
  return close(actual.r, expected.r) && close(actual.g, expected.g) && close(actual.b, expected.b) &&
         close(actual.a, expected.a);
}

Pixel pixelAt(std::span<const Pixel> pixels, wyrm::core::Extent2D extent, std::uint32_t x, std::uint32_t y) {
  if (x >= extent.width || y >= extent.height ||
      pixels.size() != static_cast<std::size_t>(extent.width) * extent.height) {
    throw std::runtime_error("skyline self-test received an invalid render target");
  }
  return pixels[static_cast<std::size_t>(y) * extent.width + x];
}

void verifySkyline(const wyrm::graphics::Device& device, std::span<const Pixel> expectedBackground) {
  const auto extent = device.extent();
  const std::span<const Pixel> pixels = device.pixels();
  const Pixel moonCenter = pixelAt(pixels, extent, 700 + 22 * 3, 42 + 22 * 3);
  if (moonCenter.r < 235 || moonCenter.g < 210 || moonCenter.b < 155 || moonCenter.a < 250) {
    throw std::runtime_error("skyline self-test: opaque amber moon atlas sprite is missing");
  }
  const Pixel transparentMoonCorner = pixelAt(pixels, extent, 700 + 1, 42 + 1);
  const Pixel expectedCorner = expectedBackground[static_cast<std::size_t>(14) * kCanvasExtent.width + 233U];
  if (!closeColor(transparentMoonCorner, expectedCorner)) {
    throw std::runtime_error("skyline self-test: transparent moon atlas pixels did not preserve the city sky");
  }
  // Radius 14 in the atlas has alpha 40/255, over an opaque background.
  const Pixel halo = pixelAt(pixels, extent, 728, 109);
  const Pixel under = expectedBackground[36 * kCanvasExtent.width + 242];
  const auto blend = [](int a, int b) { return static_cast<std::uint8_t>((40 * a + 215 * b + 127) / 255); };
  if (!closeColor(halo, {blend(255, under.r), blend(177, under.g), blend(104, under.b), 255})) {
    throw std::runtime_error("skyline self-test: incorrect halo alpha composition");
  }
  const Pixel foreground = pixelAt(pixels, extent, 20, extent.height - 12);
  if (foreground.r > 28 || foreground.g > 42 || foreground.b > 58 || foreground.a < 250) {
    throw std::runtime_error("skyline self-test: foreground city silhouette is missing");
  }
}
void verifyTextureTransferGuard(wyrm::graphics::Device& device) {
  bool rejected = false;
  try {
    wyrm::render2d::Texture oversized(device, {8192, 8192}, std::span<const Pixel>{});
  } catch (const std::invalid_argument& error) {
    if (std::string_view(error.what()).find("120 MiB") == std::string_view::npos) {
      throw;
    }
    rejected = true;
  }
  if (!rejected) {
    throw std::runtime_error("skyline self-test: oversized texture transfer was not rejected");
  }
}

void verifyPremultipliedSpriteAlpha(wyrm::graphics::Device& device, wyrm::render2d::SpriteBatch& batch) {
  const std::array<Pixel, 1> red{{{255, 0, 0, 128}}};
  wyrm::render2d::Texture halfRed(device, {1, 1}, red);
  device.clear({0, 0, 0, 0});
  batch.begin();
  batch.draw(halfRed, {0.0f, 0.0f, 1.0f, 1.0f});
  batch.flush();

  const Pixel actual = pixelAt(device.pixels(), device.extent(), 0, 0);
  if (actual.r != 255 || actual.g != 0 || actual.b != 0 || actual.a != 128) {
    throw std::runtime_error("skyline self-test: half-alpha sprite did not preserve straight RGBA on readback");
  }
  device.clear({7, 12, 27, 255});
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const wyrm::examples::CommandLine options = wyrm::examples::parseCommandLine(argc, argv, "skyline");
    if (options.scene != "skyline") {
      throw std::invalid_argument("wyrm_skyline supports only --scene skyline");
    }

    const std::vector<Pixel> canvas = makeSkylineCanvas();
    const std::vector<Pixel> atlasBytes = makeSpriteAtlas();
    wyrm::graphics::Device device({.extent = kOutputExtent, .enableValidation = options.validation});
    wyrm::render2d::Texture city(device, kCanvasExtent, canvas);
    wyrm::render2d::Texture sprites(device, kAtlasExtent, atlasBytes);
    wyrm::render2d::SpriteBatch batch(device);
    if (options.selfTest) {
      verifyTextureTransferGuard(device);
      verifyPremultipliedSpriteAlpha(device, batch);
    }

    for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
      device.clear({7, 12, 27, 255});
      batch.begin();
      batch.draw(city, {0.0f, 0.0f, static_cast<float>(kOutputExtent.width), static_cast<float>(kOutputExtent.height)});
      batch.draw(sprites, {700.0f, 42.0f, 144.0f, 144.0f}, kMoonSource);
      batch.draw(sprites, {175.0f, 58.0f, 12.0f, 12.0f}, kStarSource, {0.75f, 0.95f, 1.0f, 0.9f});
      batch.draw(sprites, {516.0f, 121.0f, 9.0f, 9.0f}, kTwinkleSource, {0.77f, 0.93f, 0.95f, 0.82f});
      batch.draw(sprites, {858.0f, 67.0f, 15.0f, 15.0f}, kStarSource, {1.0f, 0.83f, 0.65f, 0.95f});
      batch.draw(sprites, {376.0f, 30.0f, 7.0f, 7.0f}, kTwinkleSource, {0.69f, 0.92f, 0.94f, 0.76f});
      batch.flush();
    }

    if (options.selfTest) {
      verifySkyline(device, canvas);
    }
    if (!options.screenshot.empty()) {
      device.savePng(options.screenshot);
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "wyrm_skyline: " << error.what() << '\n';
    return 1;
  }
}
