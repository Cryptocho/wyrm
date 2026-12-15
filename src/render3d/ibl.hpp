#pragma once

#include <wyrm/render3d.hpp>

#include <lvk/LVK.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace wyrm::render3d::detail::ibl {

struct Image final {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<glm::vec4> pixels;
};

struct CpuData final {
  // Diffuse irradiance divided by pi, lat-long layout with +Y as north.
  Image irradiance;
  // GGX importance-sampled levels, ordered sharp to fully rough.
  std::vector<Image> prefilteredSpecular;
  // Split-sum BRDF scale and bias in R/G, indexed by (NdotV, roughness).
  Image brdfLut;
};

struct BakeConfig final {
  std::uint32_t specularWidth = 256;
  std::uint32_t specularHeight = 128;
  std::uint32_t irradianceWidth = 32;
  std::uint32_t irradianceHeight = 16;
  std::uint32_t brdfSize = 128;
  std::uint32_t irradianceSamples = 256;
  std::uint32_t specularSamples = 256;
  std::uint32_t brdfSamples = 256;
};

// Deterministically derives an HDR environment from the scene's procedural sky and
// directional source. No random state, assets, wall clock, or GPU readback is used.
[[nodiscard]] CpuData bake(const SkySettings& sky, const DirectionalLight& directional,
                           const BakeConfig& config = {});

struct GpuData final {
  lvk::Holder<lvk::TextureHandle> irradiance;
  lvk::Holder<lvk::TextureHandle> prefilteredSpecular;
  lvk::Holder<lvk::TextureHandle> brdfLut;
  std::uint32_t prefilteredMipCount = 0;
  lvk::Holder<lvk::SamplerHandle> environmentSampler;

  [[nodiscard]] std::uint32_t irradianceIndex() const noexcept { return irradiance.index(); }
  [[nodiscard]] std::uint32_t prefilteredSpecularIndex() const noexcept { return prefilteredSpecular.index(); }
  [[nodiscard]] std::uint32_t brdfLutIndex() const noexcept { return brdfLut.index(); }
  [[nodiscard]] std::uint32_t samplerIndex() const noexcept { return environmentSampler.index(); }
};

// Uploads all levels in one transfer per texture as RGBA16F. Both LVK's format
// support and Vulkan's sampled/linear-filter/transfer features are checked first.
[[nodiscard]] GpuData upload(lvk::IContext& context, VkPhysicalDevice physicalDevice,
                              const CpuData& data, const char* debugPrefix = "wyrm-ibl");

}  // namespace wyrm::render3d::detail::ibl
