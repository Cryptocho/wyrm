#include "instrument.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace wyrm::examples {
namespace {

constexpr core::Extent2D kAtlasExtent{64, 32};
constexpr render2d::Rect kRingSource{0.0f, 0.0f, 32.0f, 32.0f};
constexpr render2d::Rect kCompassSource{32.0f, 0.0f, 16.0f, 16.0f};
constexpr render2d::Rect kStarSource{48.0f, 0.0f, 8.0f, 8.0f};
constexpr render2d::Rect kLineSource{56.0f, 3.0f, 8.0f, 1.0f};
constexpr render2d::Rect kDotSource{32.0f, 16.0f, 8.0f, 8.0f};

using Rgba = graphics::Pixel;

void pixel(std::vector<graphics::Pixel>& bytes, int x, int y, Rgba color) {
  if (x < 0 || y < 0 || x >= static_cast<int>(kAtlasExtent.width) || y >= static_cast<int>(kAtlasExtent.height)) {
    return;
  }
  bytes[static_cast<std::size_t>(y) * kAtlasExtent.width + static_cast<std::size_t>(x)] = color;
}

void drawRing(std::vector<graphics::Pixel>& bytes) {
  constexpr double center = 15.5;
  constexpr Rgba outer{239, 183, 102, 218};
  constexpr Rgba inner{119, 220, 213, 155};
  constexpr Rgba tick{255, 224, 159, 232};
  constexpr Rgba centerMark{255, 211, 128, 230};
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      const double dx = static_cast<double>(x) - center;
      const double dy = static_cast<double>(y) - center;
      const double radius = std::sqrt(dx * dx + dy * dy);
      if (std::abs(radius - 14.0) < 0.72) {
        pixel(bytes, x, y, outer);
      } else if (std::abs(radius - 10.0) < 0.65) {
        pixel(bytes, x, y, inner);
      }
    }
  }
  for (int index = 0; index < 24; ++index) {
    const double angle = static_cast<double>(index) * 3.14159265358979323846 / 12.0;
    const int innerRadius = index % 2 == 0 ? 10 : 11;
    const int outerRadius = index % 6 == 0 ? 14 : 13;
    for (int radius = innerRadius; radius <= outerRadius; ++radius) {
      const int x = static_cast<int>(std::lround(center + std::cos(angle) * radius));
      const int y = static_cast<int>(std::lround(center + std::sin(angle) * radius));
      pixel(bytes, x, y, tick);
    }
  }
  for (int offset = -3; offset <= 3; ++offset) {
    pixel(bytes, 15 + offset, 15, centerMark);
    pixel(bytes, 15, 15 + offset, centerMark);
  }
  pixel(bytes, 15, 15, {255, 244, 207, 255});
}

void drawCompass(std::vector<graphics::Pixel>& bytes) {
  constexpr Rgba blue{121, 231, 225, 205};
  constexpr Rgba gold{255, 215, 138, 225};
  for (int offset = 0; offset <= 7; ++offset) {
    pixel(bytes, 39, 8 - offset, gold);
    pixel(bytes, 39, 8 + offset, blue);
    pixel(bytes, 39 - offset, 8, blue);
    pixel(bytes, 39 + offset, 8, gold);
  }
  for (int offset = 0; offset < 4; ++offset) {
    pixel(bytes, 39 - offset, 8 - offset, gold);
    pixel(bytes, 39 + offset, 8 - offset, gold);
    pixel(bytes, 39 - offset, 8 + offset, blue);
    pixel(bytes, 39 + offset, 8 + offset, blue);
  }
  pixel(bytes, 39, 8, {255, 216, 138, 255});
}

void drawStar(std::vector<graphics::Pixel>& bytes) {
  constexpr Rgba glow{143, 225, 231, 100};
  constexpr Rgba bright{255, 224, 164, 240};
  for (int offset = -3; offset <= 3; ++offset) {
    pixel(bytes, 51, 3 + offset, glow);
    pixel(bytes, 51 + offset, 3, glow);
  }
  pixel(bytes, 51, 3, bright);
  pixel(bytes, 50, 3, bright);
  pixel(bytes, 52, 3, bright);
  pixel(bytes, 51, 2, bright);
  pixel(bytes, 51, 4, bright);
}

void drawLineAndDot(std::vector<graphics::Pixel>& bytes) {
  constexpr Rgba line{237, 190, 124, 175};
  constexpr Rgba dot{173, 229, 219, 230};
  for (int x = 0; x < 8; ++x) {
    pixel(bytes, 56 + x, 3, line);
  }
  pixel(bytes, 35, 19, dot);
  pixel(bytes, 36, 18, dot);
  pixel(bytes, 36, 19, dot);
  pixel(bytes, 36, 20, dot);
  pixel(bytes, 37, 19, dot);
}

render2d::Color ink(float alpha = 1.0f) { return {1.0f, 1.0f, 1.0f, alpha}; }

void queueHorizontalLine(render2d::SpriteBatch& batch, render2d::Texture& atlas, float x, float y, float width,
                         float alpha) {
  if (width <= 0.0f) return;
  batch.draw(atlas, {x, y, width, 1.0f}, kLineSource, ink(alpha));
}

}  // namespace

render2d::Texture makeInstrumentTexture(graphics::Device& device) {
  std::vector<graphics::Pixel> bytes(static_cast<std::size_t>(kAtlasExtent.width) * kAtlasExtent.height);
  drawRing(bytes);
  drawCompass(bytes);
  drawStar(bytes);
  drawLineAndDot(bytes);
  return render2d::Texture(device, kAtlasExtent, bytes);
}

void drawInstrumentHud(render2d::SpriteBatch& batch, render2d::Texture& atlas, core::Extent2D viewport) {
  if (viewport.empty() || viewport.width < 200 || viewport.height < 120) {
    throw std::invalid_argument("celestial HUD viewport must be at least 200 by 120 pixels");
  }
  const float width = static_cast<float>(viewport.width);
  const float height = static_cast<float>(viewport.height);
  const float center = width * 0.5f;
  const float topRingSize = std::min(32.0f, height * 0.045f);
  const float topRingX = center - topRingSize * 0.5f;
  const float topRingY = 8.0f;
  const float margin = 28.0f;
  const float topLineY = topRingY + topRingSize * 0.5f;

  queueHorizontalLine(batch, atlas, margin, topLineY, std::max(0.0f, topRingX - margin - 10.0f), 0.62f);
  queueHorizontalLine(batch, atlas, topRingX + topRingSize + 10.0f, topLineY,
                      std::max(0.0f, width - margin - topRingX - topRingSize - 10.0f), 0.62f);
  batch.draw(atlas, {topRingX, topRingY, topRingSize, topRingSize}, kRingSource, ink(0.82f));

  const float compassSize = std::min(20.0f, height * 0.03f);
  batch.draw(atlas, {margin, topLineY - compassSize * 0.5f, compassSize, compassSize}, kCompassSource, ink());
  batch.draw(atlas, {width - margin - compassSize, topLineY - compassSize * 0.5f, compassSize, compassSize},
             kCompassSource, {0.60f, 0.92f, 0.88f, 0.75f});

  const float lowerSize = std::min(80.0f, height * 0.17f);
  const float lowerY = height - lowerSize - 22.0f;
  batch.draw(atlas, {margin, lowerY, lowerSize, lowerSize}, kRingSource, {0.70f, 0.94f, 0.85f, 0.55f});
  batch.draw(atlas, {width - margin - lowerSize, lowerY, lowerSize, lowerSize}, kRingSource,
             {1.0f, 0.78f, 0.55f, 0.52f});

  const float bottomLineY = height - 28.0f;
  queueHorizontalLine(batch, atlas, margin + lowerSize + 10.0f, bottomLineY,
                      std::max(0.0f, width - 2.0f * (margin + lowerSize + 10.0f)), 0.5f);

  const std::array<std::pair<float, float>, 8> constellations{{
      {width * 0.24f, height * 0.22f},
      {width * 0.28f, height * 0.18f},
      {width * 0.32f, height * 0.24f},
      {width * 0.68f, height * 0.21f},
      {width * 0.72f, height * 0.17f},
      {width * 0.76f, height * 0.23f},
      {center - 6.0f, height - 31.0f},
      {center + 6.0f, height - 31.0f},
  }};
  for (const auto& [x, y] : constellations) {
    batch.draw(atlas, {x - 4.0f, y - 4.0f, 8.0f, 8.0f}, kStarSource, ink(0.65f));
  }
  const float topDotSize = std::min(6.0f, topRingSize * 0.2f);
  batch.draw(atlas,
             {center - topDotSize * 0.5f, topRingY + topRingSize * 0.5f - topDotSize * 0.5f, topDotSize, topDotSize},
             kDotSource, {1.0f, 0.84f, 0.62f, 0.9f});
}

}  // namespace wyrm::examples
