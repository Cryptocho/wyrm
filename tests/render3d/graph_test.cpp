#include "../../src/render3d/graph.hpp"
#include "../../src/render3d/graph_plan.hpp"
#include <wyrm/render3d.hpp>


#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace wyrm::render3d::graph;

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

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
               std::vector<PassId> after = {}) {
  return graph.addPass(PassDesc{std::move(name), op, std::move(reads), std::move(writes), std::move(after)});
}

const Resource& resourceNamed(const Graph& graph, std::string_view name) {
  const auto it = std::find_if(graph.resources().begin(), graph.resources().end(),
                               [name](const Resource& resource) { return resource.desc.name == name; });
  if (it == graph.resources().end()) {
    throw std::runtime_error("expected graph resource is missing");
  }
  return *it;
}

const Pass& passNamed(const Graph& graph, std::string_view name) {
  const auto it = std::find_if(graph.passes().begin(), graph.passes().end(),
                               [name](const Pass& pass) { return pass.desc.name == name; });
  if (it == graph.passes().end()) {
    throw std::runtime_error("expected graph pass is missing");
  }
  return *it;
}

std::vector<std::string> orderedNames(const Graph& graph, const ExecutionPlan& execution) {
  std::vector<std::string> names;
  for (const PassId id : execution.order) {
    names.push_back(graph.pass(id).desc.name);
  }
  return names;
}

void requireOrder(const Graph& graph, const ExecutionPlan& execution,
                  const std::vector<std::string>& expected) {
  require(orderedNames(graph, execution) == expected, "graph execution order differs from expected");
}
bool hasExtent(Extent2D extent, std::uint32_t width, std::uint32_t height) {
  return extent.width == width && extent.height == height;
}


template <typename Callback>
void expectRejected(Callback&& callback, std::string_view messageFragment) {
  try {
    callback();
  } catch (const std::invalid_argument& error) {
    const std::string actual(error.what());
    if (actual.find(messageFragment) == std::string::npos) {
      throw std::runtime_error("expected rejection containing '" + std::string(messageFragment) +
                               "', got '" + actual + "'");
    }
    return;
  }
  throw std::runtime_error("invalid graph was accepted");
}

void testStableTopologicalOrderAndDump() {
  Graph graph;
  const auto source = addImage(graph, "Source", {8, 4}, Format::RGBA16Float, Transfer::Linear,
                               Usage::Sampled, true);
  const auto half = addImage(graph, "Half", {4, 2}, Format::RGBA16Float, Transfer::Linear,
                             Usage::Sampled | Usage::ColorAttachment);
  const auto output = addImage(graph, "Output", {4, 2}, Format::RGBA8Unorm, Transfer::SRGB,
                               Usage::ColorAttachment, true);
  const auto independentOutput = addImage(graph, "Independent", {8, 4}, Format::RGBA8Unorm,
                                          Transfer::SRGB, Usage::ColorAttachment, true);
  const auto consume = addPass(graph, "consume", Op::ToneMap, {{half, ReadAccess::Sampled}},
                               {{output, WriteAccess::ColorAttachment}});
  const auto produce = addPass(graph, "produce", Op::BloomDown, {{source, ReadAccess::Sampled}},
                               {{half, WriteAccess::ColorAttachment}});
  addPass(graph, "independent", Op::FXAA, {{source, ReadAccess::Sampled}},
          {{independentOutput, WriteAccess::ColorAttachment}});

  const ExecutionPlan execution = graph.compile();
  requireOrder(graph, execution, {"produce", "consume", "independent"});
  require(execution.dependencies[consume.value] == std::vector<PassId>{produce},
          "resource dependency was not recorded");
  require(execution.dump() == graph.dump(), "execution and graph dumps disagree");
  const std::string& dump = execution.dump();
  require(!dump.empty() && dump.front() == '{' && dump.find("\"passes\":[") != std::string::npos &&
              dump.find("\"resources\":[") != std::string::npos,
          "graph dump must be a JSON object with passes and resources");
  const std::string resourceJson =
      "\"id\":" + std::to_string(half.value) +
      ",\"name\":\"Half\",\"extent\":[4,2],\"format\":\"RGBA16_SFLOAT\",\"transfer\":\"linear\","
      "\"usage\":[\"sampled\",\"color-attachment\"]";
  require(dump.find(resourceJson) != std::string::npos, "dump omitted resource metadata");
  const std::string accessJson = "\"resource\":" + std::to_string(half.value) + ",\"access\":\"sampled\"";
  require(dump.find(accessJson) != std::string::npos, "dump omitted resource access ID");
}

void testExplicitDependenciesAndCycle() {
  Graph graph;
  const auto resource = addImage(graph, "Imported", {1, 1}, Format::R8Unorm, Transfer::Data,
                                 Usage::Sampled, true);
  const auto outputA = addImage(graph, "A", {1, 1}, Format::R8Unorm, Transfer::Data,
                                Usage::ColorAttachment, true);
  const auto outputB = addImage(graph, "B", {1, 1}, Format::R8Unorm, Transfer::Data,
                                Usage::ColorAttachment, true);
  const auto first = addPass(graph, "first", Op::ToneMap, {{resource, ReadAccess::Sampled}},
                             {{outputA, WriteAccess::ColorAttachment}});
  addPass(graph, "second", Op::ToneMap, {{resource, ReadAccess::Sampled}},
          {{outputB, WriteAccess::ColorAttachment}}, {first});
  requireOrder(graph, graph.compile(), {"first", "second"});

  Graph cycle;
  const auto a = addImage(cycle, "A", {1, 1}, Format::R8Unorm, Transfer::Data,
                          Usage::Sampled | Usage::ColorAttachment);
  const auto b = addImage(cycle, "B", {1, 1}, Format::R8Unorm, Transfer::Data,
                          Usage::Sampled | Usage::ColorAttachment);
  addPass(cycle, "write-a", Op::ToneMap, {{b, ReadAccess::Sampled}}, {{a, WriteAccess::ColorAttachment}});
  addPass(cycle, "write-b", Op::ToneMap, {{a, ReadAccess::Sampled}}, {{b, WriteAccess::ColorAttachment}});
  expectRejected([&] { (void)cycle.compile(); }, "dependency cycle");
}

void testFeaturePlanAndResourceContracts() {
  PlanOptions options;
  options.ao = true;
  options.volume = true;
  options.bloom = true;
  options.aa = true;
  options.maxBloomLevels = 3;
  const FrameGraphPlan plan = buildFrameGraphPlan({1279, 721}, options);
  requireOrder(plan.graph, plan.execution,
               {"shadow", "prepass", "ao", "ao-denoise", "sky-opaque", "scatter", "scatter-composite",
                "bloom-down.0", "bloom-down.1", "bloom-down.2", "bloom-up.1", "bloom-up.0", "tone-map", "fxaa"});

  const auto& depth = resourceNamed(plan.graph, "Depth");
  require(hasExtent(depth.desc.extent, 1279, 721) && depth.desc.format == Format::D32Float &&
              depth.desc.transfer == Transfer::Data && hasUsage(depth.desc.usage, Usage::Sampled) &&
              hasUsage(depth.desc.usage, Usage::DepthAttachment),
          "depth resource contract is incorrect");
  const auto& normal = resourceNamed(plan.graph, "Normal");
  require(normal.desc.format == Format::RGBA16Float && normal.desc.transfer == Transfer::Data &&
              hasExtent(normal.desc.extent, 1279, 721),
          "normal resource contract is incorrect");
  const auto& aoRaw = resourceNamed(plan.graph, "AO.Raw");
  const auto& ao = resourceNamed(plan.graph, "AO");
  require(hasExtent(aoRaw.desc.extent, 640, 361) && hasExtent(ao.desc.extent, 1279, 721) &&
              aoRaw.desc.format == Format::R8Unorm && ao.desc.format == Format::R8Unorm,
          "AO raw/resolved extent or format contract is incorrect");
  const auto& denoise = passNamed(plan.graph, "ao-denoise");
  require(denoise.desc.reads.size() == 3 && denoise.desc.reads[0].resource == *plan.aoRaw &&
              denoise.desc.reads[1].resource == plan.depth && denoise.desc.reads[2].resource == *plan.normal &&
              denoise.desc.writes.size() == 1 && denoise.desc.writes[0].resource == *plan.ao,
          "AO denoise/upsample input-output contract is incorrect");
  const auto& sky = passNamed(plan.graph, "sky-opaque");
  require(sky.desc.reads.size() == 3 && sky.desc.reads[0].resource == plan.shadow &&
              sky.desc.reads[0].access == ReadAccess::Sampled && sky.desc.reads[1].resource == *plan.ao &&
              sky.desc.reads[1].access == ReadAccess::Sampled && sky.desc.reads[2].resource == plan.depth &&
              sky.desc.reads[2].access == ReadAccess::DepthAttachment,
          "opaque pass must sample resolved AO and depth-test without sampling its depth attachment");

  const auto& scatter = resourceNamed(plan.graph, "Scatter");
  require(hasExtent(scatter.desc.extent, 640, 361) && scatter.desc.format == Format::RGBA16Float &&
              scatter.desc.transfer == Transfer::Data,
          "half-resolution packed scatter contract is incorrect");
  const auto& bloom0 = resourceNamed(plan.graph, "BloomDown.0");
  const auto& bloom1 = resourceNamed(plan.graph, "BloomDown.1");
  const auto& bloom2 = resourceNamed(plan.graph, "BloomDown.2");
  require(hasExtent(bloom0.desc.extent, 640, 361) && hasExtent(bloom1.desc.extent, 320, 181) &&
              hasExtent(bloom2.desc.extent, 160, 91),
          "odd-sized bloom extents must use ceil-div downsampling");
  const auto& bloomUp1 = passNamed(plan.graph, "bloom-up.1");
  const auto& bloomUp0 = passNamed(plan.graph, "bloom-up.0");
  require(bloomUp1.desc.reads.size() == 2 && bloomUp1.desc.reads[0].resource == plan.bloomDown[2] &&
              bloomUp1.desc.reads[1].resource == plan.bloomDown[1] &&
              bloomUp1.desc.writes[0].resource == plan.bloomUp[1] &&
              bloomUp0.desc.reads[0].resource == plan.bloomUp[1] &&
              bloomUp0.desc.reads[1].resource == plan.bloomDown[0],
          "bloom upsample bindings must be smaller accumulated first, matching-size downsample second");
  const auto& composite = passNamed(plan.graph, "scatter-composite");
  require(composite.desc.reads.size() == 3 && composite.desc.reads[0].resource == plan.hdr &&
              composite.desc.reads[1].resource == *plan.scatter && composite.desc.reads[2].resource == plan.depth,
          "scatter composite input order does not match shader bindings");
  const auto& final = resourceNamed(plan.graph, "Final");
  require(final.desc.external && final.desc.format == Format::RGBA8Unorm && final.desc.transfer == Transfer::SRGB,
          "final output must be an external display-encoded RGBA8 target");
  require(plan.execution.dump().find("\"label\":\"bloom-down.2\"") != std::string::npos &&
              plan.execution.dump().find("\"name\":\"BloomDown.2\",\"extent\":[160,91],\"format\":\"RGBA16_SFLOAT\","
                                         "\"transfer\":\"linear\"") != std::string::npos,
          "execution JSON omitted actual pass labels or resource details");
}

void testDisabledFeaturesLeaveNoDanglingResources() {
  const FrameGraphPlan plan = buildFrameGraphPlan({17, 9});
  requireOrder(plan.graph, plan.execution, {"shadow", "sky-opaque", "tone-map"});
  require(!plan.normal && !plan.aoRaw && !plan.ao && !plan.scatter && !plan.scatteredHdr &&
              !plan.toneMapped && !plan.bloomOutput && plan.bloomDown.empty() && plan.bloomUp.empty(),
          "disabled optional feature left resources in the plan");
  for (const auto& pass : plan.graph.passes()) {
    for (const auto& read : pass.desc.reads) {
      require(read.resource.valid() && read.resource.value < plan.graph.resources().size(),
              "disabled feature left an invalid sampled resource ID");
    }
    for (const auto& write : pass.desc.writes) {
      require(write.resource.valid() && write.resource.value < plan.graph.resources().size(),
              "disabled feature left an invalid output resource ID");
    }
  }
}
void testDebugViewsDeclareOnlyAvailableSampledSources() {
  using wyrm::render3d::DebugView;
  const auto planFor = [](DebugView view, bool ao = false, bool volume = false, bool bloom = false) {
    PlanOptions options;
    options.ao = ao;
    options.volume = volume;
    options.bloom = bloom;
    options.debugView = static_cast<std::uint32_t>(view);
    return buildFrameGraphPlan({64, 32}, options);
  };
  const auto expectToneReads = [](const FrameGraphPlan& plan, const std::vector<ResourceId>& expected) {
    const auto& tone = passNamed(plan.graph, "tone-map");
    require(tone.desc.reads.size() == expected.size(), "tone-map debug source count is incorrect");
    for (std::size_t i = 0; i < expected.size(); ++i) {
      require(tone.desc.reads[i].resource == expected[i] &&
                  tone.desc.reads[i].access == ReadAccess::Sampled,
              "tone-map debug source ordering or access is incorrect");
    }
  };

  const auto normal = planFor(DebugView::Normal, true);
  require(normal.normal.has_value(), "AO-enabled Normal view requires its existing prepass resource");
  expectToneReads(normal, {normal.hdr});
  const auto normalWithoutAo = planFor(DebugView::Normal);
  require(!normalWithoutAo.normal, "Normal debug view allocated prepass Normal with AO disabled");
  expectToneReads(normalWithoutAo, {normalWithoutAo.hdr});
  const auto normalWithVolume = planFor(DebugView::Normal, false, true);
  expectToneReads(normalWithVolume, {normalWithVolume.resolvedHdr, normalWithVolume.hdr});
  const auto ao = planFor(DebugView::AO, true);
  expectToneReads(ao, {ao.hdr, *ao.ao});
  const auto depth = planFor(DebugView::Depth);
  expectToneReads(depth, {depth.hdr, depth.depth});
  const auto shadow = planFor(DebugView::Shadow);
  expectToneReads(shadow, {shadow.hdr, shadow.shadow});

  const auto disabledAo = planFor(DebugView::AO);
  require(!disabledAo.ao && !disabledAo.normal, "disabled AO debug view allocated hidden resources");
  expectToneReads(disabledAo, {disabledAo.hdr});
  const auto disabledBloom = planFor(DebugView::Bloom);
  require(!disabledBloom.bloomOutput && disabledBloom.bloomDown.empty(),
          "disabled Bloom debug view allocated hidden resources");
  expectToneReads(disabledBloom, {disabledBloom.hdr});

  const auto bloom = planFor(DebugView::Bloom, false, false, true);
  expectToneReads(bloom, {bloom.hdr, *bloom.bloomOutput});
  const auto finalWithVolume = planFor(DebugView::Final, false, true);
  expectToneReads(finalWithVolume, {finalWithVolume.resolvedHdr, finalWithVolume.hdr});
  for (const DebugView view : std::array{DebugView::Linear, DebugView::Roughness, DebugView::Metallic,
                                         DebugView::Albedo}) {
    const auto plan = planFor(view);
    expectToneReads(plan, {plan.hdr});
  }
}


void testInvalidGraphsAreRejected() {
  expectRejected([] {
    Graph graph;
    const auto orphan = addImage(graph, "Orphan", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::Sampled);
    const auto output = addImage(graph, "Output", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::ColorAttachment, true);
    addPass(graph, "reader", Op::ToneMap, {{orphan, ReadAccess::Sampled}},
            {{output, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "without a producer");

  expectRejected([] {
    Graph graph;
    const auto output = addImage(graph, "Output", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::ColorAttachment);
    addPass(graph, "first", Op::ToneMap, {}, {{output, WriteAccess::ColorAttachment}});
    addPass(graph, "second", Op::ToneMap, {}, {{output, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "conflicting writers");

  expectRejected([] {
    Graph graph;
    const auto source = addImage(graph, "Source", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::ColorAttachment, true);
    const auto output = addImage(graph, "Output", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::ColorAttachment, true);
    addPass(graph, "reader", Op::ToneMap, {{source, ReadAccess::Sampled}},
            {{output, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "without sampled usage");

  expectRejected([] {
    Graph graph;
    const auto left = addImage(graph, "Left", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                               Usage::ColorAttachment, true);
    const auto right = addImage(graph, "Right", {3, 4}, Format::RGBA16Float, Transfer::Linear,
                                Usage::ColorAttachment, true);
    addPass(graph, "mrt", Op::SkyOpaque, {},
            {{left, WriteAccess::ColorAttachment}, {right, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "attachment extent mismatch");

  expectRejected([] {
    Graph graph;
    const auto depth = addImage(graph, "Depth", {4, 4}, Format::D32Float, Transfer::Data,
                                Usage::DepthAttachment, true);
    addPass(graph, "bad-color", Op::ToneMap, {}, {{depth, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "without color-attachment usage");
  expectRejected([] {
    Graph graph;
    (void)addImage(graph, "BadTransfer", {4, 4}, Format::RGBA16Float, Transfer::SRGB, Usage::Sampled);
    (void)graph.compile();
  }, "sRGB transfer");

  expectRejected([] {
    Graph graph;
    const auto output = addImage(graph, "Output", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                 Usage::ColorAttachment);
    addPass(graph, "duplicate", Op::ToneMap, {},
            {{output, WriteAccess::ColorAttachment}, {output, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "multiple writes");


  expectRejected([] {
    Graph graph;
    const auto resource = addImage(graph, "Feedback", {4, 4}, Format::RGBA16Float, Transfer::Linear,
                                   Usage::Sampled | Usage::ColorAttachment, true);
    addPass(graph, "feedback", Op::ToneMap, {{resource, ReadAccess::Sampled}},
            {{resource, WriteAccess::ColorAttachment}});
    (void)graph.compile();
  }, "reads and writes resource");

  expectRejected([] {
    Graph graph;
    (void)addImage(graph, "Zero", {0, 1}, Format::RGBA16Float, Transfer::Linear,
                   Usage::Sampled | Usage::ColorAttachment);
    (void)graph.compile();
  }, "zero extent");

  expectRejected([] { (void)buildFrameGraphPlan({0, 720}); }, "non-zero output extent");
  PlanOptions noBloomLevels;
  noBloomLevels.bloom = true;
  noBloomLevels.maxBloomLevels = 0;
  expectRejected([&] { (void)buildFrameGraphPlan({64, 64}, noBloomLevels); }, "at least one bloom level");
  PlanOptions badDebugView;
  badDebugView.debugView = 10;
  expectRejected([&] { (void)buildFrameGraphPlan({64, 64}, badDebugView); }, "unknown debug view ordinal");
}

}  // namespace

int main() {
  try {
    testStableTopologicalOrderAndDump();
    testExplicitDependenciesAndCycle();
    testFeaturePlanAndResourceContracts();
    testDisabledFeaturesLeaveNoDanglingResources();
    testDebugViewsDeclareOnlyAvailableSampledSources();
    testInvalidGraphsAreRejected();
    std::cout << "Render graph tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Render graph: " << error.what() << '\n';
    return 1;
  }
}
