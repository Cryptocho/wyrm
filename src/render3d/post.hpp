#pragma once

#include "gpu.hpp"

#include <lvk/LVK.h>
#include <wyrm/core/extent.hpp>

#include <cstdint>

#include <memory>
#include <span>

namespace wyrm::render3d::detail {

enum class PostPass : std::uint32_t {
  BloomDown,
  BloomUp,
  ToneMap,
  FXAA,
};
static_assert(static_cast<std::uint32_t>(PostPass::BloomDown) ==
              static_cast<std::uint32_t>(gpu::FullscreenOp::BloomDown));
static_assert(static_cast<std::uint32_t>(PostPass::BloomUp) ==
              static_cast<std::uint32_t>(gpu::FullscreenOp::BloomUp));
static_assert(static_cast<std::uint32_t>(PostPass::ToneMap) ==
              static_cast<std::uint32_t>(gpu::FullscreenOp::ToneMap));
static_assert(static_cast<std::uint32_t>(PostPass::FXAA) ==
              static_cast<std::uint32_t>(gpu::FullscreenOp::FXAA));


struct PostShaderFiles final {
  std::span<const std::uint32_t> vertex;
  std::span<const std::uint32_t> bloomDown;
  std::span<const std::uint32_t> bloomUp;
  std::span<const std::uint32_t> toneMap;
  std::span<const std::uint32_t> fxaa;
};

class PostProcessor final {
 public:
  PostProcessor(lvk::IContext& context, PostShaderFiles shaders);
  ~PostProcessor();
  PostProcessor(PostProcessor&&) noexcept;
  PostProcessor& operator=(PostProcessor&&) noexcept;
  PostProcessor(const PostProcessor&) = delete;
  PostProcessor& operator=(const PostProcessor&) = delete;

  void draw(lvk::ICommandBuffer& commands, PostPass pass,
            const lvk::RenderPass& renderPass, const lvk::Framebuffer& framebuffer,
            core::Extent2D extent, ldr::Span<lvk::TextureHandle> sampledImages,
            const gpu::FullscreenPushConstants& push, lvk::Format outputFormat);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::render3d::detail
