#pragma once

#include <wyrm/core/extent.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wyrm::platform {

enum class Key : std::uint8_t {
  W,
  A,
  S,
  D,
  Q,
  E,
  Escape,
  Left,
  Right,
  Up,
  Down,
  Shift,
  R,
};

struct WindowConfig final {
  core::Extent2D extent{1600, 900};
  std::string title{"Wyrm — The Sun Archive"};
  bool resizable = true;
  bool visible = true;
};

// A resizable, high-DPI GLFW window with no graphics API bound to its client area.
// Create, use and destroy windows on the main thread. Wyrm manages the GLFW lifetime.
class Window final {
 public:
  explicit Window(WindowConfig config = {});
  ~Window();

  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;
  Window(Window&&) = delete;
  Window& operator=(Window&&) = delete;

  void pollEvents() const;
  [[nodiscard]] bool shouldClose() const noexcept;
  void requestClose() noexcept;

  [[nodiscard]] core::Extent2D extent() const noexcept;
  [[nodiscard]] core::Extent2D framebufferExtent() const noexcept;
  void setSize(core::Extent2D extent);
  void setTitle(const std::string& title);
  // Request compositor/window-manager minimization and restoration. A compositor
  // may ignore these requests; query isIconified() and framebufferExtent() for state.
  void minimize() noexcept;
  [[nodiscard]] bool isIconified() const noexcept;
  void restore() noexcept;

  // The returned GLFW-owned name pointers are borrowed until glfwTerminate; pass the list
  // to Device during construction while this Window is alive.
  [[nodiscard]] std::vector<const char*> requiredVulkanInstanceExtensions() const;
  [[nodiscard]] bool keyDown(Key key) const noexcept;
  // Programmatic input is useful for deterministic controls and automated interaction tests.
  void setInjectedKeyDown(Key key, bool down) noexcept;

 private:
  friend class VulkanPresenter;
  [[nodiscard]] void* nativeHandle() const noexcept;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::platform
