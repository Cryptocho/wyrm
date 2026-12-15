#pragma once

#include <wyrm/graphics/device.hpp>

#include <lvk/LVK.h>
#include <cstdint>
#include <string_view>

namespace wyrm::metrics {
class Recorder;
}

namespace wyrm::graphics::detail {

struct DeviceAccess final {
  static Device::Impl& impl(Device& device) noexcept;
  static const Device::Impl& impl(const Device& device) noexcept;
  static metrics::Recorder* recorder(Device& device) noexcept;
  static void setRecorder(Device& device, metrics::Recorder* recorder) noexcept;
};

}  // namespace wyrm::graphics::detail

namespace wyrm::graphics {
void checkTransferExtent(core::Extent2D extent);


inline constexpr lvk::Format kDeviceColorFormat = lvk::Format_RGBA_UN8;
inline constexpr lvk::Format kDeviceDepthFormat = lvk::Format_Z_F32;
// Current slot is selected by the renderer and remains current until selected again.
void selectFrameSlot(Device& device, std::uint32_t slot);
[[nodiscard]] std::uint32_t frameSlot(Device& device) noexcept;
[[nodiscard]] std::uint32_t frameSlotCount(const Device& device) noexcept;
[[nodiscard]] core::Extent2D frameSlotExtent(const Device& device) noexcept;

// Validate the requested optimal-tiling format features, image usage, and extent before allocation.
void requireImageFormat(Device& device, VkFormat format, VkFormatFeatureFlags requiredFeatures,
                        VkImageUsageFlags usage, core::Extent2D extent, std::string_view stage);
[[nodiscard]] lvk::TextureHandle colorTarget(Device& device) noexcept;
[[nodiscard]] lvk::TextureHandle depthTarget(Device& device) noexcept;

[[nodiscard]] lvk::IContext& context(Device& device) noexcept;
[[nodiscard]] VkInstance vkInstance(Device& device) noexcept;
[[nodiscard]] VkPhysicalDevice physicalDevice(Device& device) noexcept;
[[nodiscard]] VkDevice vkDevice(Device& device) noexcept;
[[nodiscard]] VkQueue graphicsQueue(Device& device) noexcept;
[[nodiscard]] std::uint32_t graphicsQueueFamilyIndex(Device& device) noexcept;
[[nodiscard]] VkQueue presentQueue(Device& device) noexcept;
[[nodiscard]] std::uint32_t presentQueueFamilyIndex(Device& device) noexcept;
[[nodiscard]] VkImage colorImage(Device& device) noexcept;
[[nodiscard]] VkImageLayout colorImageLayout(Device& device) noexcept;
[[nodiscard]] VkFormat colorImageFormat(Device& device) noexcept;

}  // namespace wyrm::graphics
