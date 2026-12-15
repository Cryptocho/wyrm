#pragma once

#include "observatory.hpp"

#include <wyrm/assets.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::examples {

struct SceneAssetComponent final {
  std::string component;
  std::filesystem::path path;
  std::vector<render3d::SceneObject> objects;
};

struct SceneAssetRuntime final {
  std::vector<render3d::SceneObject> proceduralObjects;
  std::vector<SceneAssetComponent> components;
};

struct SceneSetup final {
  wyrm::Scene scene;
  std::optional<SceneAssetRuntime> assets;
};

inline std::filesystem::path logicalAssetPath(const std::filesystem::path& source) {
  return (source.is_absolute() ? source : std::filesystem::absolute(source)).lexically_normal();
}

inline std::optional<std::string_view> knownComponentPrefix(std::string_view nodeName) {
  constexpr std::array<std::string_view, 5> prefixes{
      "Meridian.", "Orbits.", "Shrine.", "Arcade.", "Dressing."};
  for (std::size_t index = 0; index < prefixes.size(); ++index)
    if (nodeName.starts_with(prefixes[index])) return observatory::kComponentNames[index];
  if (nodeName.starts_with("Lamp.") || nodeName.starts_with("Standard.")) return "dressing";
  return std::nullopt;
}

inline SceneAssetComponent loadSceneComponent(std::string_view component,
                                             const std::filesystem::path& source) {
  if (source.extension() != ".glb" || source.stem().string() != component)
    throw std::invalid_argument("component GLB filename must be '" + std::string(component) + ".glb'");
  auto asset = assets::loadGlb(source);
  if (asset.objects.empty()) throw std::runtime_error("component GLB has no drawable objects");
  for (const auto& object : asset.objects) {
    if (const auto prefix = knownComponentPrefix(object.name); prefix && *prefix != component)
      throw std::runtime_error("component GLB has an obvious mismatched node '" + object.name +
                               "' for '" + std::string(component) + "'");
  }
  return {std::string(component), logicalAssetPath(source), std::move(asset.objects)};
}

inline SceneSetup makeSceneWithAssets(const std::filesystem::path& assetsDirectory,
                                      std::string_view selectedComponent) {
  if (assetsDirectory.empty()) {
    if (!selectedComponent.empty())
      throw std::invalid_argument("--component requires --assets");
    return {observatory::makeScene(), std::nullopt};
  }
  if (!std::filesystem::is_directory(assetsDirectory))
    throw std::runtime_error("asset directory does not exist or is not a directory: " + assetsDirectory.string());
  if (!selectedComponent.empty() &&
      std::find(observatory::kComponentNames.begin(), observatory::kComponentNames.end(), selectedComponent) ==
          observatory::kComponentNames.end())
    throw std::invalid_argument("unsupported scene component: " + std::string(selectedComponent));

  SceneAssetRuntime runtime;
  const auto loadOne = [&](std::string_view component) {
    runtime.components.push_back(loadSceneComponent(
        component, assetsDirectory / (std::string(component) + ".glb")));
  };
  if (selectedComponent.empty()) {
    runtime.components.reserve(observatory::kComponentNames.size());
    for (const auto component : observatory::kComponentNames) loadOne(component);
  } else {
    runtime.components.reserve(1);
    loadOne(selectedComponent);
  }

  std::vector<std::string_view> omitted;
  omitted.reserve(runtime.components.size());
  for (const auto& component : runtime.components) omitted.push_back(component.component);
  SceneSetup setup{observatory::makeScene(omitted), std::move(runtime)};
  setup.assets->proceduralObjects = std::move(setup.scene.objects);
  return setup;
}

inline void prepareSceneObjects(SceneSetup& setup, render3d::Renderer& renderer,
                                const SceneAssetComponent* replacement = nullptr) {
  if (!setup.assets) return;
  const auto& runtime = *setup.assets;
  wyrm::Scene candidate;
  candidate.camera = setup.scene.camera;
  candidate.lighting = setup.scene.lighting;
  candidate.sky = setup.scene.sky;
  std::size_t objectCount = runtime.proceduralObjects.size();
  for (const auto& component : runtime.components)
    objectCount += replacement && component.component == replacement->component
                       ? replacement->objects.size()
                       : component.objects.size();
  candidate.objects.reserve(objectCount);
  candidate.objects.insert(candidate.objects.end(), runtime.proceduralObjects.begin(),
                           runtime.proceduralObjects.end());
  for (const auto& component : runtime.components) {
    const auto& objects = replacement && component.component == replacement->component
                              ? replacement->objects
                              : component.objects;
    candidate.objects.insert(candidate.objects.end(), objects.begin(), objects.end());
  }
  renderer.prepareScene(candidate);
  setup.scene.objects.swap(candidate.objects);
}

inline bool reloadSceneComponent(SceneSetup& setup, render3d::Renderer& renderer,
                                 const std::filesystem::path& source, std::string* error = nullptr) {
  if (!setup.assets) {
    if (error) *error = "no component assets are active";
    return false;
  }
  const auto component = source.stem().string();
  auto& runtime = *setup.assets;
  const auto found = std::find_if(runtime.components.begin(), runtime.components.end(),
                                  [&](const auto& entry) { return entry.component == component; });
  if (found == runtime.components.end()) {
    if (error) *error = "component '" + component + "' is not active in this scene";
    return false;
  }
  try {
    auto replacement = loadSceneComponent(component, source);
    prepareSceneObjects(setup, renderer, &replacement);
    found->objects.swap(replacement.objects);
    found->path.swap(replacement.path);
    if (error) error->clear();
    return true;
  } catch (const std::exception& exception) {
    if (error) *error = exception.what();
    return false;
  } catch (...) {
    if (error) *error = "unknown component replacement failure";
    return false;
  }
}

inline void reloadSceneComponentAndReport(SceneSetup& setup, render3d::Renderer& renderer,
                                          const std::filesystem::path& path) {
  std::string error;
  if (!reloadSceneComponent(setup, renderer, path, &error))
    std::cerr << "Reload failed; keeping the current component (" << path << "): " << error << '\n';
}

inline void reloadSceneComponentsAndReport(SceneSetup& setup, render3d::Renderer& renderer,
                                           const std::vector<std::filesystem::path>& paths) {
  for (const auto& path : paths) reloadSceneComponentAndReport(setup, renderer, path);
}

inline void reloadDesktopComponentsAndReport(
    SceneSetup& setup, render3d::Renderer& renderer,
    const std::vector<std::filesystem::path>& configured) {
  if (!setup.assets) return;
  for (const auto& component : setup.assets->components) {
    const std::filesystem::path* selected = configured.empty() ? &component.path : nullptr;
    for (const auto& path : configured)
      if (path.stem() == component.component) selected = &path;
    if (selected) reloadSceneComponentAndReport(setup, renderer, *selected);
  }
}

}  // namespace wyrm::examples
