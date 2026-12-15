#pragma once

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>

namespace wyrm::render3d::gpu {

inline constexpr std::uint32_t kNoTexture = std::numeric_limits<std::uint32_t>::max();

// Mirrors shaders/render3d/common.slang. The 512-byte legacy prefix is fixed;
// all shader booleans and enums are uint32_t so no host bool enters the GPU ABI.
struct alignas(16) FrameData final {
  glm::mat4 viewProjection{1.0f};
  glm::mat4 lightViewProjection{1.0f};
  glm::vec4 cameraPosition{};
  glm::vec4 ambientColor{};
  glm::vec4 directionalDirectionIntensity{};
  glm::vec4 directionalColor{};
  glm::vec4 pointPositionRange[4]{};
  glm::vec4 pointColorIntensity[4]{};
  glm::vec4 pointGlowRadius{};
  std::uint32_t pointLightCount = 0;
  std::uint32_t shadowTexture = kNoTexture;
  std::uint32_t linearSampler = 0;
  std::uint32_t shadowMapSize = 1;
  glm::vec4 environmentZenith{};
  glm::vec4 environmentHorizon{};
  glm::vec4 environmentFogDensity{};
  glm::vec4 skyRightTanHalfFov{};
  glm::vec4 skyUpAspect{};
  glm::vec4 skyForwardFogDensity{};
  glm::vec4 skyZenithStarDensity{};
  glm::vec4 skyHorizonStarScale{};
  glm::vec4 skyStarColor{};
  glm::vec4 skyFogColor{};

  glm::mat4 inverseViewProjection{1.0f};
  glm::uvec4 iblTextureIds{kNoTexture};
  // {prefiltered mip count, environment rotation radians, intensity, sampler ID}
  glm::vec4 iblParameters{};
  // {ibl, ao, volume, bloom}; uint32 booleans
  glm::uvec4 effectFlags{};
  // {aa, pointGlow, fog, DebugView ordinal}
  glm::uvec4 debugFlags{};
  // {exposure EV, ToneMap ordinal, legacy display output (0/1), reserved}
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
};

struct alignas(16) ObjectData final {
  glm::mat4 model{1.0f};
  glm::mat4 normalMatrix{1.0f};
  glm::vec4 baseColor{1.0f};
  // {metallic, roughness, normalScale, occlusionStrength}
  glm::vec4 materialFactors{};
  glm::vec4 emissive{};
  // {base color, metallic-roughness, normal, emissive}
  glm::uvec4 textureIds{kNoTexture};
  // {occlusion, reserved, reserved, reserved}
  glm::uvec4 extraTextureIds{kNoTexture};
};

struct MeshPushConstants final {
  std::uint64_t frameAddress = 0;
  std::uint64_t objectAddress = 0;
};
struct SkyPushConstants final { std::uint64_t frameAddress = 0; };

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

static_assert(sizeof(FrameData) == 736);
static_assert(offsetof(FrameData, inverseViewProjection) == 512);
static_assert(offsetof(FrameData, iblTextureIds) == 576);
static_assert(offsetof(FrameData, effectFlags) == 608);
static_assert(offsetof(FrameData, cameraPlanes) == 656);
static_assert(offsetof(FrameData, bloomParameters) == 672);
static_assert(offsetof(FrameData, volumeParameters) == 704);
static_assert(offsetof(FrameData, screenTextureIds) == 720);
static_assert(sizeof(ObjectData) == 208);
static_assert(offsetof(ObjectData, extraTextureIds) == 192);
static_assert(sizeof(MeshPushConstants) == 16);
static_assert(sizeof(SkyPushConstants) == 8);
static_assert(offsetof(FullscreenPushConstants, src) == 16);
static_assert(offsetof(FullscreenPushConstants, texelSize) == 32);
static_assert(sizeof(FullscreenPushConstants) == 48);

}  // namespace wyrm::render3d::gpu
