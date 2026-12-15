#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/imgui.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) {
  try {
    wyrm::graphics::DeviceConfig config{.extent = {320, 240}};
    if (argc == 2 && std::string_view(argv[1]) == "--validation") {
      config.enableValidation = true;
    } else if (argc != 1) {
      throw std::invalid_argument("usage: wyrm_imgui_test [--validation]");
    }
    wyrm::graphics::Device device(config);
    device.clear({0, 0, 0, 255});

    wyrm::core::InputState input;
    wyrm::imgui::Overlay overlay(device);
    overlay.processInput(input);

    const auto drawFrame = [&] {
      overlay.beginFrame({320, 240}, 1.0f / 60.0f);
      if (overlay.beginWindow("ImGui Vulkan smoke")) {
        overlay.text("Dear ImGui is rendering through LVK.");
        (void)overlay.button("A real widget");
      }
      overlay.endWindow();
      overlay.render();
    };

    drawFrame();
    bool rejectedSameFrameRender = false;
    try {
      drawFrame();
    } catch (const std::logic_error&) {
      rejectedSameFrameRender = true;
    }
    if (!rejectedSameFrameRender) {
      throw std::runtime_error("ImGui allowed multiple render submissions in one Device frame");
    }

    device.clear({0, 0, 0, 255});
    drawFrame();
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
