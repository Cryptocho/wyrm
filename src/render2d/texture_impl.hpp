#pragma once

#include <lvk/LVK.h>

#include <wyrm/render2d.hpp>

namespace wyrm::render2d {

struct Texture::Impl final {
  Impl(graphics::Device& device, core::Extent2D textureExtent, std::span<const graphics::Pixel> rgba,
       TextureFilter textureFilter);

  lvk::IContext* context;
  core::Extent2D textureExtent;
  TextureFilter filter;
  lvk::Holder<lvk::TextureHandle> texture;
};

}  // namespace wyrm::render2d
