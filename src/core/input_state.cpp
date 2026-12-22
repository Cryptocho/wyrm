#include <wyrm/core/input.hpp>

namespace wyrm::core {
namespace {

[[nodiscard]] constexpr std::size_t index(Key key) noexcept {
  return static_cast<std::size_t>(key);
}

[[nodiscard]] constexpr std::size_t index(MouseButton button) noexcept {
  return static_cast<std::size_t>(button);
}

[[nodiscard]] constexpr std::uint8_t modifierBits(Modifier modifiers) noexcept {
  return static_cast<std::uint8_t>(modifiers);
}

[[nodiscard]] Modifier heldModifiers(const std::bitset<static_cast<std::size_t>(Key::Count)>& keys) noexcept {
  Modifier modifiers = Modifier::None;
  if (keys.test(index(Key::LeftShift)) || keys.test(index(Key::RightShift))) {
    modifiers |= Modifier::Shift;
  }
  if (keys.test(index(Key::LeftControl)) || keys.test(index(Key::RightControl))) {
    modifiers |= Modifier::Control;
  }
  if (keys.test(index(Key::LeftAlt)) || keys.test(index(Key::RightAlt))) {
    modifiers |= Modifier::Alt;
  }
  if (keys.test(index(Key::LeftSuper)) || keys.test(index(Key::RightSuper))) {
    modifiers |= Modifier::Super;
  }
  return modifiers;
}

void appendCodepoint(std::string& text, char32_t codepoint) {
  if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
    codepoint = U'\ufffd';
  }
  if (codepoint <= 0x7f) {
    text.push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7ff) {
    text.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
    text.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else if (codepoint <= 0xffff) {
    text.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
    text.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    text.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else {
    text.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
    text.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
    text.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    text.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  }
}

}  // namespace

void InputState::beginStep() noexcept {
  current_.keysDown = pending_.keysDown;
  current_.keysReleased = pending_.keysReleased;
  current_.keyPressedModifiers = pending_.keyPressedModifiers;
  current_.mouseButtonsDown = pending_.mouseButtonsDown;
  current_.mouseButtonsPressed = pending_.mouseButtonsPressed;
  current_.mouseButtonsReleased = pending_.mouseButtonsReleased;
  current_.mouseButtonsPressedPosition = pending_.mouseButtonsPressedPosition;
  current_.mouseButtonsReleasedPosition = pending_.mouseButtonsReleasedPosition;
  current_.mousePosition = pending_.mousePosition;
  current_.mouseDelta = pending_.mouseDelta;
  current_.scrollDelta = pending_.scrollDelta;
  current_.textInput.swap(pending_.textInput);
  current_.preeditChanged = pending_.preeditChanged;
  if (pending_.preeditChanged) {
    current_.preeditText.swap(pending_.preeditText);
    current_.preeditCaret = pending_.preeditCaret;
  }
  current_.cancelled = pending_.cancelled;

  pending_.keysReleased.reset();
  pending_.keyPressedModifiers.fill(0);
  pending_.mouseButtonsPressed.reset();
  pending_.mouseButtonsReleased.reset();
  pending_.mouseDelta = {};
  pending_.scrollDelta = {};
  pending_.textInput.clear();
  pending_.preeditChanged = false;
  pending_.cancelled = false;
}

bool InputState::keyDown(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keysDown.test(keyIndex);
}

bool InputState::keyPressed(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keyPressedModifiers[keyIndex] != 0;
}

bool InputState::keyPressed(Key key, Modifier modifiers) const noexcept {
  const auto keyIndex = index(key);
  const auto bits = modifierBits(modifiers);
  return keyIndex < keyCount && bits < 16 &&
         (current_.keyPressedModifiers[keyIndex] & (std::uint16_t{1} << bits)) != 0;
}

bool InputState::keyReleased(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keysReleased.test(keyIndex);
}

bool InputState::cancelled() const noexcept {
  return current_.cancelled;
}

bool InputState::mouseDown(MouseButton button) const noexcept {
  const auto buttonIndex = index(button);
  return buttonIndex < mouseButtonCount && current_.mouseButtonsDown.test(buttonIndex);
}

bool InputState::mousePressed(MouseButton button) const noexcept {
  const auto buttonIndex = index(button);
  return buttonIndex < mouseButtonCount && current_.mouseButtonsPressed.test(buttonIndex);
}

bool InputState::mouseReleased(MouseButton button) const noexcept {
  const auto buttonIndex = index(button);
  return buttonIndex < mouseButtonCount && current_.mouseButtonsReleased.test(buttonIndex);
}

glm::vec2 InputState::mousePosition() const noexcept {
  return current_.mousePosition;
}

glm::vec2 InputState::mousePressPosition(MouseButton button) const noexcept {
  const auto buttonIndex = index(button);
  return buttonIndex < mouseButtonCount && current_.mouseButtonsPressed.test(buttonIndex)
             ? current_.mouseButtonsPressedPosition[buttonIndex]
             : glm::vec2{};
}

glm::vec2 InputState::mouseReleasePosition(MouseButton button) const noexcept {
  const auto buttonIndex = index(button);
  return buttonIndex < mouseButtonCount && current_.mouseButtonsReleased.test(buttonIndex)
             ? current_.mouseButtonsReleasedPosition[buttonIndex]
             : glm::vec2{};
}

glm::vec2 InputState::mouseDelta() const noexcept {
  return current_.mouseDelta;
}

glm::vec2 InputState::scrollDelta() const noexcept {
  return current_.scrollDelta;
}

const std::string& InputState::textInput() const noexcept {
  return current_.textInput;
}

const std::string& InputState::preeditText() const noexcept {
  return current_.preeditText;
}

std::size_t InputState::preeditCaret() const noexcept {
  return current_.preeditCaret;
}

bool InputState::preeditChanged() const noexcept {
  return current_.preeditChanged;
}

void InputState::setKey(Key key, bool down) noexcept {
  recordKey(key, down, std::nullopt);
}

void InputState::setKey(Key key, bool down, Modifier modifiers) noexcept {
  recordKey(key, down, modifiers);
}

void InputState::recordKey(Key key, bool down, std::optional<Modifier> modifiers) noexcept {
  const auto keyIndex = index(key);
  if (keyIndex >= keyCount || pending_.keysDown.test(keyIndex) == down) {
    return;
  }
  pending_.keysDown.set(keyIndex, down);
  if (!down) {
    pending_.keysReleased.set(keyIndex);
    return;
  }
  const auto pressModifiers = modifiers.value_or(heldModifiers(pending_.keysDown));
  const auto bits = static_cast<std::uint8_t>(modifierBits(pressModifiers) & 0x0f);
  pending_.keyPressedModifiers[keyIndex] |= static_cast<std::uint16_t>(std::uint16_t{1} << bits);
}

void InputState::setMouseButton(MouseButton button, bool down) noexcept {
  const auto buttonIndex = index(button);
  if (buttonIndex >= mouseButtonCount || pending_.mouseButtonsDown.test(buttonIndex) == down) {
    return;
  }
  pending_.mouseButtonsDown.set(buttonIndex, down);
  if (down) {
    pending_.mouseButtonsPressedPosition[buttonIndex] = pending_.mousePosition;
  } else {
    pending_.mouseButtonsReleasedPosition[buttonIndex] = pending_.mousePosition;
  }
  (down ? pending_.mouseButtonsPressed : pending_.mouseButtonsReleased).set(buttonIndex);
}

void InputState::setMousePosition(glm::vec2 position) noexcept {
  pending_.mousePosition = position;
}

void InputState::addMouseDelta(glm::vec2 delta) noexcept {
  pending_.mouseDelta += delta;
}

void InputState::addScroll(glm::vec2 delta) noexcept {
  pending_.scrollDelta += delta;
}

void InputState::pushText(std::string_view utf8) {
  if (!utf8.empty()) {
    pending_.textInput.append(utf8.data(), utf8.size());
  }
}

void InputState::pushText(char32_t codepoint) {
  appendCodepoint(pending_.textInput, codepoint);
}

void InputState::setPreedit(std::u32string_view text, std::size_t caret) {
  pending_.preeditText.clear();
  pending_.preeditCaret = 0;
  const auto caretIndex = caret < text.size() ? caret : text.size();
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (index == caretIndex) {
      pending_.preeditCaret = pending_.preeditText.size();
    }
    appendCodepoint(pending_.preeditText, text[index]);
  }
  if (caretIndex == text.size()) {
    pending_.preeditCaret = pending_.preeditText.size();
  }
  pending_.preeditChanged = true;
}

void InputState::cancel() noexcept {
  const auto mousePosition = pending_.mousePosition;
  const bool clearPreedit = !current_.preeditText.empty();
  pending_ = {};
  pending_.mousePosition = mousePosition;
  pending_.preeditChanged = clearPreedit;
  pending_.cancelled = true;
}

void InputState::reset() noexcept {
  current_ = {};
  pending_ = {};
}

}  // namespace wyrm::core
