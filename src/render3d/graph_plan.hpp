#pragma once

#include "graph.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace wyrm::render3d::graph {

struct PlanOptions final {
  bool ao = false;
  bool volume = false;
  bool bloom = false;
  bool aa = false;
  std::uint32_t shadowSize = 2048;
  std::uint32_t maxBloomLevels = 6;
  std::uint32_t debugView = 0;

  friend bool operator==(const PlanOptions&, const PlanOptions&) = default;
};

struct FrameGraphPlan final {
  Graph graph;
  ExecutionPlan execution;

  ResourceId shadow{};
  ResourceId depth{};
  ResourceId hdr{};
  ResourceId resolvedHdr{};
  ResourceId finalColor{};
  std::optional<ResourceId> normal;
  std::optional<ResourceId> aoRaw;
  std::optional<ResourceId> ao;
  std::optional<ResourceId> scatter;
  std::optional<ResourceId> scatteredHdr;
  std::optional<ResourceId> toneMapped;
  std::optional<ResourceId> bloomOutput;
  std::optional<ResourceId> debugSource;
  std::vector<ResourceId> bloomDown;
  std::vector<ResourceId> bloomUp;
};

// Builds and validates the current single-queue 3D pipeline. Resource IDs in the
// returned plan are graph IDs, not shader descriptor-array indices.
[[nodiscard]] FrameGraphPlan buildFrameGraphPlan(::wyrm::core::Extent2D extent, const PlanOptions& options = {});

}  // namespace wyrm::render3d::graph
