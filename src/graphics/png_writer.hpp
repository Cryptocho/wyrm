#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/graphics/offscreen_renderer.hpp>

#include <filesystem>
#include <span>

namespace wyrm::graphics::detail {

void writePng(const std::filesystem::path& path, core::Extent2D extent, std::span<const Pixel> pixels);

}  // namespace wyrm::graphics::detail
