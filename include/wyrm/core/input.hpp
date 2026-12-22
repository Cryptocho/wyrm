#pragma once

#include <glm/glm.hpp>

#include <wyrm/core/geometry.hpp>

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace wyrm::core {

// An IME candidate area tied to the text field that owns the composition.
// A zero focusId is reserved for manually positioned rectangles without an editor identity.
struct TextInputArea : Rect2D {
  std::uint64_t focusId = 0;

  TextInputArea() = default;
  TextInputArea(Rect2D rect, std::uint64_t focus = 0) : Rect2D(rect), focusId(focus) {}
};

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

enum class Modifier : std::uint8_t {
  None = 0,
  Shift = 1 << 0,
  Control = 1 << 1,
  Alt = 1 << 2,
  Super = 1 << 3,
};

[[nodiscard]] constexpr Modifier operator|(Modifier lhs, Modifier rhs) noexcept {
  return static_cast<Modifier>(static_cast<std::uint8_t>(lhs) | static_cast<std::uint8_t>(rhs));
}

constexpr Modifier& operator|=(Modifier& lhs, Modifier rhs) noexcept {
  lhs = lhs | rhs;
  return lhs;
}

class InputState final {
 public:
  void beginStep() noexcept;

  [[nodiscard]] bool keyDown(Key key) const noexcept;
  [[nodiscard]] bool keyPressed(Key key) const noexcept;
  // Modifiers are matched exactly as they were held when the key was pressed.
  [[nodiscard]] bool keyPressed(Key key, Modifier modifiers) const noexcept;
  [[nodiscard]] bool keyReleased(Key key) const noexcept;
  [[nodiscard]] bool cancelled() const noexcept;
  [[nodiscard]] bool mouseDown(MouseButton button) const noexcept;
  [[nodiscard]] bool mousePressed(MouseButton button) const noexcept;
  [[nodiscard]] bool mouseReleased(MouseButton button) const noexcept;
  [[nodiscard]] glm::vec2 mousePosition() const noexcept;
  // Position at the press edge; only meaningful when mousePressed(button) is true.
  [[nodiscard]] glm::vec2 mousePressPosition(MouseButton button) const noexcept;
  // Position at the release edge; only meaningful when mouseReleased(button) is true.
  [[nodiscard]] glm::vec2 mouseReleasePosition(MouseButton button) const noexcept;
  [[nodiscard]] glm::vec2 mouseDelta() const noexcept;
  [[nodiscard]] glm::vec2 scrollDelta() const noexcept;
  [[nodiscard]] const std::string& textInput() const noexcept;
  // Persistent UTF-8 composition, updated independently from committed text.
  [[nodiscard]] const std::string& preeditText() const noexcept;
  // UTF-8 byte offset at the preedit caret, always on a codepoint boundary.
  [[nodiscard]] std::size_t preeditCaret() const noexcept;
  // True only on the simulation step that received a composition update.
  [[nodiscard]] bool preeditChanged() const noexcept;

  void setKey(Key key, bool down) noexcept;
  // Use this overload when the event source provides an authoritative modifier snapshot.
  void setKey(Key key, bool down, Modifier modifiers) noexcept;
  void setMouseButton(MouseButton button, bool down) noexcept;

  // Cursor coordinates use framebuffer pixels: top-left origin, +x right, +y down.
  void setMousePosition(glm::vec2 position) noexcept;
  void addMouseDelta(glm::vec2 delta) noexcept;

  // Scroll follows the conventional wheel axes: +x right, +y up.
  void addScroll(glm::vec2 delta) noexcept;

  void pushText(std::string_view utf8);
  void pushText(char32_t codepoint);
  // Queues preedit text; caret is a Unicode codepoint index into text.
  void setPreedit(std::u32string_view text, std::size_t caret);
  // Cancels pending held input on the next step; unlike reset(), it preserves current state.
  void cancel() noexcept;
  void reset() noexcept;

 private:
  static constexpr std::size_t keyCount = static_cast<std::size_t>(Key::Count);
  static constexpr std::size_t mouseButtonCount = static_cast<std::size_t>(MouseButton::Count);

  struct StepState {
    std::bitset<keyCount> keysDown;
    std::bitset<keyCount> keysReleased;
    // Sixteen bits store modifier combos; nonzero also means this key was pressed this step.
    std::array<std::uint16_t, keyCount> keyPressedModifiers{};
    std::bitset<mouseButtonCount> mouseButtonsDown;
    std::bitset<mouseButtonCount> mouseButtonsPressed;
    std::bitset<mouseButtonCount> mouseButtonsReleased;
    std::array<glm::vec2, mouseButtonCount> mouseButtonsPressedPosition{};
    std::array<glm::vec2, mouseButtonCount> mouseButtonsReleasedPosition{};
    glm::vec2 mousePosition{};
    glm::vec2 mouseDelta{};
    glm::vec2 scrollDelta{};
    std::string textInput;
    std::string preeditText;
    std::size_t preeditCaret = 0;
    bool preeditChanged = false;
    bool cancelled = false;
  };

  void recordKey(Key key, bool down, std::optional<Modifier> modifiers) noexcept;

  StepState current_;
  StepState pending_;
};

}  // namespace wyrm::core
