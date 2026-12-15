#pragma once

#include "archive/manifest.hpp"
#include "procedural_spans.hpp"

#include <wyrm/assets/component_selection.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::examples {

struct SceneAssetRuntime final {
  std::vector<render3d::SceneObject> proceduralBase;
  std::vector<assets::ComponentSelection> components;
  // Absolute normalized invocation paths preserve symlink aliases for native metadata and reloads.
  std::vector<std::filesystem::path> logicalPaths;
  bool active = false;
};

inline std::filesystem::path logicalAssetPath(const std::filesystem::path& source) {
  return (source.is_absolute() ? source : std::filesystem::absolute(source)).lexically_normal();
}

inline bool hasSunArchiveComponentPrefix(std::string_view component, std::string_view nodeName) {
  if (component == "dressing")
    return nodeName.starts_with("Lamp.") || nodeName.starts_with("Standard.") ||
           nodeName.starts_with("Dressing.");
  if (component.empty()) return false;
  std::string prefix(component);
  prefix.front() = static_cast<char>(prefix.front() - 'a' + 'A');
  prefix += '.';
  return nodeName.starts_with(prefix);
}

inline void validateSunArchiveComponentIdentity(const assets::ComponentSelection& selection) {
  for (const auto& object : selection.objects)
    if (!hasSunArchiveComponentPrefix(selection.identity.component, object.name))
      throw std::runtime_error("component GLB has unrelated internal node '" + object.name +
                               "' for '" + selection.identity.component + "'");
}

inline assets::ComponentSelection loadSunArchiveComponent(
    std::string_view component, const std::filesystem::path& source) {
  auto selection = assets::loadComponentSelection(component, source, procedural_spans::spansFor(component));
  validateSunArchiveComponentIdentity(selection);
  return selection;
}


inline SceneAssetRuntime attachSceneAssets(
    wyrm::Scene& scene, render3d::Renderer& renderer,
    const std::filesystem::path& assetsDirectory, std::string_view selectedComponent,
    std::string_view geometrySha256) {
  if (!assetsDirectory.empty() && !std::filesystem::is_directory(assetsDirectory))
    throw std::runtime_error("asset directory does not exist or is not a directory: " + assetsDirectory.string());
  if (!procedural_spans::verifyFrozenProceduralBase(scene, geometrySha256))
    throw std::runtime_error("frozen procedural component span invariants failed; refusing asset replacement");
  if (!selectedComponent.empty() &&
      std::find(kAssetComponentNames.begin(), kAssetComponentNames.end(), selectedComponent) == kAssetComponentNames.end())
    throw std::invalid_argument("unsupported scene component: " + std::string(selectedComponent));

  SceneAssetRuntime runtime;
  runtime.proceduralBase = scene.objects;
  const auto loadOne = [&](std::string_view component) {
    const auto source = assetsDirectory / (std::string(component) + ".glb");
    auto selection = loadSunArchiveComponent(component, source);
    runtime.logicalPaths.push_back(logicalAssetPath(source));
    runtime.components.push_back(std::move(selection));
  };
  if (selectedComponent.empty()) {
    runtime.components.reserve(kAssetComponentNames.size());
    runtime.logicalPaths.reserve(kAssetComponentNames.size());
    for (const auto component : kAssetComponentNames) loadOne(component);
  } else {
    runtime.components.reserve(1);
    runtime.logicalPaths.reserve(1);
    loadOne(selectedComponent);
  }

  std::string error;
  if (!assets::replaceComponents(scene, renderer, runtime.proceduralBase, runtime.components, &error))
    throw std::runtime_error("cannot prepare component assets: " + error);
  runtime.active = true;
  return runtime;
}

inline const assets::ComponentSelection* findSceneComponent(
    const SceneAssetRuntime& runtime, std::string_view component) {
  const auto found = std::find_if(runtime.components.begin(), runtime.components.end(),
                                  [&](const auto& entry) { return entry.identity.component == component; });
  return found == runtime.components.end() ? nullptr : &*found;
}

inline std::vector<std::filesystem::path> desktopReloadTargets(
    const SceneAssetRuntime& runtime, const std::vector<std::filesystem::path>& configured) {
  if (runtime.logicalPaths.size() != runtime.components.size())
    throw std::logic_error("component asset logical-path table is inconsistent");
  std::vector<std::filesystem::path> targets;
  targets.reserve(runtime.components.size());
  for (std::size_t index = 0; index < runtime.components.size(); ++index) {
    const std::filesystem::path* selected = configured.empty() ? &runtime.logicalPaths[index] : nullptr;
    for (const auto& path : configured)
      if (path.stem() == runtime.components[index].identity.component) selected = &path;
    if (selected) targets.push_back(*selected);
  }
  return targets;
}

inline bool reloadSceneComponent(SceneAssetRuntime& runtime, wyrm::Scene& scene,
                                 render3d::Renderer& renderer,
                                 const std::filesystem::path& source, std::string* error = nullptr) {
  if (!runtime.active) {
    if (error) *error = "no component asset is active";
    return false;
  }
  const auto component = source.stem().string();
  const auto current = std::find_if(runtime.components.begin(), runtime.components.end(),
                                    [&](const auto& entry) { return entry.identity.component == component; });
  if (current == runtime.components.end()) {
    if (error) *error = "component '" + component + "' is not active in this scene";
    return false;
  }
  try {
    auto replacement = loadSunArchiveComponent(component, source);
    const auto index = static_cast<std::size_t>(current - runtime.components.begin());
    auto candidates = runtime.components;
    auto candidatePaths = runtime.logicalPaths;
    candidates[index] = std::move(replacement);
    candidatePaths[index] = logicalAssetPath(source);
    std::string preparationError;
    if (!assets::replaceComponents(scene, renderer, runtime.proceduralBase, candidates, &preparationError)) {
      if (error) *error = std::move(preparationError);
      return false;
    }
    runtime.components.swap(candidates);
    runtime.logicalPaths.swap(candidatePaths);
    return true;
  } catch (const std::exception& exception) {
    if (error) *error = exception.what();
    return false;
  } catch (...) {
    if (error) *error = "unknown component replacement failure";
    return false;
  }
}

inline std::vector<archive::AssetIdentityMetadata> assetIdentityMetadata(const SceneAssetRuntime& runtime) {
  if (runtime.logicalPaths.size() != runtime.components.size())
    throw std::logic_error("component asset logical-path table is inconsistent");
  std::vector<archive::AssetIdentityMetadata> result;
  result.reserve(runtime.components.size());
  for (std::size_t index = 0; index < runtime.components.size(); ++index) {
    const auto& identity = runtime.components[index].identity;
    result.push_back({identity.component, runtime.logicalPaths[index].generic_string(), identity.sha256,
                      identity.stats.nodeCount, identity.stats.primitiveCount, identity.stats.triangleCount,
                      identity.stats.materialCount, identity.stats.imageCount});
  }
  return result;
}

inline void emitAssetReloadEvent(std::string_view status, const std::filesystem::path& attempted,
                                const SceneAssetRuntime& runtime, std::string_view error = {}) {
  const auto component = attempted.stem().string();
  const auto* current = findSceneComponent(runtime, component);
  std::cout << "ASSET_RELOAD_JSON {\"status\":" << archive::escape(status)
            << ",\"component\":" << archive::escape(component)
            << ",\"path\":" << archive::escape(attempted.generic_string());
  if (current) std::cout << ",\"sha256\":" << archive::escape(current->identity.sha256);
  if (!error.empty()) std::cout << ",\"error\":" << archive::escape(error);
  std::cout << "}\n";
}


}  // namespace wyrm::examples
