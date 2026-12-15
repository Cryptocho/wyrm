#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "graphics/device_access.hpp"
#include "graphics/image.hpp"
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
      width * height > std::numeric_limits<std::size_t>::max() / sizeof(graphics::Pixel)) {
    throw std::invalid_argument("sprite texture extent is too large");
  }
  return width * height;
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

void validateFilter(TextureFilter filter) {
  if (filter != TextureFilter::Nearest && filter != TextureFilter::Linear) {
    throw std::invalid_argument("sprite texture filter must be Nearest or Linear");
  }
}

}  // namespace

Texture::Impl::Impl(graphics::Device& device, core::Extent2D requestedExtent,
                    std::span<const graphics::Pixel> rgba, TextureFilter textureFilter)
    : context(&graphics::context(device)), textureExtent(requestedExtent), filter(textureFilter) {
  static_assert(sizeof(graphics::Pixel) == 4);
  const std::size_t expectedPixels = pixelCount(textureExtent);
  graphics::checkTransferExtent(textureExtent);
  validateFilter(filter);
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

Texture::Texture(graphics::Device& device, core::Extent2D extent, std::span<const graphics::Pixel> rgba,
                 TextureFilter filter)
    : impl_(std::make_shared<Impl>(device, extent, rgba, filter)) {}

Texture::~Texture() = default;
Texture::Texture(Texture&&) noexcept = default;
Texture& Texture::operator=(Texture&&) noexcept = default;

Texture Texture::loadFromFile(graphics::Device& device, const std::filesystem::path& path, TextureFilter filter) {
  validateFilter(filter);
  if (path.empty()) {
    throw std::invalid_argument("sprite texture file path must not be empty");
  }
  graphics::detail::RgbaImage image = graphics::detail::loadRgbaImage(path);
  const core::Extent2D extent{image.width, image.height};
  static_assert(sizeof(graphics::Pixel) == 4);
  if (image.pixels.size() % sizeof(graphics::Pixel) != 0) {
    throw std::runtime_error("RGBA image loader returned a malformed pixel buffer");
  }
  std::vector<graphics::Pixel> pixels(image.pixels.size() / sizeof(graphics::Pixel));
  std::memcpy(pixels.data(), image.pixels.data(), image.pixels.size());
  return Texture(device, extent, pixels, filter);
}

core::Extent2D Texture::extent() const noexcept { return impl_ ? impl_->textureExtent : core::Extent2D{}; }

void Texture::updateRegion(core::Extent2D origin, core::Extent2D regionExtent,
                           std::span<const graphics::Pixel> rgba) {
  if (!impl_ || !impl_->texture.valid()) {
    throw std::logic_error("cannot update a sprite texture without a live LVK resource");
  }
  const std::size_t expectedPixels = pixelCount(regionExtent);
  if (rgba.size() != expectedPixels) {
    throw std::invalid_argument("sprite texture update must contain exactly width * height RGBA pixels");
  }
  if (origin.width > impl_->textureExtent.width || origin.height > impl_->textureExtent.height ||
      regionExtent.width > impl_->textureExtent.width - origin.width ||
      regionExtent.height > impl_->textureExtent.height - origin.height) {
    throw std::out_of_range("sprite texture update region lies outside its texture");
  }

  lvk::TextureRangeDesc range;
  range.offset = {static_cast<std::int32_t>(origin.width), static_cast<std::int32_t>(origin.height), 0};
  range.dimensions = {regionExtent.width, regionExtent.height, 1};
  requireResult(impl_->context->upload(impl_->texture, range, rgba.data()), "LVK update sprite texture region");
}

}  // namespace wyrm::render2d
