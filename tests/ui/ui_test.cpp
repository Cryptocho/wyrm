#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/ui.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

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

void declareHud(Context& ui, const wyrm::core::InputState& input, wyrm::render2d::Texture& image, bool hasCjkFont) {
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
  ui.button("play", hasCjkFont ? "Start 开始" : "Start", button);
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
  ui.text(hasCjkFont ? "中文无空格换行：Hud / menu for Wyrm 与中文" : "ASCII text wrapping", mixed);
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

void declareButtons(Context& ui, const wyrm::core::InputState& input, ButtonStyle style) {
  PanelStyle root;
  root.gap = 0.0f;
  ui.begin(input, {128.0f, 128.0f}, 1.0f / 60.0f, root);
  style.size = {Axis::fixed(36.0f), Axis::fixed(22.0f)};
  style.padding = {};
  ui.button("first", "", style);
  ui.button("second", "", style);
  ui.finish();
}

void renderPixels(wyrm::graphics::Device& device, wyrm::render2d::SpriteBatch& batch, const Context& ui) {
  device.clear({0, 0, 0, 255});
  batch.begin();
  ui.render(batch);
  batch.flush();
}

void runInteractionChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                          wyrm::render2d::SpriteBatch& batch) {
  Context ui(font);
  wyrm::core::InputState input;
  input.setMousePosition({100.0f, 100.0f});
  input.beginStep();
  ButtonStyle style;
  style.background = {0.0f, 0.0f, 0.0f, 0.0f};
  style.hoverBackground = {0.0f, 1.0f, 0.0f, 1.0f};
  style.pressedBackground = {0.0f, 0.0f, 1.0f, 1.0f};
  declareButtons(ui, input, style);

  const auto first = ui.bounds("first").rect;
  const auto second = ui.bounds("second").rect;
  const glm::vec2 firstCenter{first.x + first.width * 0.5f, first.y + first.height * 0.5f};
  const glm::vec2 secondCenter{second.x + second.width * 0.5f, second.y + second.height * 0.5f};
  input.setMousePosition(firstCenter);
  input.beginStep();
  declareButtons(ui, input, style);
  renderPixels(device, batch, ui);
  auto pixels = device.pixels();
  const auto hoveredPixel = pixelAt(pixels, 128, static_cast<int>(firstCenter.x), static_cast<int>(firstCenter.y));
  require(hoveredPixel.g > 220 && hoveredPixel.r < 30 && hoveredPixel.b < 30,
          "The button hover color must match the current hover interaction");

  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareButtons(ui, input, style);
  require(ui.interaction("first").pressed && ui.capturesPointer(),
          "A button press must expose its state and capture the pointer");
  renderPixels(device, batch, ui);
  pixels = device.pixels();
  const auto pressedPixel = pixelAt(pixels, 128, static_cast<int>(firstCenter.x), static_cast<int>(firstCenter.y));
  require(pressedPixel.b > 220 && pressedPixel.r < 30 && pressedPixel.g < 30,
          "The pressed button color must match its captured interaction");

  input.setMousePosition(secondCenter);
  input.beginStep();
  declareButtons(ui, input, style);
  require(ui.interaction("first").pressed && !ui.interaction("first").hovered && ui.hovered("second") &&
              ui.capturesPointer(),
          "Dragging must preserve capture while updating hover on the new target");
  renderPixels(device, batch, ui);
  pixels = device.pixels();
  const auto draggedFirstPixel = pixelAt(pixels, 128, static_cast<int>(firstCenter.x), static_cast<int>(firstCenter.y));
  const auto draggedSecondPixel = pixelAt(pixels, 128, static_cast<int>(secondCenter.x), static_cast<int>(secondCenter.y));
  require(draggedFirstPixel.b > 220 && draggedSecondPixel.g > 220,
          "Drag rendering must show pressed capture and hover on their respective buttons");

  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareButtons(ui, input, style);
  require(!ui.clicked("first") && !ui.clicked("second") && ui.interaction("second").pressed,
          "A release/repress in one step must not click the new target using the old capture");
  renderPixels(device, batch, ui);
  pixels = device.pixels();
  const auto sameStepPixel = pixelAt(pixels, 128, static_cast<int>(secondCenter.x), static_cast<int>(secondCenter.y));
  require(sameStepPixel.b > 220, "A same-step re-press must use the pressed color of the new capture");

  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareButtons(ui, input, style);
  require(ui.clicked("second") && !ui.clicked("first") && ui.capturesPointer(),
          "The new capture must click only its own target when released");

  input.beginStep();
  declareButtons(ui, input, style);
  require(!ui.capturesPointer(), "Pointer capture must end after the release step");

  input.setMousePosition(firstCenter);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareButtons(ui, input, style);
  require(ui.capturesPointer(), "A pressed UI control must capture the pointer");
  input.cancel();
  input.beginStep();
  declareButtons(ui, input, style);
  require(!ui.capturesPointer() && !ui.clicked("first") && !ui.clicked("second"),
          "Input cancellation must abandon pointer capture without clicking");
}

void declareTextField(Context& ui, const wyrm::core::InputState& input, std::string& value, float width = 112.0f) {
  ui.begin(input, {128.0f, 48.0f});
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(width), Axis::fixed(28.0f)};
  ui.textField("name", value, style);
  ui.finish();
}

void declareScrollableTextField(Context& ui, const wyrm::core::InputState& input, std::string& value) {
  ui.begin(input, {128.0f, 64.0f});
  PanelStyle scroll;
  scroll.size = {Axis::fixed(80.0f), Axis::fixed(28.0f)};
  scroll.scrollY = true;
  ui.panel("scroll", scroll);
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(80.0f), Axis::fixed(24.0f)};
  style.padding = {4.0f, 4.0f, 4.0f, 4.0f};
  style.fontSize = 8.0f;
  ui.textField("scroll-field", value, style);
  PanelStyle content;
  content.size = {Axis::fixed(80.0f), Axis::fixed(48.0f)};
  ui.panel("content", content);
  ui.endPanel();
  ui.endPanel();
  ui.finish();
}

void runTextFieldChecks(wyrm::render2d::Font& font) {
  {
    Context anonymousUi(font);
    wyrm::core::InputState anonymousInput;
    anonymousInput.setMousePosition({20.0f, 14.0f});
    anonymousInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    anonymousInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    anonymousInput.beginStep();
    std::string anonymousValue;
    anonymousUi.begin(anonymousInput, {128.0f, 48.0f});
    wyrm::ui::TextFieldStyle style;
    style.size = {Axis::fixed(112.0f), Axis::fixed(28.0f)};
    anonymousUi.textField("", anonymousValue, style);
    anonymousUi.finish();
    require(!anonymousUi.capturesKeyboard() && anonymousValue.empty(),
            "An anonymous field must not acquire focus through an empty id");
  }

  Context ui(font);
  wyrm::core::InputState input;
  std::string value = "A中文";
  int clipboardReads = 0;
  ui.setClipboardReader([&clipboardReads] {
    ++clipboardReads;
    return std::string("粘贴\ntext");
  });

  input.beginStep();
  declareTextField(ui, input, value);
  const auto field = ui.bounds("name").rect;
  input.setMousePosition({field.x + field.width * 0.5f, field.y + field.height * 0.5f});
  input.beginStep();
  declareTextField(ui, input, value);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.hovered("name") && ui.interaction("name").clicked && ui.interaction("name").focused &&
              ui.capturesPointer() && ui.capturesKeyboard(),
          "A same-step press and release must click, focus, and capture a text field");
  input.pushText("界");
  input.beginStep();
  declareTextField(ui, input, value);
  require(value == "A中文界", "A focused field must append UTF-8 text input");

  input.setKey(wyrm::core::Key::Backspace, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(value == "A中文", "Backspace must remove one UTF-8 codepoint, not one byte");
  input.setKey(wyrm::core::Key::Backspace, false);
  input.setKey(wyrm::core::Key::LeftControl, true);
  input.setKey(wyrm::core::Key::V, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(value == "A中文粘贴text" && clipboardReads == 1,
          "Ctrl+V must read the opt-in clipboard and keep pasted text on one line");

  input.setKey(wyrm::core::Key::LeftControl, false);
  input.setKey(wyrm::core::Key::V, false);
  input.beginStep();
  declareTextField(ui, input, value);
  ui.setClipboardReader({});
  input.setKey(wyrm::core::Key::LeftControl, true);
  input.setKey(wyrm::core::Key::V, true);
  input.pushText("中");
  input.beginStep();
  declareTextField(ui, input, value);
  require(value == "A中文粘贴text中" && clipboardReads == 1,
          "Ctrl+V must not discard committed text input when no clipboard reader is configured");

  input.setKey(wyrm::core::Key::LeftControl, false);
  input.setKey(wyrm::core::Key::V, false);
  input.setKey(wyrm::core::Key::Enter, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.interaction("name").submitted && ui.capturesKeyboard() &&
              !ui.interaction("name").focused,
          "Enter must commit the value while retaining keyboard capture for that step");

  input.setKey(wyrm::core::Key::Enter, false);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextField(ui, input, value);
  input.pushText("x");
  input.beginStep();
  declareTextField(ui, input, value);
  input.setKey(wyrm::core::Key::Escape, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(value == "A中文粘贴text中" && ui.capturesKeyboard() && !ui.interaction("name").focused,
          "Escape must restore the original field value and capture keyboard input for its cancel step");

  input.setKey(wyrm::core::Key::Escape, false);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.capturesKeyboard(), "A focused field must continue to capture the keyboard");
  input.cancel();
  input.beginStep();
  declareTextField(ui, input, value);
  require(!ui.capturesKeyboard() && !ui.interaction("name").focused && !ui.capturesPointer(),
          "Input cancellation must clear keyboard focus and pointer capture");
  input.cancel();
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.interaction("name").focused && ui.capturesKeyboard() && ui.capturesPointer(),
          "A fresh press after cancellation must establish new UI capture");

  Context scrollUi(font);
  wyrm::core::InputState scrollInput;
  scrollInput.setMousePosition({10.0f, 10.0f});
  scrollInput.beginStep();
  std::string scrollValue = "field";
  declareScrollableTextField(scrollUi, scrollInput, scrollValue);
  const float initialFieldY = scrollUi.bounds("scroll-field").rect.y;
  scrollInput.addScroll({0.0f, -1.0f});
  scrollInput.beginStep();
  declareScrollableTextField(scrollUi, scrollInput, scrollValue);
  require(scrollUi.bounds("scroll-field").rect.y < initialFieldY,
          "A text field must not swallow vertical wheel input from its scrollable parent");
}

void runPreeditChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                      wyrm::render2d::SpriteBatch& batch) {
  Context ui(font);
  wyrm::core::InputState input;
  std::string value;
  input.setMousePosition({56.0f, 14.0f});
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextField(ui, input, value);
  const auto field = ui.bounds("name").rect;
  const auto emptyCaret = ui.textInputArea();
  require(emptyCaret.has_value() && std::abs(emptyCaret->x - (field.x + 8.0f)) < 0.5f &&
              emptyCaret->height > 0.0f,
          "A focused empty field must expose its caret rectangle to the platform");
  renderPixels(device, batch, ui);
  const auto emptyPixels = device.pixels();
  const std::vector<wyrm::graphics::Pixel> beforePreedit(emptyPixels.begin(), emptyPixels.end());

  input.setPreedit(U"かな", 1);
  input.beginStep();
  declareTextField(ui, input, value);
  const auto compositionCaret = ui.textInputArea();
  const float scale = 16.0f / std::max(font.lineHeight(), 1.0f);
  const float expectedCaretX = field.x + 8.0f + font.measureText("か", scale).x;
  require(value.empty() && compositionCaret.has_value() &&
              std::abs(compositionCaret->x - expectedCaretX) < 0.5f,
          "IME preedit must remain a preview and place the caret at its UTF-8 boundary");
  renderPixels(device, batch, ui);
  const auto preeditPixels = device.pixels();
  require(beforePreedit != std::vector<wyrm::graphics::Pixel>(preeditPixels.begin(), preeditPixels.end()),
          "Focused fields must visibly render IME preedit text");

  input.setKey(wyrm::core::Key::Backspace, true);
  input.setKey(wyrm::core::Key::Enter, true);
  input.setKey(wyrm::core::Key::Escape, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(value.empty() && !ui.interaction("name").submitted && ui.interaction("name").focused,
          "Backspace, Enter, and Escape must be suppressed during composition");

  input.setKey(wyrm::core::Key::Backspace, false);
  input.setKey(wyrm::core::Key::Escape, false);
  input.setKey(wyrm::core::Key::Enter, false);
  input.setKey(wyrm::core::Key::Enter, true);
  input.setPreedit(U"", 0);
  input.pushText("かな");
  input.beginStep();
  declareTextField(ui, input, value);
  const float committedCaretX = field.x + 8.0f + font.measureText("かな", scale).x;
  require(value == "かな" && !ui.interaction("name").submitted && ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->x - committedCaretX) < 0.5f,
          "Composition commit text must apply once without treating the ending-step Enter as submit");

  input.setKey(wyrm::core::Key::Enter, false);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setKey(wyrm::core::Key::Enter, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.interaction("name").submitted && !ui.textInputArea().has_value(),
          "Enter after composition has ended must submit and clear the platform caret area");

  input.setKey(wyrm::core::Key::Enter, false);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setPreedit(U"仮", 1);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.textInputArea().has_value(), "A new composition must restore the text input area");
  input.cancel();
  input.beginStep();
  declareTextField(ui, input, value);
  require(!ui.capturesKeyboard() && !ui.textInputArea().has_value(),
          "Input cancellation must clear the IME preview and text input area");
}

void runFieldOverflowCheck(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                           wyrm::render2d::SpriteBatch& batch) {
  constexpr float fieldWidth = 44.0f;
  constexpr float availableWidth = fieldWidth - 16.0f;
  const float scale = 16.0f / std::max(font.lineHeight(), 1.0f);
  std::string emptyValue;
  wyrm::core::InputState emptyInput;
  emptyInput.setMousePosition({fieldWidth * 0.5f, 14.0f});
  emptyInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  emptyInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  emptyInput.beginStep();
  Context emptyUi(font);
  declareTextField(emptyUi, emptyInput, emptyValue, fieldWidth);
  const auto emptyBounds = emptyUi.bounds("name");
  require(emptyBounds.found && emptyBounds.rect.width > 0.0f && emptyBounds.rect.height > 0.0f &&
              emptyUi.interaction("name").clicked,
          "An empty text field must still have visible bounds and accept a click");
  renderPixels(device, batch, emptyUi);
  const auto emptyPixel = pixelAt(device.pixels(), 128, 1, 1);
  require(emptyPixel.r > 0 && emptyPixel.g > 0 && emptyPixel.b > 0,
          "An empty text field must still render its visible background");

  std::string longValue = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  std::string visibleSuffix = longValue;
  while (!visibleSuffix.empty() &&
         font.measureText(visibleSuffix + "|", scale).x > availableWidth) {
    visibleSuffix.erase(0, 1);
  }

  wyrm::core::InputState longInput;
  longInput.setMousePosition({fieldWidth * 0.5f, 14.0f});
  longInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  longInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  longInput.beginStep();
  Context longUi(font);
  declareTextField(longUi, longInput, longValue, fieldWidth);
  require(longUi.capturesKeyboard(), "A narrow focused field must retain keyboard focus");
  const auto overflowCaret = longUi.textInputArea();
  const float expectedOverflowCaretX =
      longUi.bounds("name").rect.x + 8.0f + font.measureText(visibleSuffix, scale).x;
  require(overflowCaret.has_value() && std::abs(overflowCaret->x - expectedOverflowCaretX) < 0.5f,
          "A focused field must keep the platform caret aligned when its value overflows");
  renderPixels(device, batch, longUi);
  const auto actualPixels = device.pixels();
  const std::vector<wyrm::graphics::Pixel> actual(actualPixels.begin(), actualPixels.end());

  wyrm::core::InputState suffixInput;
  suffixInput.setMousePosition({fieldWidth * 0.5f, 14.0f});
  suffixInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  suffixInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  suffixInput.beginStep();
  Context suffixUi(font);
  declareTextField(suffixUi, suffixInput, visibleSuffix, fieldWidth);
  renderPixels(device, batch, suffixUi);
  const auto expectedPixels = device.pixels();
  require(actual == std::vector<wyrm::graphics::Pixel>(expectedPixels.begin(), expectedPixels.end()),
          "A long focused value must keep its ending and caret visible while clipped");
}

void declareClipScroll(Context& ui, const wyrm::core::InputState& input, wyrm::render2d::Texture& texture,
                       bool scrollY = true, bool clipY = false) {
  ui.begin(input, {128.0f, 128.0f});
  PanelStyle clipping;
  clipping.size = {Axis::fixed(40.0f), Axis::fixed(20.0f)};
  clipping.clipX = true;
  clipping.clipY = clipY;
  clipping.scrollY = scrollY;
  ui.panel("clip-scroll", clipping);
  wyrm::ui::ImageStyle content;
  content.size = {Axis::fixed(80.0f), Axis::fixed(60.0f)};
  ui.image("clip-content", texture, content);
  ui.endPanel();
  ui.finish();
}

void declareSizingCases(Context& ui, const wyrm::core::InputState& input, wyrm::render2d::Texture& texture) {
  ui.begin(input, {128.0f, 128.0f});
  wyrm::ui::ImageStyle widthFit;
  widthFit.size = {Axis::fit(), Axis::fixed(11.0f)};
  ui.image("width-fit", texture, widthFit);
  wyrm::ui::ImageStyle heightFit;
  heightFit.size = {Axis::fixed(13.0f), Axis::fit()};
  ui.image("height-fit", texture, heightFit);
  wyrm::ui::ImageStyle zeroImage;
  zeroImage.size = {Axis::fixed(8.0f), Axis::fixed(0.0f)};
  ui.image("zero-image", texture, zeroImage);

  PanelStyle zeroRectangle;
  zeroRectangle.size = {Axis::fixed(0.0f), Axis::fixed(8.0f)};
  zeroRectangle.background = {1.0f, 0.0f, 0.0f, 1.0f};
  ui.panel("zero-rectangle", zeroRectangle);
  ui.endPanel();

  PanelStyle flatBorder;
  flatBorder.size = {Axis::fixed(12.0f), Axis::fixed(2.0f)};
  flatBorder.borderWidth = {1.0f, 1.0f, 1.0f, 1.0f};
  flatBorder.borderColor = {1.0f, 1.0f, 1.0f, 1.0f};
  ui.panel("flat-border", flatBorder);
  ui.endPanel();
  ui.finish();
}

void declareLifecycleFrame(Context& ui, const wyrm::core::InputState& input, std::string_view id, float width) {
  ui.begin(input, {128.0f, 128.0f});
  PanelStyle panel;
  panel.size = {Axis::fixed(width), Axis::fixed(10.0f)};
  ui.panel(id, panel);
  ui.endPanel();
  ui.finish();
}

void runLifecycleChecks(wyrm::render2d::Font& font) {
  wyrm::core::InputState input;
  {
    Context panelUi(font);
    wyrm::core::InputState panelInput;
    panelInput.setMousePosition({1.0f, 1.0f});
    panelInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    panelInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    panelInput.beginStep();
    declareLifecycleFrame(panelUi, panelInput, "panel", 30.0f);
    require(panelUi.interaction("panel").clicked && !panelUi.capturesPointer(),
            "Public layout panels keep hit interactions without capturing the game pointer");
  }
  {
    Context first(font);
    declareLifecycleFrame(first, input, "first-context", 30.0f);
    {
      Context second(font);
      declareLifecycleFrame(second, input, "second-context", 50.0f);
      declareLifecycleFrame(first, input, "first-context", 30.0f);
      require(!first.capturesPointer(),
              "Layout-only panels must not capture the pointer across empty scene space");
      declareLifecycleFrame(second, input, "second-context", 50.0f);
      require(first.bounds("first-context").rect.width == 30.0f &&
                  second.bounds("second-context").rect.width == 50.0f,
              "Alternating live UI contexts must retain independent Clay state");
    }
    declareLifecycleFrame(first, input, "first-context", 30.0f);
  }
  Context recreated(font);
  declareLifecycleFrame(recreated, input, "recreated-context", 40.0f);
  require(recreated.bounds("recreated-context").rect.width == 40.0f,
          "A new UI context must be safe after destroying the current Clay context");
}

void runCjkWrapChecks(wyrm::render2d::Font& font) {
  Context ui(font);
  wyrm::core::InputState input;
  ui.begin(input, {128.0f, 128.0f});
  PanelStyle shrinkToFit;
  shrinkToFit.size = {Axis::fit(0.0f, 30.0f), Axis::fit()};
  ui.panel("shrink-fit", shrinkToFit);
  TextStyle wrapped;
  wrapped.fontSize = 12.0f;
  ui.text("A 中文中文中文", wrapped);
  ui.endPanel();

  PanelStyle crlf;
  crlf.size = {Axis::fixed(42.0f), Axis::fit()};
  ui.panel("crlf", crlf);
  ui.text("甲乙\r\n丙丁", wrapped);
  ui.endPanel();

  const float glyphWidth = font.measureText("中").x + 0.5f;
  PanelStyle punctuation;
  punctuation.size = {Axis::fixed(glyphWidth), Axis::fit()};
  ui.panel("closing-punctuation", punctuation);
  ui.text("中文，", wrapped);
  ui.endPanel();
  ui.panel("opening-punctuation", punctuation);
  ui.text("（中文", wrapped);
  ui.endPanel();
  ui.finish();

  const float lineHeight = wrapped.fontSize;
  require(ui.bounds("shrink-fit").rect.width <= 30.0f && ui.bounds("shrink-fit").rect.height > lineHeight,
          "CJK text must wrap within a shrink-to-fit ancestor's maximum width");
  require(ui.bounds("crlf").rect.height >= lineHeight * 2.0f - 1.0f &&
              ui.bounds("crlf").rect.height < lineHeight * 3.0f,
          "CRLF must form exactly one line break when wrapping CJK text");
  require(ui.bounds("closing-punctuation").rect.height < lineHeight * 3.0f &&
              ui.bounds("opening-punctuation").rect.height < lineHeight * 3.0f,
          "Fullwidth punctuation must stay with its CJK phrase at line boundaries");
}

void run(const std::filesystem::path& fontPath, bool validation) {
  constexpr wyrm::core::Extent2D extent{128, 128};
  wyrm::graphics::Device device({.extent = extent, .enableValidation = validation});
  auto font = fontPath.empty() ? wyrm::render2d::Font::builtin(device)
                               : wyrm::render2d::Font::load(device, fontPath, 12.0f);
  const bool hasCjkFont = font.hasGlyph(U'中');
  const std::array<wyrm::graphics::Pixel, 1> imagePixels{{{220, 36, 24, 255}}};
  wyrm::render2d::Texture texture(device, {1, 1}, imagePixels);
  wyrm::render2d::SpriteBatch batch(device);
  Context ui(font);
  wyrm::core::InputState input;

  const glm::vec2 latin = font.measureText("Wyrm");
  require(latin.x > 0.0f, "Font measurement must shape printable ASCII text");
  if (hasCjkFont) {
    const glm::vec2 mixed = font.measureText("Wyrm 中文");
    require(mixed.x > latin.x && mixed.y > 0.0f, "Font measurement must shape mixed Latin and CJK UTF-8 text");
  }

  declareHud(ui, input, texture, hasCjkFont);
  const auto clipBounds = ui.bounds("clipped");
  const auto imageBounds = ui.bounds("avatar");
  const auto scrollBounds = ui.bounds("scroll");
  const auto buttonBounds = ui.bounds("play");
  const auto wrapBounds = ui.bounds("wrap");
  require(clipBounds.found && imageBounds.found && scrollBounds.found && buttonBounds.found && wrapBounds.found,
          "Clay must return bounds for panels, buttons, and images");
  require(imageBounds.rect.height == 42.0f && clipBounds.rect.height == 20.0f,
          "Fixed sizing must preserve image and clipping-panel layout");
  if (hasCjkFont) {
    require(wrapBounds.rect.height > font.lineHeight(),
            "Unspaced Chinese text must wrap into multiple measured glyph lines");
  }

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
  declareHud(ui, input, texture, hasCjkFont);
  require(ui.hovered("play"), "InputState framebuffer mouse coordinates must hit-test Clay buttons");

  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareHud(ui, input, texture, hasCjkFont);
  require(ui.interaction("play").pressed, "A mouse-down edge must produce a pressed button state");

  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareHud(ui, input, texture, hasCjkFont);
  require(ui.clicked("play"), "A captured press followed by release over the button must click");

  const float oldButtonY = ui.bounds("play").rect.y;
  const glm::vec2 scrollCenter{scrollBounds.rect.x + scrollBounds.rect.width * 0.5f,
                               scrollBounds.rect.y + scrollBounds.rect.height * 0.5f};
  input.setMousePosition(scrollCenter);
  input.addScroll({0.0f, -1.0f});
  input.beginStep();
  declareHud(ui, input, texture, hasCjkFont);
  require(ui.bounds("play").rect.y < oldButtonY,
          "InputState wheel deltas must scroll a Clay scroll panel in framebuffer space");

  const std::array<wyrm::graphics::Pixel, 6> sizedPixels{{
      {220, 36, 24, 255}, {220, 36, 24, 255}, {220, 36, 24, 255},
      {220, 36, 24, 255}, {220, 36, 24, 255}, {220, 36, 24, 255},
  }};
  wyrm::render2d::Texture sizedTexture(device, {3, 2}, sizedPixels);
  {
    Context sizingUi(font);
    wyrm::core::InputState sizingInput;
    sizingInput.setMousePosition({1.0f, 1.0f});
    sizingInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    sizingInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    sizingInput.beginStep();
    declareSizingCases(sizingUi, sizingInput, sizedTexture);
    const auto widthFit = sizingUi.bounds("width-fit").rect;
    const auto heightFit = sizingUi.bounds("height-fit").rect;
    require(widthFit.width == 3.0f && widthFit.height == 11.0f && heightFit.width == 13.0f &&
                heightFit.height == 2.0f,
            "Image intrinsic sizing must resolve Fit independently on each axis");
    require(sizingUi.interaction("width-fit").clicked && !sizingUi.capturesPointer(),
            "Public image hit interactions must remain available without implicit game capture");
    require(sizingUi.bounds("zero-image").rect.height == 0.0f &&
                sizingUi.bounds("zero-rectangle").rect.width == 0.0f,
            "Zero-sized image and rectangle declarations must remain zero-sized");
    renderPixels(device, batch, sizingUi);
  }

  {
    Context clipUi(font);
    wyrm::core::InputState clipInput;
    clipInput.setMousePosition({10.0f, 10.0f});
    clipInput.beginStep();
    declareClipScroll(clipUi, clipInput, sizedTexture);
    const auto original = clipUi.bounds("clip-content").rect;

    clipInput.addScroll({-1.0f, 0.0f});
    clipInput.beginStep();
    declareClipScroll(clipUi, clipInput, sizedTexture);
    const auto clipped = clipUi.bounds("clip-content").rect;
    require(clipped.x == original.x,
            "A clip-only horizontal axis must not consume wheel input when the other axis scrolls");

    clipInput.addScroll({0.0f, -1.0f});
    clipInput.beginStep();
    declareClipScroll(clipUi, clipInput, sizedTexture);
    require(clipUi.bounds("clip-content").rect.y < original.y,
            "The enabled vertical scroll axis must remain independent from horizontal clipping");

    clipInput.addScroll({0.0f, -1.0f});
    clipInput.beginStep();
    declareClipScroll(clipUi, clipInput, sizedTexture, false, true);
    require(clipUi.bounds("clip-content").rect.y == original.y,
            "A clip-only vertical axis must reject wheel input and reset its previous scroll offset");
  }

  runInteractionChecks(device, font, batch);
  runTextFieldChecks(font);
  runPreeditChecks(device, font, batch);
  runFieldOverflowCheck(device, font, batch);
  if (hasCjkFont) {
    runCjkWrapChecks(font);
  }
  runLifecycleChecks(font);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    std::filesystem::path fontPath;
    bool hasFont = false;
    bool validation = false;
    const auto usage = [] { return "usage: wyrm_ui_test [--validation] [--font <font-file>]"; };
    for (int index = 1; index < argc; ++index) {
      const std::string_view argument(argv[index]);
      if (argument == "--validation") {
        if (validation) {
          throw std::invalid_argument(usage());
        }
        validation = true;
      } else if (argument == "--font") {
        if (hasFont || index + 1 >= argc || std::string_view(argv[index + 1]).starts_with("--")) {
          throw std::invalid_argument(usage());
        }
        fontPath = argv[++index];
        if (fontPath.empty()) {
          throw std::invalid_argument(usage());
        }
        hasFont = true;
      } else if (!argument.starts_with("--") && !hasFont) {
        // Keep accepting the original positional font argument for existing launchers.
        fontPath = std::string(argument);
        hasFont = true;
      } else {
        throw std::invalid_argument(usage());
      }
    }
    run(fontPath, validation);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Clay UI: " << error.what() << '\n';
    return 1;
  }
}
