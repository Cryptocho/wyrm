#include <wyrm/platform/window.hpp>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::platform {
namespace {

std::mutex glfwMutex;
std::size_t liveWindows = 0;

void glfwErrorCallback(int code, const char* description) {
  std::fprintf(stderr, "GLFW error %d: %s\n", code, description ? description : "unknown error");
}

void acquireGlfw() {
  std::lock_guard lock(glfwMutex);
  if (liveWindows == 0) {
    glfwSetErrorCallback(glfwErrorCallback);
    if (glfwInit() != GLFW_TRUE) {
      throw std::runtime_error("GLFW initialization failed");
    }
  }
  ++liveWindows;
}

void releaseGlfw() noexcept {
  std::lock_guard lock(glfwMutex);
  if (liveWindows > 0 && --liveWindows == 0) {
    glfwTerminate();
  }
}

glm::vec2 windowFramebufferScale(GLFWwindow* window) noexcept {
  int windowWidth = 0;
  int windowHeight = 0;
  int framebufferWidth = 0;
  int framebufferHeight = 0;
  glfwGetWindowSize(window, &windowWidth, &windowHeight);
  glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
  if (windowWidth <= 0 || windowHeight <= 0 || framebufferWidth <= 0 || framebufferHeight <= 0) {
    return {1.0f, 1.0f};
  }
  return {static_cast<float>(framebufferWidth) / static_cast<float>(windowWidth),
          static_cast<float>(framebufferHeight) / static_cast<float>(windowHeight)};
}

std::optional<core::Key> coreKey(int key) noexcept {
  if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
    return static_cast<core::Key>(static_cast<std::uint16_t>(core::Key::A) + key - GLFW_KEY_A);
  }
  if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
    return static_cast<core::Key>(static_cast<std::uint16_t>(core::Key::Num0) + key - GLFW_KEY_0);
  }
  if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F12) {
    return static_cast<core::Key>(static_cast<std::uint16_t>(core::Key::F1) + key - GLFW_KEY_F1);
  }
  if (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9) {
    return static_cast<core::Key>(static_cast<std::uint16_t>(core::Key::Keypad0) + key - GLFW_KEY_KP_0);
  }
  switch (key) {
    case GLFW_KEY_SPACE: return core::Key::Space;
    case GLFW_KEY_ENTER: return core::Key::Enter;
    case GLFW_KEY_ESCAPE: return core::Key::Escape;
    case GLFW_KEY_TAB: return core::Key::Tab;
    case GLFW_KEY_BACKSPACE: return core::Key::Backspace;
    case GLFW_KEY_DELETE: return core::Key::Delete;
    case GLFW_KEY_INSERT: return core::Key::Insert;
    case GLFW_KEY_HOME: return core::Key::Home;
    case GLFW_KEY_END: return core::Key::End;
    case GLFW_KEY_PAGE_UP: return core::Key::PageUp;
    case GLFW_KEY_PAGE_DOWN: return core::Key::PageDown;
    case GLFW_KEY_LEFT: return core::Key::Left;
    case GLFW_KEY_RIGHT: return core::Key::Right;
    case GLFW_KEY_UP: return core::Key::Up;
    case GLFW_KEY_DOWN: return core::Key::Down;
    case GLFW_KEY_LEFT_SHIFT: return core::Key::LeftShift;
    case GLFW_KEY_RIGHT_SHIFT: return core::Key::RightShift;
    case GLFW_KEY_LEFT_CONTROL: return core::Key::LeftControl;
    case GLFW_KEY_RIGHT_CONTROL: return core::Key::RightControl;
    case GLFW_KEY_LEFT_ALT: return core::Key::LeftAlt;
    case GLFW_KEY_RIGHT_ALT: return core::Key::RightAlt;
    case GLFW_KEY_LEFT_SUPER: return core::Key::LeftSuper;
    case GLFW_KEY_RIGHT_SUPER: return core::Key::RightSuper;
    case GLFW_KEY_MENU: return core::Key::Menu;
    case GLFW_KEY_CAPS_LOCK: return core::Key::CapsLock;
    case GLFW_KEY_SCROLL_LOCK: return core::Key::ScrollLock;
    case GLFW_KEY_NUM_LOCK: return core::Key::NumLock;
    case GLFW_KEY_PRINT_SCREEN: return core::Key::PrintScreen;
    case GLFW_KEY_PAUSE: return core::Key::Pause;
    case GLFW_KEY_APOSTROPHE: return core::Key::Apostrophe;
    case GLFW_KEY_COMMA: return core::Key::Comma;
    case GLFW_KEY_MINUS: return core::Key::Minus;
    case GLFW_KEY_PERIOD: return core::Key::Period;
    case GLFW_KEY_SLASH: return core::Key::Slash;
    case GLFW_KEY_SEMICOLON: return core::Key::Semicolon;
    case GLFW_KEY_EQUAL: return core::Key::Equal;
    case GLFW_KEY_LEFT_BRACKET: return core::Key::LeftBracket;
    case GLFW_KEY_BACKSLASH: return core::Key::Backslash;
    case GLFW_KEY_RIGHT_BRACKET: return core::Key::RightBracket;
    case GLFW_KEY_GRAVE_ACCENT: return core::Key::GraveAccent;
    case GLFW_KEY_KP_DECIMAL: return core::Key::KeypadDecimal;
    case GLFW_KEY_KP_DIVIDE: return core::Key::KeypadDivide;
    case GLFW_KEY_KP_MULTIPLY: return core::Key::KeypadMultiply;
    case GLFW_KEY_KP_SUBTRACT: return core::Key::KeypadSubtract;
    case GLFW_KEY_KP_ADD: return core::Key::KeypadAdd;
    case GLFW_KEY_KP_ENTER: return core::Key::KeypadEnter;
    case GLFW_KEY_KP_EQUAL: return core::Key::KeypadEqual;
  }
  return std::nullopt;
}

std::optional<core::MouseButton> coreMouseButton(int button) noexcept {
  switch (button) {
    case GLFW_MOUSE_BUTTON_LEFT: return core::MouseButton::Left;
    case GLFW_MOUSE_BUTTON_RIGHT: return core::MouseButton::Right;
    case GLFW_MOUSE_BUTTON_MIDDLE: return core::MouseButton::Middle;
    case GLFW_MOUSE_BUTTON_4: return core::MouseButton::Button4;
    case GLFW_MOUSE_BUTTON_5: return core::MouseButton::Button5;
  }
  return std::nullopt;
}

core::Modifier coreModifiers(int mods) noexcept {
  core::Modifier result = core::Modifier::None;
  if ((mods & GLFW_MOD_SHIFT) != 0) result |= core::Modifier::Shift;
  if ((mods & GLFW_MOD_CONTROL) != 0) result |= core::Modifier::Control;
  if ((mods & GLFW_MOD_ALT) != 0) result |= core::Modifier::Alt;
  if ((mods & GLFW_MOD_SUPER) != 0) result |= core::Modifier::Super;
  return result;
}

void requireExtent(core::Extent2D extent) {
  if (extent.empty() || extent.width > std::numeric_limits<int>::max() || extent.height > std::numeric_limits<int>::max()) {
    throw std::invalid_argument("window dimensions must be positive and fit in int");
  }
}

int windowCoordinate(float value, float framebufferScale) noexcept {
  if (!std::isfinite(value) || !std::isfinite(framebufferScale) || framebufferScale <= 0.0f) {
    return 0;
  }
  const double scaled = std::round(static_cast<double>(value) / framebufferScale);
  return static_cast<int>(std::clamp(scaled,
                                     static_cast<double>(std::numeric_limits<int>::min()),
                                     static_cast<double>(std::numeric_limits<int>::max())));
}

int windowDimension(float value, float framebufferScale) noexcept {
  const int dimension = windowCoordinate(value, framebufferScale);
  return value > 0.0f ? std::max(dimension, 1) : 0;
}

struct WindowBounds final {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  bool valid = false;
};

bool hasGlobalWindowPositions() noexcept {
  return glfwGetPlatform() != GLFW_PLATFORM_WAYLAND;
}

WindowBounds windowBounds(GLFWwindow* window) noexcept {
  WindowBounds bounds;
  if (hasGlobalWindowPositions()) glfwGetWindowPos(window, &bounds.x, &bounds.y);
  glfwGetWindowSize(window, &bounds.width, &bounds.height);
  bounds.valid = bounds.width > 0 && bounds.height > 0;
  return bounds;
}

void setWindowBounds(GLFWwindow* window, const WindowBounds& bounds) noexcept {
  if (!bounds.valid) return;
  if (hasGlobalWindowPositions()) glfwSetWindowPos(window, bounds.x, bounds.y);
  glfwSetWindowSize(window, bounds.width, bounds.height);
}

GLFWmonitor* monitorForWindow(GLFWwindow* window) noexcept {
  // Wayland intentionally exposes no global window coordinates, so a window's
  // output cannot be inferred with GLFW until it is already monitor-attached.
  if (!hasGlobalWindowPositions()) return glfwGetPrimaryMonitor();
  int monitorCount = 0;
  GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);
  if (!monitors || monitorCount <= 0) return glfwGetPrimaryMonitor();

  const auto bounds = windowBounds(window);
  const std::int64_t windowLeft = bounds.x;
  const std::int64_t windowTop = bounds.y;
  const std::int64_t windowRight = windowLeft + bounds.width;
  const std::int64_t windowBottom = windowTop + bounds.height;
  GLFWmonitor* bestMonitor = nullptr;
  std::int64_t bestArea = -1;
  for (int index = 0; index < monitorCount; ++index) {
    int x = 0;
    int y = 0;
    glfwGetMonitorPos(monitors[index], &x, &y);
    const GLFWvidmode* mode = glfwGetVideoMode(monitors[index]);
    if (!mode) continue;
    const std::int64_t left = std::max<std::int64_t>(windowLeft, x);
    const std::int64_t top = std::max<std::int64_t>(windowTop, y);
    const std::int64_t right = std::min<std::int64_t>(windowRight,
                                                       static_cast<std::int64_t>(x) + mode->width);
    const std::int64_t bottom = std::min<std::int64_t>(windowBottom,
                                                        static_cast<std::int64_t>(y) + mode->height);
    const std::int64_t area = std::max<std::int64_t>(0, right - left) *
                              std::max<std::int64_t>(0, bottom - top);
    if (area > bestArea) {
      bestArea = area;
      bestMonitor = monitors[index];
    }
  }
  return bestMonitor ? bestMonitor : glfwGetPrimaryMonitor();
}

WindowBounds monitorWorkArea(GLFWmonitor* monitor) noexcept {
  WindowBounds area;
  if (!monitor) return area;
  glfwGetMonitorWorkarea(monitor, &area.x, &area.y, &area.width, &area.height);
  if (area.width <= 0 || area.height <= 0) {
    const GLFWvidmode* mode = glfwGetVideoMode(monitor);
    if (!mode) return {};
    if (hasGlobalWindowPositions()) glfwGetMonitorPos(monitor, &area.x, &area.y);
    area.width = mode->width;
    area.height = mode->height;
  }
  area.valid = true;
  return area;
}

}  // namespace

struct Window::Impl final {
  struct FullscreenRestore final {
    WindowBounds bounds;
    bool maximized = false;
  };
  struct KeyChange final {
    core::Key key;
    bool down;
    core::Modifier modifiers;
  };
  struct ButtonChange final {
    core::MouseButton button;
    bool down;
    glm::vec2 position;
  };

  GLFWwindow* window = nullptr;
  bool ownsGlfwLease = false;
  bool maximizeFallback = false;
  bool maximizeRequestPending = false;
  WindowBounds normalBounds;
  std::optional<FullscreenRestore> fullscreenRestore;
  std::vector<KeyChange> pendingKeys;
  std::vector<ButtonChange> pendingButtons;
  std::optional<core::TextInputArea> textInputArea;
  glm::vec2 pendingCursorPosition{0.0f};
  glm::vec2 pendingCursorDelta{0.0f};
  glm::vec2 pendingScrollDelta{0.0f};
  std::u32string pendingText;
  std::u32string pendingPreedit;
  std::size_t pendingPreeditCaret = 0;
  std::exception_ptr callbackError;
  bool pendingCursorPositionValid = false;
  bool cancelInputPending = false;
  bool preeditPending = false;
  bool resettingTextInput = false;
  bool focused = false;
  bool textInputAreaConfigured = false;
  bool textInputAreaNeedsRefresh = false;
  std::optional<bool> textInputFocused;
  std::array<int, 4> preeditCursorRectangle{};
  bool preeditCursorRectangleValid = false;
  glm::vec2 lastCursorPosition{0.0f};
  glm::vec2 lastCursorScale{1.0f};
  bool hasCursorPosition = false;

  static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
  static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);
  static void cursorPositionCallback(GLFWwindow* window, double x, double y);
  static void scrollCallback(GLFWwindow* window, double x, double y);
  static void characterCallback(GLFWwindow* window, unsigned int codepoint);
  static void focusCallback(GLFWwindow* window, int focused);
  static void positionCallback(GLFWwindow* window, int x, int y);
  static void sizeCallback(GLFWwindow* window, int width, int height);
  static void maximizeCallback(GLFWwindow* window, int maximized);
  static void preeditCallback(GLFWwindow* window, int count, unsigned int* text,
                              int blockCount, int* blockSizes, int focusedBlock, int caret);
  void synchronizeTextInput() noexcept;
  [[nodiscard]] bool isMaximized() const noexcept;
  void trackNormalBounds() noexcept;
  void maximize(bool rememberBounds);
  void restoreWindowed() noexcept;
};

namespace {

template <typename Callback>
void captureCallbackError(auto& state, Callback&& callback) noexcept {
  try {
    std::forward<Callback>(callback)();
  } catch (...) {
    if (!state.callbackError) state.callbackError = std::current_exception();
  }
}

}  // namespace

bool Window::Impl::isMaximized() const noexcept {
  return !fullscreenRestore &&
         (maximizeFallback || glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_TRUE);
}

void Window::Impl::trackNormalBounds() noexcept {
  if (!fullscreenRestore && !maximizeFallback && !maximizeRequestPending &&
      glfwGetWindowAttrib(window, GLFW_MAXIMIZED) != GLFW_TRUE) {
    normalBounds = windowBounds(window);
  }
}

void Window::Impl::maximize(bool rememberBounds) {
  if (rememberBounds && !isMaximized()) normalBounds = windowBounds(window);
  maximizeFallback = false;
  maximizeRequestPending = true;
  glfwMaximizeWindow(window);
  if (glfwGetPlatform() != GLFW_PLATFORM_X11) {
    glfwPollEvents();
    maximizeRequestPending = false;
    return;
  }

  // X11 window managers acknowledge asynchronously. Give one time to resize
  // before treating a missing manager (e.g. Xvfb) as a reason for the fallback.
  const auto area = monitorWorkArea(monitorForWindow(window));
  const auto initialBounds = windowBounds(window);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  do {
    glfwPollEvents();
    const auto currentBounds = windowBounds(window);
    const bool changedSize = currentBounds.width != initialBounds.width ||
                             currentBounds.height != initialBounds.height;
    const auto closeToWorkArea = [&] {
      if (!area.valid) return false;
      const int widthTolerance = std::max(96, area.width / 8);
      const int heightTolerance = std::max(96, area.height / 8);
      return std::abs(currentBounds.width - area.width) <= widthTolerance &&
             std::abs(currentBounds.height - area.height) <= heightTolerance;
    };
    if (glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_TRUE &&
        (changedSize || closeToWorkArea())) {
      maximizeRequestPending = false;
      return;
    }
    if (std::chrono::steady_clock::now() >= deadline) break;
    glfwWaitEventsTimeout(0.01);
  } while (true);

  maximizeRequestPending = false;
  if (area.valid) {
    setWindowBounds(window, area);
    maximizeFallback = true;
  }
}

void Window::Impl::restoreWindowed() noexcept {
  const bool usedFallback = maximizeFallback;
  maximizeFallback = false;
  glfwRestoreWindow(window);
  if (usedFallback) setWindowBounds(window, normalBounds);
}

void Window::Impl::synchronizeTextInput() noexcept {
  if (!textInputAreaConfigured) return;
  const bool shouldFocus = focused && !textInputAreaNeedsRefresh && textInputArea.has_value();
  const bool focusChanged = !textInputFocused || shouldFocus != *textInputFocused;
  if (focusChanged) {
    glfwSetTextInputFocus(window, shouldFocus ? GLFW_TRUE : GLFW_FALSE);
    textInputFocused = shouldFocus;
  }
  if (!shouldFocus) return;

  const auto scale = windowFramebufferScale(window);
  const auto& area = *textInputArea;
  const std::array<int, 4> rectangle{
      windowCoordinate(area.x, scale.x), windowCoordinate(area.y, scale.y),
      windowDimension(area.width, scale.x), windowDimension(area.height, scale.y)};
  if (focusChanged || !preeditCursorRectangleValid || rectangle != preeditCursorRectangle) {
    glfwSetPreeditCursorRectangle(window, rectangle[0], rectangle[1], rectangle[2], rectangle[3]);
    preeditCursorRectangle = rectangle;
    preeditCursorRectangleValid = true;
  }
}

void Window::Impl::keyCallback(GLFWwindow* window, int key, int, int action, int mods) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl || (action != GLFW_PRESS && action != GLFW_RELEASE)) return;
  const auto mapped = coreKey(key);
  if (!mapped) return;
  captureCallbackError(*impl, [&] {
    impl->pendingKeys.push_back({*mapped, action == GLFW_PRESS, coreModifiers(mods)});
  });
}

void Window::Impl::mouseButtonCallback(GLFWwindow* window, int button, int action, int) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl || (action != GLFW_PRESS && action != GLFW_RELEASE)) return;
  const auto mapped = coreMouseButton(button);
  if (!mapped) return;
  double cursorX = 0.0;
  double cursorY = 0.0;
  glfwGetCursorPos(window, &cursorX, &cursorY);
  const auto scale = windowFramebufferScale(window);
  const glm::vec2 position{static_cast<float>(cursorX) * scale.x, static_cast<float>(cursorY) * scale.y};
  captureCallbackError(*impl, [&] {
    impl->pendingButtons.push_back({*mapped, action == GLFW_PRESS, position});
  });
}

void Window::Impl::cursorPositionCallback(GLFWwindow* window, double x, double y) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl || !impl->focused) return;
  const auto scale = windowFramebufferScale(window);
  const glm::vec2 position{static_cast<float>(x) * scale.x, static_cast<float>(y) * scale.y};
  captureCallbackError(*impl, [&] {
    impl->pendingCursorPosition = position;
    impl->pendingCursorPositionValid = true;
    if (impl->hasCursorPosition && impl->lastCursorScale.x == scale.x &&
        impl->lastCursorScale.y == scale.y) {
      impl->pendingCursorDelta += position - impl->lastCursorPosition;
    }
    impl->lastCursorPosition = position;
    impl->lastCursorScale = scale;
    impl->hasCursorPosition = true;
  });
}

void Window::Impl::scrollCallback(GLFWwindow* window, double x, double y) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl) return;
  captureCallbackError(*impl, [&] {
    impl->pendingScrollDelta += glm::vec2{static_cast<float>(x), static_cast<float>(y)};
  });
}

void Window::Impl::characterCallback(GLFWwindow* window, unsigned int codepoint) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  // Some platforms report a discarded composition as committed text while focus resets.
  if (!impl || impl->resettingTextInput) return;
  captureCallbackError(*impl, [&] {
    impl->pendingText.push_back(static_cast<char32_t>(codepoint));
  });
}

void Window::Impl::focusCallback(GLFWwindow* window, int focused) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl) return;
  impl->focused = focused == GLFW_TRUE;
  impl->hasCursorPosition = false;
  if (!impl->focused) {
    impl->pendingKeys.clear();
    impl->pendingButtons.clear();
    impl->pendingCursorPositionValid = false;
    impl->pendingCursorDelta = {};
    impl->pendingScrollDelta = {};
    impl->pendingText.clear();
    impl->pendingPreedit.clear();
    impl->preeditPending = false;
    impl->cancelInputPending = true;
    if (impl->textInputAreaConfigured) impl->textInputAreaNeedsRefresh = true;
  }
  impl->synchronizeTextInput();
}

void Window::Impl::positionCallback(GLFWwindow* window, int, int) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (impl) impl->trackNormalBounds();
}

void Window::Impl::sizeCallback(GLFWwindow* window, int, int) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (impl) impl->trackNormalBounds();
}

void Window::Impl::maximizeCallback(GLFWwindow* window, int) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (impl) impl->maximizeFallback = false;
}

void Window::Impl::preeditCallback(GLFWwindow* window, int count, unsigned int* text,
                                   int, int*, int, int caret) {
  auto* impl = static_cast<Impl*>(glfwGetWindowUserPointer(window));
  if (!impl || !impl->focused || !impl->textInputArea) return;
  captureCallbackError(*impl, [&] {
    impl->preeditPending = false;
    impl->pendingPreedit.clear();
    if (text) {
      for (int index = 0; index < count; ++index) {
        impl->pendingPreedit.push_back(static_cast<char32_t>(text[index]));
      }
    }
    const auto textCount = impl->pendingPreedit.size();
    impl->pendingPreeditCaret =
        caret > 0 ? std::min(static_cast<std::size_t>(caret), textCount) : 0;
    impl->preeditPending = true;
  });
}

Window::Window(WindowConfig config) : impl_(std::make_unique<Impl>()) {
  requireExtent(config.extent);
  acquireGlfw();
  impl_->ownsGlfwLease = true;

  glfwDefaultWindowHints();
  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);
  glfwWindowHint(GLFW_VISIBLE, config.visible ? GLFW_TRUE : GLFW_FALSE);
  glfwWindowHint(GLFW_MAXIMIZED, config.maximized ? GLFW_TRUE : GLFW_FALSE);
#if defined(GLFW_SCALE_TO_MONITOR)
  glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif

  impl_->window = glfwCreateWindow(static_cast<int>(config.extent.width),
                                   static_cast<int>(config.extent.height),
                                   config.title.c_str(),
                                   nullptr,
                                   nullptr);
  if (!impl_->window) {
    releaseGlfw();
    impl_->ownsGlfwLease = false;
    throw std::runtime_error("GLFW failed to create a Vulkan-compatible window");
  }
  glfwSetWindowUserPointer(impl_->window, impl_.get());
  glfwSetKeyCallback(impl_->window, Impl::keyCallback);
  glfwSetMouseButtonCallback(impl_->window, Impl::mouseButtonCallback);
  glfwSetCursorPosCallback(impl_->window, Impl::cursorPositionCallback);
  glfwSetScrollCallback(impl_->window, Impl::scrollCallback);
  glfwSetCharCallback(impl_->window, Impl::characterCallback);
  glfwSetWindowFocusCallback(impl_->window, Impl::focusCallback);
  glfwSetWindowPosCallback(impl_->window, Impl::positionCallback);
  glfwSetWindowSizeCallback(impl_->window, Impl::sizeCallback);
  glfwSetWindowMaximizeCallback(impl_->window, Impl::maximizeCallback);
  glfwSetPreeditCallback(impl_->window, Impl::preeditCallback);
  impl_->focused = glfwGetWindowAttrib(impl_->window, GLFW_FOCUSED) == GLFW_TRUE;
  impl_->normalBounds = windowBounds(impl_->window);
  if (config.maximized) impl_->maximize(true);
}

Window::~Window() {
  if (!impl_) {
    return;
  }
  if (impl_->window) {
    glfwSetWindowUserPointer(impl_->window, nullptr);
    glfwDestroyWindow(impl_->window);
  }
  if (impl_->ownsGlfwLease) {
    releaseGlfw();
  }
}

void Window::pollEvents(core::InputState& input) const {
  glfwPollEvents();
  if (impl_->focused) {
    double cursorX = 0.0;
    double cursorY = 0.0;
    glfwGetCursorPos(impl_->window, &cursorX, &cursorY);
    Impl::cursorPositionCallback(impl_->window, cursorX, cursorY);
  }

  if (impl_->cancelInputPending) {
    input.cancel();
    impl_->cancelInputPending = false;
  }
  for (const auto& change : impl_->pendingKeys) {
    input.setKey(change.key, change.down, change.modifiers);
  }
  impl_->pendingKeys.clear();
  for (const auto& change : impl_->pendingButtons) {
    input.setMousePosition(change.position);
    input.setMouseButton(change.button, change.down);
  }
  impl_->pendingButtons.clear();
  if (impl_->pendingCursorPositionValid) input.setMousePosition(impl_->pendingCursorPosition);
  impl_->pendingCursorPositionValid = false;
  input.addMouseDelta(impl_->pendingCursorDelta);
  impl_->pendingCursorDelta = {};
  input.addScroll(impl_->pendingScrollDelta);
  impl_->pendingScrollDelta = {};
  for (const char32_t codepoint : impl_->pendingText) input.pushText(codepoint);
  impl_->pendingText.clear();
  if (impl_->preeditPending) {
    input.setPreedit(impl_->pendingPreedit, impl_->pendingPreeditCaret);
  }
  impl_->pendingPreedit.clear();
  impl_->preeditPending = false;
  const auto callbackError = std::exchange(impl_->callbackError, nullptr);
  if (callbackError) std::rethrow_exception(callbackError);
}

void Window::setTextInputArea(std::optional<core::TextInputArea> area) {
  const bool resetTextInput =
      impl_->textInputArea && (!area || impl_->textInputArea->focusId != area->focusId);
  if (resetTextInput) {
    impl_->pendingPreedit.clear();
    impl_->pendingPreeditCaret = 0;
    impl_->preeditPending = true;
  }
  if (resetTextInput && impl_->textInputFocused.value_or(false)) {
    // A geometry update only moves the candidate rectangle. Ending or changing
    // fields needs a fresh IME session so old composition cannot leak forward.
    impl_->resettingTextInput = true;
    glfwSetTextInputFocus(impl_->window, GLFW_FALSE);
    impl_->resettingTextInput = false;
    impl_->textInputFocused = false;
  }
  impl_->textInputArea = area;
  impl_->textInputAreaConfigured = true;
  if (impl_->focused) impl_->textInputAreaNeedsRefresh = false;
  impl_->synchronizeTextInput();
}

bool Window::shouldClose() const noexcept {
  return glfwWindowShouldClose(impl_->window) == GLFW_TRUE;
}

void Window::requestClose() noexcept {
  glfwSetWindowShouldClose(impl_->window, GLFW_TRUE);
}

core::Extent2D Window::extent() const noexcept {
  int width = 0;
  int height = 0;
  glfwGetWindowSize(impl_->window, &width, &height);
  return {static_cast<std::uint32_t>(width > 0 ? width : 0), static_cast<std::uint32_t>(height > 0 ? height : 0)};
}

core::Extent2D Window::framebufferExtent() const noexcept {
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(impl_->window, &width, &height);
  return {static_cast<std::uint32_t>(width > 0 ? width : 0), static_cast<std::uint32_t>(height > 0 ? height : 0)};
}

glm::vec2 Window::framebufferScale() const noexcept {
  const auto windowSize = extent();
  const auto pixels = framebufferExtent();
  if (windowSize.empty() || pixels.empty()) return {1.0f, 1.0f};
  return {static_cast<float>(pixels.width) / static_cast<float>(windowSize.width),
          static_cast<float>(pixels.height) / static_cast<float>(windowSize.height)};
}

glm::vec2 Window::contentScale() const noexcept {
  float x = 1.0f;
  float y = 1.0f;
  glfwGetWindowContentScale(impl_->window, &x, &y);
  return {x > 0.0f ? x : 1.0f, y > 0.0f ? y : 1.0f};
}

void Window::setSize(core::Extent2D extent) {
  requireExtent(extent);
  if (impl_->fullscreenRestore) return;
  glfwSetWindowSize(impl_->window, static_cast<int>(extent.width), static_cast<int>(extent.height));
  impl_->trackNormalBounds();
}

void Window::minimize() noexcept {
  glfwIconifyWindow(impl_->window);
}

bool Window::isIconified() const noexcept {
  return glfwGetWindowAttrib(impl_->window, GLFW_ICONIFIED) == GLFW_TRUE;
}

void Window::restore() noexcept {
  glfwRestoreWindow(impl_->window);
}

void Window::setMaximized(bool maximized) {
  if (impl_->fullscreenRestore) setFullscreen(false);
  if (impl_->isMaximized() == maximized) return;
  if (maximized) {
    impl_->maximize(true);
  } else {
    impl_->restoreWindowed();
  }
}

bool Window::isMaximized() const noexcept {
  return impl_->isMaximized();
}

void Window::setFullscreen(bool fullscreen) {
  if (impl_->fullscreenRestore.has_value() == fullscreen) return;
  if (fullscreen) {
    GLFWmonitor* monitor = monitorForWindow(impl_->window);
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    if (!monitor || !mode || mode->width <= 0 || mode->height <= 0) return;

    const bool wasMaximized = impl_->isMaximized();
    impl_->fullscreenRestore = Impl::FullscreenRestore{
        .bounds = wasMaximized && impl_->normalBounds.valid
                      ? impl_->normalBounds
                      : windowBounds(impl_->window),
        .maximized = wasMaximized,
    };
    int x = 0;
    int y = 0;
    if (hasGlobalWindowPositions()) glfwGetMonitorPos(monitor, &x, &y);
    // Attach to the selected monitor at its already-active desktop mode. This
    // gives GLFW/Wayland a real borderless fullscreen surface without selecting
    // a different resolution or refresh rate.
    const int refreshRate = mode->refreshRate > 0 ? mode->refreshRate : GLFW_DONT_CARE;
    glfwSetWindowMonitor(impl_->window, monitor, x, y, mode->width, mode->height,
                         refreshRate);
    impl_->maximizeFallback = false;
    return;
  }

  const auto previous = impl_->fullscreenRestore;
  impl_->fullscreenRestore.reset();
  impl_->maximizeFallback = false;
  if (previous && previous->maximized) {
    glfwSetWindowMonitor(impl_->window, nullptr, previous->bounds.x, previous->bounds.y,
                         previous->bounds.width, previous->bounds.height, GLFW_DONT_CARE);
    impl_->maximize(false);
  } else {
    if (previous && previous->bounds.valid) {
      glfwSetWindowMonitor(impl_->window, nullptr, previous->bounds.x, previous->bounds.y,
                           previous->bounds.width, previous->bounds.height, GLFW_DONT_CARE);
    } else {
      glfwRestoreWindow(impl_->window);
    }
  }
}

bool Window::isFullscreen() const noexcept {
  return impl_->fullscreenRestore.has_value();
}

void Window::setCursorMode(CursorMode mode) noexcept {
  int glfwMode = GLFW_CURSOR_NORMAL;
  switch (mode) {
    case CursorMode::Normal: glfwMode = GLFW_CURSOR_NORMAL; break;
    case CursorMode::Hidden: glfwMode = GLFW_CURSOR_HIDDEN; break;
    case CursorMode::Locked: glfwMode = GLFW_CURSOR_DISABLED; break;
  }
  impl_->hasCursorPosition = false;
  impl_->pendingCursorDelta = {};
  impl_->pendingCursorPositionValid = false;
  glfwSetInputMode(impl_->window, GLFW_CURSOR, glfwMode);
}

void Window::setTitle(const std::string& title) {
  glfwSetWindowTitle(impl_->window, title.c_str());
}

std::string Window::clipboardText() const {
  const char* text = glfwGetClipboardString(impl_->window);
  return text ? std::string{text} : std::string{};
}

void Window::setClipboardText(std::string_view utf8) {
  const std::string text{utf8};
  glfwSetClipboardString(impl_->window, text.c_str());
}

std::vector<const char*> Window::requiredVulkanInstanceExtensions() const {
  std::uint32_t count = 0;
  const char** extensions = glfwGetRequiredInstanceExtensions(&count);
  if (!extensions || count == 0) {
    throw std::runtime_error("GLFW reports that Vulkan is unavailable for the selected window platform");
  }
  return {extensions, extensions + count};
}

void* Window::nativeHandle() const noexcept {
  return impl_->window;
}

}  // namespace wyrm::platform
