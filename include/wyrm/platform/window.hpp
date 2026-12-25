#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/core/input.hpp>

#include <cstdint>
#include <glm/vec2.hpp>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wyrm::platform {

enum class CursorMode : std::uint8_t {
  Normal,
  Hidden,
  Locked,
};

struct WindowConfig final {
  core::Extent2D extent{1600, 900};
  std::string title{"Wyrm"};
  bool resizable = true;
  bool visible = true;
  bool maximized = false;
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

  // Polls GLFW and sends pending keyboard, pointer, scroll, and text events to input.
  // Pointer positions and deltas are in framebuffer pixels (top-left origin, +x right, +y down).
  // GLFW client-area coordinates are scaled by framebufferScale() before entering InputState.
  void pollEvents(core::InputState& input) const;
  // Positions the IME candidate area in framebuffer pixels; nullopt exits text input.
  void setTextInputArea(std::optional<core::TextInputArea> area);
  [[nodiscard]] bool shouldClose() const noexcept;
  void requestClose() noexcept;

  [[nodiscard]] core::Extent2D extent() const noexcept;
  [[nodiscard]] core::Extent2D framebufferExtent() const noexcept;
  // Ratio of framebuffer pixels to GLFW window coordinates; if either extent is zero, returns 1.
  [[nodiscard]] glm::vec2 framebufferScale() const noexcept;
  // GLFW's nominal content scale, useful for UI sizing; pointer coordinates use framebufferScale().
  [[nodiscard]] glm::vec2 contentScale() const noexcept;
  // Sets the windowed client size; fullscreen always uses the current monitor mode.
  void setSize(core::Extent2D extent);
  void setTitle(const std::string& title);
  [[nodiscard]] std::string clipboardText() const;
  void setClipboardText(std::string_view utf8);
  // Request compositor/window-manager minimization and restoration. A compositor
  // may ignore these requests; query isIconified() and framebufferExtent() for state.
  void minimize() noexcept;
  [[nodiscard]] bool isIconified() const noexcept;
  void restore() noexcept;
  // Request window-manager maximization. Without a window manager, Wyrm sizes the
  // window to the current monitor work area as a desktop-sized fallback.
  void setMaximized(bool maximized);
  [[nodiscard]] bool isMaximized() const noexcept;
  // Request borderless fullscreen at the current desktop resolution, without
  // changing display modes. Exiting restores the prior windowed size and state.
  void setFullscreen(bool fullscreen);
  [[nodiscard]] bool isFullscreen() const noexcept;
  void setCursorMode(CursorMode mode) noexcept;

  // The returned GLFW-owned name pointers are borrowed until glfwTerminate; pass the list
  // to Device during construction while this Window is alive.
  [[nodiscard]] std::vector<const char*> requiredVulkanInstanceExtensions() const;

 private:
  friend class VulkanPresenter;
  [[nodiscard]] void* nativeHandle() const noexcept;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::platform
