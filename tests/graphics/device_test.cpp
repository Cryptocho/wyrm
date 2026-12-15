#include <wyrm/graphics/device.hpp>

#include "graphics/device_access.hpp"

#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool expect(bool condition, std::string_view message) {
  if (condition) {
    return true;
  }
  std::cerr << "graphics test failed: " << message << '\n';
  return false;
}

template<typename Exception, typename Callable>
bool expectThrows(Callable&& callable, std::string_view message) {
  try {
    callable();
  } catch (const Exception&) {
    return true;
  } catch (const std::exception& error) {
    std::cerr << "graphics test failed: " << message << " threw unexpected exception: " << error.what() << '\n';
    return false;
  }
  std::cerr << "graphics test failed: " << message << " did not throw\n";
  return false;
}

bool nearByte(std::uint8_t value, std::uint8_t expected) {
  const int difference = static_cast<int>(value) - static_cast<int>(expected);
  return difference >= -1 && difference <= 1;
}

bool testTransferLimits() {
  bool passed = true;
  passed &= expectThrows<std::invalid_argument>([] { wyrm::graphics::checkTransferExtent({0, 1}); }, "zero transfer extent");
  passed &= expectThrows<std::invalid_argument>([] { wyrm::graphics::checkTransferExtent({4096, 7681}); }, "oversized RGBA8 transfer");
  try {
    wyrm::graphics::checkTransferExtent({4096, 7680});
  } catch (const std::exception& error) {
    std::cerr << "graphics test failed: 120 MiB transfer boundary was rejected: " << error.what() << '\n';
    passed = false;
  }
  return passed;
}

bool testExtensionValidation() {
  bool passed = true;
  constexpr const char* unavailableInstanceExtension[] = {"VK_WYRM_unavailable_instance_extension"};
  wyrm::graphics::DeviceConfig instanceConfig;
  instanceConfig.extent = {1, 1};
  instanceConfig.instanceExtensions = unavailableInstanceExtension;
  passed &= expectThrows<std::invalid_argument>([&] { wyrm::graphics::Device device(instanceConfig); },
                                                "unavailable Vulkan instance extension");


  std::array<std::string, 33> extensionStorage;
  std::array<const char*, 33> tooManyExtensions{};
  for (std::size_t index = 0; index < extensionStorage.size(); ++index) {
    extensionStorage[index] = "VK_WYRM_test_extension_" + std::to_string(index);
    tooManyExtensions[index] = extensionStorage[index].c_str();
  }
  wyrm::graphics::DeviceConfig oversizedConfig;
  oversizedConfig.extent = {1, 1};
  oversizedConfig.instanceExtensions = tooManyExtensions;
  passed &= expectThrows<std::invalid_argument>([&] { wyrm::graphics::Device device(oversizedConfig); },
                                                "oversized Vulkan extension list");
  return passed;
}

bool testDeviceLifecycleAndPixels(bool enableValidation, bool enableValidationSync) {
  bool passed = true;
  {
    wyrm::graphics::Device device({.extent = {4, 3}, .enableValidation = enableValidation,
                                   .enableValidationSync = enableValidationSync});
    passed &= expect(wyrm::graphics::frameSlotCount(device) == 1 &&
                         wyrm::graphics::frameSlot(device) == 0,
                     "original Device configuration defaults to one selected frame slot");
    passed &= expect(device.trackedResourceCount() == 2 && device.trackedResourceBytes() == 96,
                     "single-slot target resource diagnostics");
    passed &= expectThrows<std::runtime_error>([] { wyrm::graphics::Device second({.extent = {1, 1}}); },
                                                "second simultaneous LVK context");

    device.clear({255, 64, 32, 128});
    auto pixels = device.pixels();
    passed &= expect(pixels.size() == 12, "initial color target readback size");
    if (!pixels.empty()) {
      passed &= expect(nearByte(pixels[0].r, 255) && nearByte(pixels[0].g, 64) && nearByte(pixels[0].b, 32) &&
                           nearByte(pixels[0].a, 128),
                       "straight-alpha pixels round-trip through premultiplied target");
    }

    device.clear({200, 100, 50, 0});
    pixels = device.pixels();
    if (!pixels.empty()) {
      passed &= expect(pixels[0] == wyrm::graphics::Pixel{0, 0, 0, 0}, "transparent clear unpremultiplies to transparent black");
    }

    device.clear({17, 45, 230, 255});
    pixels = device.pixels();
    if (!pixels.empty()) {
      passed &= expect(pixels[0] == wyrm::graphics::Pixel{17, 45, 230, 255}, "opaque clear remains byte-exact");
    }

    device.resize({3, 2});
    passed &= expect(device.extent().width == 3 && device.extent().height == 2, "resize updates the public extent");
    pixels = device.pixels();
    passed &= expect(pixels.size() == 6, "resize recreates the color readback extent");
    if (!pixels.empty()) {
      passed &= expect(pixels[0] == wyrm::graphics::Pixel{}, "resized target starts cleared");
    }
  }

  {
    wyrm::graphics::Device reopened({.extent = {1, 1}, .enableValidation = enableValidation,
                                     .enableValidationSync = enableValidationSync});
    reopened.clear({8, 9, 10, 255});
    const auto pixels = reopened.pixels();
    passed &= expect(pixels.size() == 1 && pixels[0] == wyrm::graphics::Pixel{8, 9, 10, 255},
                     "LVK context can be recreated after Device teardown");
  }
  return passed;
}
bool testFrameSlotConfiguration() {
  bool passed = true;
  wyrm::graphics::DeviceConfig config;
  config.framesInFlight = 0;
  passed &= expectThrows<std::invalid_argument>([&] { wyrm::graphics::Device device(config); },
                                                "zero frame slots");
  config.framesInFlight = 3;
  passed &= expectThrows<std::invalid_argument>([&] { wyrm::graphics::Device device(config); },
                                                "more than two frame slots");
  config = {};
  config.enableValidationSync = true;
  passed &= expectThrows<std::invalid_argument>([&] { wyrm::graphics::Device device(config); },
                                                "synchronization validation without validation layers");
  return passed;
}

bool testDeviceFrameSlots() {
  bool passed = true;
  wyrm::graphics::Device device({.extent = {4, 3}, .framesInFlight = 2});
  passed &= expect(wyrm::graphics::frameSlotCount(device) == 2 &&
                       wyrm::graphics::frameSlot(device) == 0,
                   "two frame slots are created with slot zero selected");
  passed &= expect(device.trackedResourceCount() == 4 && device.trackedResourceBytes() == 192,
                   "two-slot target resource diagnostics");

  const VkImage firstImage = wyrm::graphics::colorImage(device);
  wyrm::graphics::selectFrameSlot(device, 1);
  const VkImage secondImage = wyrm::graphics::colorImage(device);
  passed &= expect(wyrm::graphics::frameSlot(device) == 1 && firstImage != VK_NULL_HANDLE &&
                       secondImage != VK_NULL_HANDLE && firstImage != secondImage,
                   "selected slot exposes its own final color image");

  device.clear({31, 57, 93, 255});
  auto pixels = device.pixels();
  passed &= expect(pixels.size() == 12 && pixels[0] == wyrm::graphics::Pixel{31, 57, 93, 255},
                   "clear and readback use the selected frame slot");
  wyrm::graphics::selectFrameSlot(device, 0);
  pixels = device.pixels();
  passed &= expect(pixels.size() == 12 && pixels[0] == wyrm::graphics::Pixel{},
                   "frame slots retain independent color contents");

  wyrm::graphics::selectFrameSlot(device, 1);
  device.resize({2, 3});
  const auto resizedExtent = wyrm::graphics::frameSlotExtent(device);
  passed &= expect(wyrm::graphics::frameSlot(device) == 1 && resizedExtent.width == 2 &&
                       resizedExtent.height == 3,
                   "resize preserves the selected slot while updating all slot extents");
  passed &= expect(device.trackedResourceCount() == 4 && device.trackedResourceBytes() == 96,
                   "resize updates two-slot resource diagnostics");
  pixels = device.pixels();
  passed &= expect(pixels.size() == 6 && pixels[0] == wyrm::graphics::Pixel{},
                   "resized selected slot is initialized and readable");
  device.collectGarbage();
  const wyrm::graphics::ResourceStats stableResources = device.resourceStats();
  const std::array<wyrm::core::Extent2D, 3> resizeCycles{
      wyrm::core::Extent2D{1, 2}, wyrm::core::Extent2D{3, 4}, wyrm::core::Extent2D{4, 3}};
  for (const wyrm::core::Extent2D cycleExtent : resizeCycles) {
    device.resize(cycleExtent);
    device.collectGarbage();
    passed &= expect(device.resourceStats() == stableResources,
                     "LVK live resource counts return to baseline after resize collection");
  }
  passed &= expectThrows<std::out_of_range>(
      [&] { wyrm::graphics::selectFrameSlot(device, 2); }, "frame slot index range");
  return passed;
}

}  // namespace

int main(int argc, char** argv) {
  bool enableValidation = false;
  bool enableValidationSync = false;
  if (argc == 2 && std::string_view(argv[1]) == "--validation") {
    enableValidation = true;
  } else if (argc == 2 && std::string_view(argv[1]) == "--validation-sync") {
    enableValidation = true;
    enableValidationSync = true;
  } else if (argc != 1) {
    std::cerr << "usage: wyrm_graphics_test [--validation|--validation-sync]\n";
    return 2;
  }

  bool passed = true;
  passed &= testTransferLimits();
  passed &= testExtensionValidation();
  passed &= testFrameSlotConfiguration();
  passed &= testDeviceLifecycleAndPixels(enableValidation, enableValidationSync);
  passed &= testDeviceFrameSlots();
  return passed ? 0 : 1;
}
