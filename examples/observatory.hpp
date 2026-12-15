#pragma once

#include <wyrm/render3d.hpp>

#include <array>
#include <span>
#include <string_view>

namespace observatory {

inline constexpr std::array<std::string_view, 5> kComponentNames{
    "meridian", "orbits", "shrine", "arcade", "dressing"};

// The Sun Archive. All geometry, materials and lights are generated locally.
// Omitted components are skipped as they are generated, before finish batching.
[[nodiscard]] wyrm::Scene makeScene(std::span<const std::string_view> omittedComponents = {});

}  // namespace observatory
