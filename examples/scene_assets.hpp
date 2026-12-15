#pragma once

#include "archive/manifest.hpp"
#include "procedural_spans.hpp"

#include <wyrm/assets/component_selection.hpp>
#include <wyrm/render3d.hpp>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::examples {

struct SceneAssetRuntime final {
  std::string component;
  std::vector<render3d::SceneObject> proceduralBase;
  assets::ComponentIdentity current;
  bool active = false;
};

inline SceneAssetRuntime attachSceneComponent(
    wyrm::Scene& scene, render3d::Renderer& renderer, std::string component,
    const std::filesystem::path& assetsDirectory, std::string_view geometrySha256) {
  if (component != "meridian")
    throw std::invalid_argument("only the C1 meridian component is currently available");
  if (!procedural_spans::verifyFrozenProceduralBase(scene, geometrySha256))
    throw std::runtime_error("frozen procedural component span invariants failed; refusing asset replacement");

  SceneAssetRuntime runtime;
  runtime.component = std::move(component);
  runtime.proceduralBase = scene.objects;
  const auto source = assetsDirectory / (runtime.component + ".glb");
  std::string error;
  if (!assets::replaceComponent(scene, renderer, runtime.proceduralBase, runtime.component, source,
                                procedural_spans::spansFor(runtime.component), &runtime.current, &error))
    throw std::runtime_error("cannot load initial " + runtime.component + " asset: " + error);
  runtime.active = true;
  return runtime;
}

inline bool reloadSceneComponent(SceneAssetRuntime& runtime, wyrm::Scene& scene,
                                 render3d::Renderer& renderer,
                                 const std::filesystem::path& source, std::string* error = nullptr) {
  if (!runtime.active) {
    if (error) *error = "no component asset is active";
    return false;
  }
  assets::ComponentIdentity replacement;
  if (!assets::replaceComponent(scene, renderer, runtime.proceduralBase, runtime.component, source,
                                procedural_spans::spansFor(runtime.component), &replacement, error))
    return false;
  runtime.current = std::move(replacement);
  return true;
}

inline archive::AssetIdentityMetadata assetIdentityMetadata(const SceneAssetRuntime& runtime) {
  const auto& identity = runtime.current;
  return {identity.component, identity.path.generic_string(), identity.sha256,
          identity.stats.nodeCount, identity.stats.primitiveCount, identity.stats.triangleCount,
          identity.stats.materialCount, identity.stats.imageCount};
}

inline void emitAssetReloadEvent(std::string_view status, const std::filesystem::path& attempted,
                                const SceneAssetRuntime& runtime, std::string_view error = {}) {
  std::cout << "ASSET_RELOAD_JSON {\"status\":" << archive::escape(status)
            << ",\"component\":" << archive::escape(runtime.component)
            << ",\"path\":" << archive::escape(attempted.generic_string())
            << ",\"sha256\":" << archive::escape(runtime.current.sha256);
  if (!error.empty()) std::cout << ",\"error\":" << archive::escape(error);
  std::cout << "}\n";
}

inline void emitFinalCaptureEvent(const std::filesystem::path& image) {
  if (!image.empty())
    std::cout << "CAPTURE_FINAL_JSON {\"screenshot\":" << archive::escape(image.generic_string()) << "}\n";
}

}  // namespace wyrm::examples
