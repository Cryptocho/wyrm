#include <limits>
#include <stdexcept>
#include <string>

#include "graphics/device_access.hpp"
#include "texture_impl.hpp"

namespace wyrm::render2d {
namespace {

std::size_t pixelCount(core::Extent2D extent) {
  if (extent.empty()) {
    throw std::invalid_argument("sprite texture extent must be non-zero");
  }
  const std::size_t width = extent.width;
  const std::size_t height = extent.height;
  if (height > std::numeric_limits<std::size_t>::max() / width ||
      width * height > std::numeric_limits<std::size_t>::max() / 4U) {
    throw std::invalid_argument("sprite texture extent is too large");
  }
  return width * height;
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

}  // namespace

Texture::Impl::Impl(graphics::Device& device, core::Extent2D textureExtent, std::span<const graphics::Pixel> rgba)
    : context(&graphics::context(device)), textureExtent(textureExtent) {
  static_assert(sizeof(graphics::Pixel) == 4);
  const std::size_t expectedPixels = pixelCount(textureExtent);
  graphics::checkTransferExtent(textureExtent);
  if (rgba.size() != expectedPixels) {
    throw std::invalid_argument("sprite texture data must contain exactly width * height RGBA pixels");
  }

  lvk::TextureDesc desc;
  desc.type = lvk::TextureType_2D;
  desc.format = lvk::Format_RGBA_UN8;
  desc.dimensions = {textureExtent.width, textureExtent.height, 1};
  desc.usage = lvk::TextureUsageBits_Sampled;
  desc.data = rgba.data();
  desc.debugName = "wyrm-render2d-texture";

  lvk::Result result;
  texture = context->createTexture(desc, desc.debugName, &result);
  requireResult(result, "LVK create sprite texture");
  if (!texture.valid()) {
    throw std::runtime_error("LVK createTexture returned an invalid sprite texture");
  }
}

Texture::Texture(graphics::Device& device, core::Extent2D extent, std::span<const graphics::Pixel> rgba)
    : impl_(std::make_unique<Impl>(device, extent, rgba)) {}

Texture::~Texture() = default;
Texture::Texture(Texture&&) noexcept = default;
Texture& Texture::operator=(Texture&&) noexcept = default;

core::Extent2D Texture::extent() const noexcept { return impl_ ? impl_->textureExtent : core::Extent2D{}; }

}  // namespace wyrm::render2d
