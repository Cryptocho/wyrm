#pragma once

#include <wyrm/assets.hpp>
#include <wyrm/render3d.hpp>

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace wyrm::examples {

inline void attachAssets(wyrm::Scene& scene, render3d::Renderer& renderer,
                         const std::filesystem::path& directory) {
  if (directory.empty()) return;

  constexpr std::array<std::string_view, 5> components{
      "meridian.glb", "orbits.glb", "shrine.glb", "arcade.glb", "dressing.glb"};
  for (const auto filename : components) {
    const auto path = directory / filename;
    auto model = assets::loadGlb(path);
    auto uploaded = assets::uploadModel(renderer, model);
    if (uploaded.objects.empty())
      throw std::runtime_error("GLB contains no drawable objects: " + path.string());
    scene.objects.insert(scene.objects.end(), uploaded.objects.begin(), uploaded.objects.end());
  }
}

}  // namespace wyrm::examples
