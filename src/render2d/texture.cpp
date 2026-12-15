#include <algorithm>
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

void Texture::Impl::queueAtlasRegion(core::Extent2D origin, core::Extent2D regionExtent,
                                     std::span<const graphics::Pixel> pixels) {
  const std::size_t expectedPixels = pixelCount(regionExtent);
  if (pixels.size() != expectedPixels) {
    throw std::invalid_argument("font atlas update must contain exactly width * height RGBA pixels");
  }
  if (origin.width > textureExtent.width || origin.height > textureExtent.height ||
      regionExtent.width > textureExtent.width - origin.width ||
      regionExtent.height > textureExtent.height - origin.height) {
    throw std::out_of_range("font atlas upload region lies outside its texture");
  }
  if (atlasPixels.empty()) {
    atlasPixels.assign(pixelCount(textureExtent), graphics::Pixel{255, 255, 255, 0});
  }

  for (std::uint32_t row = 0; row < regionExtent.height; ++row) {
    const std::size_t sourceOffset = static_cast<std::size_t>(row) * regionExtent.width;
    const std::size_t destinationOffset = static_cast<std::size_t>(origin.height + row) * textureExtent.width +
                                          origin.width;
    std::copy_n(pixels.data() + sourceOffset, regionExtent.width, atlasPixels.data() + destinationOffset);
  }

  if (pendingExtent.empty()) {
    pendingOrigin = origin;
    pendingExtent = regionExtent;
    return;
  }

  const std::uint32_t left = std::min(pendingOrigin.width, origin.width);
  const std::uint32_t top = std::min(pendingOrigin.height, origin.height);
  const std::uint32_t right = std::max(pendingOrigin.width + pendingExtent.width,
                                       origin.width + regionExtent.width);
  const std::uint32_t bottom = std::max(pendingOrigin.height + pendingExtent.height,
                                        origin.height + regionExtent.height);
  pendingOrigin = {left, top};
  pendingExtent = {right - left, bottom - top};
}

void Texture::Impl::flushAtlasUpload() {
  if (pendingExtent.empty()) {
    return;
  }
  std::vector<graphics::Pixel> pixels(pixelCount(pendingExtent));
  for (std::uint32_t row = 0; row < pendingExtent.height; ++row) {
    const std::size_t sourceOffset =
        static_cast<std::size_t>(pendingOrigin.height + row) * textureExtent.width + pendingOrigin.width;
    const std::size_t destinationOffset = static_cast<std::size_t>(row) * pendingExtent.width;
    std::copy_n(atlasPixels.data() + sourceOffset, pendingExtent.width, pixels.data() + destinationOffset);
  }

  lvk::TextureRangeDesc range;
  range.offset = {static_cast<std::int32_t>(pendingOrigin.width),
                  static_cast<std::int32_t>(pendingOrigin.height), 0};
  range.dimensions = {pendingExtent.width, pendingExtent.height, 1};
  requireResult(context->upload(texture, range, pixels.data()), "LVK upload font atlas region");
  pendingOrigin = {};
  pendingExtent = {};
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

void Texture::queueAtlasRegion(core::Extent2D origin, core::Extent2D regionExtent,
                               std::span<const graphics::Pixel> pixels) {
  if (!impl_ || !impl_->texture.valid()) {
    throw std::logic_error("cannot queue an atlas update without a live LVK resource");
  }
  impl_->queueAtlasRegion(origin, regionExtent, pixels);
}

}  // namespace wyrm::render2d
