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


void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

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
  explicit Impl(DeviceConfig config)
      : extent(config.extent) {
    checkedPixelCount(extent);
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
    contextConfig.enableValidationSync = false;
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
    createTargets(extent, color, depth);
    clear(Pixel{});
  }

  void createTargets(core::Extent2D targetExtent,
                     lvk::Holder<lvk::TextureHandle>& newColor,
                     lvk::Holder<lvk::TextureHandle>& newDepth) {
    const auto& limits = context->getVkPhysicalDeviceProperties().limits;
    if (targetExtent.width > std::min(limits.maxImageDimension2D, limits.maxFramebufferWidth) ||
        targetExtent.height > std::min(limits.maxImageDimension2D, limits.maxFramebufferHeight)) {
      throw std::invalid_argument("graphics extent exceeds Vulkan framebuffer limits");
    }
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

    lvk::TextureDesc depthDesc;
    depthDesc.format = lvk::Format_Z_F32;
    depthDesc.dimensions = {targetExtent.width, targetExtent.height, 1};
    depthDesc.usage = lvk::TextureUsageBits_Attachment | lvk::TextureUsageBits_Sampled;
    newDepth = context->createTexture(depthDesc, "wyrm-device-depth", &result);
    requireResult(result, "LVK create depth target");
    if (!newDepth.valid()) {
      throw std::runtime_error("LVK create depth target returned an invalid texture");
    }
    if (recorder != nullptr) {
      const std::uint64_t pixels = static_cast<std::uint64_t>(targetExtent.width) * targetExtent.height;
      recorder->trackAllocation("device-color-target", pixels * sizeof(Pixel));
      recorder->trackAllocation("device-depth-target", pixels * sizeof(float));
    }
  }

  void clear(Pixel colorValue) {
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
    framebuffer.color[0].texture = color;
    framebuffer.depthStencil.texture = depth;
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

    lvk::Holder<lvk::TextureHandle> newColor;
    lvk::Holder<lvk::TextureHandle> newDepth;
    createTargets(newExtent, newColor, newDepth);
    color = std::move(newColor);
    depth = std::move(newDepth);
    extent = newExtent;
    readbackPixels.clear();
    clear(Pixel{});
  }

  std::span<const Pixel> pixels() {
    checkTransferExtent(extent);
    readbackPixels.resize(checkedPixelCount(extent));
    lvk::TextureRangeDesc range;
    range.dimensions = {extent.width, extent.height, 1};
    context->wait({});
    const lvk::Result result = context->download(color, range, readbackPixels.data());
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

  // Declared first so it outlives all LVK resources and the context during teardown.
  ContextLease contextLease;
  std::vector<std::string> instanceExtensionNames;
  // LVK handles are non-owning; destroy them before their context.
  std::unique_ptr<lvk::VulkanContext> context;
  lvk::Holder<lvk::TextureHandle> color;
  lvk::Holder<lvk::TextureHandle> depth;
  core::Extent2D extent;
  metrics::Recorder* recorder = nullptr;
  std::vector<Pixel> readbackPixels;
};

Device::Device(DeviceConfig config) : impl_(std::make_unique<Impl>(config)) {
  static_assert(sizeof(Pixel) == 4);
}

Device::~Device() = default;

core::Extent2D Device::extent() const noexcept {
  return impl_->extent;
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

lvk::IContext& context(Device& device) noexcept {
  return *detail::DeviceAccess::impl(device).context;
}

lvk::TextureHandle colorTarget(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).color;
}

lvk::TextureHandle depthTarget(Device& device) noexcept {
  return detail::DeviceAccess::impl(device).depth;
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
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(implementation.color);
  return image ? image->vkImage_ : VK_NULL_HANDLE;
}

VkImageLayout colorImageLayout(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(implementation.color);
  return image ? image->vkImageLayout_ : VK_IMAGE_LAYOUT_UNDEFINED;
}

VkFormat colorImageFormat(Device& device) noexcept {
  auto& implementation = detail::DeviceAccess::impl(device);
  const lvk::VulkanImage* image = implementation.context->texturesPool_.get(implementation.color);
  return image ? image->vkImageFormat_ : VK_FORMAT_UNDEFINED;
}

}  // namespace wyrm::graphics
