#pragma once

#include <glm/glm.hpp>

#include <wyrm/core/input.hpp>
#include <wyrm/render2d.hpp>

#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace wyrm::ui {

enum class Sizing { Fit, Grow, Fixed, Percent };
enum class Direction { Column, Row };
enum class Align { Start, Center, End };

struct Axis final {
  Sizing sizing = Sizing::Fit;
  float value = 0.0f;
  float min = 0.0f;
  float max = std::numeric_limits<float>::max();

  [[nodiscard]] static constexpr Axis fit(float min = 0.0f,
                                           float max = std::numeric_limits<float>::max()) noexcept {
    return {Sizing::Fit, 0.0f, min, max};
  }
  [[nodiscard]] static constexpr Axis grow(float min = 0.0f,
                                            float max = std::numeric_limits<float>::max()) noexcept {
    return {Sizing::Grow, 0.0f, min, max};
  }
  [[nodiscard]] static constexpr Axis fixed(float pixels) noexcept {
    return {Sizing::Fixed, pixels, pixels, pixels};
  }
  [[nodiscard]] static constexpr Axis percent(float fraction) noexcept {
    return {Sizing::Percent, fraction, 0.0f, std::numeric_limits<float>::max()};
  }
};

struct Size final {
  Axis width{};
  Axis height{};
};

struct Insets final {
  float left = 0.0f;
  float top = 0.0f;
  float right = 0.0f;
  float bottom = 0.0f;
};

struct PanelStyle final {
  Size size{};
  Insets padding{};
  Insets borderWidth{};
  render2d::Color background{0.0f, 0.0f, 0.0f, 0.0f};
  render2d::Color borderColor{0.0f, 0.0f, 0.0f, 0.0f};
  float gap = 0.0f;
  Direction direction = Direction::Column;
  Align alignX = Align::Start;
  Align alignY = Align::Start;
  bool clipX = false;
  bool clipY = false;
  bool scrollX = false;
  bool scrollY = false;
};

struct TextStyle final {
  Size size{Axis::grow(), Axis::fit()};
  render2d::Color color{1.0f, 1.0f, 1.0f, 1.0f};
  float fontSize = 16.0f;
  Align align = Align::Start;
  bool wrap = true;
};

struct ButtonStyle final {
  Size size{};
  Insets padding{12.0f, 8.0f, 12.0f, 8.0f};
  Insets borderWidth{};
  render2d::Color background{0.16f, 0.20f, 0.28f, 1.0f};
  render2d::Color hoverBackground{0.24f, 0.31f, 0.43f, 1.0f};
  render2d::Color pressedBackground{0.11f, 0.14f, 0.20f, 1.0f};
  render2d::Color borderColor{0.0f, 0.0f, 0.0f, 0.0f};
  render2d::Color textColor{1.0f, 1.0f, 1.0f, 1.0f};
  float fontSize = 16.0f;
};

struct TextFieldStyle final {
  Size size{Axis::grow(), Axis::fit()};
  Insets padding{8.0f, 5.0f, 8.0f, 5.0f};
  Insets borderWidth{};
  render2d::Color background{0.10f, 0.12f, 0.16f, 1.0f};
  render2d::Color hoverBackground{0.14f, 0.17f, 0.23f, 1.0f};
  render2d::Color focusedBackground{0.14f, 0.18f, 0.25f, 1.0f};
  render2d::Color borderColor{0.0f, 0.0f, 0.0f, 0.0f};
  render2d::Color textColor{1.0f, 1.0f, 1.0f, 1.0f};
  float fontSize = 16.0f;
};

using TextAreaStyle = TextFieldStyle;

struct ImageStyle final {
  Size size{};
  render2d::Color tint{1.0f, 1.0f, 1.0f, 1.0f};
};

struct Interaction final {
  bool hovered = false;
  bool pressed = false;
  bool clicked = false;
  bool focused = false;
  bool submitted = false;
};

struct ElementBounds final {
  render2d::Rect rect{};
  bool found = false;
};

// A small immediate-mode facade over the system Clay layout engine. Call finish()
// before querying interactions, then render() into an already-begun SpriteBatch.
// render() only queues work; it never flushes the batch.
class Context final {
 public:
  explicit Context(render2d::Font& font);
  ~Context();

  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;
  Context(Context&&) = delete;
  Context& operator=(Context&&) = delete;

  // Mouse coordinates and viewport dimensions are framebuffer pixels.
  void begin(const core::InputState& input, glm::vec2 viewport, float deltaTime = 1.0f / 60.0f,
             PanelStyle root = {});
  void panel(std::string_view id, PanelStyle style = {});
  void endPanel();
  void text(std::string_view utf8, TextStyle style = {});
  void button(std::string_view id, std::string_view label, ButtonStyle style = {});
  // Edits value in place; Enter and KeypadEnter commit, while Escape restores the value
  // from when the field was focused.
  void textField(std::string_view id, std::string& value, TextFieldStyle style = {});
  // Edits value as plain multiline UTF-8 text; Enter inserts a newline and Escape restores the focused value.
  void textArea(std::string_view id, std::string& value);
  void textArea(std::string_view id, std::string& value, TextAreaStyle style);
  void image(std::string_view id, render2d::Texture& texture, ImageStyle style = {});
  void finish();

  // Clipboard access is opt-in and occurs only on Ctrl+V while a text editor is focused.
  void setClipboardReader(std::function<std::string()> reader);
  // Clipboard writes are opt-in and occur only for selected text on Ctrl+C/Ctrl+X.
  void setClipboardWriter(std::function<void(std::string_view)> writer);

  // Capture remains active from a control press through its release step.
  [[nodiscard]] bool capturesPointer() const noexcept;
  [[nodiscard]] bool capturesKeyboard() const noexcept;
  // Framebuffer-pixel caret area for platform IME placement; empty without a focused text editor.
  [[nodiscard]] std::optional<core::TextInputArea> textInputArea() const noexcept;
  [[nodiscard]] Interaction interaction(std::string_view id) const noexcept;
  [[nodiscard]] bool hovered(std::string_view id) const noexcept;
  [[nodiscard]] bool clicked(std::string_view id) const noexcept;
  [[nodiscard]] ElementBounds bounds(std::string_view id) const noexcept;

  void render(render2d::SpriteBatch& batch) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::ui
