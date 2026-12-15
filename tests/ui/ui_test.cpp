#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/ui.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using wyrm::ui::Align;
using wyrm::ui::Axis;
using wyrm::ui::ButtonStyle;
using wyrm::ui::Context;
using wyrm::ui::PanelStyle;
using wyrm::ui::TextStyle;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void declareHud(Context& ui, const wyrm::core::InputState& input, wyrm::render2d::Texture& image) {
  PanelStyle root;
  root.padding = {2.0f, 2.0f, 2.0f, 2.0f};
  root.gap = 4.0f;
  ui.begin(input, {128.0f, 128.0f}, 1.0f / 60.0f, root);

  PanelStyle clipped;
  clipped.size = {Axis::fixed(36.0f), Axis::fixed(20.0f)};
  clipped.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
  clipped.borderColor = {1.0f, 1.0f, 1.0f, 1.0f};
  clipped.clipY = true;
  ui.panel("clipped", clipped);
  wyrm::ui::ImageStyle icon;
  icon.size = {Axis::fixed(22.0f), Axis::fixed(42.0f)};
  ui.image("avatar", image, icon);
  ui.endPanel();

  PanelStyle scroll;
  scroll.size = {Axis::fixed(78.0f), Axis::fixed(26.0f)};
  scroll.padding = {2.0f, 2.0f, 2.0f, 2.0f};
  scroll.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
  scroll.borderColor = {0.2f, 0.8f, 1.0f, 1.0f};
  scroll.scrollY = true;
  scroll.background = {0.08f, 0.12f, 0.20f, 1.0f};
  ui.panel("scroll", scroll);
  ButtonStyle button;
  button.size = {Axis::grow(), Axis::fit()};
  button.padding = {2.0f, 2.0f, 2.0f, 2.0f};
  button.fontSize = 10.0f;
  ui.button("play", "Start 开始", button);
  TextStyle scrollText;
  scrollText.fontSize = 8.0f;
  ui.text("one\ntwo\nthree\nfour\nfive\nsix\nseven\neight", scrollText);
  ui.endPanel();

  PanelStyle wrapping;
  wrapping.size = {Axis::fixed(58.0f), Axis::fit()};
  wrapping.background = {0.04f, 0.18f, 0.08f, 1.0f};
  ui.panel("wrap", wrapping);
  TextStyle mixed;
  mixed.fontSize = 12.0f;
  mixed.color = {1.0f, 1.0f, 1.0f, 1.0f};
  mixed.align = Align::Start;
  ui.text("中文无空格换行：Hud / menu for Wyrm 与中文", mixed);
  ui.endPanel();

  ui.finish();
}

void compose(wyrm::graphics::Device& device, wyrm::render2d::SpriteBatch& batch, const Context& ui) {
  device.clear({0, 0, 0, 255});
  batch.begin();
  ui.render(batch);
  // UI work stays in the game's existing SpriteBatch composition.
  batch.drawRect({120.0f, 120.0f, 4.0f, 4.0f}, {0.0f, 1.0f, 0.0f, 1.0f});
  batch.flush();
}

const wyrm::graphics::Pixel& pixelAt(std::span<const wyrm::graphics::Pixel> pixels, std::uint32_t width, int x,
                                    int y) {
  return pixels[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)];
}

bool near(std::uint8_t value, int expected, int tolerance = 5) {
  return static_cast<int>(value) >= expected - tolerance && static_cast<int>(value) <= expected + tolerance;
}

void run(const std::filesystem::path& fontPath, bool validation) {
  constexpr wyrm::core::Extent2D extent{128, 128};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
  auto font = wyrm::render2d::Font::load(device, fontPath, 12.0f);
  const std::array<wyrm::graphics::Pixel, 1> imagePixels{{{220, 36, 24, 255}}};
  wyrm::render2d::Texture texture(device, {1, 1}, imagePixels);
  wyrm::render2d::SpriteBatch batch(device);
  Context ui(font);
  wyrm::core::InputState input;

  const glm::vec2 latin = font.measureText("Wyrm");
  const glm::vec2 mixed = font.measureText("Wyrm 中文");
  require(latin.x > 0.0f && mixed.x > latin.x && mixed.y > 0.0f,
          "Font measurement must shape mixed Latin and CJK UTF-8 text");

  declareHud(ui, input, texture);
  const auto clipBounds = ui.bounds("clipped");
  const auto imageBounds = ui.bounds("avatar");
  const auto scrollBounds = ui.bounds("scroll");
  const auto buttonBounds = ui.bounds("play");
  const auto wrapBounds = ui.bounds("wrap");
  require(clipBounds.found && imageBounds.found && scrollBounds.found && buttonBounds.found && wrapBounds.found,
          "Clay must return bounds for panels, buttons, and images");
  require(imageBounds.rect.height == 42.0f && clipBounds.rect.height == 20.0f,
          "Fixed sizing must preserve image and clipping-panel layout");
  require(wrapBounds.rect.height > font.lineHeight(),
          "Unspaced Chinese text must wrap into multiple measured glyph lines");

  compose(device, batch, ui);
  auto pixels = device.pixels();
  const auto iconPixel = pixelAt(pixels, extent.width, static_cast<int>(imageBounds.rect.x + 4.0f),
                                 static_cast<int>(imageBounds.rect.y + 4.0f));
  require(iconPixel.r > 190 && iconPixel.g < 80 && iconPixel.b < 65,
          "Clay IMAGE commands must draw their texture through the SpriteBatch");
  const auto borderPixel = pixelAt(pixels, extent.width, static_cast<int>(clipBounds.rect.x + clipBounds.rect.width - 1.0f),
                                   static_cast<int>(clipBounds.rect.y + 8.0f));
  require(borderPixel.r > 220 && borderPixel.g > 220 && borderPixel.b > 220,
          "Clay BORDER commands must render each panel edge");
  const int clippedGapY = static_cast<int>(clipBounds.rect.y + clipBounds.rect.height + 1.0f);
  const auto outsideClip = pixelAt(pixels, extent.width, static_cast<int>(imageBounds.rect.x + 4.0f), clippedGapY);
  require(near(outsideClip.r, 0) && near(outsideClip.g, 0) && near(outsideClip.b, 0),
          "SCISSOR commands must prevent oversized image pixels from escaping their panel");
  const auto composedPixel = pixelAt(pixels, extent.width, 121, 121);
  require(composedPixel.g > 220 && composedPixel.r < 30,
          "UI and game sprites must remain in one ordered SpriteBatch composition");

  const glm::vec2 buttonCenter{buttonBounds.rect.x + buttonBounds.rect.width * 0.5f,
                               buttonBounds.rect.y + buttonBounds.rect.height * 0.5f};
  input.setMousePosition(buttonCenter);
  input.beginStep();
  declareHud(ui, input, texture);
  require(ui.hovered("play"), "InputState framebuffer mouse coordinates must hit-test Clay buttons");

  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareHud(ui, input, texture);
  require(ui.interaction("play").pressed, "A mouse-down edge must produce a pressed button state");

  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareHud(ui, input, texture);
  require(ui.clicked("play"), "A captured press followed by release over the button must click");

  const float oldButtonY = ui.bounds("play").rect.y;
  const glm::vec2 scrollCenter{scrollBounds.rect.x + scrollBounds.rect.width * 0.5f,
                               scrollBounds.rect.y + scrollBounds.rect.height * 0.5f};
  input.setMousePosition(scrollCenter);
  input.addScroll({0.0f, -1.0f});
  input.beginStep();
  declareHud(ui, input, texture);
  require(ui.bounds("play").rect.y < oldButtonY,
          "InputState wheel deltas must scroll a Clay scroll panel in framebuffer space");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc < 2 || argc > 3) {
      throw std::invalid_argument("usage: wyrm_ui_test <font-file> [--validation]");
    }
    const bool validation = argc == 3 && std::string_view(argv[2]) == "--validation";
    if (argc == 3 && !validation) {
      throw std::invalid_argument("usage: wyrm_ui_test <font-file> [--validation]");
    }
    run(argv[1], validation);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Clay UI: " << error.what() << '\n';
    return 1;
  }
}
