#pragma once

#include <wyrm/render3d.hpp>

namespace observatory {

// Build the Sun Archive and upload its procedural geometry and materials.
// When GLB components are requested, keep the procedural terrain and lighting.
[[nodiscard]] wyrm::Scene makeScene(wyrm::render3d::Renderer& renderer, bool useGlbComponents = false);

}  // namespace observatory
