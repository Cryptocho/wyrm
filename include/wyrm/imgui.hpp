#pragma once

#include <wyrm/core/extent.hpp>

#include <filesystem>
#include <memory>
#include <string_view>

namespace wyrm::core {
class InputState;
}

namespace wyrm::graphics {
class Device;
}

namespace wyrm::platform {
class Window;
}

namespace wyrm::imgui {

// Optional Dear ImGui overlay rendered into the current graphics::Device color target.
// Keep the overlay shorter-lived than its Device and use it on the Device's owning thread.
class Overlay final {
 public:
  explicit Overlay(graphics::Device& device);
  // Loads a user TTF/OTF face at pixelHeight (collectionIndex is zero-based and defaults
  // to the first face). Glyphs are added to the atlas on demand, so CJK fonts do not require
  // preloading a huge Unicode range. A newly used glyph may trigger a synchronized Vulkan
  // atlas update on the frame it first appears.
  Overlay(graphics::Device& device, const std::filesystem::path& userFontPath,
          float pixelHeight = 18.0f, long collectionIndex = 0);
  ~Overlay();

  Overlay(const Overlay&) = delete;
  Overlay& operator=(const Overlay&) = delete;
  Overlay(Overlay&&) = delete;
  Overlay& operator=(Overlay&&) = delete;

  // Call once after each InputState::beginStep(). This queues key, pointer, scroll, and UTF-8
  // text events for the next rendered ImGui frame, avoiding repeated edge events when the
  // renderer draws more than once per fixed simulation step.
  void processInput(const core::InputState& input);
  // Starts a UI frame. The extent and mouse coordinates are in framebuffer pixels. Skip the
  // call while the window is minimized (zero framebuffer size).
  void beginFrame(core::Extent2D framebufferExtent, float deltaSeconds);
  // Convenience overload using Window::framebufferExtent(); DPI scaling is already represented
  // by that extent, so input coordinates are not multiplied a second time.
  void beginFrame(const platform::Window& window, float deltaSeconds);
  // Capture state from the most recently rendered ImGui frame. Query before routing the next
  // simulation step to the game; always pass input to processInput regardless of these values.
  [[nodiscard]] bool capturesMouse() const noexcept;
  [[nodiscard]] bool capturesKeyboard() const noexcept;

  // Opens one window; always pair a call with endWindow(), even when it returns false.
  [[nodiscard]] bool beginWindow(std::string_view title);
  void endWindow();
  // Draws literal UTF-8 text (not a printf-style format string) in the active window.
  // Uses the built-in bitmap font by default, or the optional user font supplied at construction.
  void text(std::string_view utf8);
  // Adds a button to the active window and returns true on activation.
  [[nodiscard]] bool button(std::string_view label);
  // Finalizes this UI frame and submits it to the current device target without waiting.
  void render();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::imgui
