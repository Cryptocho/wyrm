#include <wyrm/graphics/device.hpp>

#include "graphics/device_access.hpp"
#include "graphics/png_writer.hpp"
#include <wyrm/metrics/recorder.hpp>

#include <lvk/vulkan/VulkanClasses.h>
#include <volk.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::graphics {
namespace {
std::string_view targetAllocationKey(std::size_t slot, std::string_view resource) noexcept {
  constexpr std::array<std::array<std::string_view, 2>, 2> keys{{
      {{"device.slot.0.color", "device.slot.0.depth"}},
      {{"device.slot.1.color", "device.slot.1.depth"}},
  }};
  return keys[slot][resource == "color" ? 0 : 1];
}

std::string formatName(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM: return "VK_FORMAT_R8G8B8A8_UNORM";
    case VK_FORMAT_D32_SFLOAT: return "VK_FORMAT_D32_SFLOAT";
    case VK_FORMAT_R16G16B16A16_SFLOAT: return "VK_FORMAT_R16G16B16A16_SFLOAT";
    default: return "VkFormat(" + std::to_string(static_cast<int>(format)) + ")";
  }
}

void checkImageFormat(VkPhysicalDevice gpu, VkFormat format, VkFormatFeatureFlags requiredFeatures,
                      VkImageUsageFlags usage, core::Extent2D extent, std::string_view stage) {
  const std::string label = std::string(stage) + " (" + formatName(format) + ")";
  if (extent.empty()) {
    throw std::invalid_argument("graphics stage " + label + " requires a non-zero extent");
  }

  VkFormatProperties formatProperties{};
  vkGetPhysicalDeviceFormatProperties(gpu, format, &formatProperties);
  if ((formatProperties.optimalTilingFeatures & requiredFeatures) != requiredFeatures) {
    throw std::runtime_error("graphics stage " + label +
                             " lacks required optimal-tiling format features (required mask " +
                             std::to_string(requiredFeatures) + ")");
  }

  VkImageFormatProperties imageProperties{};
  const VkResult result = vkGetPhysicalDeviceImageFormatProperties(
      gpu, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &imageProperties);
  if (result != VK_SUCCESS) {
    throw std::runtime_error("graphics stage " + label +
                             " does not support the requested image usage (VkResult " +
                             std::to_string(result) + ")");
  }
  if (extent.width > imageProperties.maxExtent.width || extent.height > imageProperties.maxExtent.height ||
      imageProperties.maxExtent.depth < 1) {
    throw std::runtime_error("graphics stage " + label + " exceeds the image extent limit");
  }
}

void validateCreatedFormat(lvk::IContext& context, lvk::TextureHandle texture, lvk::Format expected,
                           VkFormat expectedVkFormat, std::string_view stage) {
  if (context.getFormat(texture) != expected) {
    throw std::runtime_error("graphics stage " + std::string(stage) + " created " +
                             formatName(expectedVkFormat) + " with an unexpected LVK format");
  }
}

constexpr char kValidationLayer[] = "VK_LAYER_KHRONOS_validation";
constexpr char kContextLeaseError[] = "LightweightVK permits only one active Wyrm offscreen renderer or graphics Device";

struct ContextLease final {
  inline static std::atomic_flag active = ATOMIC_FLAG_INIT;

  ContextLease() {
    if (active.test_and_set(std::memory_order_acquire)) {
      throw std::runtime_error(kContextLeaseError);
    }
  }
  ~ContextLease() { active.clear(std::memory_order_release); }
  ContextLease(const ContextLease&) = delete;
  ContextLease& operator=(const ContextLease&) = delete;
};

[[noreturn]] void failBeforeLVKDeviceCreation(const std::string& message) {
  std::cerr << "Vulkan graphics initialization failed: " << message << '\n' << std::flush;
  std::_Exit(EXIT_FAILURE);
}

void requireValidationLayer() {
  const VkResult loaderResult = volkInitialize();
  if (loaderResult != VK_SUCCESS) {
    throw std::runtime_error("cannot initialize Vulkan loader (VkResult " + std::to_string(loaderResult) + ")");
  }

  std::uint32_t count = 0;
  const VkResult countResult = vkEnumerateInstanceLayerProperties(&count, nullptr);
  if (countResult != VK_SUCCESS) {
    throw std::runtime_error("cannot enumerate Vulkan layers (VkResult " + std::to_string(countResult) + ")");
  }

  std::vector<VkLayerProperties> layers(count);
  const VkResult listResult = vkEnumerateInstanceLayerProperties(&count, layers.data());
  if (listResult != VK_SUCCESS) {
    throw std::runtime_error("cannot read Vulkan layers (VkResult " + std::to_string(listResult) + ")");
  }

  for (const VkLayerProperties& layer : layers) {
    if (std::strcmp(layer.layerName, kValidationLayer) == 0) {
      return;
    }
  }
  throw std::runtime_error("required Vulkan validation layer VK_LAYER_KHRONOS_validation is unavailable");
}

std::size_t checkedPixelCount(core::Extent2D extent) {
  if (extent.empty()) {
    throw std::invalid_argument("graphics extent must be non-zero");
  }
  const std::uint64_t count = static_cast<std::uint64_t>(extent.width) * extent.height;
  if (count > std::numeric_limits<std::size_t>::max() / sizeof(Pixel)) {
    throw std::invalid_argument("graphics extent exceeds supported memory range");
  }
  return static_cast<std::size_t>(count);
}

std::vector<std::string> collectAdditionalInstanceExtensions(std::span<const char* const> source) {
  std::vector<std::string> names;
  names.reserve(source.size());
  for (const char* name : source) {
    if (name == nullptr || *name == '\0') {
      throw std::invalid_argument("Vulkan extension names must not be null or empty");
    }
    if (std::strcmp(name, VK_KHR_SURFACE_EXTENSION_NAME) == 0) {
      continue;
    }
    if (std::find(names.begin(), names.end(), name) != names.end()) {
      continue;
    }
    if (names.size() == lvk::kMaxCustomExtensions) {
      throw std::invalid_argument("too many additional Vulkan extensions");
    }
    names.emplace_back(name);
  }
  return names;
}

template<std::size_t N>
void copyExtensionNames(const std::vector<std::string>& source, const char* (&destination)[N]) {
  if (source.size() > N) {
    throw std::logic_error("extension list exceeded the LVK ContextConfig capacity");
  }
  for (std::size_t i = 0; i < source.size(); ++i) {
    destination[i] = source[i].c_str();
  }
}

void requireVulkanLoader() {
  const VkResult result = volkInitialize();
  if (result != VK_SUCCESS) {
    throw std::runtime_error("cannot initialize Vulkan loader (VkResult " + std::to_string(result) + ")");
  }
}

std::vector<VkExtensionProperties> enumerateInstanceExtensions(const char* layerName) {
  std::uint32_t count = 0;
  VkResult result = vkEnumerateInstanceExtensionProperties(layerName, &count, nullptr);
  if (result != VK_SUCCESS) {
    throw std::runtime_error("cannot enumerate Vulkan instance extensions (VkResult " + std::to_string(result) + ")");
  }
  std::vector<VkExtensionProperties> extensions(count);
  result = vkEnumerateInstanceExtensionProperties(layerName, &count, extensions.data());
  if (result != VK_SUCCESS) {
    throw std::runtime_error("cannot read Vulkan instance extensions (VkResult " + std::to_string(result) + ")");
  }
  return extensions;
}

void validateRequestedInstanceExtensions(const std::vector<std::string>& requested, bool enableValidation) {
  if (requested.empty()) {
    return;
  }
  requireVulkanLoader();
  std::vector<VkExtensionProperties> available = enumerateInstanceExtensions(nullptr);
  if (enableValidation) {
    std::vector<VkExtensionProperties> layerExtensions = enumerateInstanceExtensions(kValidationLayer);
    available.insert(available.end(), layerExtensions.begin(), layerExtensions.end());
  }
  for (const std::string& name : requested) {
    const bool supported = std::any_of(available.begin(), available.end(), [&name](const VkExtensionProperties& extension) {
      return name == extension.extensionName;
    });
    if (!supported) {
      throw std::invalid_argument("requested Vulkan instance extension is unavailable: " + name);
    }
  }
}


std::size_t checkedFrameSlotCount(std::uint32_t count) {
  if (count == 0 || count > 2) {
    throw std::invalid_argument("graphics framesInFlight must be one or two");
  }
  return count;
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

void requireImageFormat(Device& device, VkFormat format, VkFormatFeatureFlags requiredFeatures,
                        VkImageUsageFlags usage, core::Extent2D targetExtent, std::string_view stage) {
  checkImageFormat(physicalDevice(device), format, requiredFeatures, usage, targetExtent, stage);
}

void checkTransferExtent(core::Extent2D extent) {
  constexpr std::uint64_t kMaxRgba8TransferBytes = 120ull * 1024ull * 1024ull;
  constexpr std::uint64_t kMaxRgba8TransferPixels = kMaxRgba8TransferBytes / sizeof(Pixel);
  if (extent.empty()) {
    throw std::invalid_argument("RGBA8 transfer extent must be non-zero");
  }
  if (static_cast<std::uint64_t>(extent.width) * extent.height > kMaxRgba8TransferPixels) {
    throw std::invalid_argument("RGBA8 transfer extent exceeds the 120 MiB safety limit");
  }
}


struct Device::Impl final {
  struct FrameSlotTargets final {
    lvk::Holder<lvk::TextureHandle> color;
    lvk::Holder<lvk::TextureHandle> depth;
  };

  explicit Impl(DeviceConfig config)
      : extent(config.extent), slots(checkedFrameSlotCount(config.framesInFlight)) {
    checkedPixelCount(extent);
    if (config.enableValidationSync && !config.enableValidation) {
      throw std::invalid_argument("synchronization validation requires enableValidation");
    }
    instanceExtensionNames = collectAdditionalInstanceExtensions(config.instanceExtensions);
    if (config.enableValidation) {
      requireValidationLayer();
    } else {
      requireVulkanLoader();
    }
    validateRequestedInstanceExtensions(instanceExtensionNames, config.enableValidation);

    lvk::ContextConfig contextConfig;
    contextConfig.vulkanVersion = lvk::VulkanVersion_1_3;
    contextConfig.enableValidation = config.enableValidation;
    contextConfig.terminateOnValidationError = config.enableValidation;
    contextConfig.enableValidationGpuAV = false;
    contextConfig.enableValidationSync = config.enableValidationSync;
    contextConfig.enableHeadlessSurface = false;
    copyExtensionNames(instanceExtensionNames, contextConfig.extensionsInstance);
    context = std::make_unique<lvk::VulkanContext>(contextConfig, nullptr, nullptr);

    std::array<lvk::HWDeviceDesc, 8> devices{};
    const std::uint32_t deviceCount = context->queryDevices(devices.data(), static_cast<std::uint32_t>(devices.size()));
    if (deviceCount == 0) {
      failBeforeLVKDeviceCreation("LVK found no Vulkan physical devices");
    }
    const lvk::Result initResult = context->initContext(devices[0]);
    if (!initResult.isOk() && context->getVkDevice() == VK_NULL_HANDLE) {
      failBeforeLVKDeviceCreation(std::string("LVK initContext failed before creating a VkDevice: ") + initResult.message);
    }
    requireResult(initResult, "LVK initContext");
    for (FrameSlotTargets& slot : slots) {
      createTargets(extent, slot.color, slot.depth);
    }
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      clear(Pixel{}, index);
    }
  }

  ~Impl() {
    releaseTargetAllocations();
  }

  void createTargets(core::Extent2D targetExtent,
                     lvk::Holder<lvk::TextureHandle>& newColor,
                     lvk::Holder<lvk::TextureHandle>& newDepth) {
    const auto& limits = context->getVkPhysicalDeviceProperties().limits;
    if (targetExtent.width > std::min(limits.maxImageDimension2D, limits.maxFramebufferWidth) ||
        targetExtent.height > std::min(limits.maxImageDimension2D, limits.maxFramebufferHeight)) {
      throw std::invalid_argument("graphics extent exceeds Vulkan framebuffer limits");
    }

    constexpr VkImageUsageFlags targetUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr VkFormatFeatureFlags colorFeatures =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    checkImageFormat(context->getVkPhysicalDevice(), VK_FORMAT_R8G8B8A8_UNORM,
                     colorFeatures, targetUsage, targetExtent, "Device final color target");

    constexpr VkImageUsageFlags depthUsage =
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr VkFormatFeatureFlags depthFeatures =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    checkImageFormat(context->getVkPhysicalDevice(), VK_FORMAT_D32_SFLOAT,
                     depthFeatures, depthUsage, targetExtent, "Device D32 depth target");

    lvk::Result result;
    lvk::TextureDesc colorDesc;
    colorDesc.format = lvk::Format_RGBA_UN8;
    colorDesc.dimensions = {targetExtent.width, targetExtent.height, 1};
    colorDesc.usage = lvk::TextureUsageBits_Attachment | lvk::TextureUsageBits_Sampled;
    newColor = context->createTexture(colorDesc, "wyrm-device-color", &result);
    requireResult(result, "LVK create color target");
    if (!newColor.valid()) {
      throw std::runtime_error("LVK create color target returned an invalid texture");
    }
    validateCreatedFormat(*context, newColor, lvk::Format_RGBA_UN8, VK_FORMAT_R8G8B8A8_UNORM,
                          "Device final color target");

    lvk::TextureDesc depthDesc;
    depthDesc.format = lvk::Format_Z_F32;
    depthDesc.dimensions = {targetExtent.width, targetExtent.height, 1};
    depthDesc.usage = lvk::TextureUsageBits_Attachment | lvk::TextureUsageBits_Sampled;
    newDepth = context->createTexture(depthDesc, "wyrm-device-depth", &result);
    requireResult(result, "LVK create depth target");
    if (!newDepth.valid()) {
      throw std::runtime_error("LVK create depth target returned an invalid texture");
    }
    validateCreatedFormat(*context, newDepth, lvk::Format_Z_F32, VK_FORMAT_D32_SFLOAT,
                          "Device D32 depth target");
  }

  void trackTargetAllocations() {
    if (recorder == nullptr) return;
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(extent.width) * extent.height;
    for (std::size_t index = 0; index < slots.size(); ++index) {
      recorder->trackAllocation(targetAllocationKey(index, "color"), pixelCount * sizeof(Pixel));
      recorder->trackAllocation(targetAllocationKey(index, "depth"), pixelCount * sizeof(float));
    }
  }

  void releaseTargetAllocations() noexcept {
    if (recorder == nullptr) return;
    for (std::size_t index = 0; index < slots.size(); ++index) {
      recorder->releaseAllocation(targetAllocationKey(index, "color"));
      recorder->releaseAllocation(targetAllocationKey(index, "depth"));
    }
  }

  void clear(Pixel colorValue) {
    clear(colorValue, currentSlot);
  }

  void clear(Pixel colorValue, std::uint32_t slotIndex) {
    FrameSlotTargets& slot = slots[slotIndex];
    lvk::RenderPass renderPass;
    auto& colorAttachment = renderPass.color[0];
    colorAttachment.loadOp = lvk::LoadOp_Clear;
    colorAttachment.storeOp = lvk::StoreOp_Store;
    const float alpha = static_cast<float>(colorValue.a) / 255.0f;
    colorAttachment.clearColor.float32[0] = (static_cast<float>(colorValue.r) / 255.0f) * alpha;
    colorAttachment.clearColor.float32[1] = (static_cast<float>(colorValue.g) / 255.0f) * alpha;
    colorAttachment.clearColor.float32[2] = (static_cast<float>(colorValue.b) / 255.0f) * alpha;
    colorAttachment.clearColor.float32[3] = alpha;
    renderPass.depth.loadOp = lvk::LoadOp_Clear;
    renderPass.depth.storeOp = lvk::StoreOp_Store;
    renderPass.depth.clearDepth = 1.0f;

    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = slot.color;
    framebuffer.depthStencil.texture = slot.depth;
    framebuffer.debugName = "wyrm-device-clear-framebuffer";

    lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
    if (recorder != nullptr) recorder->gpuBegin(commandBuffer, metrics::GpuStage::Clear);
    commandBuffer.cmdBeginRendering(renderPass, framebuffer);
    commandBuffer.cmdEndRendering();
    if (recorder != nullptr) recorder->gpuEnd(commandBuffer, metrics::GpuStage::Clear);
    const bool measure = recorder != nullptr && recorder->collectingFrame();
    const auto submitStart = measure ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};
    (void)context->submit(commandBuffer, {});
    if (measure) {
      const auto elapsed = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - submitStart).count();
      recorder->recordSubmit(elapsed);
    }
  }

  void resize(core::Extent2D newExtent) {
    checkedPixelCount(newExtent);
    if (newExtent.width == extent.width && newExtent.height == extent.height) {
      return;
    }
    context->wait({});

    std::vector<FrameSlotTargets> newSlots(slots.size());
    for (FrameSlotTargets& slot : newSlots) {
      createTargets(newExtent, slot.color, slot.depth);
    }
    slots.swap(newSlots);
    extent = newExtent;
    readbackPixels.clear();
    newSlots.clear();
    releaseTargetAllocations();
    trackTargetAllocations();
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
      clear(Pixel{}, index);
    }
  }

  std::span<const Pixel> pixels() {
    checkTransferExtent(extent);
    readbackPixels.resize(checkedPixelCount(extent));
    lvk::TextureRangeDesc range;
    range.dimensions = {extent.width, extent.height, 1};
    context->wait({});
    const lvk::Result result = context->download(slots[currentSlot].color, range, readbackPixels.data());
    requireResult(result, "LVK color target readback");
    for (Pixel& pixel : readbackPixels) {
      if (pixel.a == 0) {
        pixel.r = 0;
        pixel.g = 0;
        pixel.b = 0;
        continue;
      }
      const std::uint32_t alpha = pixel.a;
      pixel.r = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel.r) * 255u + alpha / 2u) / alpha));
      pixel.g = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel.g) * 255u + alpha / 2u) / alpha));
      pixel.b = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(pixel.b) * 255u + alpha / 2u) / alpha));
    }
    return readbackPixels;
  }

  [[nodiscard]] std::uint64_t trackedResourceCount() const noexcept {
    return static_cast<std::uint64_t>(slots.size()) * 2;
  }

  [[nodiscard]] std::uint64_t trackedResourceBytes() const noexcept {
    const std::uint64_t pixelCount = static_cast<std::uint64_t>(extent.width) * extent.height;
    return pixelCount * (sizeof(Pixel) + sizeof(float)) * slots.size();
  }

  [[nodiscard]] ResourceStats resourceStats() const noexcept {
    const lvk::VulkanContext& lvkContext = *context;
    return {
        .textures = lvkContext.texturesPool_.numObjects(),
        .buffers = lvkContext.buffersPool_.numObjects(),
        .samplers = lvkContext.samplersPool_.numObjects(),
        .pipelines = static_cast<std::uint64_t>(lvkContext.renderPipelinesPool_.numObjects()) +
                     lvkContext.computePipelinesPool_.numObjects() +
                     lvkContext.rayTracingPipelinesPool_.numObjects() +
                     lvkContext.dataGraphPipelinesPool_.numObjects(),
    };
  }

  void collectGarbage() {
    // wait() does not process LVK's deferred destruction queue; a harmless submit does.
    context->wait({});
    lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
    (void)context->submit(commandBuffer, {});
  }

  // Declared before all LVK resources so it outlives them during teardown.
  ContextLease contextLease;
  std::vector<std::string> instanceExtensionNames;
  core::Extent2D extent;
  std::unique_ptr<lvk::VulkanContext> context;
  std::vector<FrameSlotTargets> slots;
  metrics::Recorder* recorder = nullptr;
  std::uint32_t currentSlot = 0;
  std::vector<Pixel> readbackPixels;
};

Device::Device(DeviceConfig config) : impl_(std::make_unique<Impl>(config)) {
  static_assert(sizeof(Pixel) == 4);
}

Device::~Device() = default;

core::Extent2D Device::extent() const noexcept {
  return impl_->extent;
}

std::uint64_t Device::trackedResourceCount() const noexcept {
  return impl_->trackedResourceCount();
}

std::uint64_t Device::trackedResourceBytes() const noexcept {
  return impl_->trackedResourceBytes();
}
ResourceStats Device::resourceStats() const noexcept {
  return impl_->resourceStats();
}

void Device::collectGarbage() {
  impl_->collectGarbage();
}


void Device::resize(core::Extent2D newExtent) {
  impl_->resize(newExtent);
}

void Device::clear(Pixel color) {
  impl_->clear(color);
}

std::span<const Pixel> Device::pixels() const {
  return impl_->pixels();
}

void Device::savePng(const std::filesystem::path& path) const {
  detail::writePng(path, extent(), pixels());
}

namespace detail {

Device::Impl& DeviceAccess::impl(Device& device) noexcept {
  return *device.impl_;
}

const Device::Impl& DeviceAccess::impl(const Device& device) noexcept {
  return *device.impl_;
}

metrics::Recorder* DeviceAccess::recorder(Device& device) noexcept {
  return device.impl_->recorder;
}

void DeviceAccess::setRecorder(Device& device, metrics::Recorder* recorder) noexcept {
  device.impl_->recorder = recorder;
}
}  // namespace detail
void selectFrameSlot(Device& device, std::uint32_t slot) {
  auto& implementation = detail::DeviceAccess::impl(device);
  if (slot >= implementation.slots.size()) {
    throw std::out_of_range("graphics frame slot index is out of range");
  }
  implementation.currentSlot = slot;
}

std::uint32_t frameSlot(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).currentSlot;
}

std::uint32_t frameSlotCount(const Device& device) noexcept {
  return static_cast<std::uint32_t>(detail::DeviceAccess::impl(device).slots.size());
}

core::Extent2D frameSlotExtent(const Device& device) noexcept {
  return detail::DeviceAccess::impl(device).extent;
}


lvk::IContext& context(Device& device) noexcept {
  return *detail::DeviceAccess::impl(device).context;
}

lvk::TextureHandle colorTarget(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  return implementation.slots[implementation.currentSlot].color;
}

lvk::TextureHandle depthTarget(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  return implementation.slots[implementation.currentSlot].depth;
}

VkInstance vkInstance(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).context->getVkInstance();
}

VkPhysicalDevice physicalDevice(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).context->getVkPhysicalDevice();
}

VkDevice vkDevice(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).context->getVkDevice();
}

VkQueue graphicsQueue(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).context->deviceQueues_.graphicsQueue;
}

std::uint32_t graphicsQueueFamilyIndex(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).context->deviceQueues_.graphicsQueueFamilyIndex;
}

VkQueue presentQueue(Device& device) noexcept {
  return graphicsQueue(device);
}

std::uint32_t presentQueueFamilyIndex(Device& device) noexcept {
  return graphicsQueueFamilyIndex(device);
}

VkImage colorImage(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  const lvk::TextureHandle texture = implementation.slots[implementation.currentSlot].color;
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(texture);
  return image ? image->vkImage_ : VK_NULL_HANDLE;
}

VkImageLayout colorImageLayout(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  const lvk::TextureHandle texture = implementation.slots[implementation.currentSlot].color;
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(texture);
  return image ? image->vkImageLayout_ : VK_IMAGE_LAYOUT_UNDEFINED;
}

VkFormat colorImageFormat(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  const lvk::TextureHandle texture = implementation.slots[implementation.currentSlot].color;
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(texture);
  return image ? image->vkImageFormat_ : VK_FORMAT_UNDEFINED;
}

}  // namespace wyrm::graphics
