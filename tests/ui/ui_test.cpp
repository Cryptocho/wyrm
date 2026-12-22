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

  const auto makeGestureInput = [&](wyrm::ui::Context& gestureUi, wyrm::core::InputState& gestureInput) {
    gestureInput.setMousePosition({120.0f, 120.0f});
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
  };

  {
    Context gestureUi(font);
    wyrm::core::InputState gestureInput;
    makeGestureInput(gestureUi, gestureInput);
    const auto gestureButton = gestureUi.bounds("first").rect;
    const glm::vec2 gestureCenter{gestureButton.x + gestureButton.width * 0.5f,
                                  gestureButton.y + gestureButton.height * 0.5f};

    gestureInput.setMousePosition(gestureCenter);
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    gestureInput.setMousePosition({120.0f, 120.0f});
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(gestureUi.capturesPointer() && !gestureUi.clicked("first"),
            "A UI-origin gesture released outside before beginStep must capture through release without clicking");

    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(!gestureUi.capturesPointer(), "A same-step UI-origin release must end pointer capture on the next step");
  }

  {
    Context gestureUi(font);
    wyrm::core::InputState gestureInput;
    makeGestureInput(gestureUi, gestureInput);
    const auto gestureButton = gestureUi.bounds("first").rect;
    const glm::vec2 gestureCenter{gestureButton.x + gestureButton.width * 0.5f,
                                  gestureButton.y + gestureButton.height * 0.5f};

    gestureInput.setMousePosition({120.0f, 120.0f});
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    gestureInput.setMousePosition(gestureCenter);
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(!gestureUi.capturesPointer() && !gestureUi.clicked("first"),
            "A gesture started outside must not be captured or activated after moving inside before beginStep");
  }

  {
    Context gestureUi(font);
    wyrm::core::InputState gestureInput;
    makeGestureInput(gestureUi, gestureInput);
    const auto gestureButton = gestureUi.bounds("first").rect;
    const glm::vec2 gestureCenter{gestureButton.x + gestureButton.width * 0.5f,
                                  gestureButton.y + gestureButton.height * 0.5f};

    gestureInput.setMousePosition(gestureCenter);
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    gestureInput.setMousePosition({120.0f, 120.0f});
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(gestureUi.capturesPointer() && gestureUi.interaction("first").pressed &&
                !gestureUi.interaction("first").hovered,
            "A UI-origin held gesture must capture the pressed control even when it moves before beginStep");
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(gestureUi.capturesPointer() && !gestureUi.clicked("first"),
            "A held UI-origin gesture released outside must retain capture through release without clicking");
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(!gestureUi.capturesPointer(), "A captured release must not repeat on a catch-up step");
  }

  {
    Context gestureUi(font);
    wyrm::core::InputState gestureInput;
    makeGestureInput(gestureUi, gestureInput);
    const auto gestureButton = gestureUi.bounds("first").rect;
    const glm::vec2 gestureCenter{gestureButton.x + gestureButton.width * 0.5f,
                                  gestureButton.y + gestureButton.height * 0.5f};

    gestureInput.setMousePosition({120.0f, 120.0f});
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    gestureInput.setMousePosition(gestureCenter);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(!gestureUi.capturesPointer() && !gestureUi.interaction("first").pressed,
            "A held gesture started outside must not be stolen by a UI control after moving inside before beginStep");
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(!gestureUi.capturesPointer() && !gestureUi.clicked("first"),
            "A gesture started outside must not activate the UI on release inside");
  }

  {
    Context gestureUi(font);
    wyrm::core::InputState gestureInput;
    makeGestureInput(gestureUi, gestureInput);
    const auto gestureButton = gestureUi.bounds("first").rect;
    const glm::vec2 gestureCenter{gestureButton.x + gestureButton.width * 0.5f,
                                  gestureButton.y + gestureButton.height * 0.5f};

    gestureInput.setMousePosition(gestureCenter);
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    gestureInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    gestureInput.beginStep();
    declareButtons(gestureUi, gestureInput, style);
    require(gestureUi.clicked("first") && gestureUi.capturesPointer(),
            "A same-step press and release on a UI button must still click normally");
  }
}

void runTransparentTextFieldChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                                   wyrm::render2d::SpriteBatch& batch) {
  Context ui(font);
  wyrm::core::InputState input;
  input.setMousePosition({56.0f, 14.0f});
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(112.0f), Axis::fixed(28.0f)};
  style.background = {0.0f, 0.0f, 0.0f, 0.0f};
  style.hoverBackground = {0.0f, 1.0f, 0.0f, 1.0f};
  style.focusedBackground = {0.0f, 0.0f, 1.0f, 1.0f};
  std::string value;
  const auto declare = [&] {
    ui.begin(input, {128.0f, 48.0f});
    ui.textField("transparent", value, style);
    ui.finish();
  };

  input.beginStep();
  declare();
  const auto field = ui.bounds("transparent").rect;
  require(ui.hovered("transparent"), "A transparent text field must still receive hover");
  renderPixels(device, batch, ui);
  auto pixels = device.pixels();
  const auto hoveredPixel = pixelAt(pixels, 128, static_cast<int>(field.x + field.width * 0.5f),
                                    static_cast<int>(field.y + field.height * 0.5f));
  require(hoveredPixel.g > 220 && hoveredPixel.r < 30 && hoveredPixel.b < 30,
          "A transparent text field must render its hover background");

  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declare();
  require(ui.interaction("transparent").focused && ui.capturesKeyboard(),
          "A transparent text field must accept focus without changing input routing");
  const auto caret = ui.textInputArea();
  require(caret.has_value(), "A focused transparent empty field must expose its caret");
  renderPixels(device, batch, ui);
  pixels = device.pixels();
  const auto focusedPixel = pixelAt(pixels, 128, static_cast<int>(field.x + field.width * 0.5f),
                                    static_cast<int>(field.y + field.height * 0.5f));
  require(focusedPixel.b > 220 && focusedPixel.r < 30 && focusedPixel.g < 30,
          "A transparent text field must render its focused background");
  const auto& caretPixel = pixelAt(pixels, 128, static_cast<int>(caret->x), static_cast<int>(caret->y + 2.0f));
  require(caretPixel.r > 180 && caretPixel.g > 180 && caretPixel.b > 180,
          "A focused transparent empty field must visibly draw its caret");
}

void declareTextField(Context& ui, const wyrm::core::InputState& input, std::string& value, float width = 112.0f) {
  ui.begin(input, {128.0f, 48.0f});
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(width), Axis::fixed(28.0f)};
  ui.textField("name", value, style);
  ui.finish();
}

void declareTextArea(Context& ui, const wyrm::core::InputState& input, std::string& value,
                     float width = 112.0f, float height = 76.0f) {
  ui.begin(input, {128.0f, 128.0f});
  wyrm::ui::TextAreaStyle style;
  style.size = {Axis::fixed(width), Axis::fixed(height)};
  ui.textArea("source", value, style);
  ui.finish();
}

void declareTwoTextFields(Context& ui, const wyrm::core::InputState& input, std::string& first,
                          std::string& second) {
  PanelStyle root;
  root.direction = wyrm::ui::Direction::Row;
  root.gap = 4.0f;
  ui.begin(input, {128.0f, 48.0f}, 1.0f / 60.0f, root);
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(48.0f), Axis::fixed(28.0f)};
  ui.textField("first", first, style);
  ui.textField("second", second, style);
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
  input.setKey(wyrm::core::Key::KeypadEnter, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.interaction("name").submitted && ui.capturesKeyboard() &&
              !ui.interaction("name").focused,
          "KeypadEnter must commit a focused text field like Enter");
  input.setKey(wyrm::core::Key::KeypadEnter, false);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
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

  {
    Context editUi(font);
    wyrm::core::InputState editInput;
    std::string editValue = "A中B";
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    const auto editBounds = editUi.bounds("name").rect;
    const float editScale = 16.0f / std::max(font.lineHeight(), 1.0f);
    editInput.setMousePosition(
        {editBounds.x + 8.0f + font.measureText("A", editScale).x, editBounds.y + editBounds.height * 0.5f});
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    editInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    editInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editUi.textInputArea().has_value() &&
                std::abs(editUi.textInputArea()->x -
                         (editBounds.x + 8.0f + font.measureText("A", editScale).x)) < 0.5f,
            "A mouse click must place the caret at the nearest shaped UTF-8 insertion point");

    const auto tap = [&](wyrm::core::Key key) {
      editInput.setKey(key, true);
      editInput.beginStep();
      declareTextField(editUi, editInput, editValue);
      editInput.setKey(key, false);
      editInput.beginStep();
      declareTextField(editUi, editInput, editValue);
    };
    tap(wyrm::core::Key::Right);
    require(editUi.textInputArea().has_value() &&
                std::abs(editUi.textInputArea()->x -
                         (editBounds.x + 8.0f + font.measureText("A中", editScale).x)) < 0.5f,
            "Right must advance over one complete CJK codepoint");
    tap(wyrm::core::Key::Backspace);
    require(editValue == "AB", "Backspace at the caret must remove the preceding UTF-8 codepoint");
    tap(wyrm::core::Key::Delete);
    require(editValue == "A", "Delete at the caret must remove the following codepoint");
    editInput.pushText("中");
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editValue == "A中", "Committed text must insert at the caret rather than append");
    tap(wyrm::core::Key::Home);
    editInput.pushText("字");
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editValue == "字A中", "Home must position the caret before the first codepoint");
    tap(wyrm::core::Key::End);
    tap(wyrm::core::Key::Backspace);
    require(editValue == "字A", "End and Backspace must edit at the end of mixed UTF-8 text");

    const auto chord = [&](wyrm::core::Key key) {
      editInput.setKey(wyrm::core::Key::LeftControl, true);
      editInput.setKey(key, true);
      editInput.beginStep();
      declareTextField(editUi, editInput, editValue);
      editInput.setKey(key, false);
      editInput.setKey(wyrm::core::Key::LeftControl, false);
      editInput.beginStep();
      declareTextField(editUi, editInput, editValue);
    };
    chord(wyrm::core::Key::A);
    std::string clipboard;
    editUi.setClipboardWriter([&clipboard](std::string_view text) { clipboard.assign(text); });
    chord(wyrm::core::Key::C);
    require(clipboard == "字A", "Ctrl+C must write the selected UTF-8 range");
    editUi.setClipboardWriter({});
    chord(wyrm::core::Key::X);
    require(editValue == "字A", "Ctrl+X without a clipboard writer must not discard selection text");
    editUi.setClipboardWriter([&clipboard](std::string_view text) { clipboard.assign(text); });
    chord(wyrm::core::Key::X);
    require(editValue.empty() && clipboard == "字A", "Ctrl+X must copy and remove the selected range");
    editUi.setClipboardReader([] { return std::string("剪贴\n文本"); });
    chord(wyrm::core::Key::V);
    require(editValue == "剪贴文本", "Ctrl+V must insert one-line text at the current caret");
    chord(wyrm::core::Key::A);
    editUi.setClipboardReader([] { return std::string("新"); });
    chord(wyrm::core::Key::V);
    require(editValue == "新", "Pasting must replace the selected range");

    editInput.setKey(wyrm::core::Key::LeftShift, true);
    editInput.setKey(wyrm::core::Key::Home, true);
    editInput.setKey(wyrm::core::Key::LeftShift, false);
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editUi.textInputArea().has_value() &&
                std::abs(editUi.textInputArea()->x - (editBounds.x + 8.0f)) < 0.5f,
            "Shift+Home must extend selection while moving the visible caret to the start");
    editInput.setKey(wyrm::core::Key::Home, false);
    editInput.setKey(wyrm::core::Key::LeftShift, false);
    editInput.pushText("替");
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editValue == "替", "Committed input must replace the active Shift selection");

    editValue = "外部";
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editUi.textInputArea().has_value() &&
                std::abs(editUi.textInputArea()->x -
                         (editBounds.x + 8.0f + font.measureText("外部", editScale).x)) < 0.5f,
            "Replacing the caller-owned string while focused must safely reset the caret");
    editInput.setMousePosition(
        {editBounds.x + 8.0f + font.measureText("外", editScale).x, editBounds.y + editBounds.height * 0.5f});
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    editInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    editInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    editInput.setKey(wyrm::core::Key::LeftShift, true);
    editInput.setKey(wyrm::core::Key::Right, true);
    editInput.setKey(wyrm::core::Key::LeftShift, false);
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    editInput.setKey(wyrm::core::Key::Right, false);
    editInput.setPreedit(U"仮", 1);
    editInput.setKey(wyrm::core::Key::Backspace, true);
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editValue == "外部" && editUi.textInputArea().has_value() &&
                std::abs(editUi.textInputArea()->x -
                         (editBounds.x + 8.0f + font.measureText("外仮", editScale).x)) < 0.5f,
            "IME preview and caret must appear at an in-text insertion point without editing the value");
    editInput.setKey(wyrm::core::Key::Backspace, false);
    editInput.setPreedit(U"", 0);
    editInput.setKey(wyrm::core::Key::LeftControl, true);
    editInput.setKey(wyrm::core::Key::A, true);
    editInput.pushText("成");
    editInput.beginStep();
    declareTextField(editUi, editInput, editValue);
    require(editValue == "外成",
            "Composition preview must target selection start and commit only the replacement, despite ending-step shortcuts");
  }

  {
    Context focusUi(font);
    wyrm::core::InputState focusInput;
    std::string firstValue;
    std::string secondValue = "BC";
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    const auto firstBounds = focusUi.bounds("first").rect;
    const auto secondBounds = focusUi.bounds("second").rect;

    focusInput.setMousePosition({firstBounds.x + firstBounds.width * 0.5f,
                                 firstBounds.y + firstBounds.height * 0.5f});
    focusInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    focusInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    focusInput.setPreedit(U"候補", 2);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(focusUi.textInputArea().has_value() && focusUi.textInputArea()->focusId != 0,
            "A focused text field must expose its own stable IME focus identity");
    const auto firstFocusId = focusUi.textInputArea()->focusId;

    const float editScale = 16.0f / std::max(font.lineHeight(), 1.0f);
    const float expectedSecondCaret =
        secondBounds.x + 8.0f + font.measureText("B", editScale).x;
    const float contentWidth = secondBounds.width - 16.0f;
    const std::string_view visibleCompositionPrefix =
        font.measureText("B新", editScale).x + 1.0f <= contentWidth ? "B新" : "新";
    const float expectedCompositionCaret =
        secondBounds.x + 8.0f + font.measureText(visibleCompositionPrefix, editScale).x;
    focusInput.setMousePosition(
        {expectedSecondCaret, secondBounds.y + secondBounds.height * 0.5f});
    focusInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    focusInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(focusUi.textInputArea().has_value() &&
                focusUi.textInputArea()->focusId != 0 &&
                focusUi.textInputArea()->focusId != firstFocusId &&
                std::abs(focusUi.textInputArea()->x - expectedSecondCaret) < 0.5f &&
                secondValue == "BC",
            "Switching fields must cancel the old preview and restore click-based caret placement");

    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(focusUi.textInputArea().has_value() &&
                std::abs(focusUi.textInputArea()->x - expectedSecondCaret) < 0.5f,
            "A stale preedit retained by InputState must not reappear on later steps");
    focusInput.setPreedit(U"新", 1);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(secondValue == "BC" && focusUi.textInputArea().has_value() &&
                std::abs(focusUi.textInputArea()->x - expectedCompositionCaret) < 0.5f,
            "The new field must accept its own composition at the click-position caret");
    focusInput.setPreedit(U"", 0);
    focusInput.pushText("新");
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(secondValue == "B新C" && firstValue.empty() && focusUi.textInputArea().has_value() &&
                std::abs(focusUi.textInputArea()->x - expectedCompositionCaret) < 0.5f,
            "The new field must commit its IME text at the click position without altering the old field");
    focusInput.pushText("x");
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(secondValue == "B新xC",
            "Normal text must remain available immediately after switching fields");
    focusInput.setKey(wyrm::core::Key::Home, true);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    focusInput.setKey(wyrm::core::Key::Home, false);
    focusInput.setPreedit(U"候補", 2);
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    const float resetCaretX = secondBounds.x + 8.0f;
    require(focusUi.textInputArea().has_value() &&
                focusUi.textInputArea()->x > resetCaretX,
            "The reset regression must begin with an active preview");
    focusInput.reset();
    focusInput.beginStep();
    declareTwoTextFields(focusUi, focusInput, firstValue, secondValue);
    require(secondValue == "B新xC" && focusUi.textInputArea().has_value() &&
                std::abs(focusUi.textInputArea()->x - resetCaretX) < 0.5f,
            "Resetting InputState must clear its preedit from the focused field without moving the caret");
  }

  {
    Context borderedUi(font);
    wyrm::core::InputState borderedInput;
    std::string value;
    wyrm::ui::TextFieldStyle style;
    style.size = {Axis::fixed(112.0f), Axis::fixed(28.0f)};
    style.padding = {7.0f, 3.0f, 11.0f, 6.0f};
    style.borderWidth = {4.0f, 2.0f, 5.0f, 8.0f};
    const auto declareBorderedField = [&] {
      borderedUi.begin(borderedInput, {128.0f, 48.0f});
      borderedUi.textField("bordered", value, style);
      borderedUi.finish();
    };
    borderedInput.setMousePosition({20.0f, 14.0f});
    borderedInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    borderedInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    borderedInput.beginStep();
    declareBorderedField();
    const auto bounds = borderedUi.bounds("bordered").rect;
    const auto emptyCaret = borderedUi.textInputArea();
    require(emptyCaret.has_value() &&
                std::abs(emptyCaret->x - (bounds.x + style.padding.left)) < 0.5f,
            "An empty field's caret must start at its text origin, excluding asymmetric borders");

    borderedInput.pushText("x");
    borderedInput.beginStep();
    declareBorderedField();
    borderedInput.setKey(wyrm::core::Key::Home, true);
    borderedInput.beginStep();
    declareBorderedField();
    const auto textCaret = borderedUi.textInputArea();
    require(emptyCaret.has_value() && textCaret.has_value() &&
                std::abs(emptyCaret->x - textCaret->x) < 0.5f &&
                std::abs(emptyCaret->y - textCaret->y) < 0.5f,
            "The empty caret must align with the text node after input, including vertically");
  }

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

void runTextAreaChecks(wyrm::render2d::Font& font) {
  Context ui(font);
  wyrm::core::InputState input;
  std::string value = "ab\n中d\nxyz";
  std::string clipboard;
  ui.setClipboardWriter([&clipboard](std::string_view text) { clipboard.assign(text); });
  ui.setClipboardReader([&clipboard] { return clipboard; });
  input.beginStep();
  declareTextArea(ui, input, value);
  const auto bounds = ui.bounds("source").rect;
  const float scale = 16.0f / std::max(font.lineHeight(), 1.0f);
  const float lineHeight = font.lineHeight() * scale;
  const float secondLineX = bounds.x + 8.0f + font.measureText("中", scale).x;
  input.setMousePosition({secondLineX, bounds.y + 5.0f + lineHeight * 1.5f});
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextArea(ui, input, value);
  require(ui.interaction("source").focused && ui.capturesKeyboard() && ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->y - (bounds.y + 5.0f + lineHeight)) < 1.0f,
          "A multiline text area must focus and place its caret on the clicked UTF-8 line");

  const auto tap = [&](wyrm::core::Key key) {
    input.setKey(key, true);
    input.beginStep();
    declareTextArea(ui, input, value);
    input.setKey(key, false);
    input.beginStep();
    declareTextArea(ui, input, value);
  };
  const auto chord = [&](wyrm::core::Key key, bool shift = false) {
    input.setKey(wyrm::core::Key::LeftControl, true);
    if (shift) {
      input.setKey(wyrm::core::Key::LeftShift, true);
    }
    input.setKey(key, true);
    input.beginStep();
    declareTextArea(ui, input, value);
    input.setKey(key, false);
    if (shift) {
      input.setKey(wyrm::core::Key::LeftShift, false);
    }
    input.setKey(wyrm::core::Key::LeftControl, false);
    input.beginStep();
    declareTextArea(ui, input, value);
  };

  tap(wyrm::core::Key::Down);
  input.pushText("字");
  input.beginStep();
  declareTextArea(ui, input, value);
  require(value == "ab\n中d\nx字yz",
          "Up and Down must preserve the UTF-8 caret column when moving between lines");
  chord(wyrm::core::Key::Z);
  require(value == "ab\n中d\nxyz" && ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->x - (bounds.x + 8.0f + font.measureText("x", scale).x)) < 0.5f,
          "Ctrl+Z must undo multiline edits and restore the pre-edit UTF-8 caret");
  chord(wyrm::core::Key::Y);
  require(value == "ab\n中d\nx字yz" && ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->x -
                       (bounds.x + 8.0f + font.measureText("x字", scale).x)) < 0.5f,
          "Ctrl+Y must redo multiline edits and restore the post-edit caret");

  tap(wyrm::core::Key::Home);
  input.setKey(wyrm::core::Key::LeftShift, true);
  input.setKey(wyrm::core::Key::End, true);
  input.beginStep();
  declareTextArea(ui, input, value);
  input.setKey(wyrm::core::Key::End, false);
  input.setKey(wyrm::core::Key::LeftShift, false);
  input.beginStep();
  declareTextArea(ui, input, value);
  input.pushText("尾");
  input.beginStep();
  declareTextArea(ui, input, value);
  require(value == "ab\n中d\n尾", "Shift+End must replace a complete line without changing other lines");
  chord(wyrm::core::Key::Z);
  require(value == "ab\n中d\nx字yz", "Undo must restore the selection anchor as well as the caret");
  input.pushText("末");
  input.beginStep();
  declareTextArea(ui, input, value);
  require(value == "ab\n中d\n末", "A restored undo selection must remain replaceable");
  chord(wyrm::core::Key::Z);
  chord(wyrm::core::Key::Y);
  require(value == "ab\n中d\n末", "Redo must restore the caret and anchor around replacement edits");
  tap(wyrm::core::Key::Home);
  chord(wyrm::core::Key::End, true);
  chord(wyrm::core::Key::C);
  require(clipboard == "末", "Shift+End selection must be available to the clipboard");

  chord(wyrm::core::Key::A);
  chord(wyrm::core::Key::C);
  require(clipboard == "ab\n中d\n末", "Copying a selection across lines must preserve newline bytes");
  chord(wyrm::core::Key::X);
  require(value.empty(), "Cut must remove selected text across line boundaries");
  chord(wyrm::core::Key::V);
  require(value == "ab\n中d\n末", "Paste must preserve multiline clipboard contents");
  tap(wyrm::core::Key::Home);
  tap(wyrm::core::Key::Backspace);
  require(value == "ab\n中d末", "Backspace at a line start must merge with the preceding line");
  chord(wyrm::core::Key::Z);
  chord(wyrm::core::Key::Home);
  tap(wyrm::core::Key::Down);
  tap(wyrm::core::Key::End);
  tap(wyrm::core::Key::Delete);
  require(value == "ab\n中d末", "Delete at a line end must merge with the following line");
  chord(wyrm::core::Key::Z);

  input.setMousePosition(
      {bounds.x + 8.0f + font.measureText("a", scale).x, bounds.y + 5.0f + lineHeight * 0.5f});
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.beginStep();
  declareTextArea(ui, input, value);
  input.setMousePosition({secondLineX, bounds.y + 5.0f + lineHeight * 1.5f});
  input.beginStep();
  declareTextArea(ui, input, value);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  input.beginStep();
  declareTextArea(ui, input, value);
  chord(wyrm::core::Key::C);
  require(clipboard == "b\n中", "Dragging the mouse must select text across multiline boundaries");

  chord(wyrm::core::Key::End);
  tap(wyrm::core::Key::Enter);
  input.pushText("末\r\n行");
  input.beginStep();
  declareTextArea(ui, input, value);
  require(value == "ab\n中d\n末\n末\n行", "Enter and committed text must insert normalized multiline UTF-8");
  chord(wyrm::core::Key::Z);
  require(value == "ab\n中d\n末\n", "Undo must revert multiline committed text as one edit");
  chord(wyrm::core::Key::Y);
  require(value == "ab\n中d\n末\n末\n行", "Redo must restore multiline committed text");

  input.setPreedit(U"かな", 1);
  input.beginStep();
  declareTextArea(ui, input, value);
  const auto compositionCaret = ui.textInputArea();
  require(value == "ab\n中d\n末\n末\n行" && compositionCaret.has_value() &&
              compositionCaret->y > bounds.y + bounds.height * 0.5f,
          "IME preview must leave committed text intact and expose the caret on its actual line");
  input.setPreedit(U"", 0);
  input.pushText("仮名");
  input.beginStep();
  declareTextArea(ui, input, value);
  require(value == "ab\n中d\n末\n末\n行仮名",
          "IME commit must insert UTF-8 text at the multiline caret without consuming Enter");

  {
    Context leadingUi(font);
    wyrm::core::InputState leadingInput;
    std::string leadingValue = "\na";
    wyrm::ui::TextAreaStyle style;
    style.size = {Axis::fixed(80.0f), Axis::fixed(48.0f)};
    const auto declare = [&] {
      leadingUi.begin(leadingInput, {128.0f, 128.0f});
      leadingUi.textArea("leading", leadingValue, style);
      leadingUi.finish();
    };
    leadingInput.beginStep();
    declare();
    require(leadingValue == "\na" && leadingUi.bounds("leading").found,
            "A leading newline must create an empty first line without invalid Clay text ranges");
  }

  {
    Context pageUi(font);
    wyrm::core::InputState pageInput;
    std::string pageValue = "a\na\na\na\na\na\na\na";
    wyrm::ui::TextAreaStyle style;
    style.size = {Axis::fixed(80.0f), Axis::percent(0.5f)};
    style.padding = {};
    const auto declare = [&] {
      pageUi.begin(pageInput, {128.0f, 128.0f});
      pageUi.textArea("page", pageValue, style);
      pageUi.finish();
    };
    pageInput.setMousePosition({0.0f, 8.0f});
    pageInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    pageInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    pageInput.beginStep();
    declare();
    pageInput.setKey(wyrm::core::Key::PageDown, true);
    pageInput.beginStep();
    declare();
    const auto pageCaret = pageUi.textInputArea();
    const auto pageBounds = pageUi.bounds("page").rect;
    require(pageCaret.has_value() &&
                std::abs(pageCaret->y - (pageBounds.y + pageBounds.height - lineHeight)) < 1.0f,
            "PageDown must use the resolved percent-sized text-area height");
  }

  Context scrollUi(font);
  wyrm::core::InputState scrollInput;
  std::string scrollValue = "one\ntwo\nthree\nfour\nfive\nsix\nseven";
  scrollInput.setMousePosition({30.0f, 20.0f});
  scrollInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  scrollInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  scrollInput.beginStep();
  declareTextArea(scrollUi, scrollInput, scrollValue, 80.0f, 44.0f);
  scrollInput.setKey(wyrm::core::Key::LeftControl, true);
  scrollInput.setKey(wyrm::core::Key::End, true);
  scrollInput.beginStep();
  declareTextArea(scrollUi, scrollInput, scrollValue, 80.0f, 44.0f);
  const auto scrolledCaret = scrollUi.textInputArea();
  const auto scrollBounds = scrollUi.bounds("source").rect;
  require(scrolledCaret.has_value() && scrolledCaret->y + scrolledCaret->height <=
                                           scrollBounds.y + scrollBounds.height - 3.0f,
          "Moving to the document end must scroll the caret into the visible text-area viewport");
  const float caretY = scrolledCaret->y;
  scrollInput.setMousePosition({scrollBounds.x + 20.0f, scrollBounds.y + 15.0f});
  scrollInput.addScroll({0.0f, 10.0f});
  scrollInput.beginStep();
  declareTextArea(scrollUi, scrollInput, scrollValue, 80.0f, 44.0f);
  require(scrollUi.textInputArea().has_value() && std::abs(scrollUi.textInputArea()->y - caretY) > 0.5f,
          "A text area must also allow the user to scroll its viewport manually");
  scrollInput.setPreedit(U"かな", 1);
  scrollInput.beginStep();
  declareTextArea(scrollUi, scrollInput, scrollValue, 80.0f, 44.0f);
  const auto preeditCaret = scrollUi.textInputArea();
  require(preeditCaret.has_value() && scrollValue == "one\ntwo\nthree\nfour\nfive\nsix\nseven" &&
              preeditCaret->y >= scrollBounds.y &&
              preeditCaret->y + preeditCaret->height <= scrollBounds.y + scrollBounds.height,
          "An IME caret must scroll into view even when committed text and caret are unchanged");

  {
    Context trailingUi(font);
    wyrm::core::InputState trailingInput;
    std::string trailingValue = "a\nb\n";
    wyrm::ui::TextAreaStyle style;
    style.size = {Axis::fixed(80.0f), Axis::fixed(32.0f)};
    style.padding = {};
    const auto declare = [&] {
      trailingUi.begin(trailingInput, {128.0f, 128.0f});
      trailingUi.textArea("trailing", trailingValue, style);
      trailingUi.finish();
    };
    trailingInput.setMousePosition({2.0f, 8.0f});
    trailingInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    trailingInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    trailingInput.beginStep();
    declare();
    trailingInput.setKey(wyrm::core::Key::LeftControl, true);
    trailingInput.setKey(wyrm::core::Key::End, true);
    trailingInput.beginStep();
    declare();
    const auto endCaret = trailingUi.textInputArea();
    trailingInput.setKey(wyrm::core::Key::End, false);
    trailingInput.setKey(wyrm::core::Key::LeftControl, false);
    trailingInput.beginStep();
    declare();
    require(endCaret.has_value() && trailingUi.textInputArea().has_value() &&
                std::abs(trailingUi.textInputArea()->y - endCaret->y) < 0.5f &&
                trailingUi.textInputArea()->y + trailingUi.textInputArea()->height <=
                    trailingUi.bounds("trailing").rect.y + style.size.height.value,
            "An empty final line must remain visible after the editor becomes idle");
  }

  {
    Context rightEdgeUi(font);
    wyrm::core::InputState rightEdgeInput;
    std::string rightEdgeValue = "a very long source line that exceeds this tiny editor";
    wyrm::ui::TextAreaStyle style;
    style.size = {Axis::fixed(32.0f), Axis::fixed(32.0f)};
    style.padding = {};
    const auto declare = [&] {
      rightEdgeUi.begin(rightEdgeInput, {128.0f, 128.0f});
      rightEdgeUi.textArea("right-edge", rightEdgeValue, style);
      rightEdgeUi.finish();
    };
    rightEdgeInput.setMousePosition({8.0f, 8.0f});
    rightEdgeInput.setMouseButton(wyrm::core::MouseButton::Left, true);
    rightEdgeInput.setMouseButton(wyrm::core::MouseButton::Left, false);
    rightEdgeInput.beginStep();
    declare();
    rightEdgeInput.setKey(wyrm::core::Key::LeftControl, true);
    rightEdgeInput.setKey(wyrm::core::Key::End, true);
    rightEdgeInput.beginStep();
    declare();
    const auto endCaret = rightEdgeUi.textInputArea();
    rightEdgeInput.setKey(wyrm::core::Key::End, false);
    rightEdgeInput.setKey(wyrm::core::Key::LeftControl, false);
    rightEdgeInput.beginStep();
    declare();
    const auto idleCaret = rightEdgeUi.textInputArea();
    const auto areaBounds = rightEdgeUi.bounds("right-edge").rect;
    require(endCaret.has_value() && idleCaret.has_value() &&
                std::abs(idleCaret->x - endCaret->x) < 0.5f &&
                idleCaret->x + idleCaret->width <= areaBounds.x + areaBounds.width + 0.5f,
            "Horizontal scrolling must retain the caret width at the end of an overflowing line");
  }

  {
    Context parentScrollUi(font);
    wyrm::core::InputState parentScrollInput;
    std::string shortValue = "a";
    const auto declare = [&] {
      parentScrollUi.begin(parentScrollInput, {128.0f, 128.0f});
      PanelStyle scrolling;
      scrolling.size = {Axis::fixed(80.0f), Axis::fixed(40.0f)};
      scrolling.scrollY = true;
      parentScrollUi.panel("parent-scroll", scrolling);
      wyrm::ui::TextAreaStyle style;
      style.size = {Axis::fixed(80.0f), Axis::fixed(28.0f)};
      style.padding = {};
      parentScrollUi.textArea("short", shortValue, style);
      PanelStyle overflow;
      overflow.size = {Axis::fixed(80.0f), Axis::fixed(80.0f)};
      parentScrollUi.panel("overflow", overflow);
      parentScrollUi.endPanel();
      parentScrollUi.endPanel();
      parentScrollUi.finish();
    };
    parentScrollInput.setMousePosition({20.0f, 10.0f});
    parentScrollInput.beginStep();
    declare();
    const float originalY = parentScrollUi.bounds("short").rect.y;
    parentScrollInput.addScroll({0.0f, -1.0f});
    parentScrollInput.beginStep();
    declare();
    require(parentScrollUi.bounds("short").rect.y < originalY,
            "A text area without overflowing content must leave wheel scrolling to its parent");
  }
}

void runPreeditChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                      wyrm::render2d::SpriteBatch& batch, wyrm::core::Key enterKey) {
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
  const auto& caretPixel = pixelAt(emptyPixels, 128, static_cast<int>(emptyCaret->x),
                                  static_cast<int>(emptyCaret->y + 2.0f));
  require(caretPixel.r > 180 && caretPixel.g > 180 && caretPixel.b > 180,
          "A focused empty field must visibly draw its caret");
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
  input.setKey(enterKey, true);
  input.setKey(wyrm::core::Key::Escape, true);
  input.setKey(wyrm::core::Key::Left, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(value.empty() && !ui.interaction("name").submitted && ui.interaction("name").focused &&
              ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->x - expectedCaretX) < 0.5f,
          "Editing keys, including arrows, must be suppressed during composition");

  input.setKey(wyrm::core::Key::Backspace, false);
  input.setKey(wyrm::core::Key::Escape, false);
  input.setKey(enterKey, false);
  input.setKey(wyrm::core::Key::Left, false);
  input.setKey(enterKey, true);
  input.setPreedit(U"", 0);
  input.pushText("かな");
  input.beginStep();
  declareTextField(ui, input, value);
  const float committedCaretX = field.x + 8.0f + font.measureText("かな", scale).x;
  require(value == "かな" && !ui.interaction("name").submitted && ui.textInputArea().has_value() &&
              std::abs(ui.textInputArea()->x - committedCaretX) < 0.5f,
          "Composition commit text must apply once without treating the ending-step enter key as submit");

  input.setKey(enterKey, false);
  input.beginStep();
  declareTextField(ui, input, value);
  input.setKey(enterKey, true);
  input.beginStep();
  declareTextField(ui, input, value);
  require(ui.interaction("name").submitted && ui.capturesKeyboard() &&
              !ui.interaction("name").focused && !ui.textInputArea().has_value(),
          "Enter after composition must submit and retain keyboard capture for its step");

  input.setKey(enterKey, false);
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

  Context selectionUi(font);
  wyrm::core::InputState selectionInput;
  std::string selectionValue = "AB";
  selectionInput.setMousePosition({56.0f, 14.0f});
  selectionInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  selectionInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  selectionInput.beginStep();
  declareTextField(selectionUi, selectionInput, selectionValue);
  renderPixels(device, batch, selectionUi);
  const auto unselectedPixels = device.pixels();
  const std::vector<wyrm::graphics::Pixel> unselected(unselectedPixels.begin(), unselectedPixels.end());
  selectionInput.setKey(wyrm::core::Key::LeftControl, true);
  selectionInput.setKey(wyrm::core::Key::A, true);
  selectionInput.beginStep();
  declareTextField(selectionUi, selectionInput, selectionValue);
  renderPixels(device, batch, selectionUi);
  const auto selectedPixels = device.pixels();
  require(unselected != std::vector<wyrm::graphics::Pixel>(selectedPixels.begin(), selectedPixels.end()),
          "Selected text must render a visible clipped highlight");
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
         font.measureText(visibleSuffix, scale).x + 1.0f > availableWidth) {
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
  longInput.setKey(wyrm::core::Key::End, true);
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  const auto overflowCaret = longUi.textInputArea();
  const float expectedOverflowCaretX =
      longUi.bounds("name").rect.x + 8.0f + font.measureText(visibleSuffix, scale).x;
  require(overflowCaret.has_value() && std::abs(overflowCaret->x - expectedOverflowCaretX) < 0.5f,
          "A focused field must keep the platform caret aligned when its value overflows");
  longInput.setKey(wyrm::core::Key::End, false);
  longInput.setKey(wyrm::core::Key::Left, true);
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  const std::string prefixBeforeLast = visibleSuffix.substr(0, visibleSuffix.size() - 1);
  require(longUi.textInputArea().has_value() &&
              std::abs(longUi.textInputArea()->x -
                       (longUi.bounds("name").rect.x + 8.0f +
                        font.measureText(prefixBeforeLast, scale).x)) < 0.5f,
          "Left must move within the current horizontally scrolled view");
  longInput.setKey(wyrm::core::Key::Left, false);
  longInput.setKey(wyrm::core::Key::End, true);
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  renderPixels(device, batch, longUi);
  const auto actualPixels = device.pixels();
  const std::vector<wyrm::graphics::Pixel> actual(actualPixels.begin(), actualPixels.end());
  longInput.setKey(wyrm::core::Key::End, false);
  longInput.setMousePosition({longUi.bounds("name").rect.x + 8.0f, 14.0f});
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  longInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  longInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  require(longUi.textInputArea().has_value() &&
              std::abs(longUi.textInputArea()->x - (longUi.bounds("name").rect.x + 8.0f)) < 0.5f,
          "A click inside horizontally scrolled text must place the caret in the visible range");
  longInput.setKey(wyrm::core::Key::End, true);
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  longInput.setKey(wyrm::core::Key::End, false);
  longInput.setKey(wyrm::core::Key::LeftControl, true);
  longInput.setKey(wyrm::core::Key::A, true);
  longInput.pushText("Q");
  longInput.beginStep();
  declareTextField(longUi, longInput, longValue, fieldWidth);
  require(longValue == "Q" && longUi.textInputArea().has_value() &&
              std::abs(longUi.textInputArea()->x -
                       (longUi.bounds("name").rect.x + 8.0f + font.measureText("Q", scale).x)) < 0.5f,
          "Replacing long scrolled text with a short value must keep the value and caret visible");

  wyrm::core::InputState suffixInput;
  suffixInput.setMousePosition({fieldWidth * 0.5f, 14.0f});
  suffixInput.setMouseButton(wyrm::core::MouseButton::Left, true);
  suffixInput.setMouseButton(wyrm::core::MouseButton::Left, false);
  suffixInput.beginStep();
  Context suffixUi(font);
  declareTextField(suffixUi, suffixInput, visibleSuffix, fieldWidth);
  suffixInput.setKey(wyrm::core::Key::End, true);
  suffixInput.beginStep();
  declareTextField(suffixUi, suffixInput, visibleSuffix, fieldWidth);
  renderPixels(device, batch, suffixUi);
  const auto expectedPixels = device.pixels();
  require(actual == std::vector<wyrm::graphics::Pixel>(expectedPixels.begin(), expectedPixels.end()),
          "A long focused value must keep its ending and caret visible while clipped");
}

void runNarrowFieldChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                          wyrm::render2d::SpriteBatch& batch) {
  Context ui(font);
  wyrm::core::InputState input;
  const float scale = 16.0f / std::max(font.lineHeight(), 1.0f);
  const float glyphWidth = font.measureText("A", scale).x;
  constexpr float fieldWidth = 16.0f;
  const float availableWidth = fieldWidth - 16.0f;
  require(glyphWidth > 0.0f && glyphWidth + 1.0f > availableWidth,
          "The narrow-field regression must leave no room for a glyph or caret");
  input.setMousePosition({fieldWidth * 0.5f, 14.0f});
  input.setMouseButton(wyrm::core::MouseButton::Left, true);
  input.setMouseButton(wyrm::core::MouseButton::Left, false);
  std::string value = "A";
  wyrm::ui::TextFieldStyle style;
  style.size = {Axis::fixed(fieldWidth), Axis::fixed(28.0f)};
  const auto declare = [&] {
    ui.begin(input, {128.0f, 48.0f});
    ui.textField("narrow", value, style);
    ui.finish();
  };

  input.beginStep();
  declare();
  require(ui.interaction("narrow").focused && value == "A",
          "A narrow field must keep focus and its committed value");
  auto caret = ui.textInputArea();
  require(caret.has_value(), "A narrow field must keep exposing the platform caret");
  require(std::abs(caret->x - std::round(caret->x)) < 0.001f,
          "The zero-content-width caret must have an integer x coordinate");
  renderPixels(device, batch, ui);
  auto pixels = device.pixels();
  const auto& caretPixel = pixelAt(pixels, 128, static_cast<int>(caret->x), static_cast<int>(caret->y + 2.0f));
  require(caretPixel.r > 180 && caretPixel.g > 180 && caretPixel.b > 180,
          "A focused narrow non-empty field must draw a caret when no glyph fits");

  input.setPreedit(U"かな", 1);
  input.beginStep();
  declare();
  caret = ui.textInputArea();
  require(ui.interaction("narrow").focused && ui.capturesKeyboard() && value == "A" && caret.has_value(),
          "A preedit that leaves no visible glyph must preserve focus and committed text");
  renderPixels(device, batch, ui);
  pixels = device.pixels();
  const auto& preeditCaretPixel =
      pixelAt(pixels, 128, static_cast<int>(caret->x), static_cast<int>(caret->y + 2.0f));
  require(preeditCaretPixel.r > 180 && preeditCaretPixel.g > 180 && preeditCaretPixel.b > 180,
          "A narrow field must draw its composition caret when no preedit glyph fits");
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

void runCjkWrapChecks(wyrm::graphics::Device& device, wyrm::render2d::Font& font,
                      wyrm::render2d::SpriteBatch& batch) {
  Context ui(font);
  wyrm::core::InputState input;
  ui.begin(input, {128.0f, 128.0f});
  PanelStyle shrinkToFit;
  shrinkToFit.size = {Axis::fit(0.0f, 30.0f), Axis::fit()};
  ui.panel("shrink-fit", shrinkToFit);
  TextStyle wrapped;
  wrapped.fontSize = 12.0f;
  wrapped.wrap = true;
  ui.text("A 中文中文中文", wrapped);
  ui.endPanel();

  PanelStyle crlf;
  crlf.size = {Axis::fixed(42.0f), Axis::fit()};
  ui.panel("crlf", crlf);
  ui.text("甲乙\r\n丙丁", wrapped);
  ui.endPanel();

  const float scale = wrapped.fontSize / std::max(font.lineHeight(), 1.0f);
  const float glyphWidth = font.measureText("中", scale).x + 0.5f;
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

  const auto runStaysWithinWidth = [&](std::string_view text, float maxWidth) {
    Context runUi(font);
    wyrm::core::InputState runInput;
    runUi.begin(runInput, {128.0f, 128.0f});
    TextStyle punctuationRuns;
    punctuationRuns.fontSize = wrapped.fontSize;
    punctuationRuns.wrap = true;
    punctuationRuns.color = {1.0f, 0.0f, 1.0f, 1.0f};
    PanelStyle run;
    run.size = {Axis::fixed(maxWidth), Axis::fit()};
    runUi.panel("punctuation-run", run);
    runUi.text(text, punctuationRuns);
    runUi.endPanel();
    runUi.finish();
    const auto bounds = runUi.bounds("punctuation-run").rect;
    renderPixels(device, batch, runUi);
    const auto pixels = device.pixels();
    const int firstX = static_cast<int>(std::ceil(bounds.x + maxWidth + glyphWidth));
    const int top = std::max(static_cast<int>(bounds.y), 0);
    const int bottom = std::min(static_cast<int>(bounds.y + bounds.height), 128);
    bool sawText = false;
    for (int y = top; y < bottom; ++y) {
      for (int x = firstX; x < 128; ++x) {
        const auto& pixel = pixelAt(pixels, 128, x, y);
        if (pixel.r > 100 && pixel.g < 100 && pixel.b > 100) {
          return false;
        }
      }
      for (int x = std::max(static_cast<int>(bounds.x), 0); x < firstX && x < 128; ++x) {
        const auto& pixel = pixelAt(pixels, 128, x, y);
        sawText = sawText || (pixel.r > 100 && pixel.g < 100 && pixel.b > 100);
      }
    }
    return sawText;
  };
  require(runStaysWithinWidth("中！！！！！！！！", glyphWidth) &&
              runStaysWithinWidth("（（（（（（（（", glyphWidth * 0.5f),
          "Opening and closing punctuation runs must not grow more than one glyph past the line width");

  const auto renderClosingBreak = [&](std::string_view text) {
    Context wrapUi(font);
    wyrm::core::InputState wrapInput;
    wrapUi.begin(wrapInput, {128.0f, 128.0f});
    PanelStyle narrow;
    narrow.size = {Axis::fixed(glyphWidth * 3.0f), Axis::fit()};
    wrapUi.panel("three-glyph-line", narrow);
    TextStyle closingStyle = wrapped;
    closingStyle.color = {1.0f, 0.0f, 1.0f, 1.0f};
    wrapUi.text(text, closingStyle);
    wrapUi.endPanel();
    wrapUi.finish();
    renderPixels(device, batch, wrapUi);
    const auto image = device.pixels();
    return std::vector<wyrm::graphics::Pixel>(image.begin(), image.end());
  };
  require(renderClosingBreak("甲乙丙！！") == renderClosingBreak("甲乙\n丙！！"),
          "Closing marks must wrap with the preceding glyph when that cluster fits the line");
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
  runTransparentTextFieldChecks(device, font, batch);
  runTextFieldChecks(font);
  runTextAreaChecks(font);
  runPreeditChecks(device, font, batch, wyrm::core::Key::Enter);
  runPreeditChecks(device, font, batch, wyrm::core::Key::KeypadEnter);
  runFieldOverflowCheck(device, font, batch);
  runNarrowFieldChecks(device, font, batch);
  if (hasCjkFont) {
    runCjkWrapChecks(device, font, batch);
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
