#include "lines.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::render3d::detail {
namespace {

bool finite(const glm::vec3& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(const glm::vec4& value) {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z) && std::isfinite(value.w);
}

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

std::size_t grownCapacity(std::size_t oldCapacity, std::size_t required) {
  std::size_t capacity = std::max<std::size_t>(oldCapacity, sizeof(gpu::DebugLineVertex));
  while (capacity < required) {
    if (capacity > std::numeric_limits<std::size_t>::max() / 2U) return required;
    capacity *= 2U;
  }
  return capacity;
}

void uploadStream(lvk::IContext& context, const std::vector<gpu::DebugLineVertex>& vertices,
                  DebugLineStream& stream, const char* debugName) {
  if (vertices.size() > std::numeric_limits<std::uint32_t>::max()) {
    throw std::invalid_argument("debug line vertex count exceeds LVK draw limits");
  }
  stream.vertexCount = static_cast<std::uint32_t>(vertices.size());
  if (vertices.empty()) return;
  if (vertices.size() > std::numeric_limits<std::size_t>::max() / sizeof(gpu::DebugLineVertex)) {
    throw std::invalid_argument("debug line upload size overflows size_t");
  }
  const std::size_t required = vertices.size() * sizeof(gpu::DebugLineVertex);
  if (required > stream.capacityBytes) {
    const std::size_t capacity = grownCapacity(stream.capacityBytes, required);
    lvk::Result result;
    auto replacement = context.createBuffer({
        .usage = lvk::BufferUsageBits_Vertex,
        .storage = lvk::StorageType_HostVisible,
        .size = capacity,
        .debugName = debugName}, debugName, &result);
    requireResult(result, "LVK create render3d debug line buffer");
    if (!replacement.valid()) {
      throw std::runtime_error(std::string("LVK returned an invalid debug line buffer: ") + debugName);
    }
    stream.vertexBuffer = std::move(replacement);
    stream.capacityBytes = capacity;
  }
  requireResult(context.upload(stream.vertexBuffer, vertices.data(), required),
                "LVK upload render3d debug lines");
}

void packLineVertices(const DebugDraw3D& lines, DebugLineDepth depth,
                      std::vector<gpu::DebugLineVertex>& vertices) {
  if (depth != DebugLineDepth::Test && depth != DebugLineDepth::Overlay) {
    throw std::invalid_argument("debug line depth mode is unknown");
  }
  std::size_t lineCount = 0;
  for (const DebugLine3D& line : lines.lines) {
    if (!finite(line.from) || !finite(line.to) || !finite(line.color) ||
        (line.depth != DebugLineDepth::Test && line.depth != DebugLineDepth::Overlay)) {
      throw std::invalid_argument("debug line data must contain finite endpoints/color and valid depth");
    }
    if (line.depth == depth) ++lineCount;
  }
  if (lineCount > std::numeric_limits<std::size_t>::max() / 2U ||
      lineCount * 2U > std::numeric_limits<std::uint32_t>::max()) {
    throw std::invalid_argument("debug line vertex count exceeds 32-bit draw limits");
  }
  const std::size_t vertexCount = lineCount * 2U;
  vertices.clear();
  if (vertexCount > vertices.capacity()) vertices.reserve(vertexCount);
  for (const DebugLine3D& line : lines.lines) {
    if (line.depth != depth) continue;
    vertices.push_back({line.from, line.color});
    vertices.push_back({line.to, line.color});
  }
}

}  // namespace

void uploadDebugLines(lvk::IContext& context, const DebugDraw3D& lines,
                      DebugLineBatch& batch) {
  packLineVertices(lines, DebugLineDepth::Test, batch.scratch);
  uploadStream(context, batch.scratch, batch.tested, "wyrm-render3d-debug-lines-tested");
  packLineVertices(lines, DebugLineDepth::Overlay, batch.scratch);
  uploadStream(context, batch.scratch, batch.overlay, "wyrm-render3d-debug-lines-overlay");
}

void drawDebugLines(lvk::ICommandBuffer& commands, const DebugLineBatch& batch,
                    lvk::RenderPipelineHandle pipeline, std::uint64_t frameAddress,
                    DebugLineDepth depth) {
  if (depth != DebugLineDepth::Test && depth != DebugLineDepth::Overlay) {
    throw std::invalid_argument("debug line depth mode is unknown");
  }
  const DebugLineStream& stream = depth == DebugLineDepth::Test ? batch.tested : batch.overlay;
  if (stream.vertexCount == 0U) return;
  if (!pipeline.valid() || !stream.vertexBuffer.valid()) {
    throw std::logic_error("debug line draw requires a live pipeline and uploaded vertex buffer");
  }
  commands.cmdBindRenderPipeline(pipeline);
  commands.cmdBindVertexBuffer(0, stream.vertexBuffer);
  commands.cmdBindDepthState({
      .compareOp = depth == DebugLineDepth::Test ? lvk::CompareOp_LessEqual : lvk::CompareOp_AlwaysPass,
      .isDepthWriteEnabled = false});
  commands.cmdPushConstants(gpu::DebugLinePushConstants{frameAddress});
  commands.cmdDraw(stream.vertexCount);
}

}  // namespace wyrm::render3d::detail
