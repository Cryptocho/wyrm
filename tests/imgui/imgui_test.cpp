#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/imgui.hpp>

#include "../../src/imgui/input_transitions.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using wyrm::core::Extent2D;

void testInputTransitionOrder() {
  bool previous = false;
  std::vector<bool> events;
  wyrm::imgui::detail::emitInputTransitions(true, true, false, previous,
                                            [&events](bool down) { events.push_back(down); });
  if (events != std::vector<bool>{true, false} || previous) {
    throw std::runtime_error("same-step key/mouse release did not emit press then release");
  }

  events.clear();
  previous = true;
  wyrm::imgui::detail::emitInputTransitions(true, true, true, previous,
                                            [&events](bool down) { events.push_back(down); });
  if (events != std::vector<bool>{false, true} || !previous) {
    throw std::runtime_error("same-step key/mouse re-press did not preserve final down state");
  }
}

void testInvalidFontCollectionIndices(wyrm::graphics::Device& device) {
  const auto requireRejected = [&device](long index) {
    bool rejected = false;
    try {
      wyrm::imgui::Overlay overlay(device, "font-index-validation-only.ttf", 13.0f, index);
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    if (!rejected) {
      throw std::runtime_error("ImGui accepted an out-of-range font collection index");
    }
  };
  requireRejected(-1);
  if constexpr (std::numeric_limits<long>::max() > std::numeric_limits<int>::max()) {
    requireRejected(std::numeric_limits<long>::max());
  }
}

bool drawFrame(wyrm::imgui::Overlay& overlay, Extent2D extent) {
  overlay.beginFrame(extent, 1.0f / 60.0f);
  bool activated = false;
  if (overlay.beginWindow("ImGui Vulkan smoke")) {
    overlay.text("Inspector · 中文状态 · Dear ImGui");
    activated = overlay.button("A real widget");
  }
  overlay.endWindow();
  overlay.render();
  return activated;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    testInputTransitionOrder();
    wyrm::graphics::DeviceConfig config{.extent = {320, 240}};
    std::filesystem::path userFontPath;
    long userFontFace = 0;
    for (int argument = 1; argument < argc; ++argument) {
      const std::string_view option(argv[argument]);
      if (option == "--validation") {
        config.enableValidation = true;
      } else if (option == "--font" && argument + 1 < argc) {
        userFontPath = argv[++argument];
      } else if (option == "--font-face" && argument + 1 < argc) {
        const std::string_view face(argv[++argument]);
        const auto parsed = std::from_chars(face.data(), face.data() + face.size(), userFontFace);
        if (parsed.ec != std::errc{} || parsed.ptr != face.data() + face.size()) {
          throw std::invalid_argument("font face must be an integer");
        }
      } else {
        throw std::invalid_argument(
            "usage: wyrm_imgui_test [--validation] [--font path] [--font-face index]");
      }
    }
    if (userFontFace != 0 && userFontPath.empty()) {
      throw std::invalid_argument("--font-face requires --font");
    }
    wyrm::graphics::Device device(config);
    testInvalidFontCollectionIndices(device);
    device.clear({0, 0, 0, 255});

    wyrm::core::InputState input;
    if (!userFontPath.empty()) {
      wyrm::imgui::Overlay builtinOverlay(device);
      builtinOverlay.processInput(input);
      device.clear({0, 0, 0, 255});
      (void)drawFrame(builtinOverlay, device.extent());
      device.clear({0, 0, 0, 255});
      (void)drawFrame(builtinOverlay, device.extent());
      const auto builtinPixels = device.pixels();
      if (std::none_of(builtinPixels.begin(), builtinPixels.end(),
                       [](const wyrm::graphics::Pixel& pixel) {
                         return pixel.r != 0 || pixel.g != 0 || pixel.b != 0;
                       })) {
        throw std::runtime_error("ImGui built-in font did not render");
      }
    }

    std::unique_ptr<wyrm::imgui::Overlay> overlay;
    if (userFontPath.empty()) {
      overlay = std::make_unique<wyrm::imgui::Overlay>(device);
    } else {
      overlay = std::make_unique<wyrm::imgui::Overlay>(device, userFontPath, 13.0f, userFontFace);
    }
    overlay->processInput(input);

    const auto drawInputFrame = [&] {
      overlay->processInput(input);
      device.clear({0, 0, 0, 255});
      return drawFrame(*overlay, device.extent());
    };

    (void)drawFrame(*overlay, device.extent());
    bool rejectedSameFrameRender = false;
    try {
      (void)drawFrame(*overlay, device.extent());
    } catch (const std::logic_error&) {
      rejectedSameFrameRender = true;
    }
    if (!rejectedSameFrameRender) {
      throw std::runtime_error("ImGui allowed multiple render submissions in one Device frame");
    }

    device.clear({0, 0, 0, 255});
    (void)drawFrame(*overlay, device.extent());
    const auto pixels = device.pixels();
    const bool drewOverlay = std::any_of(pixels.begin(), pixels.end(), [](const wyrm::graphics::Pixel& pixel) {
      return pixel.r != 0 || pixel.g != 0 || pixel.b != 0;
    });
    if (!drewOverlay) {
      throw std::runtime_error("ImGui frame did not change the offscreen color target");
    }

    // Dear ImGui's default event trickling may spread these taps across frames.
    // Keep processing neutral input steps until the queued release is consumed.
    unsigned int mouseActivations = 0;
    input.setMousePosition({110.0f, 110.0f});
    input.setMouseButton(wyrm::core::MouseButton::Left, true);
    input.setMouseButton(wyrm::core::MouseButton::Left, false);
    input.beginStep();
    mouseActivations += drawInputFrame();
    for (int frame = 0; frame < 4; ++frame) {
      input.beginStep();
      mouseActivations += drawInputFrame();
    }
    if (mouseActivations != 1) {
      throw std::runtime_error("same-step ImGui mouse tap did not activate its button exactly once");
    }
    if (!overlay->capturesMouse()) {
      throw std::runtime_error("ImGui did not request mouse capture while the pointer was over a widget");
    }

    // The final state is down: this step contains release then press. A later
    // release must produce a second click, proving the re-press was not lost.
    mouseActivations = 0;
    input.setMouseButton(wyrm::core::MouseButton::Left, true);
    input.beginStep();
    mouseActivations += drawInputFrame();
    input.setMouseButton(wyrm::core::MouseButton::Left, false);
    input.setMouseButton(wyrm::core::MouseButton::Left, true);
    input.beginStep();
    mouseActivations += drawInputFrame();
    input.setMouseButton(wyrm::core::MouseButton::Left, false);
    input.beginStep();
    mouseActivations += drawInputFrame();
    for (int frame = 0; frame < 4; ++frame) {
      input.beginStep();
      mouseActivations += drawInputFrame();
    }
    if (mouseActivations != 2) {
      throw std::runtime_error("same-step ImGui mouse release/press did not preserve final-down order");
    }

    // Focus cancellation abandons a press held by the overlay instead of turning it into a click.
    input.setMousePosition({110.0f, 110.0f});
    input.setMouseButton(wyrm::core::MouseButton::Left, true);
    input.beginStep();
    (void)drawInputFrame();
    input.cancel();
    input.beginStep();
    if (!input.cancelled()) {
      throw std::runtime_error("injected input cancellation was not delivered by beginStep");
    }
    overlay->processInput(input);
    if (overlay->capturesMouse() || overlay->capturesKeyboard()) {
      throw std::runtime_error("input cancellation did not clear ImGui capture state");
    }
    device.clear({0, 0, 0, 255});
    mouseActivations = drawFrame(*overlay, device.extent());
    input.beginStep();
    if (input.cancelled()) {
      throw std::runtime_error("input cancellation was not a one-step signal");
    }
    mouseActivations += drawInputFrame();
    if (mouseActivations != 0) {
      throw std::runtime_error("focus cancellation activated a held ImGui button");
    }

    // Fresh input arriving after cancellation in the same step is not part of the abandoned
    // gesture and must still be forwarded to ImGui.
    input.cancel();
    input.setMouseButton(wyrm::core::MouseButton::Left, true);
    input.beginStep();
    if (!input.cancelled() || !input.mousePressed(wyrm::core::MouseButton::Left)) {
      throw std::runtime_error("failed to prepare fresh input alongside a cancellation signal");
    }
    (void)drawInputFrame();
    input.setMouseButton(wyrm::core::MouseButton::Left, false);
    input.beginStep();
    mouseActivations = drawInputFrame();
    for (int frame = 0; frame < 4; ++frame) {
      input.beginStep();
      mouseActivations += drawInputFrame();
    }
    if (mouseActivations != 1) {
      throw std::runtime_error("ImGui dropped fresh input delivered in a cancellation step");
    }

    // A same-extent resize is a no-op and must not invalidate an open overlay frame.
    device.clear({0, 0, 0, 255});
    overlay->beginFrame(device.extent(), 1.0f / 60.0f);
    if (overlay->beginWindow("ImGui Vulkan smoke")) {
      overlay->text("Inspector · 中文状态 · Dear ImGui");
      (void)overlay->button("A real widget");
    }
    overlay->endWindow();
    device.resize(device.extent());
    overlay->render();

    // A real resize invalidates an overlay frame recording against the old target.
    device.clear({0, 0, 0, 255});
    overlay->beginFrame(device.extent(), 1.0f / 60.0f);
    if (overlay->beginWindow("ImGui Vulkan smoke")) {
      overlay->text("Inspector · 中文状态 · Dear ImGui");
      (void)overlay->button("A real widget");
    }
    overlay->endWindow();
    const Extent2D oldExtent = device.extent();
    device.resize({oldExtent.width + 1, oldExtent.height});
    bool rejectedResizedFrame = false;
    try {
      overlay->render();
    } catch (const std::logic_error&) {
      rejectedResizedFrame = true;
    }
    if (!rejectedResizedFrame) {
      throw std::runtime_error("ImGui accepted a frame recorded before Device resize");
    }
    input.beginStep();
    (void)drawInputFrame();
  } catch (const std::exception& error) {
    std::cerr << "ImGui smoke test failed: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
