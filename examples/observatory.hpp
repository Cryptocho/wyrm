#pragma once

#include <wyrm/render3d.hpp>

namespace observatory {

// The Sun Archive. All geometry, materials and lights are generated locally.
[[nodiscard]] wyrm::Scene makeScene();

}  // namespace observatory
