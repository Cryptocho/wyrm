#pragma once

#include <wyrm/assets/component_selection.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <string_view>

namespace wyrm::examples::procedural_spans {

// Captured by an isolated instrumented build of the unmodified observatory.cpp
// (SHA-256 below). Indices are half-open triangle-aligned spans per original
// finish mesh in Archive::finish order: gold, brass, enamel, slate, basalt,
// marble, silk, sun, amber, turquoise. No spatial clipping is used.
inline constexpr std::string_view kFrozenGeometrySha256 =
    "d03243fe48fe81ec4f60f28886f82606161a9a3c15c24850b81b3691839e1e76";
inline constexpr std::array<std::size_t, 10> kFrozenIndexCounts{
    36024, 50508, 10032, 16560, 14796, 432, 360, 12816, 5832, 2304};

using Span = assets::ProceduralIndexSpan;
inline constexpr std::array<Span, 4> kMeridian{
    Span{0, 0, 10368}, Span{1, 0, 6912}, Span{2, 0, 6912}, Span{9, 0, 2304}};
inline constexpr std::array<Span, 5> kOrbits{
    Span{0, 10368, 15840}, Span{1, 6912, 6144}, Span{2, 6912, 2688},
    Span{7, 0, 11904}, Span{8, 0, 2688}};
inline constexpr std::array<Span, 6> kShrine{
    Span{0, 26208, 6336}, Span{1, 13056, 26568}, Span{2, 9600, 432},
    Span{3, 0, 10152}, Span{4, 0, 4968}, Span{5, 0, 432}};
inline constexpr std::array<Span, 5> kArcade{
    Span{1, 39624, 2670}, Span{1, 43614, 3726}, Span{1, 48660, 1080},
    Span{3, 10152, 6168}, Span{4, 4968, 2340}};
inline constexpr std::array<Span, 9> kDressing{
    Span{0, 32544, 3480}, Span{1, 42294, 1320}, Span{1, 47340, 1320},
    Span{1, 49740, 768}, Span{3, 16320, 240}, Span{4, 14508, 288},
    Span{6, 0, 360}, Span{8, 4632, 96}, Span{8, 5232, 96}};

inline constexpr std::array<Span, 6> kRetainedHorizonAndSparks{
    Span{4, 7308, 7200}, Span{8, 2688, 384}, Span{7, 11904, 912},
    Span{8, 3072, 1560}, Span{8, 4728, 504}, Span{8, 5328, 504}};
inline std::span<const Span> spansFor(std::string_view component) {
  if (component == "meridian") return kMeridian;
  if (component == "orbits") return kOrbits;
  if (component == "shrine") return kShrine;
  if (component == "arcade") return kArcade;
  if (component == "dressing") return kDressing;
  return {};
}

inline bool validateSpanManifest() {
  constexpr std::array<std::span<const Span>, 5> groups{
      std::span<const Span>{kMeridian}, std::span<const Span>{kOrbits},
      std::span<const Span>{kShrine}, std::span<const Span>{kArcade},
      std::span<const Span>{kDressing}};
  for (std::size_t groupIndex = 0; groupIndex < groups.size(); ++groupIndex) {
    const auto group = groups[groupIndex];
    for (std::size_t i = 0; i < group.size(); ++i) {
      const auto& span = group[i];
      if (span.objectIndex >= kFrozenIndexCounts.size() || span.indexCount == 0 ||
          span.firstIndex % 3 != 0 || span.indexCount % 3 != 0 ||
          span.firstIndex > kFrozenIndexCounts[span.objectIndex] ||
          span.indexCount > kFrozenIndexCounts[span.objectIndex] - span.firstIndex)
        return false;
      for (std::size_t j = i + 1; j < group.size(); ++j) {
        const auto& other = group[j];
        if (span.objectIndex == other.objectIndex &&
            span.firstIndex < other.firstIndex + other.indexCount &&
            other.firstIndex < span.firstIndex + span.indexCount)
          return false;
      }
      for (std::size_t otherGroupIndex = groupIndex + 1; otherGroupIndex < groups.size(); ++otherGroupIndex)
        for (const auto& other : groups[otherGroupIndex])
          if (span.objectIndex == other.objectIndex &&
              span.firstIndex < other.firstIndex + other.indexCount &&
              other.firstIndex < span.firstIndex + span.indexCount)
            return false;
    }
  }
  for (const auto group : groups)
    for (const auto& span : group)
      for (const auto& retained : kRetainedHorizonAndSparks)
        if (span.objectIndex == retained.objectIndex &&
            span.firstIndex < retained.firstIndex + retained.indexCount &&
            retained.firstIndex < span.firstIndex + span.indexCount)
          return false;
  return true;
}

inline bool close(float a, float b) { return std::abs(a - b) <= 1.0e-6f; }
inline bool close(glm::vec3 a, glm::vec3 b) {
  return close(a.x, b.x) && close(a.y, b.y) && close(a.z, b.z);
}
inline bool close(glm::vec4 a, glm::vec4 b) {
  return close(a.x, b.x) && close(a.y, b.y) && close(a.z, b.z) && close(a.w, b.w);
}

inline bool verifyFrozenProceduralBase(const wyrm::Scene& scene, std::string_view geometrySha256) {
  if (geometrySha256 != kFrozenGeometrySha256 || !validateSpanManifest() || scene.objects.size() != 10)
    return false;
  struct Finish final { glm::vec4 color; float metallic; float roughness; glm::vec3 emissive; };
  const std::array<Finish, 10> finishes{{
      {{.94f, .57f, .15f, 1}, .7f, .29f, {.134f, .053f, .006f}},
      {{.56f, .24f, .062f, 1}, .72f, .39f, {.041f, .014f, .002f}},
      {{.015f, .11f, .12f, 1}, .48f, .21f, {0, 0, 0}},
      {{.063f, .099f, .135f, 1}, .07f, .56f, {0, 0, 0}},
      {{.022f, .037f, .054f, 1}, .1f, .73f, {0, 0, 0}},
      {{.275f, .32f, .31f, 1}, 0, .65f, {0, 0, 0}},
      {{.225f, .019f, .027f, 1}, .025f, .86f, {0, 0, 0}},
      {{1, .8f, .46f, 1}, 0, .84f, {6, 1.3f, .15f}},
      {{1, .37f, .06f, 1}, .1f, .3f, {4, 1.05f, .1f}},
      {{.04f, .65f, .63f, 1}, .25f, .16f, {.025f, .74f, .83f}},
  }};
  for (std::size_t i = 0; i < scene.objects.size(); ++i) {
    const auto& object = scene.objects[i];
    if (!object.mesh || !object.material || object.mesh->indices.size() != kFrozenIndexCounts[i] ||
        object.mesh->indices.size() % 3 != 0 || !close(object.material->baseColor, finishes[i].color) ||
        !close(object.material->metallic, finishes[i].metallic) ||
        !close(object.material->roughness, finishes[i].roughness) ||
        !close(object.material->emissive, finishes[i].emissive))
      return false;
    for (const auto index : object.mesh->indices)
      if (index >= object.mesh->vertices.size()) return false;
  }
  return true;
}

}  // namespace wyrm::examples::procedural_spans
