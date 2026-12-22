#pragma once

#include <lvk/LVK.h>

#include <wyrm/render2d.hpp>

namespace wyrm::render2d {

struct Canvas::Impl final {
  Impl(graphics::Device& device, core::Extent2D extent, TextureFilter sampling);

  lvk::IContext* context = nullptr;
  core::Extent2D canvasExtent{};
  TextureFilter samplingFilter = TextureFilter::Nearest;
  lvk::Holder<lvk::TextureHandle> texture;
};

}  // namespace wyrm::render2d
