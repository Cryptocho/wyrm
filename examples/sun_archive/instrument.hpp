#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>

namespace wyrm::examples {

// Creates a small nearest-filtered atlas of transparent celestial instrument glyphs.
[[nodiscard]] render2d::Texture makeInstrumentTexture(graphics::Device& device);

// Queues a subtle top/bottom celestial navigation overlay inside an existing sprite batch.
void drawInstrumentHud(render2d::SpriteBatch& batch, render2d::Texture& atlas, core::Extent2D viewport);

}  // namespace wyrm::examples
