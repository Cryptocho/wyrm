#include <wyrm/core/input.hpp>

namespace wyrm::core {
namespace {

[[nodiscard]] constexpr std::size_t index(Key key) noexcept {
  return static_cast<std::size_t>(key);
}

[[nodiscard]] constexpr std::size_t index(MouseButton button) noexcept {
  return static_cast<std::size_t>(button);
}

}  // namespace

void InputState::beginStep() noexcept {
  current_.keysDown = pending_.keysDown;
  current_.keysPressed = pending_.keysPressed;
  current_.keysReleased = pending_.keysReleased;
  current_.mouseButtonsDown = pending_.mouseButtonsDown;
  current_.mouseButtonsPressed = pending_.mouseButtonsPressed;
  current_.mouseButtonsReleased = pending_.mouseButtonsReleased;
  current_.mousePosition = pending_.mousePosition;
  current_.mouseDelta = pending_.mouseDelta;
  current_.scrollDelta = pending_.scrollDelta;
  current_.textInput.swap(pending_.textInput);

  pending_.keysPressed.reset();
  pending_.keysReleased.reset();
  pending_.mouseButtonsPressed.reset();
  pending_.mouseButtonsReleased.reset();
  pending_.mouseDelta = {};
  pending_.scrollDelta = {};
  pending_.textInput.clear();
}

bool InputState::keyDown(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keysDown.test(keyIndex);
}

bool InputState::keyPressed(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keysPressed.test(keyIndex);
}

bool InputState::keyReleased(Key key) const noexcept {
  const auto keyIndex = index(key);
  return keyIndex < keyCount && current_.keysReleased.test(keyIndex);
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

glm::vec2 InputState::mouseDelta() const noexcept {
  return current_.mouseDelta;
}

glm::vec2 InputState::scrollDelta() const noexcept {
  return current_.scrollDelta;
}

const std::string& InputState::textInput() const noexcept {
  return current_.textInput;
}

void InputState::setKey(Key key, bool down) noexcept {
  const auto keyIndex = index(key);
  if (keyIndex >= keyCount || pending_.keysDown.test(keyIndex) == down) {
    return;
  }
  pending_.keysDown.set(keyIndex, down);
  (down ? pending_.keysPressed : pending_.keysReleased).set(keyIndex);
}

void InputState::setMouseButton(MouseButton button, bool down) noexcept {
  const auto buttonIndex = index(button);
  if (buttonIndex >= mouseButtonCount || pending_.mouseButtonsDown.test(buttonIndex) == down) {
    return;
  }
  pending_.mouseButtonsDown.set(buttonIndex, down);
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
  if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
    codepoint = U'\ufffd';
  }
  if (codepoint <= 0x7f) {
    pending_.textInput.push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7ff) {
    pending_.textInput.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
    pending_.textInput.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else if (codepoint <= 0xffff) {
    pending_.textInput.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
    pending_.textInput.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    pending_.textInput.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else {
    pending_.textInput.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
    pending_.textInput.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
    pending_.textInput.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    pending_.textInput.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  }
}

void InputState::reset() noexcept {
  current_ = {};
  pending_ = {};
}

}  // namespace wyrm::core
