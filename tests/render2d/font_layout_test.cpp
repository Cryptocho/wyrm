#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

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

bool hasInk(const wyrm::core::ImageData& image) {
  for (std::size_t i = 3; i < image.rgba8.size(); i += 4) {
    if (image.rgba8[i] != 0) {
      return true;
    }
  }
  return false;
}

void parseArguments(int argc, char** argv, std::optional<std::filesystem::path>& fontPath,
                    bool& validation) {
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
      throw std::invalid_argument("usage: wyrm_font_layout_test [--validation] [--font PATH]");
    }
  }
  if (fontPath && !std::filesystem::is_regular_file(*fontPath)) {
    throw std::invalid_argument("--font must name an existing font file");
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
    parseArguments(argc, argv, fontPath, validation);

    constexpr wyrm::core::Extent2D extent{64, 40};
    wyrm::graphics::Device device(
        {.extent = extent, .enableValidation = validation, .framesInFlight = 2});
    auto font = wyrm::render2d::Font::builtin(device);

    wyrm::render2d::TextLayoutOptions options;
    options.maxWidth = 32.0f;
    options.alignment = wyrm::render2d::TextAlignment::Center;
    options.lineSpacing = 1.5f;
    const auto wrapped = font.layoutText("AB CD", options);
    require(wrapped.lineCount() == 2, "wrapped Latin text should use two lines");
    requireNear(wrapped.size().x, 32.0f, "paragraph width should include its alignment box");
    requireNear(wrapped.size().y, 20.0f, "line spacing should affect the measured bounds");
    requireNear(font.measureText("A\r\nAA").x, 16.0f,
                "legacy measurement should retain the widest explicit line");
    requireNear(font.measureText("A\r\nAA").y, 16.0f,
                "legacy measurement should retain the original line height");
    wyrm::render2d::TextLayoutOptions narrowOptions;
    narrowOptions.maxWidth = 16.0f;
    require(font.layoutText("AB CD", narrowOptions).lineCount() == 2,
            "a separator that does not fit must not become its own wrapped line");

    wyrm::core::ImageData actual{extent.width, extent.height,
                                 std::vector<std::uint8_t>(extent.width * extent.height * 4U)};
    wyrm::core::ImageData expected{extent.width, extent.height,
                                   std::vector<std::uint8_t>(extent.width * extent.height * 4U)};
    font.drawText(actual, wrapped, {32.0f, 20.0f}, {0.5f, 0.5f});
    font.drawText(expected, "AB ", {20.0f, 10.0f});
    font.drawText(expected, "CD", {24.0f, 22.0f});
    require(actual.rgba8 == expected.rgba8,
            "reusable layout drawing should match word wrapping, center alignment, and line spacing");
    require(hasInk(actual), "anchored CPU layout drawing should produce glyph pixels");

    wyrm::render2d::SpriteBatch batch(device);
    device.clear({0, 0, 0, 0});
    batch.begin();
    batch.drawText(wrapped, {32.0f, 20.0f}, {0.5f, 0.5f});
    batch.flush();
    const auto drawnPixels = device.pixels();
    require(std::any_of(drawnPixels.begin(), drawnPixels.end(),
                        [](wyrm::graphics::Pixel pixel) { return pixel.a != 0; }),
            "SpriteBatch should draw a precomputed layout");

    if (fontPath) {
      auto proportionalFont = wyrm::render2d::Font::load(device, *fontPath, 12.0f);
      constexpr std::string_view accented = "A\xCC\x81";
      if (proportionalFont.hasGlyph(U'A') && proportionalFont.hasGlyph(U'\u0301')) {
        const float clusterWidth = proportionalFont.measureText(accented).x;
        wyrm::render2d::TextLayoutOptions clusterOptions;
        clusterOptions.maxWidth = clusterWidth * 0.5f;
        const auto clusterLayout = proportionalFont.layoutText(accented, clusterOptions);
        require(clusterLayout.lineCount() == 1 && clusterLayout.size().x > clusterOptions.maxWidth,
                "a grapheme shaping cluster wider than the line must remain intact");
      }
      if (proportionalFont.hasGlyph(U'W') && proportionalFont.hasGlyph(U'i')) {
        const float wideWidth = proportionalFont.measureText("W").x;
        const float narrowWidth = proportionalFont.measureText("i").x;
        if (wideWidth > narrowWidth + 0.01f) {
          wyrm::render2d::TextLayoutOptions rightOptions;
          rightOptions.maxWidth = (wideWidth + narrowWidth) * 0.5f;
          rightOptions.alignment = wyrm::render2d::TextAlignment::Right;
          const auto rightAligned = proportionalFont.layoutText("W\ni", rightOptions);
          requireNear(rightAligned.size().x, wideWidth,
                      "an over-wide glyph should expand measured bounds");

          wyrm::core::ImageData rightActual{
              extent.width, extent.height,
              std::vector<std::uint8_t>(extent.width * extent.height * 4U)};
          wyrm::core::ImageData rightExpected{
              extent.width, extent.height,
              std::vector<std::uint8_t>(extent.width * extent.height * 4U)};
          proportionalFont.drawText(rightActual, rightAligned, {0.0f, 0.0f});
          proportionalFont.drawText(rightExpected, "W", {0.0f, 0.0f});
          proportionalFont.drawText(
              rightExpected, "i",
              {rightOptions.maxWidth - narrowWidth, proportionalFont.lineHeight()});
          require(rightActual.rgba8 == rightExpected.rgba8,
                  "other lines should align to maxWidth, not an over-wide glyph");
        }
      }

      auto cjkFont = wyrm::render2d::Font::load(device, *fontPath, 28.0f);
      constexpr std::u32string_view requiredCjkGlyphs = U"开战时全队获得护甲和攻击速度。甲乙（";
      const bool hasRequiredCjkGlyphs =
          std::all_of(requiredCjkGlyphs.begin(), requiredCjkGlyphs.end(),
                      [&cjkFont](char32_t codepoint) { return cjkFont.hasGlyph(codepoint); });
      if (hasRequiredCjkGlyphs) {
        const auto requireMatchingLayout = [&cjkFont](
                                               std::string_view text, std::string_view expected,
                                               wyrm::render2d::TextLayoutOptions layoutOptions,
                                               std::string_view message) {
          const auto actualLayout = cjkFont.layoutText(text, layoutOptions);
          const auto expectedLayout = cjkFont.layoutText(expected, layoutOptions);
          constexpr wyrm::core::Extent2D comparisonExtent{320, 100};
          wyrm::core::ImageData actualImage{
              comparisonExtent.width, comparisonExtent.height,
              std::vector<std::uint8_t>(comparisonExtent.width * comparisonExtent.height * 4U)};
          wyrm::core::ImageData expectedImage{
              comparisonExtent.width, comparisonExtent.height,
              std::vector<std::uint8_t>(comparisonExtent.width * comparisonExtent.height * 4U)};
          cjkFont.drawText(actualImage, actualLayout, {0.0f, 0.0f});
          cjkFont.drawText(expectedImage, expectedLayout, {0.0f, 0.0f});
          require(actualImage.rgba8 == expectedImage.rgba8, message);
        };

        wyrm::render2d::TextLayoutOptions hudOptions;
        hudOptions.maxWidth = 268.0f;
        hudOptions.scale = 18.0f / 28.0f;
        requireMatchingLayout("开战时全队获得护甲和攻击速度。",
                              "开战时全队获得护甲和攻击速\n度。", hudOptions,
                              "a closing ideographic full stop should stay with preceding CJK text");

        auto closingOptions = hudOptions;
        closingOptions.maxWidth = cjkFont.measureText("乙。", closingOptions.scale).x;
        requireMatchingLayout("甲乙。", "甲\n乙。", closingOptions,
                              "CJK wrapping should move text with a closing mark instead of stranding the mark");

        auto openingOptions = hudOptions;
        openingOptions.maxWidth = cjkFont.measureText("（乙", openingOptions.scale).x;
        requireMatchingLayout("甲（乙", "甲\n（乙", openingOptions,
                              "CJK wrapping should keep an opening mark with following text");

        auto narrowOptions = hudOptions;
        narrowOptions.maxWidth = cjkFont.measureText("乙", narrowOptions.scale).x;
        requireMatchingLayout("乙。", "乙\n。", narrowOptions,
                              "a column too narrow for a character and its mark should still make progress");
        require(cjkFont.layoutText("甲\n。", hudOptions).lineCount() == 2,
                "an explicit hard break must remain before CJK punctuation");
      }

      std::optional<wyrm::render2d::TextLayout> retained;
      {
        auto mixedFont = wyrm::render2d::Font::builtin(device);
        mixedFont.addFallback(*fontPath);
        if (mixedFont.hasGlyph(U'中') && mixedFont.hasGlyph(U'文')) {
          const float cjkWidth =
              std::max(mixedFont.measureText("中").x, mixedFont.measureText("文").x) + 0.1f;
          wyrm::render2d::TextLayoutOptions cjkOptions;
          cjkOptions.maxWidth = cjkWidth;
          const auto cjk = mixedFont.layoutText("中文", cjkOptions);
          require(cjk.lineCount() == 2,
                  "paragraph wrapping should allow a break between CJK shaping clusters");

          retained.emplace(mixedFont.layoutText("A中B"));
          require(retained->size().x > mixedFont.measureText("A").x,
                  "mixed-script layout should include fallback face advances");
        }
      }
      if (retained) {
        device.clear({0, 0, 0, 0});
        batch.begin();
        batch.drawText(*retained, {2.0f, 2.0f});
        batch.flush();
        const auto fallbackPixels = device.pixels();
        require(std::any_of(fallbackPixels.begin(), fallbackPixels.end(),
                            [](wyrm::graphics::Pixel pixel) { return pixel.a != 0; }),
                "a layout should retain fallback font resources after its Font is destroyed");
      }
    }

    std::cout << "Font layout checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Font layout check failed: " << error.what() << '\n';
    return 1;
  }
}
