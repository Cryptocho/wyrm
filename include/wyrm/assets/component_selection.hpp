#pragma once

#include <wyrm/assets.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wyrm::assets {
inline constexpr std::string_view kProceduralTrimAssetPrefix = "wyrm:component-trim:v1:";

// An exact half-open interval in one frozen procedural SceneObject index buffer.
// The mapping is supplied by the owning application; this API never guesses from
// spatial bounds or clips geometry by position.
struct ProceduralIndexSpan final {
  std::size_t objectIndex = 0;
  std::size_t firstIndex = 0;
  std::size_t indexCount = 0;
};

struct ComponentIdentity final {
  std::string component;
  std::filesystem::path path;
  std::string sha256;
  AssetStats stats;
};

namespace detail {

inline std::string lowerAscii(std::string_view value) {
  std::string result;
  result.reserve(value.size());
  for (const unsigned char c : value) result.push_back(static_cast<char>(std::tolower(c)));
  return result;
}

inline bool isSha256(std::string_view digest) {
  return digest.size() == 64 && std::all_of(digest.begin(), digest.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

inline bool validComponentName(std::string_view component) {
  return !component.empty() && std::all_of(component.begin(), component.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
  });
}

inline void validateMesh(const render3d::SceneObject& object, std::string_view context) {
  if (!object.mesh || !object.material) throw std::runtime_error(std::string(context) + " has a null mesh or material");
  const auto& mesh = *object.mesh;
  if (mesh.indices.size() % 3 != 0) throw std::runtime_error(std::string(context) + " index count is not triangular");
  for (const auto index : mesh.indices)
    if (index >= mesh.vertices.size()) throw std::runtime_error(std::string(context) + " has an out-of-range index");
}

inline std::string trimmedMeshIdentity(const render3d::MeshData& base, const void* baseHandle,
                                       std::string_view component, std::size_t objectIndex,
                                       std::span<const std::pair<std::size_t, std::size_t>> ranges) {
  std::string key{kProceduralTrimAssetPrefix};
  if (base.assetId.empty())
    key += "pointer:" + std::to_string(reinterpret_cast<std::uintptr_t>(baseHandle));
  else
    key += "asset:" + std::to_string(base.assetId.size()) + ":" + base.assetId;
  key += ":generation:" + std::to_string(base.generation);
  key += ":mesh:" + std::to_string(base.meshIndex);
  key += ":component:" + std::string(component);
  key += ":object:" + std::to_string(objectIndex);
  for (const auto& [first, end] : ranges)
    key += ":range:" + std::to_string(first) + "-" + std::to_string(end);
  return key;
}

}  // namespace detail

// Transactionally replaces one named component in a scene. `proceduralBase` is
// an immutable snapshot of the original generated scene, and `spans` identifies
// exactly which of its index ranges belong to this component. Every attempt is
// rebuilt from that same base, so repeated reloads cannot remove the component
// twice or mutate previously shared mesh data. The GLB and complete candidate
// scene are loaded/prepared before the live Scene.objects vector is swapped.
// Returns false with `errorMessage` populated on failure; the scene, camera,
// lighting, sky, and renderer settings are unchanged in that case.
[[nodiscard]] inline bool replaceComponent(
    wyrm::Scene& scene, render3d::Renderer& renderer,
    std::span<const render3d::SceneObject> proceduralBase,
    std::string_view component, const std::filesystem::path& glb,
    std::span<const ProceduralIndexSpan> spans,
    ComponentIdentity* identity = nullptr, std::string* errorMessage = nullptr) {
  try {
    if (!detail::validComponentName(component))
      throw std::invalid_argument("component name must use lowercase ASCII letters, digits, '-' or '_'");
    if (glb.extension() != ".glb" || glb.stem().string() != std::string(component))
      throw std::invalid_argument("component GLB filename must be '" + std::string(component) + ".glb'");

    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> ranges(proceduralBase.size());
    for (std::size_t objectIndex = 0; objectIndex < proceduralBase.size(); ++objectIndex)
      detail::validateMesh(proceduralBase[objectIndex], "procedural base object " + std::to_string(objectIndex));
    for (const auto& span : spans) {
      if (span.objectIndex >= proceduralBase.size())
        throw std::out_of_range("procedural component span object index is outside the base scene");
      const auto indexSize = proceduralBase[span.objectIndex].mesh->indices.size();
      if (span.indexCount == 0 || span.firstIndex % 3 != 0 || span.indexCount % 3 != 0 ||
          span.firstIndex > indexSize || span.indexCount > indexSize - span.firstIndex)
        throw std::invalid_argument("procedural component span is empty, non-triangular, or outside its index buffer");
      ranges[span.objectIndex].emplace_back(span.firstIndex, span.firstIndex + span.indexCount);
    }
    for (auto& objectRanges : ranges) {
      std::sort(objectRanges.begin(), objectRanges.end());
      std::vector<std::pair<std::size_t, std::size_t>> normalized;
      normalized.reserve(objectRanges.size());
      for (const auto& range : objectRanges) {
        if (!normalized.empty() && range.first < normalized.back().second)
          throw std::invalid_argument("procedural component spans overlap within a material index buffer");
        if (!normalized.empty() && range.first == normalized.back().second)
          normalized.back().second = range.second;
        else
          normalized.push_back(range);
      }
      objectRanges = std::move(normalized);
    }

    Asset asset = loadGlb(glb);
    if (asset.objects.empty()) throw std::runtime_error("component GLB has no drawable objects");
    if (!detail::isSha256(asset.sourceSha256)) throw std::runtime_error("component GLB importer returned an invalid SHA-256 identity");
    const auto expectedName = detail::lowerAscii(component);
    for (std::size_t i = 0; i < asset.objects.size(); ++i) {
      const auto& object = asset.objects[i];
      detail::validateMesh(object, "component GLB object " + std::to_string(i));
      if (detail::lowerAscii(object.name).find(expectedName) == std::string::npos)
        throw std::runtime_error("component GLB node name does not identify '" + std::string(component) + "': " + object.name);
    }

    wyrm::Scene candidate = scene;
    candidate.objects.clear();
    candidate.objects.reserve(proceduralBase.size() + asset.objects.size());
    for (std::size_t objectIndex = 0; objectIndex < proceduralBase.size(); ++objectIndex) {
      const auto& source = proceduralBase[objectIndex];
      if (!source.mesh || !source.material)
        throw std::runtime_error("procedural base object " + std::to_string(objectIndex) + " has a null mesh or material");
      const auto& objectRanges = ranges[objectIndex];
      if (objectRanges.empty()) {
        candidate.objects.push_back(source);
        continue;
      }

      auto filteredMesh = std::make_shared<render3d::MeshData>(*source.mesh);
      filteredMesh->assetId = detail::trimmedMeshIdentity(
          *source.mesh, source.mesh.get(), component, objectIndex, objectRanges);
      filteredMesh->generation = source.mesh->generation;
      filteredMesh->meshIndex = source.mesh->meshIndex;
      std::vector<std::uint32_t> retained;
      retained.reserve(source.mesh->indices.size());
      std::size_t rangeIndex = 0;
      for (std::size_t index = 0; index < source.mesh->indices.size(); ++index) {
        while (rangeIndex < objectRanges.size() && index >= objectRanges[rangeIndex].second) ++rangeIndex;
        const bool removed = rangeIndex < objectRanges.size() && index >= objectRanges[rangeIndex].first;
        if (!removed) retained.push_back(source.mesh->indices[index]);
      }
      if (!retained.empty()) {
        constexpr auto unused = std::numeric_limits<std::size_t>::max();
        std::vector<std::size_t> remap(source.mesh->vertices.size(), unused);
        std::vector<render3d::Vertex> compactVertices;
        compactVertices.reserve(retained.size());
        for (auto& index : retained) {
          auto& mapped = remap[index];
          if (mapped == unused) {
            if (compactVertices.size() > std::numeric_limits<std::uint32_t>::max())
              throw std::overflow_error("filtered procedural mesh exceeds 32-bit vertex indexing");
            mapped = compactVertices.size();
            compactVertices.push_back(source.mesh->vertices[index]);
          }
          index = static_cast<std::uint32_t>(mapped);
        }
        filteredMesh->vertices = std::move(compactVertices);
        filteredMesh->indices = std::move(retained);
        auto filteredObject = source;
        filteredObject.mesh = std::move(filteredMesh);
        candidate.objects.push_back(std::move(filteredObject));
      }
    }
    candidate.objects.insert(candidate.objects.end(), asset.objects.begin(), asset.objects.end());
    ComponentIdentity committedIdentity{std::string(component), asset.source, asset.sourceSha256, asset.stats};

    renderer.prepareScene(candidate);
    scene.objects.swap(candidate.objects);
    if (identity) {
      identity->component.swap(committedIdentity.component);
      identity->path.swap(committedIdentity.path);
      identity->sha256.swap(committedIdentity.sha256);
      identity->stats = committedIdentity.stats;
    }
    if (errorMessage) errorMessage->clear();
    return true;
  } catch (const std::exception& error) {
    if (errorMessage) *errorMessage = error.what();
    return false;
  } catch (...) {
    if (errorMessage) *errorMessage = "unknown component replacement failure";
    return false;
  }
}

}  // namespace wyrm::assets
