#pragma once

#include <wyrm/graphics/device.hpp>

#include <glm/vec3.hpp>
#include <lvk/LVK.h>

#include <cstdint>

namespace wyrm::render3d::detail::ibl {

// RGB stores the response to unit white sunlight, A the horizon weight.
// Sky and source colors are applied at sampling time, not baked into the maps.
struct Probe final {
  static constexpr std::uint32_t mipCount = 6;  // 256x128 through 8x4

  explicit Probe(graphics::Device& device);

  lvk::Holder<lvk::TextureHandle> irradiance;
  lvk::Holder<lvk::TextureHandle> prefilteredSpecular;
  glm::vec3 sunDirection{0.0f};  // Zero until the first bake is recorded.
};

class Baker final {
 public:
  Baker(graphics::Device& device, lvk::ShaderModuleHandle fullscreenVertex);
  void record(lvk::ICommandBuffer& commands, Probe& probe, glm::vec3 sunDirection);

  lvk::Holder<lvk::TextureHandle> brdfLut;
  lvk::Holder<lvk::SamplerHandle> sampler;

 private:
  lvk::Holder<lvk::ShaderModuleHandle> brdfFragment_;
  lvk::Holder<lvk::ShaderModuleHandle> probeFragment_;
  lvk::Holder<lvk::RenderPipelineHandle> brdfPipeline_;
  lvk::Holder<lvk::RenderPipelineHandle> probePipeline_;
  bool brdfReady_ = false;
};

}  // namespace wyrm::render3d::detail::ibl
