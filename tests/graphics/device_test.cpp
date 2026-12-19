#include <wyrm/graphics/device.hpp>

#include "graphics/device_access.hpp"

#include <volk.h>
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

bool testNoVulkanDevice() {
  try {
    wyrm::graphics::Device device({.extent = {1, 1}});
  } catch (const std::runtime_error& error) {
    const std::string_view message(error.what());
    const bool hasStage = message.find("createInstance") != std::string_view::npos ||
                          message.find("physical-device") != std::string_view::npos ||
                          message.find("logical-device") != std::string_view::npos ||
                          message.find("loader") != std::string_view::npos;
    return expect(hasStage && message.find("failed") != std::string_view::npos,
                  "missing Vulkan driver reports a stage-specific runtime_error");
  } catch (const std::exception& error) {
    std::cerr << "graphics test failed: missing Vulkan driver threw unexpected exception: " << error.what() << '\n';
    return false;
  }
  return expect(false, "missing Vulkan driver throws a stage-specific runtime_error");
}

bool testDeviceLifecycleAndPixels(bool enableValidation, bool enableValidationSync) {
  bool passed = true;
  {
    wyrm::graphics::Device device({.extent = {4, 3}, .enableValidation = enableValidation,
                                   .enableValidationSync = enableValidationSync});
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(wyrm::graphics::physicalDevice(device), &properties);
    std::cout << "Vulkan device: " << properties.deviceName << '\n';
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
  device.clear({31, 57, 93, 255});
  auto pixels = device.pixels();
  passed &= expect(pixels.size() == 12 && pixels[0] == wyrm::graphics::Pixel{31, 57, 93, 255},
                   "clear and readback work with two frames in flight");
  device.clear({9, 73, 181, 255});
  pixels = device.pixels();
  passed &= expect(pixels.size() == 12 && pixels[0] == wyrm::graphics::Pixel{9, 73, 181, 255},
                   "successive frames update the public readback target");

  device.resize({2, 3});
  passed &= expect(device.extent().width == 2 && device.extent().height == 3,
                   "resize updates the public extent with two frames in flight");
  pixels = device.pixels();
  passed &= expect(pixels.size() == 6 && pixels[0] == wyrm::graphics::Pixel{},
                   "resized target is initialized and readable");
  const std::array<wyrm::core::Extent2D, 3> resizeCycles{
      wyrm::core::Extent2D{1, 2}, wyrm::core::Extent2D{3, 4}, wyrm::core::Extent2D{4, 3}};
  for (const wyrm::core::Extent2D cycleExtent : resizeCycles) {
    device.resize(cycleExtent);
    pixels = device.pixels();
    passed &= expect(device.extent().width == cycleExtent.width &&
                         device.extent().height == cycleExtent.height &&
                         pixels.size() == static_cast<std::size_t>(cycleExtent.width) * cycleExtent.height &&
                         pixels[0] == wyrm::graphics::Pixel{},
                     "repeated resize leaves a cleared, readable target");
  }
  return passed;
}

bool testResizeFrameBoundary() {
  bool passed = true;
  wyrm::graphics::Device device({.extent = {2, 2}, .framesInFlight = 2});
  const std::uint32_t activeSlot = wyrm::graphics::beginFrame(device);
  const std::uint64_t activeSerial = wyrm::graphics::frameSerial(device);

  device.resize({2, 2});
  passed &= expect(wyrm::graphics::frameSlot(device) == activeSlot &&
                       wyrm::graphics::frameSerial(device) == activeSerial,
                   "no-op resize preserves the in-flight frame");

  device.resize({3, 2});
  passed &= expect(wyrm::graphics::frameSlot(device) == activeSlot &&
                       wyrm::graphics::frameSerial(device) == activeSerial + 1,
                   "extent change invalidates the in-flight frame without changing the slot cursor");
  auto pixels = device.pixels();
  passed &= expect(pixels.size() == 6 && pixels[0] == wyrm::graphics::Pixel{},
                   "resize reclaims the active slot with a cleared target of the new extent");

  device.resize({3, 2});
  passed &= expect(wyrm::graphics::frameSerial(device) == activeSerial + 1,
                   "repeated no-op resize does not advance the frame serial");
  const std::uint32_t nextSlot = wyrm::graphics::beginFrame(device);
  passed &= expect(nextSlot == (activeSlot + 1) % 2 &&
                       wyrm::graphics::frameSerial(device) == activeSerial + 2,
                   "frame-slot rotation resumes correctly after resize");
  pixels = device.pixels();
  passed &= expect(pixels.size() == 6 && pixels[0] == wyrm::graphics::Pixel{},
                   "next frame slot is reclaimed with the resized target");
  return passed;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--no-vulkan-device") {
    return testNoVulkanDevice() ? 0 : 1;
  }

  bool enableValidation = false;
  bool enableValidationSync = false;
  if (argc == 2 && std::string_view(argv[1]) == "--validation") {
    enableValidation = true;
  } else if (argc == 2 && std::string_view(argv[1]) == "--validation-sync") {
    enableValidation = true;
    enableValidationSync = true;
  } else if (argc != 1) {
    std::cerr << "usage: wyrm_graphics_test [--validation|--validation-sync|--no-vulkan-device]\n";
    return 2;
  }

  bool passed = true;
  passed &= testTransferLimits();
  passed &= testExtensionValidation();
  passed &= testFrameSlotConfiguration();
  passed &= testDeviceLifecycleAndPixels(enableValidation, enableValidationSync);
  passed &= testDeviceFrameSlots();
  passed &= testResizeFrameBoundary();
  return passed ? 0 : 1;
}
