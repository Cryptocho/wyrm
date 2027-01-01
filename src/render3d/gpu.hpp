#pragma once

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>

namespace wyrm::render3d::gpu {

inline constexpr std::uint32_t kNoTexture = std::numeric_limits<std::uint32_t>::max();
// ObjectData.extraTextureIds.w packs AlphaMode low bits and these flags.
// Unlit skips shading; single-sided skinned geometry rejects its back side.
inline constexpr std::uint32_t kObjectSingleSidedSkinned = 1U << 31U;
inline constexpr std::uint32_t kObjectUnlit = 1U << 30U;

struct alignas(16) PointLightData final {
  glm::vec4 positionRange{};
  glm::vec4 colorIntensity{};
  glm::vec4 glowRadius{};
};

// Mirrors shaders/render3d/common.slang. Shader booleans and enums use
// uint32_t so no host bool enters the GPU ABI.
struct alignas(16) FrameData final {
  glm::mat4 viewProjection{1.0f};
  glm::mat4 lightViewProjection[4]{
      glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)};
  glm::vec4 cameraPosition{};
  glm::vec4 ambientColor{};
  glm::vec4 directionalDirectionIntensity{};
  glm::vec4 directionalColor{};
  // Device addresses of the per-frame light and joint-palette storage arrays.
  std::uint64_t pointLightsAddress = 0;
  std::uint64_t jointMatricesAddress = 0;
  std::uint32_t pointLightCount = 0;
  std::uint32_t cascadeCount = 1;
  std::uint32_t linearSampler = 0;
  std::uint32_t shadowMapSize = 1;
  // Ascending view-distance split thresholds; the final cascade ends at farPlane.
  glm::vec4 cascadeSplits{};
  // One sampled depth texture for each active cascade.
  glm::uvec4 shadowTextureIds{kNoTexture};
  glm::vec4 environmentFogDensity{};
  glm::vec4 skyRightTanHalfFov{};
  glm::vec4 skyUpAspect{};
  glm::vec4 skyForwardFogDensity{};
  glm::vec4 skyZenithStarDensity{};
  glm::vec4 skyHorizonStarScale{};
  glm::vec4 skyStarColor{};

  glm::mat4 inverseViewProjection{1.0f};
  // {irradiance, prefiltered probe, BRDF LUT, authored equirectangular source}
  glm::uvec4 iblTextureIds{kNoTexture};
  // {prefiltered mip count, environment rotation radians, intensity, sampler ID}
  glm::vec4 iblParameters{};
  // {ibl, ao, volume, bloom}; uint32 booleans
  glm::uvec4 effectFlags{};
  // {aa, pointGlow, fog, toon diffuse steps}; 0 disables toon shading.
  glm::uvec4 renderFlags{};
  // {exposure EV, ToneMap ordinal, target is sRGB attachment, reserved}
  glm::vec4 outputParams{};
  // {near, far, width, height}
  glm::vec4 cameraPlanes{};
  // {threshold, soft knee, intensity, reserved}
  glm::vec4 bloomParameters{};
  // {world-space radius, intensity, depth bias, denoise strength}
  glm::vec4 aoParameters{};
  // {density, start distance, march steps, maximum distance}
  glm::vec4 volumeParameters{};
  // {resolved AO, prepass depth, prepass normal, reserved}
  glm::uvec4 screenTextureIds{kNoTexture};
  // Sampler descriptor IDs for the 16 min/mag/mip/address option variants.
  std::uint32_t materialSamplers[16]{};
  glm::mat4 skyRotation{1.0f};
  glm::vec4 skyTint{1.0f};
  // {visible equirectangular background ID, sampler ID, reserved, reserved}
  glm::uvec4 skyTexture{kNoTexture};
};

struct alignas(16) ObjectData final {
  glm::mat4 model{1.0f};
  glm::mat4 normalMatrix{1.0f};
  glm::vec4 baseColor{1.0f};
  // {metallic, roughness, normalScale, occlusionStrength}
  glm::vec4 materialFactors{};
  // RGB emission; alphaCutoff in .w.
  glm::vec4 emissive{};
  // {base color, metallic-roughness, normal, emissive}
  glm::uvec4 textureIds{kNoTexture};
  // {occlusion texture, joint palette base, joint count, AlphaMode + object flags}
  glm::uvec4 extraTextureIds{kNoTexture};
};

struct MeshPushConstants final {
  std::uint64_t frameAddress = 0;
  std::uint64_t objectAddress = 0;
  // Index of the directional shadow map rendered by the current depth pass.
  std::uint32_t shadowCascadeIndex = 0;
  std::uint32_t padding = 0;
};
struct SkyPushConstants final { std::uint64_t frameAddress = 0; };
struct DebugLineVertex final {
  glm::vec3 position{};
  glm::vec4 color{1.0f};
};
struct DebugLinePushConstants final { std::uint64_t frameAddress = 0; };

// Shared 48-byte push ABI for all fullscreen post/AO/volume passes.
struct alignas(8) FullscreenPushConstants final {
  std::uint64_t frameAddress = 0;
  std::uint32_t op = 0;
  std::uint32_t level = 0;
  glm::uvec4 src{kNoTexture};
  glm::vec4 texelSize{};
};

enum class FullscreenOp : std::uint32_t {
  BloomDown = 0,
  BloomUp = 1,
  ToneMap = 2,
  FXAA = 3,
  AO = 4,
  Scatter = 5,
  ScatterComposite = 6,
  AODenoise = 7,
};

static_assert(sizeof(PointLightData) == 48);
static_assert(offsetof(PointLightData, colorIntensity) == 16);
static_assert(offsetof(PointLightData, glowRadius) == 32);
static_assert(sizeof(FrameData) == 944);
static_assert(offsetof(FrameData, cameraPosition) == 320);
static_assert(offsetof(FrameData, pointLightsAddress) == 384);
static_assert(offsetof(FrameData, jointMatricesAddress) == 392);
static_assert(offsetof(FrameData, pointLightCount) == 400);
static_assert(offsetof(FrameData, cascadeCount) == 404);
static_assert(offsetof(FrameData, linearSampler) == 408);
static_assert(offsetof(FrameData, shadowMapSize) == 412);
static_assert(offsetof(FrameData, cascadeSplits) == 416);
static_assert(offsetof(FrameData, shadowTextureIds) == 432);
static_assert(offsetof(FrameData, inverseViewProjection) == 560);
static_assert(offsetof(FrameData, iblTextureIds) == 624);
static_assert(offsetof(FrameData, effectFlags) == 656);
static_assert(offsetof(FrameData, renderFlags) == 672);
static_assert(offsetof(FrameData, cameraPlanes) == 704);
static_assert(offsetof(FrameData, bloomParameters) == 720);
static_assert(offsetof(FrameData, volumeParameters) == 752);
static_assert(offsetof(FrameData, screenTextureIds) == 768);
static_assert(offsetof(FrameData, materialSamplers) == 784);
static_assert(offsetof(FrameData, skyRotation) == 848);
static_assert(offsetof(FrameData, skyTint) == 912);
static_assert(offsetof(FrameData, skyTexture) == 928);
static_assert(sizeof(ObjectData) == 208);
static_assert(offsetof(ObjectData, emissive) == 160);
static_assert(offsetof(ObjectData, extraTextureIds) == 192);
static_assert(sizeof(MeshPushConstants) == 24);
static_assert(offsetof(MeshPushConstants, shadowCascadeIndex) == 16);
static_assert(sizeof(SkyPushConstants) == 8);
static_assert(sizeof(DebugLineVertex) == 28);
static_assert(offsetof(DebugLineVertex, color) == 12);
static_assert(sizeof(DebugLinePushConstants) == 8);
static_assert(offsetof(FullscreenPushConstants, src) == 16);
static_assert(offsetof(FullscreenPushConstants, texelSize) == 32);
static_assert(sizeof(FullscreenPushConstants) == 48);

}  // namespace wyrm::render3d::gpu
