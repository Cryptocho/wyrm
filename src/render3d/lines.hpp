#pragma once

#include <wyrm/render3d.hpp>

#include "gpu.hpp"

#include <lvk/LVK.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace wyrm::render3d::detail {

struct DebugLineStream final {
  lvk::Holder<lvk::BufferHandle> vertexBuffer;
  std::size_t capacityBytes = 0;
  std::uint32_t vertexCount = 0;
};

// Keep one batch in each frame slot and reuse it only after that slot's tail completes.
struct DebugLineBatch final {
  DebugLineStream tested;
  DebugLineStream overlay;
  std::vector<gpu::DebugLineVertex> scratch;
};

// Rebuilds CPU line vertices from the scene's line list and uploads each depth group
// into reusable host-visible vertex buffers. Empty groups retain their capacity.
void uploadDebugLines(lvk::IContext& context, const DebugDraw3D& lines,
                      DebugLineBatch& batch);

// Binds the ShaderFrame line pipeline/stream/push ABI and sets depth-test/write state.
// Call inside the HDR color+depth render pass, tested before overlay if both are present.
void drawDebugLines(lvk::ICommandBuffer& commands, const DebugLineBatch& batch,
                    lvk::RenderPipelineHandle pipeline, std::uint64_t frameAddress,
                    DebugLineDepth depth);

}  // namespace wyrm::render3d::detail
