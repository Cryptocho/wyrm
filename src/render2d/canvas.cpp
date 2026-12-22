#include <wyrm/render2d.hpp>

#include <stdexcept>
#include <string>

#include "canvas_impl.hpp"
#include "graphics/device_access.hpp"

namespace wyrm::render2d {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

void validateSampling(TextureFilter filter) {
  if (filter != TextureFilter::Nearest && filter != TextureFilter::Linear) {
    throw std::invalid_argument("canvas sampling filter must be Nearest or Linear");
  }
}

}  // namespace

Canvas::Impl::Impl(graphics::Device& device, core::Extent2D requestedExtent, TextureFilter sampling)
    : context(&graphics::context(device)), canvasExtent(requestedExtent), samplingFilter(sampling) {
  if (canvasExtent.empty()) {
    throw std::invalid_argument("canvas extent must be non-zero");
  }
  validateSampling(samplingFilter);
  constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkFormatFeatureFlags features = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
  if (samplingFilter == TextureFilter::Linear) {
    features |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  }
  graphics::requireImageFormat(device, VK_FORMAT_R8G8B8A8_UNORM, features, usage, canvasExtent,
                               "render2d Canvas");

  lvk::TextureDesc desc;
  desc.type = lvk::TextureType_2D;
  desc.format = lvk::Format_RGBA_UN8;
  desc.dimensions = {canvasExtent.width, canvasExtent.height, 1};
  desc.usage = lvk::TextureUsageBits_Attachment | lvk::TextureUsageBits_Sampled;
  desc.debugName = "wyrm-render2d-canvas";
  lvk::Result result;
  texture = context->createTexture(desc, desc.debugName, &result);
  requireResult(result, "LVK create render2d canvas");
  if (!texture.valid()) {
    throw std::runtime_error("LVK createTexture returned an invalid render2d canvas");
  }
}

Canvas::Canvas(graphics::Device& device, core::Extent2D extent, TextureFilter sampling)
    : impl_(std::make_shared<Impl>(device, extent, sampling)) {}

Canvas::~Canvas() = default;
Canvas::Canvas(Canvas&&) noexcept = default;
Canvas& Canvas::operator=(Canvas&&) noexcept = default;

core::Extent2D Canvas::extent() const noexcept { return impl_ ? impl_->canvasExtent : core::Extent2D{}; }

}  // namespace wyrm::render2d
