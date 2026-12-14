#include <wyrm/graphics/offscreen_renderer.hpp>

#include "png_writer.hpp"

#include <lvk/vulkan/VulkanClasses.h>
#include <volk.h>
#include <vulkan/vulkan.h>

#include <array>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::graphics {
namespace {

constexpr char kValidationLayer[] = "VK_LAYER_KHRONOS_validation";

std::atomic_flag gLvkContextActive = ATOMIC_FLAG_INIT;

class LvkContextLease final {
 public:
  LvkContextLease() {
    if (gLvkContextActive.test_and_set(std::memory_order_acquire)) {
      throw std::runtime_error("LightweightVK permits only one active Wyrm offscreen renderer");
    }
  }

  ~LvkContextLease() {
    gLvkContextActive.clear(std::memory_order_release);
  }

  LvkContextLease(const LvkContextLease&) = delete;
  LvkContextLease& operator=(const LvkContextLease&) = delete;
  LvkContextLease(LvkContextLease&&) = delete;
  LvkContextLease& operator=(LvkContextLease&&) = delete;
};

// LVK 1.4.14's destructor unconditionally waits on VkDevice. There is no safe rollback path if initContext
// fails before creating the device.
[[noreturn]] void failBeforeLVKDeviceCreation(const std::string& message) {
  std::cerr << "Headless Vulkan initialization failed: " << message << '\n' << std::flush;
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
    throw std::runtime_error("cannot read Vulkan layer list (VkResult " + std::to_string(listResult) + ")");
  }

  for (const VkLayerProperties& layer : layers) {
    if (std::string(layer.layerName) == kValidationLayer) {
      return;
    }
  }
  throw std::runtime_error("required Vulkan validation layer VK_LAYER_KHRONOS_validation is unavailable");
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

struct OffscreenRenderer::Impl final {
  explicit Impl(const OffscreenConfig& config)
      : contextLease(), pixels(static_cast<std::size_t>(config.extent.width) * config.extent.height) {
    if (config.enableValidation) {
      requireValidationLayer();
    }

    lvk::ContextConfig contextConfig;
    contextConfig.vulkanVersion = lvk::VulkanVersion_1_3;
    contextConfig.enableValidation = config.enableValidation;
    contextConfig.terminateOnValidationError = config.enableValidation;
    contextConfig.enableValidationGpuAV = false;
    contextConfig.enableValidationSync = false;
    contextConfig.enableHeadlessSurface = false;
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
    lvk::Result result;
    lvk::TextureDesc textureDesc;
    textureDesc.format = lvk::Format_RGBA_UN8;
    textureDesc.dimensions = {config.extent.width, config.extent.height, 1};
    textureDesc.usage = lvk::TextureUsageBits_Attachment;
    target = context->createTexture(textureDesc, "wyrm-offscreen-color", &result);
    requireResult(result, "LVK createTexture");
    if (!target.valid()) {
      throw std::runtime_error("LVK createTexture returned an invalid texture");
    }

    const std::vector<char> vertexBytes = loadSpirv(config.vertexSpirvPath, "vertex");
    const std::vector<char> fragmentBytes = loadSpirv(config.fragmentSpirvPath, "fragment");
    vertexShader = context->createShaderModule(
        lvk::ShaderModuleDesc(vertexBytes.data(), vertexBytes.size(), lvk::Stage_Vert, "wyrm-triangle-vertex"), &result);
    requireResult(result, "LVK create vertex shader module");
    fragmentShader = context->createShaderModule(
        lvk::ShaderModuleDesc(fragmentBytes.data(), fragmentBytes.size(), lvk::Stage_Frag, "wyrm-triangle-fragment"), &result);
    requireResult(result, "LVK create fragment shader module");

    lvk::RenderPipelineDesc pipelineDesc;
    pipelineDesc.smVert = vertexShader;
    pipelineDesc.smFrag = fragmentShader;
    pipelineDesc.color[0].format = lvk::Format_RGBA_UN8;
    pipelineDesc.cullMode = lvk::CullMode_None;
    pipeline = context->createRenderPipeline(pipelineDesc, &result);
    requireResult(result, "LVK create render pipeline");
    if (!pipeline.valid()) {
      throw std::runtime_error("LVK createRenderPipeline returned an invalid pipeline");
    }
  }

  static std::vector<char> loadSpirv(const std::filesystem::path& path, const char* stage) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
      throw std::runtime_error(std::string("cannot open ") + stage + " SPIR-V: " + path.string());
    }
    const std::streamoff size = stream.tellg();
    if (size <= 0 || size % 4 != 0) {
      throw std::runtime_error(std::string("invalid ") + stage + " SPIR-V size: " + path.string());
    }
    std::vector<char> bytes(static_cast<std::size_t>(size));
    stream.seekg(0);
    stream.read(bytes.data(), size);
    if (!stream) {
      throw std::runtime_error(std::string("cannot read ") + stage + " SPIR-V: " + path.string());
    }
    return bytes;
  }

  void draw(core::Extent2D extent) {
    lvk::RenderPass renderPass;
    renderPass.color[0].loadOp = lvk::LoadOp_Clear;
    renderPass.color[0].storeOp = lvk::StoreOp_Store;
    renderPass.color[0].clearColor.float32[0] = 0.04f;
    renderPass.color[0].clearColor.float32[1] = 0.08f;
    renderPass.color[0].clearColor.float32[2] = 0.12f;
    renderPass.color[0].clearColor.float32[3] = 1.0f;

    lvk::Framebuffer framebuffer;
    framebuffer.color[0].texture = target;

    lvk::ICommandBuffer& commandBuffer = context->acquireCommandBuffer();
    commandBuffer.cmdBeginRendering(renderPass, framebuffer);
    commandBuffer.cmdBindViewport({0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
    commandBuffer.cmdBindScissorRect({0, 0, extent.width, extent.height});
    commandBuffer.cmdBindRenderPipeline(pipeline);
    commandBuffer.cmdDraw(3);
    commandBuffer.cmdEndRendering();

    const lvk::SubmitHandle submitted = context->submit(commandBuffer, {});
    context->wait(submitted);

    lvk::TextureRangeDesc range;
    range.dimensions = {extent.width, extent.height, 1};
    const lvk::Result readbackResult = context->download(target, range, pixels.data());
    requireResult(readbackResult, "LVK texture readback");
    rendered = true;
  }

  // First member: release the Volk dispatch lease after all LVK resources and the context are destroyed.
  LvkContextLease contextLease;
  // Holders are destroyed before their non-owning VulkanContext.
  std::unique_ptr<lvk::VulkanContext> context;
  lvk::Holder<lvk::TextureHandle> target;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  lvk::Holder<lvk::RenderPipelineHandle> pipeline;
  std::vector<Pixel> pixels;
  bool rendered = false;
};

OffscreenRenderer::OffscreenRenderer(OffscreenConfig config) : config_(std::move(config)) {
  static_assert(sizeof(Pixel) == 4);
  if (config_.extent.empty()) {
    throw std::invalid_argument("offscreen extent must be non-zero");
  }
  if (config_.extent.width > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
      config_.extent.height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
    throw std::invalid_argument("offscreen extent exceeds supported range");
  }
  if (config_.vertexSpirvPath.empty() || config_.fragmentSpirvPath.empty()) {
    throw std::invalid_argument("vertex and fragment SPIR-V paths must be set");
  }
  impl_ = std::make_unique<Impl>(config_);
}

OffscreenRenderer::~OffscreenRenderer() = default;

void OffscreenRenderer::render() {
  impl_->draw(config_.extent);
}

void OffscreenRenderer::savePng(const std::filesystem::path& path) const {
  if (!impl_->rendered) {
    throw std::logic_error("render must complete before saving a screenshot");
  }
  detail::writePng(path, config_.extent, impl_->pixels);
}

core::Extent2D OffscreenRenderer::extent() const noexcept {
  return config_.extent;
}

std::span<const Pixel> OffscreenRenderer::pixels() const noexcept {
  return impl_->pixels;
}

Pixel OffscreenRenderer::pixelAt(std::uint32_t x, std::uint32_t y) const {
  if (x >= config_.extent.width || y >= config_.extent.height) {
    throw std::out_of_range("pixel coordinates are outside the offscreen image");
  }
  return impl_->pixels[static_cast<std::size_t>(y) * config_.extent.width + x];
}

}  // namespace wyrm::graphics
