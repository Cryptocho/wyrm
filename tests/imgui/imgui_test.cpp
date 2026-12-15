#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/imgui.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>

int main() {
  try {
    wyrm::graphics::Device device({.extent = {320, 240}});
    device.clear({0, 0, 0, 255});

    wyrm::core::InputState input;
    wyrm::imgui::Overlay overlay(device);
    overlay.processInput(input);
    for (int frame = 0; frame < 2; ++frame) {
      overlay.beginFrame({320, 240}, 1.0f / 60.0f);
      if (overlay.beginWindow("ImGui Vulkan smoke")) {
        overlay.text("Dear ImGui is rendering through LVK.");
        (void)overlay.button("A real widget");
      }
      overlay.endWindow();
      overlay.render();
    }

    const auto pixels = device.pixels();
    const bool drewOverlay = std::any_of(pixels.begin(), pixels.end(), [](const wyrm::graphics::Pixel& pixel) {
      return pixel.r != 0 || pixel.g != 0 || pixel.b != 0;
    });
    if (!drewOverlay) {
      throw std::runtime_error("ImGui frame did not change the offscreen color target");
    }
  } catch (const std::exception& error) {
    std::cerr << "ImGui smoke test failed: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
