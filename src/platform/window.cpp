#include <wyrm/platform/window.hpp>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <limits>
#include <bitset>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>

namespace wyrm::platform {
namespace {

constexpr auto keyCount = static_cast<std::size_t>(Key::R) + 1;
std::mutex glfwMutex;
std::size_t liveWindows = 0;

void glfwErrorCallback(int code, const char* description) {
  std::fprintf(stderr, "GLFW error %d: %s\n", code, description ? description : "unknown error");
}

void acquireGlfw() {
  std::lock_guard lock(glfwMutex);
  if (liveWindows == 0) {
    const char* forceX11 = std::getenv("WYRM_TEST_GLFW_X11");
    if (forceX11 && forceX11[0] == '1' && forceX11[1] == '\0') {
      glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
    }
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

int glfwKey(Key key) noexcept {
  switch (key) {
    case Key::W: return GLFW_KEY_W;
    case Key::A: return GLFW_KEY_A;
    case Key::S: return GLFW_KEY_S;
    case Key::D: return GLFW_KEY_D;
    case Key::Q: return GLFW_KEY_Q;
    case Key::E: return GLFW_KEY_E;
    case Key::Escape: return GLFW_KEY_ESCAPE;
    case Key::Left: return GLFW_KEY_LEFT;
    case Key::Right: return GLFW_KEY_RIGHT;
    case Key::Up: return GLFW_KEY_UP;
    case Key::Down: return GLFW_KEY_DOWN;
    case Key::Shift: return GLFW_KEY_LEFT_SHIFT;
    case Key::R: return GLFW_KEY_R;
  }
  return GLFW_KEY_UNKNOWN;
}

std::size_t keyIndex(Key key) noexcept {
  return static_cast<std::size_t>(key);
}

void requireExtent(core::Extent2D extent) {
  if (extent.empty() || extent.width > std::numeric_limits<int>::max() || extent.height > std::numeric_limits<int>::max()) {
    throw std::invalid_argument("window dimensions must be positive and fit in int");
  }
}

}  // namespace

struct Window::Impl final {
  GLFWwindow* window = nullptr;
  std::bitset<keyCount> injectedKeys;
  bool ownsGlfwLease = false;
};

Window::Window(WindowConfig config) : impl_(std::make_unique<Impl>()) {
  requireExtent(config.extent);
  acquireGlfw();
  impl_->ownsGlfwLease = true;

  glfwDefaultWindowHints();
  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);
  glfwWindowHint(GLFW_VISIBLE, config.visible ? GLFW_TRUE : GLFW_FALSE);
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
}

Window::~Window() {
  if (!impl_) {
    return;
  }
  if (impl_->window) {
    glfwDestroyWindow(impl_->window);
  }
  if (impl_->ownsGlfwLease) {
    releaseGlfw();
  }
}

void Window::pollEvents() const {
  glfwPollEvents();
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

void Window::setSize(core::Extent2D extent) {
  requireExtent(extent);
  glfwSetWindowSize(impl_->window, static_cast<int>(extent.width), static_cast<int>(extent.height));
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

void Window::setTitle(const std::string& title) {
  glfwSetWindowTitle(impl_->window, title.c_str());
}

std::vector<const char*> Window::requiredVulkanInstanceExtensions() const {
  std::uint32_t count = 0;
  const char** extensions = glfwGetRequiredInstanceExtensions(&count);
  if (!extensions || count == 0) {
    throw std::runtime_error("GLFW reports that Vulkan is unavailable for the selected window platform");
  }
  return {extensions, extensions + count};
}

bool Window::keyDown(Key key) const noexcept {
  const auto index = keyIndex(key);
  if (index >= keyCount) {
    return false;
  }
  return impl_->injectedKeys.test(index) || glfwGetKey(impl_->window, glfwKey(key)) == GLFW_PRESS;
}

void Window::setInjectedKeyDown(Key key, bool down) noexcept {
  const auto index = keyIndex(key);
  if (index < keyCount) {
    impl_->injectedKeys.set(index, down);
  }
}

void* Window::nativeHandle() const noexcept {
  return impl_->window;
}

}  // namespace wyrm::platform
