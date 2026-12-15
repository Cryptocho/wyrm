#pragma once

#include <glm/glm.hpp>

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace wyrm::core {

enum class Key : std::uint16_t {
  A,
  B,
  C,
  D,
  E,
  F,
  G,
  H,
  I,
  J,
  K,
  L,
  M,
  N,
  O,
  P,
  Q,
  R,
  S,
  T,
  U,
  V,
  W,
  X,
  Y,
  Z,
  Num0,
  Num1,
  Num2,
  Num3,
  Num4,
  Num5,
  Num6,
  Num7,
  Num8,
  Num9,
  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12,
  Space,
  Enter,
  Escape,
  Tab,
  Backspace,
  Delete,
  Insert,
  Home,
  End,
  PageUp,
  PageDown,
  Left,
  Right,
  Up,
  Down,
  LeftShift,
  RightShift,
  LeftControl,
  RightControl,
  LeftAlt,
  RightAlt,
  LeftSuper,
  RightSuper,
  Menu,
  CapsLock,
  ScrollLock,
  NumLock,
  PrintScreen,
  Pause,
  Apostrophe,
  Comma,
  Minus,
  Period,
  Slash,
  Semicolon,
  Equal,
  LeftBracket,
  Backslash,
  RightBracket,
  GraveAccent,
  Keypad0,
  Keypad1,
  Keypad2,
  Keypad3,
  Keypad4,
  Keypad5,
  Keypad6,
  Keypad7,
  Keypad8,
  Keypad9,
  KeypadDecimal,
  KeypadDivide,
  KeypadMultiply,
  KeypadSubtract,
  KeypadAdd,
  KeypadEnter,
  KeypadEqual,
  Count,
};

enum class MouseButton : std::uint8_t {
  Left,
  Right,
  Middle,
  Button4,
  Button5,
  Count,
};

class InputState final {
 public:
  void beginStep() noexcept;

  [[nodiscard]] bool keyDown(Key key) const noexcept;
  [[nodiscard]] bool keyPressed(Key key) const noexcept;
  [[nodiscard]] bool keyReleased(Key key) const noexcept;
  [[nodiscard]] bool mouseDown(MouseButton button) const noexcept;
  [[nodiscard]] bool mousePressed(MouseButton button) const noexcept;
  [[nodiscard]] bool mouseReleased(MouseButton button) const noexcept;
  [[nodiscard]] glm::vec2 mousePosition() const noexcept;
  [[nodiscard]] glm::vec2 mouseDelta() const noexcept;
  [[nodiscard]] glm::vec2 scrollDelta() const noexcept;
  [[nodiscard]] const std::string& textInput() const noexcept;

  void setKey(Key key, bool down) noexcept;
  void setMouseButton(MouseButton button, bool down) noexcept;

  // Cursor coordinates use framebuffer pixels: top-left origin, +x right, +y down.
  void setMousePosition(glm::vec2 position) noexcept;
  void addMouseDelta(glm::vec2 delta) noexcept;

  // Scroll follows the conventional wheel axes: +x right, +y up.
  void addScroll(glm::vec2 delta) noexcept;

  void pushText(std::string_view utf8);
  void pushText(char32_t codepoint);
  void reset() noexcept;

 private:
  static constexpr std::size_t keyCount = static_cast<std::size_t>(Key::Count);
  static constexpr std::size_t mouseButtonCount = static_cast<std::size_t>(MouseButton::Count);

  struct StepState {
    std::bitset<keyCount> keysDown;
    std::bitset<keyCount> keysPressed;
    std::bitset<keyCount> keysReleased;
    std::bitset<mouseButtonCount> mouseButtonsDown;
    std::bitset<mouseButtonCount> mouseButtonsPressed;
    std::bitset<mouseButtonCount> mouseButtonsReleased;
    glm::vec2 mousePosition{};
    glm::vec2 mouseDelta{};
    glm::vec2 scrollDelta{};
    std::string textInput;
  };

  StepState current_;
  StepState pending_;
};

}  // namespace wyrm::core
