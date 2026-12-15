#include <wyrm/platform/vulkan_presenter.hpp>

#include <wyrm/graphics/device.hpp>
#include <wyrm/platform/window.hpp>

#include <wyrm/metrics/recorder.hpp>
#include "graphics/device_access.hpp"

#include <lvk/vulkan/VulkanClasses.h>
#include <lvk/vulkan/VulkanUtils.h>
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <cstdint>
#include <vector>

namespace wyrm::platform {
namespace {

void check(VkResult result, const char* operation) {
  if (result != VK_SUCCESS) {
    throw std::runtime_error(std::string(operation) + " failed with VkResult " + std::to_string(result));
  }
}

VkCompositeAlphaFlagBitsKHR chooseAlpha(VkCompositeAlphaFlagsKHR supported) {
  for (auto mode : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                    VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR}) {
    if (supported & mode) return mode;
  }
  throw std::runtime_error("No supported composite alpha mode");
}

bool supportsOptimalFormatFeature(VkPhysicalDevice gpu, VkFormat format, VkFormatFeatureFlags feature) {
  VkFormatProperties props{};
  vkGetPhysicalDeviceFormatProperties(gpu, format, &props);
  return (props.optimalTilingFeatures & feature) == feature;
}

class UnsupportedSurfaceFormat final : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

VkSurfaceFormatKHR chooseFormat(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                SurfaceFormatPreference preference) {
  std::uint32_t count = 0;
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr), "Count surface formats");
  std::vector<VkSurfaceFormatKHR> formats(count);
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data()), "Query surface formats");
  // Device images are already sRGB-encoded bytes. Blit to UNORM surfaces; copy
  // encoded bytes to sRGB surfaces so the presentation path cannot encode twice.
  constexpr std::array candidates{VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB};
  for (const VkFormat format : candidates) {
    const bool srgb = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB;
    if ((preference == SurfaceFormatPreference::UNorm && srgb) ||
        (preference == SurfaceFormatPreference::SRgb && !srgb)) continue;
    const auto required = srgb ? VK_FORMAT_FEATURE_TRANSFER_DST_BIT : VK_FORMAT_FEATURE_BLIT_DST_BIT;
    if (!supportsOptimalFormatFeature(gpu, format, required)) continue;
    // A BGRA sRGB surface uses a BGRA UNORM temporary for the channel-order
    // conversion, followed by a byte-preserving copy.
    if (format == VK_FORMAT_B8G8R8A8_SRGB &&
        !supportsOptimalFormatFeature(gpu, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_FEATURE_BLIT_DST_BIT)) continue;
    for (const auto candidate : formats) {
      if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
          (candidate.format == format || candidate.format == VK_FORMAT_UNDEFINED)) {
        return {format, candidate.colorSpace};
      }
    }
  }
  if (preference != SurfaceFormatPreference::Automatic) {
    throw UnsupportedSurfaceFormat(preference == SurfaceFormatPreference::UNorm
                                       ? "No compatible UNORM presentation format"
                                       : "No compatible sRGB presentation format");
  }
  throw UnsupportedSurfaceFormat("No compatible 8-bit RGBA/BGRA presentation format");
}

VkPresentModeKHR choosePresentMode(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                   std::optional<VkPresentModeKHR> fixedMode = std::nullopt) {
  std::uint32_t count = 0;
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr), "Count surface present modes");
  std::vector<VkPresentModeKHR> modes(count);
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data()), "Query surface present modes");
  if (fixedMode) {
    if (std::find(modes.begin(), modes.end(), *fixedMode) == modes.end()) {
      throw std::runtime_error("The selected Vulkan present mode is no longer supported after resize");
    }
    return *fixedMode;
  }
  if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND &&
      std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
    return VK_PRESENT_MODE_MAILBOX_KHR;
  }
  if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_FIFO_KHR) == modes.end()) {
    throw std::runtime_error("Vulkan surface does not support the required FIFO present mode");
  }
  return VK_PRESENT_MODE_FIFO_KHR;
}

const char* presentModeName(VkPresentModeKHR mode) {
  switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
    case VK_PRESENT_MODE_FIFO_KHR: return "FIFO";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
    default: return "UNKNOWN";
  }
}

void transition(VkCommandBuffer cmd, VkImage image, VkImageLayout before, VkImageLayout after,
                VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
                VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.srcAccessMask = srcAccess;
  barrier.dstAccessMask = dstAccess;
  barrier.oldLayout = before;
  barrier.newLayout = after;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto read = VK_ACCESS_TRANSFER_READ_BIT;
constexpr auto write = VK_ACCESS_TRANSFER_WRITE_BIT;
constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr VkImageSubresourceLayers color{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

}  // namespace

struct VulkanPresenter::Impl final {
  struct Swapchain final {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkSurfaceTransformFlagBitsKHR preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    std::uint64_t generation = 0;
    std::vector<VkImage> images;
    std::vector<VkSemaphore> finished;
    std::vector<VkFence> presentFences;
    std::vector<bool> presented;
    std::vector<bool> presentPending;
    bool srgb = false;
    bool queuedPresent = false;
  };

  struct Frame final {
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkSemaphore available = VK_NULL_HANDLE;
    VkFence blitFence = VK_NULL_HANDLE;
    VkQueryPool blitQueries = VK_NULL_HANDLE;
    bool blitPending = false;
    bool queryPending = false;
    bool capturePending = false;
    bool bgraReady = false;
    std::uint64_t retirementProofThrough = 0;
    std::optional<metrics::Recorder::FrameToken> queryFrameToken;
    lvk::Holder<lvk::BufferHandle> staging;
    lvk::Holder<lvk::TextureHandle> bgra;
  };

  Window& window;
  graphics::Device& device;
  const bool capture;
  const VkDevice vk = graphics::vkDevice(device);
  const VkPhysicalDevice gpu = graphics::physicalDevice(device);
  const VkQueue queue = graphics::graphicsQueue(device);
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkCommandPool pool = VK_NULL_HANDLE;
  std::vector<Frame> framesInFlight;
  Swapchain current;
  std::vector<Swapchain> retired;
  VkExtent2D extent{};
  SurfaceFormatPreference formatPreference = SurfaceFormatPreference::Automatic;
  std::optional<VkPresentModeKHR> fixedPresentMode;
  double timestampPeriodMs = 0.0;
  std::uint32_t timestampValidBits = 0;
  bool presentFencesEnabled = false;
  bool finalDrainComplete = false;
  bool recreatePending = false;
  std::uint64_t nextGeneration = 1;
  std::uint64_t frames = 0;
  std::uint64_t hash = 0;
  graphics::Pixel capturedPixel{};
  bool captured = false;

  Impl(Window& w, graphics::Device& d, bool verify) : window(w), device(d), capture(verify) {}

  ~Impl() {
    if (!finalDrainComplete) {
      (void)vkDeviceWaitIdle(vk);  // Explicit shutdown drain; the frame loop never idles a queue/device.
      if (presentFencesEnabled) {
        const auto drainPresentations = [this](Swapchain& state) {
          for (std::size_t i = 0; i < state.presentPending.size(); ++i) {
            if (state.presentPending[i]) (void)vkWaitForFences(vk, 1, &state.presentFences[i], VK_TRUE, UINT64_MAX);
          }
        };
        drainPresentations(current);
        for (auto& old : retired) drainPresentations(old);
      }
    }
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    for (auto& frame : framesInFlight) {
      if (frame.blitPending) {
        frame.blitPending = false;
        try {
          finishFrame(frame, recorder);
        } catch (...) {
          // Teardown must still release WSI handles if optional capture readback failed.
        }
      }
      if (frame.staging.valid()) frame.staging.reset();
      if (frame.bgra.valid()) frame.bgra.reset();
      if (frame.blitQueries != VK_NULL_HANDLE) vkDestroyQueryPool(vk, frame.blitQueries, nullptr);
      if (frame.blitFence != VK_NULL_HANDLE) vkDestroyFence(vk, frame.blitFence, nullptr);
      if (frame.available != VK_NULL_HANDLE) vkDestroySemaphore(vk, frame.available, nullptr);
    }
    if (recorder != nullptr) {
      recorder->releaseAllocation("presentation-channel-conversion");
      recorder->releaseAllocation("presentation-readback");
    }
    destroySwapchain(current);
    for (auto& old : retired) destroySwapchain(old);
    retired.clear();
    if (pool != VK_NULL_HANDLE) vkDestroyCommandPool(vk, pool, nullptr);
    if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(graphics::vkInstance(device), surface, nullptr);
  }

  static std::uint64_t imageBytes(VkExtent2D size) {
    return std::uint64_t(size.width) * size.height * 4;
  }

  std::size_t byteCount() const { return static_cast<std::size_t>(imageBytes(extent)); }

  void destroySwapchain(Swapchain& state) noexcept {
    for (auto semaphore : state.finished) {
      if (semaphore != VK_NULL_HANDLE) vkDestroySemaphore(vk, semaphore, nullptr);
    }
    state.finished.clear();
    for (auto fence : state.presentFences) {
      if (fence != VK_NULL_HANDLE) vkDestroyFence(vk, fence, nullptr);
    }
    state.presentFences.clear();
    if (state.handle != VK_NULL_HANDLE) vkDestroySwapchainKHR(vk, state.handle, nullptr);
    state = {};
  }

  void releaseRetiredThrough(std::uint64_t generation) noexcept {
    if (generation == 0 || presentFencesEnabled) return;
    auto it = retired.begin();
    while (it != retired.end()) {
      if (it->generation <= generation) {
        destroySwapchain(*it);
        it = retired.erase(it);
      } else {
        ++it;
      }
    }
  }

  void collectRetired() {
    if (!presentFencesEnabled) return;
    auto it = retired.begin();
    while (it != retired.end()) {
      bool complete = true;
      for (std::size_t i = 0; i < it->presentPending.size(); ++i) {
        if (!it->presentPending[i]) continue;
        const VkResult status = vkGetFenceStatus(vk, it->presentFences[i]);
        if (status == VK_SUCCESS) {
          it->presentPending[i] = false;
        } else if (status == VK_NOT_READY) {
          complete = false;
        } else {
          check(status, "Poll presentation completion fence");
        }
      }
      if (complete) {
        destroySwapchain(*it);
        it = retired.erase(it);
      } else {
        ++it;
      }
    }
  }

  void finishFrame(Frame& frame, metrics::Recorder* recorder) {
    if (frame.queryPending) {
      std::array<std::uint64_t, 2> results{};
      const VkResult result = vkGetQueryPoolResults(vk, frame.blitQueries, 0, 2,
          sizeof(results), results.data(), sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
      if (frame.queryFrameToken && recorder != nullptr) {
        if (result == VK_SUCCESS) {
          std::uint64_t ticks = results[1] - results[0];
          if (timestampValidBits < 64) ticks &= (std::uint64_t{1} << timestampValidBits) - 1;
          recorder->recordPresentGpuMilliseconds(*frame.queryFrameToken,
                                                  static_cast<double>(ticks) * timestampPeriodMs);
        } else {
          recorder->recordPresentGpuQueryUnavailable(*frame.queryFrameToken);
        }
      }
      frame.queryPending = false;
      frame.queryFrameToken.reset();
    }
    if (frame.capturePending) {
      auto& ctx = graphics::context(device);
      ctx.invalidateMappedMemory(frame.staging, 0, byteCount());
      const auto* bytes = ctx.getMappedPtr(frame.staging);
      if (!bytes) throw std::runtime_error("Cannot map presentation readback buffer");
      hash = 14695981039346656037ull;
      for (std::size_t i = 0; i < byteCount(); ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
      const std::size_t center =
          (std::size_t(extent.height / 2) * extent.width + extent.width / 2) * 4;
      if (current.format == VK_FORMAT_B8G8R8A8_UNORM || current.format == VK_FORMAT_B8G8R8A8_SRGB) {
        capturedPixel = {bytes[center + 2], bytes[center + 1], bytes[center], bytes[center + 3]};
      } else {
        capturedPixel = {bytes[center], bytes[center + 1], bytes[center + 2], bytes[center + 3]};
      }
      captured = true;
      frame.capturePending = false;
    }
    if (frame.retirementProofThrough != 0) {
      releaseRetiredThrough(frame.retirementProofThrough);
      frame.retirementProofThrough = 0;
    }
  }

  void waitFrame(Frame& frame) {
    if (!frame.blitPending) return;
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const auto start = recorder != nullptr ? std::chrono::steady_clock::now()
                                           : std::chrono::steady_clock::time_point{};
    check(vkWaitForFences(vk, 1, &frame.blitFence, VK_TRUE, UINT64_MAX), "Wait for presentation slot");
    if (recorder != nullptr) {
      recorder->recordWait(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - start).count(), metrics::WaitKind::Present);
    }
    frame.blitPending = false;
    finishFrame(frame, recorder);
  }

  void pollFrames() {
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    for (auto& frame : framesInFlight) {
      if (!frame.blitPending) continue;
      const VkResult status = vkGetFenceStatus(vk, frame.blitFence);
      if (status == VK_SUCCESS) {
        frame.blitPending = false;
        finishFrame(frame, recorder);
      } else if (status != VK_NOT_READY) {
        check(status, "Poll presentation slot");
      }
    }
  }

  void waitAllFrames() {
    for (auto& frame : framesInFlight) waitFrame(frame);
    collectRetired();
  }
  void waitPresentations() {
    if (!presentFencesEnabled) return;
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const auto waitState = [&](Swapchain& state) {
      for (std::size_t i = 0; i < state.presentPending.size(); ++i) {
        if (!state.presentPending[i]) continue;
        const VkResult status = vkGetFenceStatus(vk, state.presentFences[i]);
        if (status == VK_NOT_READY) {
          const auto start = recorder != nullptr ? std::chrono::steady_clock::now()
                                                 : std::chrono::steady_clock::time_point{};
          check(vkWaitForFences(vk, 1, &state.presentFences[i], VK_TRUE, UINT64_MAX),
                "Wait for final presentation fence");
          if (recorder != nullptr) {
            recorder->recordWait(std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count(), metrics::WaitKind::Present);
          }
        } else {
          check(status, "Check final presentation fence");
        }
        state.presentPending[i] = false;
      }
    };
    waitState(current);
    for (auto& old : retired) waitState(old);
  }

  Swapchain createSwapchain(core::Extent2D requested) {
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "Query surface capabilities");
    Swapchain state;
    state.extent = caps.currentExtent;
    if (state.extent.width == std::numeric_limits<std::uint32_t>::max()) {
      state.extent.width = std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width);
      state.extent.height = std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!state.extent.width || !state.extent.height) return state;
    const auto surfaceFormat = chooseFormat(gpu, surface, formatPreference);
    state.format = surfaceFormat.format;
    state.srgb = state.format == VK_FORMAT_B8G8R8A8_SRGB || state.format == VK_FORMAT_R8G8B8A8_SRGB;
    state.colorSpace = surfaceFormat.colorSpace;
    state.presentMode = choosePresentMode(gpu, surface, fixedPresentMode);
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface;
    info.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount) info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageFormat = state.format;
    info.imageColorSpace = surfaceFormat.colorSpace;
    info.imageExtent = state.extent;
    state.preTransform = caps.currentTransform;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (capture) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if ((caps.supportedUsageFlags & info.imageUsage) != info.imageUsage) {
      throw std::runtime_error("Surface lacks transfer support required for presentation or capture");
    }
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = state.preTransform;
    info.compositeAlpha = chooseAlpha(caps.supportedCompositeAlpha);
    info.presentMode = state.presentMode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = current.handle;
    check(vkCreateSwapchainKHR(vk, &info, nullptr, &state.handle), "Create swapchain");
    state.generation = nextGeneration++;
    try {
      std::uint32_t count = 0;
      check(vkGetSwapchainImagesKHR(vk, state.handle, &count, nullptr), "Count swapchain images");
      state.images.resize(count);
      check(vkGetSwapchainImagesKHR(vk, state.handle, &count, state.images.data()), "Get swapchain images");
      state.finished.resize(count, VK_NULL_HANDLE);
      state.presented.assign(count, false);
      state.presentPending.assign(count, false);
      if (presentFencesEnabled) state.presentFences.resize(count, VK_NULL_HANDLE);
      VkSemaphoreCreateInfo semaphoreInfo{};
      semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
      VkFenceCreateInfo fenceInfo{};
      fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
      for (std::size_t i = 0; i < count; ++i) {
        check(vkCreateSemaphore(vk, &semaphoreInfo, nullptr, &state.finished[i]), "Create present semaphore");
        if (presentFencesEnabled) {
          check(vkCreateFence(vk, &fenceInfo, nullptr, &state.presentFences[i]),
                "Create image presentation fence");
        }
      }
    } catch (...) {
      destroySwapchain(state);
      throw;
    }
    return state;
  }
  bool surfaceConfigurationChanged(core::Extent2D requested) {
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "Query surface capabilities");
    VkExtent2D expected = caps.currentExtent;
    if (expected.width == std::numeric_limits<std::uint32_t>::max()) {
      expected.width = std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width);
      expected.height = std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!expected.width || !expected.height || expected.width != current.extent.width ||
        expected.height != current.extent.height || caps.currentTransform != current.preTransform) return true;
    (void)choosePresentMode(gpu, surface, fixedPresentMode);
    const auto format = chooseFormat(gpu, surface, formatPreference);
    return format.format != current.format || format.colorSpace != current.colorSpace;
  }

  bool recreate(core::Extent2D size) {
    if (size.empty()) return false;
    waitAllFrames();
    Swapchain next = createSwapchain(size);
    if (next.handle == VK_NULL_HANDLE) {
      recreatePending = true;
      return false;
    }
    Swapchain old = std::move(current);
    current = std::move(next);
    extent = current.extent;
    fixedPresentMode = current.presentMode;
    recreatePending = false;
    if (old.handle != VK_NULL_HANDLE) {
      if (!old.queuedPresent) {
        destroySwapchain(old);
      } else {
        retired.push_back(std::move(old));
      }
    }
    collectRetired();
    auto& ctx = graphics::context(device);
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    for (auto& frame : framesInFlight) {
      if (frame.bgra.valid()) frame.bgra.reset();
      frame.bgraReady = false;
      if (frame.staging.valid()) frame.staging.reset();
    }
    if (recorder != nullptr) {
      recorder->releaseAllocation("presentation-channel-conversion");
      recorder->releaseAllocation("presentation-readback");
    }
    if (current.format == VK_FORMAT_B8G8R8A8_SRGB) {
      const std::uint64_t bytes = imageBytes(extent);
      for (auto& frame : framesInFlight) {
        lvk::TextureDesc desc;
        desc.format = lvk::Format_BGRA_UN8;
        desc.dimensions = {extent.width, extent.height, 1};
        desc.storage = lvk::StorageType_Device;
        frame.bgra = ctx.createTexture(desc, "presentation-channel-conversion");
        if (!frame.bgra.valid()) throw std::runtime_error("Cannot allocate BGRA presentation texture");
      }
      if (recorder != nullptr) {
        recorder->trackAllocation("presentation-channel-conversion",
                                  bytes * framesInFlight.size());
      }
    }
    if (capture) {
      for (auto& frame : framesInFlight) {
        lvk::BufferDesc desc;
        desc.usage = lvk::BufferUsageBits_Storage;
        desc.storage = lvk::StorageType_HostVisible;
        desc.size = byteCount();
        frame.staging = ctx.createBuffer(desc, "presentation-readback");
        if (!frame.staging.valid()) throw std::runtime_error("Cannot allocate presentation readback buffer");
      }
      if (recorder != nullptr) {
        recorder->trackAllocation("presentation-readback",
                                  std::uint64_t(byteCount()) * framesInFlight.size());
      }
    }
    if (recorder != nullptr) recorder->setPresentMode(presentModeName(current.presentMode));
    captured = false;
    return true;
  }

  void init() {
    check(glfwCreateWindowSurface(graphics::vkInstance(device),
                                  static_cast<GLFWwindow*>(VulkanPresenter::nativeWindowHandle(window)),
                                  nullptr, &surface), "glfwCreateWindowSurface");
    const auto family = graphics::graphicsQueueFamilyIndex(device);
    VkBool32 supported{};
    check(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &supported), "Check queue surface support");
    auto& nativeContext = static_cast<lvk::VulkanContext&>(graphics::context(device));
    presentFencesEnabled = nativeContext.has_KHR_swapchain_maintenance1_;
    if (!supported) throw std::runtime_error("The selected graphics queue cannot present to this GLFW surface");
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    bool canTimestamp = false;
    if (recorder != nullptr && recorder->timestampQueriesAvailable()) {
      std::uint32_t familyCount = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
      std::vector<VkQueueFamilyProperties> families(familyCount);
      vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
      if (family < familyCount) timestampValidBits = families[family].timestampValidBits;
      VkPhysicalDeviceProperties properties{};
      vkGetPhysicalDeviceProperties(gpu, &properties);
      timestampPeriodMs = static_cast<double>(properties.limits.timestampPeriod) * 1.0e-6;
      canTimestamp = timestampValidBits != 0 && timestampPeriodMs > 0.0;
    }
    VkFormatProperties colorProps{};
    vkGetPhysicalDeviceFormatProperties(gpu, graphics::colorImageFormat(device), &colorProps);
    if (!(colorProps.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) {
      throw std::runtime_error("The device color format does not support presentation blits");
    }
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = family;
    check(vkCreateCommandPool(vk, &poolInfo, nullptr, &pool), "Create presentation command pool");
    const auto slotCount = graphics::frameSlotCount(device);
    if (slotCount == 0) throw std::runtime_error("Device has no frame slots for presentation");
    framesInFlight.resize(slotCount);
    std::vector<VkCommandBuffer> commands(slotCount, VK_NULL_HANDLE);
    VkCommandBufferAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocation.commandPool = pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = slotCount;
    check(vkAllocateCommandBuffers(vk, &allocation, commands.data()), "Allocate presentation command buffers");
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (std::size_t i = 0; i < framesInFlight.size(); ++i) {
      auto& frame = framesInFlight[i];
      frame.command = commands[i];
      check(vkCreateSemaphore(vk, &semaphoreInfo, nullptr, &frame.available), "Create frame acquire semaphore");
      check(vkCreateFence(vk, &fenceInfo, nullptr, &frame.blitFence), "Create presentation slot fence");
    }
    if (canTimestamp) {
      for (auto& frame : framesInFlight) {
        VkQueryPoolCreateInfo queryInfo{};
        queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = 2;
        if (vkCreateQueryPool(vk, &queryInfo, nullptr, &frame.blitQueries) != VK_SUCCESS ||
            frame.blitQueries == VK_NULL_HANDLE) {
          canTimestamp = false;
          break;
        }
      }
    }
    if (!canTimestamp) {
      for (auto& frame : framesInFlight) {
        if (frame.blitQueries != VK_NULL_HANDLE) vkDestroyQueryPool(vk, frame.blitQueries, nullptr);
        frame.blitQueries = VK_NULL_HANDLE;
      }
    }
    if (recorder != nullptr) recorder->setPresentBlitTimestampCapability(canTimestamp);
    recreate(window.framebufferExtent());
  }

  void record(Frame& frame, VkImage output, bool measure) {
    auto& ctx = graphics::context(device);
    const auto input = graphics::colorImage(device);
    const auto layout = graphics::colorImageLayout(device);
    const auto size = device.extent();
    if (layout == VK_IMAGE_LAYOUT_UNDEFINED || size.width != extent.width || size.height != extent.height) {
      throw std::runtime_error("Presentation needs a rendered device target matching the surface extent");
    }
    check(vkResetCommandBuffer(frame.command, 0), "Reset presentation commands");
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(frame.command, &begin), "Begin presentation commands");
    const bool timestamp = measure && frame.blitQueries != VK_NULL_HANDLE;
    if (timestamp) vkCmdResetQueryPool(frame.command, frame.blitQueries, 0, 2);
    // LVK and WSI submit to one queue. Restore LVK's tracked layout before returning.
    transition(frame.command, input, layout, src, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
               VK_ACCESS_MEMORY_WRITE_BIT, transfer, read);
    transition(frame.command, output, VK_IMAGE_LAYOUT_UNDEFINED, dst, transfer, 0, transfer, write);
    const VkExtent3D dimensions{extent.width, extent.height, 1};
    bool timestampStarted = false;
    if (!current.srgb || frame.bgra.valid()) {
      const auto target = frame.bgra.valid() ? lvk::getVkImage(&ctx, frame.bgra) : output;
      if (frame.bgra.valid()) {
        transition(frame.command, target, frame.bgraReady ? src : VK_IMAGE_LAYOUT_UNDEFINED, dst,
                   transfer, frame.bgraReady ? read : 0, transfer, write);
      }
      VkImageBlit blit{};
      blit.srcSubresource = blit.dstSubresource = color;
      blit.srcOffsets[1] = blit.dstOffsets[1] = {int(extent.width), int(extent.height), 1};
      if (timestamp) {
        vkCmdWriteTimestamp2(frame.command, VK_PIPELINE_STAGE_2_TRANSFER_BIT, frame.blitQueries, 0);
        timestampStarted = true;
      }
      vkCmdBlitImage(frame.command, input, src, target, dst, 1, &blit, VK_FILTER_NEAREST);
      if (frame.bgra.valid()) {
        transition(frame.command, target, dst, src, transfer, write, transfer, read);
        frame.bgraReady = true;
      }
    }
    if (current.srgb) {
      const auto converted = frame.bgra.valid() ? lvk::getVkImage(&ctx, frame.bgra) : input;
      const VkImageCopy region{color, {}, color, {}, dimensions};
      if (timestamp && !timestampStarted) {
        vkCmdWriteTimestamp2(frame.command, VK_PIPELINE_STAGE_2_TRANSFER_BIT, frame.blitQueries, 0);
      }
      vkCmdCopyImage(frame.command, converted, src, output, dst, 1, &region);
    }
    if (timestamp) {
      vkCmdWriteTimestamp2(frame.command, VK_PIPELINE_STAGE_2_TRANSFER_BIT, frame.blitQueries, 1);
    }
    transition(frame.command, input, src, layout, transfer, read, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    if (capture) {
      transition(frame.command, output, dst, src, transfer, write, transfer, read);
      VkBufferImageCopy copy{};
      copy.imageSubresource = color;
      copy.imageExtent = dimensions;
      vkCmdCopyImageToBuffer(frame.command, output, src, lvk::getVkBuffer(&ctx, frame.staging), 1, &copy);
      VkBufferMemoryBarrier hostRead{};
      hostRead.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
      hostRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      hostRead.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      hostRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      hostRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      hostRead.buffer = lvk::getVkBuffer(&ctx, frame.staging);
      hostRead.offset = 0;
      hostRead.size = byteCount();
      vkCmdPipelineBarrier(frame.command, transfer, VK_PIPELINE_STAGE_HOST_BIT, 0,
                           0, nullptr, 1, &hostRead, 0, nullptr);
    }
    transition(frame.command, output, capture ? src : dst, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, transfer,
               capture ? read : write, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    check(vkEndCommandBuffer(frame.command), "Finish presentation commands");
  }

  void waitForImagePresentation(std::size_t image, bool measure, metrics::Recorder* recorder) {
    if (!presentFencesEnabled || !current.presentPending[image]) return;
    const VkResult status = vkGetFenceStatus(vk, current.presentFences[image]);
    if (status == VK_NOT_READY) {
      const auto start = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
      check(vkWaitForFences(vk, 1, &current.presentFences[image], VK_TRUE, UINT64_MAX),
            "Wait for reacquired image presentation");
      if (measure) {
        recorder->recordWait(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count(), metrics::WaitKind::Present);
      }
    } else {
      check(status, "Check reacquired image presentation fence");
    }
    current.presentPending[image] = false;
  }
  bool present() {
    const auto framebuffer = window.framebufferExtent();
    const auto targetSize = device.extent();
    if (framebuffer.empty() || targetSize.empty()) return false;
    if (framebuffer.width != targetSize.width || framebuffer.height != targetSize.height) return false;
    if (!current.handle || recreatePending || framebuffer.width != extent.width || framebuffer.height != extent.height) {
      if (!recreate(framebuffer)) return false;
    }
    if (!current.handle || framebuffer.width != extent.width || framebuffer.height != extent.height ||
        targetSize.width != extent.width || targetSize.height != extent.height) return false;
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto slotIndex = graphics::frameSlot(device);
    if (slotIndex >= framesInFlight.size()) throw std::logic_error("Device selected an invalid presentation frame slot");
    auto& frame = framesInFlight[slotIndex];
    waitFrame(frame);
    collectRetired();
    std::uint32_t index = 0;
    const auto acquireStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    const auto acquire = vkAcquireNextImageKHR(vk, current.handle, UINT64_MAX,
                                                frame.available, VK_NULL_HANDLE, &index);
    if (measure) {
      recorder->recordAcquire(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - acquireStart).count());
    }
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
      recreatePending = true;
      return false;
    }
    if (acquire != VK_SUBOPTIMAL_KHR) check(acquire, "Acquire swapchain image");
    const bool reacquiredPresentedImage = current.presented[index];
    waitForImagePresentation(index, measure, recorder);
    // Without maintenance1, only reacquiring an image successfully shown by the
    // replacement chain proves retirement. Release that snapshot after this
    // submission consumes the acquire semaphore (the slot fence covers both).
    const std::uint64_t proofThrough =
        !presentFencesEnabled && reacquiredPresentedImage && !retired.empty()
            ? retired.back().generation
            : 0;
    record(frame, current.images[index], measure);
    const VkPipelineStageFlags waitStage = transfer;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.available;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame.command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &current.finished[index];
    check(vkResetFences(vk, 1, &frame.blitFence), "Reset presentation slot fence");
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};
    check(vkQueueSubmit(queue, 1, &submit, frame.blitFence), "Submit presentation blit");
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count(), metrics::SubmitKind::Present);
    }
    frame.blitPending = true;
    frame.queryPending = measure && frame.blitQueries != VK_NULL_HANDLE;
    if (frame.queryPending) frame.queryFrameToken = recorder->frameToken();
    else frame.queryFrameToken.reset();
    frame.capturePending = capture;
    frame.retirementProofThrough = proofThrough;
    VkSwapchainPresentFenceInfoKHR fenceInfo{};
    if (presentFencesEnabled) {
      check(vkResetFences(vk, 1, &current.presentFences[index]), "Reset image presentation fence");
      fenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
      fenceInfo.swapchainCount = 1;
      fenceInfo.pFences = &current.presentFences[index];
    }
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    if (presentFencesEnabled) info.pNext = &fenceInfo;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &current.finished[index];
    info.swapchainCount = 1;
    info.pSwapchains = &current.handle;
    info.pImageIndices = &index;
    const auto presentStart = measure ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
    const auto result = vkQueuePresentKHR(queue, &info);
    if (measure) {
      recorder->recordPresentCall(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - presentStart).count());
    }
    const bool queued = result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR ||
                        result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR;
    if (queued) {
      current.queuedPresent = true;
      if (presentFencesEnabled) current.presentPending[index] = true;
    }
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) current.presented[index] = true;
    if (capture) waitFrame(frame);
    else pollFrames();
    collectRetired();
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
      recreatePending = true;
      return false;
    }
    if (result != VK_SUBOPTIMAL_KHR) check(result, "Present swapchain image");
    if (result == VK_SUBOPTIMAL_KHR || acquire == VK_SUBOPTIMAL_KHR) {
      recreatePending = surfaceConfigurationChanged(framebuffer);
    }
    ++frames;
    return true;
  }
  void drain() {
    waitAllFrames();
    waitPresentations();
    collectRetired();
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    finalDrainComplete = recorder != nullptr && recorder->drained();
  }

  ColorOutputTestResult testSolidColor(SurfaceFormatPreference preference, graphics::Pixel expected) {
    if (!capture) throw std::logic_error("Solid-color output checks require capture mode");
    if (preference == SurfaceFormatPreference::Automatic) {
      throw std::invalid_argument("Solid-color output checks require an explicit surface format class");
    }
    const auto framebuffer = window.framebufferExtent();
    if (framebuffer.empty()) return ColorOutputTestResult::Unsupported;
    const auto previousPreference = formatPreference;
    formatPreference = preference;
    try {
      if (!recreate(framebuffer)) {
        formatPreference = previousPreference;
        return ColorOutputTestResult::Unsupported;
      }
    } catch (const UnsupportedSurfaceFormat&) {
      formatPreference = previousPreference;
      return ColorOutputTestResult::Unsupported;
    } catch (...) {
      formatPreference = previousPreference;
      throw;
    }
    ColorOutputTestResult result = ColorOutputTestResult::Mismatch;
    try {
      device.clear(expected);
      captured = false;
      for (int attempt = 0; attempt < 8 && !captured; ++attempt) (void)present();
      if (captured && capturedPixel == expected) result = ColorOutputTestResult::Match;
    } catch (...) {
      formatPreference = previousPreference;
      try {
        if (!framebuffer.empty()) (void)recreate(framebuffer);
      } catch (...) {
      }
      throw;
    }
    formatPreference = previousPreference;
    if (!recreate(framebuffer)) {
      throw std::runtime_error("Could not restore the automatic surface format after the color test");
    }
    return result;
  }
};
void* VulkanPresenter::nativeWindowHandle(Window& window) noexcept {
  return window.nativeHandle();
}


VulkanPresenter::VulkanPresenter(Window& window, graphics::Device& device, bool capture)
    : impl_(std::make_unique<Impl>(window, device, capture)) {
  impl_->init();
}
VulkanPresenter::~VulkanPresenter() = default;
void VulkanPresenter::resize(core::Extent2D size) { impl_->recreate(size); }
bool VulkanPresenter::present() { return impl_->present(); }
void VulkanPresenter::drain() { impl_->drain(); }
ColorOutputTestResult VulkanPresenter::testSolidColor(SurfaceFormatPreference preference,
                                                       graphics::Pixel color) {
  return impl_->testSolidColor(preference, color);
}
std::uint64_t VulkanPresenter::presentedFrames() const noexcept { return impl_->frames; }
bool VulkanPresenter::usesPresentationFences() const noexcept { return impl_->presentFencesEnabled; }
bool VulkanPresenter::hasCapturedFrame() const noexcept { return impl_->captured; }
std::uint64_t VulkanPresenter::capturedFrameHash() const noexcept { return impl_->hash; }
std::uint32_t VulkanPresenter::retiredSwapchainCount() const noexcept {
  return static_cast<std::uint32_t>(impl_->retired.size());
}

}  // namespace wyrm::platform
