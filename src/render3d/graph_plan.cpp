#include "graph_plan.hpp"
#include <wyrm/render3d.hpp>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::render3d::graph {
namespace {

constexpr Usage kSampledColor = Usage::Sampled | Usage::ColorAttachment;
constexpr Usage kSampledDepth = Usage::Sampled | Usage::DepthAttachment;

Extent2D halfExtent(Extent2D extent) {
  return {extent.width / 2U + extent.width % 2U, extent.height / 2U + extent.height % 2U};
}

bool isOneByOne(Extent2D extent) { return extent.width == 1 && extent.height == 1; }

ResourceId addImage(Graph& graph,
                    std::string name,
                    Extent2D extent,
                    Format format,
                    Transfer transfer,
                    Usage usage,
                    bool external = false) {
  return graph.addResource(ResourceDesc{std::move(name), extent, format, transfer, usage, external});
}

PassId addPass(Graph& graph,
               std::string name,
               Op op,
               std::vector<ResourceRead> reads,
               std::vector<ResourceWrite> writes,
               std::uint32_t level = 0) {
  return graph.addPass(PassDesc{std::move(name), op, std::move(reads), std::move(writes), level});
}

}  // namespace

FrameGraphPlan buildFrameGraphPlan(::wyrm::core::Extent2D extent, const PlanOptions& options) {
  if (extent.width == 0 || extent.height == 0) {
    throw std::invalid_argument("render graph plan requires a non-zero output extent");
  }
  if (options.shadowSize == 0) {
    throw std::invalid_argument("render graph plan requires a non-zero shadow size");
  }
  if (options.bloom && options.maxBloomLevels == 0) {
    throw std::invalid_argument("render graph plan requires at least one bloom level when bloom is enabled");
  }
  if (options.debugView > static_cast<std::uint32_t>(DebugView::Albedo)) {
    throw std::invalid_argument("render graph plan has an unknown debug view ordinal");
  }

  FrameGraphPlan plan;
  const Usage hdrUsage = Usage::Sampled | Usage::ColorAttachment | Usage::TransferSource;
  plan.shadow = addImage(plan.graph, "Shadow", {options.shadowSize, options.shadowSize}, Format::D32Float,
                         Transfer::Data, kSampledDepth);
  plan.depth = addImage(plan.graph, "Depth", extent, Format::D32Float, Transfer::Data,
                        kSampledDepth | Usage::TransferSource);
  plan.hdr = addImage(plan.graph, "HDR", extent, Format::RGBA16Float, Transfer::Linear, hdrUsage);
  plan.finalColor = addImage(plan.graph, "Final", extent, Format::RGBA8Unorm, Transfer::SRGB,
                             Usage::ColorAttachment | Usage::TransferSource, true);

  addPass(plan.graph, "shadow", Op::Shadow, {}, {{plan.shadow, WriteAccess::DepthAttachment}});
  std::vector<ResourceRead> skyReads{{plan.shadow, ReadAccess::Sampled}};
  std::vector<ResourceWrite> skyWrites{{plan.hdr, WriteAccess::ColorAttachment}};
  if (options.ao) {
    plan.normal = addImage(plan.graph, "Normal", extent, Format::RGBA16Float, Transfer::Data, kSampledColor);
    const Extent2D aoExtent = halfExtent(extent);
    plan.aoRaw = addImage(plan.graph, "AO.Raw", aoExtent, Format::R8Unorm, Transfer::Data, kSampledColor);
    plan.ao = addImage(plan.graph, "AO", extent, Format::R8Unorm, Transfer::Data, kSampledColor);
    addPass(plan.graph, "prepass", Op::Prepass, {},
            {{plan.depth, WriteAccess::DepthAttachment}, {*plan.normal, WriteAccess::ColorAttachment}});
    addPass(plan.graph, "ao", Op::AO,
            {{plan.depth, ReadAccess::Sampled}, {*plan.normal, ReadAccess::Sampled}},
            {{*plan.aoRaw, WriteAccess::ColorAttachment}});
    addPass(plan.graph, "ao-denoise", Op::AODenoise,
            {{*plan.aoRaw, ReadAccess::Sampled}, {plan.depth, ReadAccess::Sampled},
             {*plan.normal, ReadAccess::Sampled}},
            {{*plan.ao, WriteAccess::ColorAttachment}});
    skyReads.push_back({*plan.ao, ReadAccess::Sampled});
    skyReads.push_back({plan.depth, ReadAccess::DepthAttachment});
  } else {
    skyWrites.push_back({plan.depth, WriteAccess::DepthAttachment});
  }
  addPass(plan.graph, "sky-opaque", Op::SkyOpaque, std::move(skyReads), std::move(skyWrites));

  plan.resolvedHdr = plan.hdr;
  if (options.volume) {
    plan.scatter = addImage(plan.graph, "Scatter", halfExtent(extent), Format::RGBA16Float, Transfer::Data,
                            kSampledColor);
    plan.scatteredHdr = addImage(plan.graph, "ScatteredHDR", extent, Format::RGBA16Float, Transfer::Linear,
                                 hdrUsage);
    addPass(plan.graph, "scatter", Op::Scatter,
            {{plan.depth, ReadAccess::Sampled}, {plan.shadow, ReadAccess::Sampled}},
            {{*plan.scatter, WriteAccess::ColorAttachment}});
    addPass(plan.graph, "scatter-composite", Op::ScatterComposite,
            {{plan.hdr, ReadAccess::Sampled}, {*plan.scatter, ReadAccess::Sampled},
             {plan.depth, ReadAccess::Sampled}},
            {{*plan.scatteredHdr, WriteAccess::ColorAttachment}});
    plan.resolvedHdr = *plan.scatteredHdr;
  }

  if (options.bloom) {
    Extent2D bloomExtent = halfExtent(extent);
    ResourceId previous = plan.resolvedHdr;
    for (std::uint32_t level = 0; level < options.maxBloomLevels; ++level) {
      const std::string name = "BloomDown." + std::to_string(level);
      const ResourceId down = addImage(plan.graph, name, bloomExtent, Format::RGBA16Float, Transfer::Linear,
                                       kSampledColor);
      plan.bloomDown.push_back(down);
      addPass(plan.graph, "bloom-down." + std::to_string(level), Op::BloomDown,
              {{previous, ReadAccess::Sampled}}, {{down, WriteAccess::ColorAttachment}}, level);
      previous = down;
      if (isOneByOne(bloomExtent)) {
        break;
      }
      bloomExtent = halfExtent(bloomExtent);
    }

    if (plan.bloomDown.size() > 1) {
      plan.bloomUp.resize(plan.bloomDown.size() - 1U);
      ResourceId accumulated = plan.bloomDown.back();
      for (std::size_t level = plan.bloomDown.size() - 1U; level > 0; --level) {
        const std::size_t targetLevel = level - 1U;
        const ResourceId up = addImage(plan.graph, "BloomUp." + std::to_string(targetLevel),
                                       plan.graph.resource(plan.bloomDown[targetLevel]).desc.extent,
                                       Format::RGBA16Float, Transfer::Linear, kSampledColor);
        plan.bloomUp[targetLevel] = up;
        addPass(plan.graph, "bloom-up." + std::to_string(targetLevel), Op::BloomUp,
                {{accumulated, ReadAccess::Sampled}, {plan.bloomDown[targetLevel], ReadAccess::Sampled}},
                {{up, WriteAccess::ColorAttachment}}, static_cast<std::uint32_t>(targetLevel));
        accumulated = up;
      }
      plan.bloomOutput = accumulated;
    } else {
      plan.bloomOutput = plan.bloomDown.front();
    }
  }

  ResourceId toneOutput = plan.finalColor;
  if (options.aa) {
    plan.toneMapped = addImage(plan.graph, "ToneMapped", extent, Format::RGBA8Unorm, Transfer::SRGB,
                               kSampledColor);
    toneOutput = *plan.toneMapped;
  }
  std::vector<ResourceRead> toneReads{{plan.resolvedHdr, ReadAccess::Sampled}};
  if (plan.bloomOutput) {
    toneReads.push_back({*plan.bloomOutput, ReadAccess::Sampled});
  }
  switch (static_cast<DebugView>(options.debugView)) {
    case DebugView::Final:
    case DebugView::Linear:
      break;
    case DebugView::Normal:
    case DebugView::Roughness:
    case DebugView::Metallic:
    case DebugView::Albedo:
      plan.debugSource = plan.hdr;
      break;
    case DebugView::Depth:
      plan.debugSource = plan.depth;
      break;
    case DebugView::Shadow:
      plan.debugSource = plan.shadow;
      break;
    case DebugView::AO:
      plan.debugSource = plan.ao;
      break;
    case DebugView::Bloom:
      plan.debugSource = plan.bloomOutput;
      break;
  }
  if (plan.debugSource && *plan.debugSource != plan.resolvedHdr &&
      (!plan.bloomOutput || *plan.debugSource != *plan.bloomOutput)) {
    toneReads.push_back({*plan.debugSource, ReadAccess::Sampled});
  }
  addPass(plan.graph, "tone-map", Op::ToneMap, std::move(toneReads),
          {{toneOutput, WriteAccess::ColorAttachment}});
  if (options.aa) {
    addPass(plan.graph, "fxaa", Op::FXAA, {{*plan.toneMapped, ReadAccess::Sampled}},
            {{plan.finalColor, WriteAccess::ColorAttachment}});
  }

  plan.execution = plan.graph.compile();
  return plan;
}

}  // namespace wyrm::render3d::graph
