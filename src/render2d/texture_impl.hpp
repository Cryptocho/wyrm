#pragma once

#include <lvk/LVK.h>

#include <wyrm/render2d.hpp>

#include <cstdint>
#include <vector>

namespace wyrm::render2d {

struct Texture::Impl final {
  Impl(graphics::Device& device, core::Extent2D textureExtent, std::span<const graphics::Pixel> rgba,
       TextureFilter textureFilter);
  void queueAtlasRegion(core::Extent2D origin, core::Extent2D regionExtent,
                        std::span<const graphics::Pixel> pixels);
  void flushAtlasUpload();

  lvk::IContext* context;
  core::Extent2D textureExtent;
  TextureFilter filter;
  lvk::Holder<lvk::TextureHandle> texture;
  std::vector<graphics::Pixel> mipPixels;
  std::vector<graphics::Pixel> atlasPixels;
  core::Extent2D pendingOrigin{};
  core::Extent2D pendingExtent{};
};

}  // namespace wyrm::render2d
