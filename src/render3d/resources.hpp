#pragma once

#include <wyrm/render3d.hpp>

#include "gpu.hpp"

#include <lvk/LVK.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace wyrm::render3d {

struct TextureGpu final {
  lvk::Holder<lvk::TextureHandle> texture;
};

// These are the private, uploaded definitions behind the public opaque handles.
// The Device must outlive every handle; frame slots retain submitted handles.
struct Mesh final {
  const graphics::Device* device = nullptr;
  lvk::Holder<lvk::BufferHandle> vertexBuffer;
  lvk::Holder<lvk::BufferHandle> indexBuffer;
  std::uint32_t indexCount = 0;
  core::Sphere bounds{};
  std::uint32_t maximumJointIndex = 0;
};

struct Texture final {
  const graphics::Device* device = nullptr;
  std::shared_ptr<TextureGpu> gpu;
  // Device frame slots retain their versions until safe reuse (at most two).
  std::array<std::shared_ptr<TextureGpu>, 2> retiredGpu{};
  core::Extent2D extent{};
  ImageColorSpace colorSpace = ImageColorSpace::Linear;
  TextureOptions options{};
  bool renderTarget = false;
};

struct Material final {
  const graphics::Device* device = nullptr;
  MaterialDesc desc{};  // Holds referenced TextureHandles for the material's full lifetime.
  gpu::ObjectData packed{};
};

}  // namespace wyrm::render3d

namespace wyrm::render3d::detail {

[[nodiscard]] constexpr std::uint32_t textureSamplerVariant(TextureOptions options) noexcept {
  return (options.minFilter == TextureFilter::Nearest ? 1U : 0U) |
         (options.magFilter == TextureFilter::Nearest ? 2U : 0U) |
         (options.generateMipmaps && options.mipFilter == TextureFilter::Nearest ? 4U : 0U) |
         (options.addressMode == TextureAddressMode::ClampToEdge ? 8U : 0U);
}

struct DrawItem final {
  MeshHandle mesh;
  MaterialHandle material;
  std::uint32_t objectIndex = 0;
  bool mirrored = false;
  AlphaMode alphaMode = AlphaMode::Opaque;
  double cameraDepth = 0.0;
};

struct PreparedDraws final {
  std::vector<gpu::ObjectData> objectData;
  std::vector<glm::mat4> jointMatrices;
  // Opaque/mask casters in pipeline/material order; includes off-screen casters.
  std::vector<DrawItem> all;
  // Main-camera-visible objects: opaque/mask sorted by pipeline/material, then Blend back-to-front.
  std::vector<DrawItem> visible;
};

[[nodiscard]] MeshHandle createMesh(lvk::IContext& context, graphics::Device& device,
                                    const MeshData& data);
[[nodiscard]] TextureHandle createTexture(lvk::IContext& context, graphics::Device& device,
                                          const ImageData& data, TextureOptions options);
[[nodiscard]] TextureHandle createTexture(lvk::IContext& context, graphics::Device& device,
                                          const std::filesystem::path& path,
                                          ImageColorSpace colorSpace, TextureOptions options);
void updateTexture(lvk::IContext& context, graphics::Device& device, const TextureHandle& texture,
                   std::span<const std::uint8_t> rgba8);
[[nodiscard]] MaterialHandle createMaterial(graphics::Device& device, const MaterialDesc& desc);

[[nodiscard]] const Mesh& meshResource(const MeshHandle& mesh);
[[nodiscard]] const Material& materialResource(const MaterialHandle& material);

void prepareDraws(const Scene& scene, const graphics::Device& device,
                  const glm::mat4& viewProjection, PreparedDraws& output);

}  // namespace wyrm::render3d::detail
