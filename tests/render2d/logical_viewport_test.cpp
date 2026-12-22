#include <wyrm/render2d/logical_viewport.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void requireNear(float actual, float expected, std::string_view message) {
  if (std::abs(actual - expected) > 0.001f) {
    throw std::runtime_error(std::string(message));
  }
}

template <typename Function>
void requireThrows(Function&& function, std::string_view message) {
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(std::string(message));
}

}  // namespace

int main() {
  try {
    using wyrm::core::Extent2D;
    using wyrm::render2d::LogicalViewport;

    LogicalViewport fractional({320, 180}, {1000, 800});
    const auto content = fractional.contentRect();
    requireNear(content.x, 0.0f, "fractional viewport must be centered horizontally");
    requireNear(content.y, 118.75f, "fractional viewport must be centered vertically");
    requireNear(content.width, 1000.0f, "fractional viewport must fit framebuffer width");
    requireNear(content.height, 562.5f, "fractional viewport must preserve logical aspect ratio");
    const auto framebufferCenter = fractional.logicalToFramebuffer({160.0f, 90.0f});
    requireNear(framebufferCenter.x, 500.0f, "logical-to-framebuffer X conversion must share viewport scale");
    requireNear(framebufferCenter.y, 400.0f, "logical-to-framebuffer Y conversion must share viewport offset");
    const auto logicalCenter = fractional.framebufferToLogical(framebufferCenter);
    require(logicalCenter.has_value(), "inside pointer positions must map to logical coordinates");
    requireNear(logicalCenter->x, 160.0f, "framebuffer-to-logical X conversion must round-trip");
    requireNear(logicalCenter->y, 90.0f, "framebuffer-to-logical Y conversion must round-trip");
    require(!fractional.framebufferToLogical({500.0f, 118.0f}).has_value(),
            "letterbox bars must be reported as outside the playfield");
    require(!fractional.framebufferToLogical({1000.0f, 400.0f}).has_value(),
            "the right edge of the content rectangle must be outside");

    LogicalViewport integer({320, 180}, {1000, 800}, true);
    const auto integerContent = integer.contentRect();
    requireNear(integerContent.x, 20.0f, "integer scaling must center the fitted content horizontally");
    requireNear(integerContent.y, 130.0f, "integer scaling must center the fitted content vertically");
    requireNear(integerContent.width, 960.0f, "integer scaling must choose the largest whole scale");
    requireNear(integerContent.height, 540.0f, "integer scaling must preserve the aspect ratio");
    requireNear(integer.logicalToFramebuffer({320.0f, 180.0f}).x, 980.0f,
                "integer logical-to-framebuffer conversion must include its centered offset");

    LogicalViewport small({320, 180}, {160, 90}, true);
    requireNear(small.contentRect().width, 160.0f,
                "integer scaling must fall back to fractional fit below scale one");
    requireNear(small.contentRect().height, 90.0f,
                "fractional fallback must preserve the logical aspect ratio");

    LogicalViewport roundedOffset({300, 200}, {1000, 800});
    const auto mappedOrigin = roundedOffset.logicalToFramebuffer({0.0f, 0.0f});
    const auto originHit = roundedOffset.framebufferToLogical(mappedOrigin);
    require(originHit.has_value() && originHit->x == 0.0f && originHit->y == 0.0f,
            "a float-rounded content origin must remain a valid round-trip pointer hit");

    fractional.setFramebufferExtent({0, 800});
    const auto empty = fractional.contentRect();
    require(empty.width == 0.0f && empty.height == 0.0f,
            "zero-sized framebuffers must have no drawable content");
    require(!fractional.framebufferToLogical({0.0f, 0.0f}).has_value(),
            "zero-sized framebuffers must have no valid pointer hit");
    requireThrows([] { LogicalViewport invalid(Extent2D{0, 180}, {640, 360}); },
                  "logical playfield dimensions must be positive");

    std::cout << "Logical viewport CPU tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Logical viewport CPU tests failed: " << error.what() << '\n';
    return 1;
  }
}
