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

VkSurfaceFormatKHR chooseFormat(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
  std::uint32_t count = 0;
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr), "Count surface formats");
  std::vector<VkSurfaceFormatKHR> formats(count);
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data()), "Query surface formats");
  // Renderers already encode display RGB into RGBA8. Prefer UNORM to avoid applying
  // an extra transfer curve. An sRGB-only surface needs a byte-preserving copy.
  for (auto format : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
                      VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
    for (auto candidate : formats) {
      if (candidate.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
          (candidate.format != format && candidate.format != VK_FORMAT_UNDEFINED)) continue;
      VkFormatProperties props{};
      vkGetPhysicalDeviceFormatProperties(gpu, format, &props);
      if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) return {format, candidate.colorSpace};
    }
  }
  throw std::runtime_error("No compatible 8-bit RGBA/BGRA presentation format");
}

VkPresentModeKHR choosePresentMode(VkPhysicalDevice gpu, VkSurfaceKHR surface) {
  std::uint32_t count = 0;
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr), "Count surface present modes");
  std::vector<VkPresentModeKHR> modes(count);
  check(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data()), "Query surface present modes");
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
  Window& window;
  graphics::Device& device;
  const bool capture;
  const VkDevice vk = graphics::vkDevice(device);
  const VkPhysicalDevice gpu = graphics::physicalDevice(device);
  const VkQueue queue = graphics::graphicsQueue(device);
  VkQueryPool blitQueries{};
  double timestampPeriodMs = 0.0;
  std::uint32_t timestampValidBits = 0;
  VkSurfaceKHR surface{};
  VkSwapchainKHR chain{};
  VkExtent2D extent{};
  VkCommandPool pool{};
  VkCommandBuffer cmd{};
  VkSemaphore available{};
  std::vector<VkImage> images;
  std::vector<bool> presented;
  std::vector<VkSemaphore> finished;
  lvk::Holder<lvk::BufferHandle> staging;
  lvk::Holder<lvk::TextureHandle> bgra;
  bool srgb = false;
  VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
  struct RetiredSwapchain final {
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    std::vector<VkSemaphore> semaphores;
  };
  VkFence presentFence{};
  bool presentFencesEnabled = false;
  bool presentFencePending = false;
  std::vector<RetiredSwapchain> retired;
  std::uint64_t frames = 0;
  std::uint64_t hash = 0;
  bool captured = false;

  Impl(Window& w, graphics::Device& d, bool verify) : window(w), device(d), capture(verify) {}

  ~Impl() {
    (void)vkDeviceWaitIdle(vk);
    if (presentFencePending) {
      (void)vkWaitForFences(vk, 1, &presentFence, VK_TRUE, UINT64_MAX);
    }
    destroyChain(chain, finished);
    for (auto& old : retired) destroyChain(old.chain, old.semaphores);
    if (blitQueries != VK_NULL_HANDLE) vkDestroyQueryPool(vk, blitQueries, nullptr);
    if (presentFence != VK_NULL_HANDLE) vkDestroyFence(vk, presentFence, nullptr);
    if (available != VK_NULL_HANDLE) vkDestroySemaphore(vk, available, nullptr);
    if (pool != VK_NULL_HANDLE) vkDestroyCommandPool(vk, pool, nullptr);
    if (surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(graphics::vkInstance(device), surface, nullptr);
  }

  void destroyChain(VkSwapchainKHR oldChain, std::vector<VkSemaphore>& semaphores) noexcept {
    for (auto semaphore : semaphores) {
      if (semaphore != VK_NULL_HANDLE) vkDestroySemaphore(vk, semaphore, nullptr);
    }
    semaphores.clear();
    if (oldChain != VK_NULL_HANDLE) vkDestroySwapchainKHR(vk, oldChain, nullptr);
  }

  void releaseRetiredSwapchains() noexcept {
    for (auto& old : retired) destroyChain(old.chain, old.semaphores);
    retired.clear();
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
    bool blitTimestampAvailable = false;
    if (recorder != nullptr && recorder->timestampQueriesAvailable()) {
      std::uint32_t familyCount = 0;
      vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
      std::vector<VkQueueFamilyProperties> families(familyCount);
      vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
      if (family < familyCount) {
        timestampValidBits = families[family].timestampValidBits;
      }
      VkPhysicalDeviceProperties properties{};
      vkGetPhysicalDeviceProperties(gpu, &properties);
      timestampPeriodMs = static_cast<double>(properties.limits.timestampPeriod) * 1.0e-6;
      if (timestampValidBits != 0 && timestampPeriodMs > 0.0) {
        VkQueryPoolCreateInfo queryInfo{};
        queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = 2;
        blitTimestampAvailable =
            vkCreateQueryPool(vk, &queryInfo, nullptr, &blitQueries) == VK_SUCCESS &&
            blitQueries != VK_NULL_HANDLE;
      }
      if (!blitTimestampAvailable && blitQueries != VK_NULL_HANDLE) {
        vkDestroyQueryPool(vk, blitQueries, nullptr);
        blitQueries = VK_NULL_HANDLE;
      }
    }
    if (recorder != nullptr) {
      recorder->setPresentBlitTimestampCapability(blitTimestampAvailable);
    }
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(gpu, graphics::colorImageFormat(device), &props);
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) {
      throw std::runtime_error("The device color format does not support presentation blits");
    }
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = family;
    check(vkCreateCommandPool(vk, &poolInfo, nullptr, &pool), "Create presentation command pool");
    VkCommandBufferAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocation.commandPool = pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(vk, &allocation, &cmd), "Allocate presentation command buffer");
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    check(vkCreateSemaphore(vk, &info, nullptr, &available), "Create acquire semaphore");
    if (presentFencesEnabled) {
      VkFenceCreateInfo fenceInfo{};
      fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
      check(vkCreateFence(vk, &fenceInfo, nullptr, &presentFence), "Create presentation completion fence");
    }
    recreate(window.framebufferExtent());
  }

  void recreate(core::Extent2D size) {
    if (size.empty()) return;
    if (presentFencePending) {
      check(vkWaitForFences(vk, 1, &presentFence, VK_TRUE, UINT64_MAX), "Wait for prior presentation fence");
      presentFencePending = false;
    }
    check(vkQueueWaitIdle(queue), "Wait for presentation before resize");
    VkSurfaceCapabilitiesKHR caps{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps), "Query surface capabilities");
    extent = caps.currentExtent;
    if (extent.width == std::numeric_limits<std::uint32_t>::max()) {
      extent.width = std::clamp(size.width, caps.minImageExtent.width, caps.maxImageExtent.width);
      extent.height = std::clamp(size.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!extent.width || !extent.height) return;
    const auto format = chooseFormat(gpu, surface);
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface;
    info.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount) info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (capture) info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if ((caps.supportedUsageFlags & info.imageUsage) != info.imageUsage) {
      throw std::runtime_error("Surface lacks transfer support required for presentation or capture");
    }
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = chooseAlpha(caps.supportedCompositeAlpha);
    presentMode = choosePresentMode(gpu, surface);
    info.presentMode = presentMode;
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->setPresentMode(presentModeName(presentMode));
    }
    info.clipped = VK_TRUE;
    info.oldSwapchain = chain;
    VkSwapchainKHR next{};
    check(vkCreateSwapchainKHR(vk, &info, nullptr, &next), "Create swapchain");
    const auto oldChain = std::exchange(chain, next);
    if (oldChain != VK_NULL_HANDLE) {
      if (presentFencesEnabled) {
        destroyChain(oldChain, finished);
      } else {
        retired.push_back({oldChain, std::move(finished)});
      }
    }
    std::uint32_t count = 0;
    check(vkGetSwapchainImagesKHR(vk, chain, &count, nullptr), "Count swapchain images");
    images.resize(count);
    check(vkGetSwapchainImagesKHR(vk, chain, &count, images.data()), "Get swapchain images");
    presented.assign(count, false);
    // A present wait semaphore is reusable once its own image is reacquired.
    for (auto semaphore : finished) vkDestroySemaphore(vk, semaphore, nullptr);
    finished.assign(count, VK_NULL_HANDLE);
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (auto& semaphore : finished) {
      check(vkCreateSemaphore(vk, &semaphoreInfo, nullptr, &semaphore), "Create present semaphore");
    }
    auto& ctx = graphics::context(device);
    srgb = format.format == VK_FORMAT_B8G8R8A8_SRGB || format.format == VK_FORMAT_R8G8B8A8_SRGB;
    if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
      recorder->releaseAllocation("presentation-channel-conversion");
    }
    bgra.reset();
    if (format.format == VK_FORMAT_B8G8R8A8_SRGB) {
      lvk::TextureDesc desc;
      desc.format = lvk::Format_BGRA_UN8;
      desc.dimensions = {extent.width, extent.height, 1};
      desc.storage = lvk::StorageType_Device;
      bgra = ctx.createTexture(desc, "presentation-channel-conversion");
      if (!bgra.valid()) throw std::runtime_error("Cannot allocate BGRA presentation texture");
      if (auto* recorder = graphics::detail::DeviceAccess::recorder(device)) {
        recorder->trackAllocation("presentation-channel-conversion",
                                  std::uint64_t(extent.width) * extent.height * 4);
      }
    }
    if (capture) {
      lvk::BufferDesc desc;
      desc.usage = lvk::BufferUsageBits_Storage;
      desc.storage = lvk::StorageType_HostVisible;
      desc.size = byteCount();
      staging = ctx.createBuffer(desc, "presentation-readback");
      if (!staging.valid()) throw std::runtime_error("Cannot allocate presentation readback buffer");
    }
    captured = false;
  }

  std::size_t byteCount() const { return std::size_t(extent.width) * extent.height * 4; }

  void record(VkImage output, bool measure) {
    auto& ctx = graphics::context(device);
    const auto input = graphics::colorImage(device);
    const auto layout = graphics::colorImageLayout(device);
    const auto size = device.extent();
    if (layout == VK_IMAGE_LAYOUT_UNDEFINED || size.width != extent.width || size.height != extent.height) {
      throw std::runtime_error("Presentation needs a rendered device target matching the surface extent");
    }
    check(vkResetCommandBuffer(cmd, 0), "Reset presentation commands");
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "Begin presentation commands");
    if (measure && blitQueries != VK_NULL_HANDLE) {
      vkCmdResetQueryPool(cmd, blitQueries, 0, 2);
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, blitQueries, 0);
    }
    // LVK and WSI submit to one queue. Restore LVK's tracked layout before returning.
    transition(cmd, input, layout, src, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, transfer, read);
    transition(cmd, output, VK_IMAGE_LAYOUT_UNDEFINED, dst, transfer, 0, transfer, write);
    const VkExtent3D dimensions{extent.width, extent.height, 1};
    if (!srgb || bgra.valid()) {
      const auto target = bgra.valid() ? lvk::getVkImage(&ctx, bgra) : output;
      if (bgra.valid()) transition(cmd, target, VK_IMAGE_LAYOUT_UNDEFINED, dst, transfer, 0, transfer, write);
      VkImageBlit blit{};
      blit.srcSubresource = blit.dstSubresource = color;
      blit.srcOffsets[1] = blit.dstOffsets[1] = {int(extent.width), int(extent.height), 1};
      vkCmdBlitImage(cmd, input, src, target, dst, 1, &blit, VK_FILTER_NEAREST);
      if (bgra.valid()) transition(cmd, target, dst, src, transfer, write, transfer, read);
    }
    if (srgb) {
      const auto converted = bgra.valid() ? lvk::getVkImage(&ctx, bgra) : input;
      const VkImageCopy region{color, {}, color, {}, dimensions};
      vkCmdCopyImage(cmd, converted, src, output, dst, 1, &region);
    }
    transition(cmd, input, src, layout, transfer, read, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    if (capture) {
      transition(cmd, output, dst, src, transfer, write, transfer, read);
      VkBufferImageCopy copy{};
      copy.imageSubresource = color;
      copy.imageExtent = dimensions;
      vkCmdCopyImageToBuffer(cmd, output, src, lvk::getVkBuffer(&ctx, staging), 1, &copy);
      VkBufferMemoryBarrier hostRead{};
      hostRead.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
      hostRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      hostRead.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      hostRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      hostRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      hostRead.buffer = lvk::getVkBuffer(&ctx, staging);
      hostRead.offset = 0;
      hostRead.size = byteCount();
      vkCmdPipelineBarrier(cmd, transfer, VK_PIPELINE_STAGE_HOST_BIT, 0,
                           0, nullptr, 1, &hostRead, 0, nullptr);
    }
    transition(cmd, output, capture ? src : dst, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, transfer,
               capture ? read : write, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    if (measure && blitQueries != VK_NULL_HANDLE) {
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, blitQueries, 1);
    }
    check(vkEndCommandBuffer(cmd), "Finish presentation commands");
  }

  bool present() {
    const auto framebuffer = window.framebufferExtent();
    const auto targetSize = device.extent();
    if (framebuffer.empty() || targetSize.empty()) return false;
    if (framebuffer.width != targetSize.width || framebuffer.height != targetSize.height) return false;
    if (!chain || framebuffer.width != extent.width || framebuffer.height != extent.height) recreate(framebuffer);
    if (framebuffer.width != extent.width || framebuffer.height != extent.height ||
        targetSize.width != extent.width || targetSize.height != extent.height) return false;
    auto* recorder = graphics::detail::DeviceAccess::recorder(device);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    std::uint32_t index = 0;
    const auto acquireStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    const auto acquire = vkAcquireNextImageKHR(vk, chain, UINT64_MAX, available, VK_NULL_HANDLE, &index);
    if (measure) {
      recorder->recordAcquire(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - acquireStart).count());
    }
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
      recreate(framebuffer);
      return false;
    }
    if (acquire != VK_SUBOPTIMAL_KHR) check(acquire, "Acquire swapchain image");
    const bool reacquiredPresentedImage = presented[index];
    record(images[index], measure);
    const VkPipelineStageFlags waitStage = transfer;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &available;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &finished[index];
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                     : std::chrono::steady_clock::time_point{};
    check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "Submit presentation blit");
    if (measure) {
      recorder->recordSubmit(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count());
    }
    VkSwapchainPresentFenceInfoKHR fenceInfo{};
    if (presentFencesEnabled) {
      check(vkResetFences(vk, 1, &presentFence), "Reset presentation completion fence");
      fenceInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
      fenceInfo.swapchainCount = 1;
      fenceInfo.pFences = &presentFence;
    }
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    if (presentFencesEnabled) info.pNext = &fenceInfo;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &finished[index];
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    const auto presentStart = measure ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
    const auto result = vkQueuePresentKHR(queue, &info);
    if (measure) {
      recorder->recordPresentCall(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - presentStart).count());
    }
    if (presentFencesEnabled && result != VK_ERROR_OUT_OF_HOST_MEMORY &&
        result != VK_ERROR_OUT_OF_DEVICE_MEMORY && result != VK_ERROR_DEVICE_LOST) {
      // OUT_OF_DATE and other presentation-engine rejections still enqueue the
      // semaphore wait; the fence is signaled when presentation references retire.
      presentFencePending = true;
    }
    // One frame in flight: safe reuse of the command buffer and acquire semaphore.
    const auto queueWaitStart = measure ? std::chrono::steady_clock::now()
                                        : std::chrono::steady_clock::time_point{};
    check(vkQueueWaitIdle(queue), "Wait for presentation commands");
    if (measure) {
      recorder->recordWait(std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - queueWaitStart).count(), metrics::WaitKind::Present);
    }
    if (measure && blitQueries != VK_NULL_HANDLE) {
      std::array<std::uint64_t, 4> queryResults{};
      const VkResult queryStatus = vkGetQueryPoolResults(
          vk, blitQueries, 0, 2, sizeof(queryResults), queryResults.data(),
          2 * sizeof(std::uint64_t),
          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
      if (queryStatus == VK_SUCCESS && queryResults[1] != 0 && queryResults[3] != 0) {
        std::uint64_t ticks = queryResults[2] - queryResults[0];
        if (timestampValidBits < 64) {
          ticks &= (std::uint64_t{1} << timestampValidBits) - 1;
        }
        recorder->recordPresentGpuMilliseconds(static_cast<double>(ticks) * timestampPeriodMs);
      } else {
        recorder->recordPresentGpuQueryUnavailable();
      }
    }
    if (presentFencePending) {
      const auto fenceWaitStart = measure ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
      check(vkWaitForFences(vk, 1, &presentFence, VK_TRUE, UINT64_MAX), "Wait for presentation completion fence");
      if (measure) {
        recorder->recordWait(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - fenceWaitStart).count(), metrics::WaitKind::Present);
      }
      presentFencePending = false;
    }
    if (!presentFencesEnabled && reacquiredPresentedImage) {
      // The current chain's acquire wait has been consumed, and this image was
      // previously presented successfully on that chain.
      releaseRetiredSwapchains();
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
      recreate(framebuffer);
      return false;
    }
    if (result != VK_SUBOPTIMAL_KHR) check(result, "Present swapchain image");
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) presented[index] = true;
    ++frames;
    if (capture) {
      auto& ctx = graphics::context(device);
      ctx.invalidateMappedMemory(staging, 0, byteCount());
      const auto* bytes = ctx.getMappedPtr(staging);
      if (!bytes) throw std::runtime_error("Cannot map presentation readback buffer");
      hash = 14695981039346656037ull;
      for (std::size_t i = 0; i < byteCount(); ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
      captured = true;
    }
    return true;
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
std::uint64_t VulkanPresenter::presentedFrames() const noexcept { return impl_->frames; }
bool VulkanPresenter::usesPresentationFences() const noexcept { return impl_->presentFencesEnabled; }
bool VulkanPresenter::hasCapturedFrame() const noexcept { return impl_->captured; }
std::uint64_t VulkanPresenter::capturedFrameHash() const noexcept { return impl_->hash; }

}  // namespace wyrm::platform
