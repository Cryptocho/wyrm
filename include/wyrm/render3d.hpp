#pragma once

#include <wyrm/core/extent.hpp>
#include <wyrm/core/geometry.hpp>
#include <wyrm/core/image.hpp>
#include <wyrm/render3d/primitives.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace wyrm::graphics {
class Device;
}

namespace wyrm::render3d {

struct Vertex final {
  glm::vec3 position{};
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  glm::vec2 texCoord{};
  glm::vec4 tangent{};
  glm::uvec4 joints{0};
  glm::vec4 weights{0.0f};
};

struct MeshData final {
  std::vector<Vertex> vertices{};
  std::vector<std::uint32_t> indices{};
};

using core::ImageColorSpace;
using core::ImageData;

enum class TextureFilter : std::uint8_t { Nearest, Linear };
enum class TextureAddressMode : std::uint8_t { ClampToEdge, Repeat };

struct TextureOptions final {
  // Minification, magnification, and mip-level interpolation are independent.
  TextureFilter minFilter = TextureFilter::Linear;
  TextureFilter magFilter = TextureFilter::Linear;
  TextureFilter mipFilter = TextureFilter::Linear;
  TextureAddressMode addressMode = TextureAddressMode::Repeat;
  bool generateMipmaps = true;
};

struct Mesh;
struct Material;
struct Texture;
using MeshHandle = std::shared_ptr<Mesh>;
using MaterialHandle = std::shared_ptr<Material>;
using TextureHandle = std::shared_ptr<Texture>;

enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };

struct MaterialDesc final {
  glm::vec4 baseColor{1.0f};
  float metallic = 0.0f;
  float roughness = 0.7f;
  glm::vec3 emissive{0.0f};
  TextureHandle baseColorTexture{};
  TextureHandle metallicRoughnessTexture{};
  TextureHandle normalTexture{};
  TextureHandle emissiveTexture{};
  TextureHandle occlusionTexture{};
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  float emissiveStrength = 1.0f;
  AlphaMode alphaMode = AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = true;
  // Unlit materials output baseColor * baseColorTexture in linear HDR and
  // ignore lighting, occlusion, fog/volume, other maps, and emissive. AlphaMode still applies.
  bool unlit = false;
};

struct ProjectedPoint final {
  glm::vec2 pixelPosition{};  // Viewport-local pixels; may lie outside the viewport.
  float forwardDepth = 0.0f;  // Positive in front of the camera, negative behind it.
  bool visible = false;
};

struct Camera final {
  glm::vec3 position{3.0f, 4.0f, 11.0f};
  glm::vec3 target{0.0f, 3.35f, 0.0f};
  glm::vec3 up{0.0f, 1.0f, 0.0f};
  float verticalFovRadians = glm::radians(45.0f);
  float nearPlane = 0.1f;
  float farPlane = 100.0f;

  [[nodiscard]] glm::mat4 view() const;
  [[nodiscard]] glm::mat4 projection(float aspectRatio) const;
  [[nodiscard]] core::Ray screenPointToRay(glm::vec2 pixelPosition,
                                           core::Extent2D viewport) const;
  // Pixel coordinates are viewport-local with a top-left origin. Backward points keep their
  // camera-space lateral bearing (not a center-mirrored projection); zero-depth points stay finite.
  // Visible is true only inside the viewport and clip volume.
  [[nodiscard]] ProjectedPoint worldToScreen(glm::vec3 worldPosition,
                                             core::Extent2D viewport) const;
};

struct DirectionalLight final {
  // Direction in which light rays travel, in world space.
  glm::vec3 direction{-0.4f, -1.0f, -0.3f};
  glm::vec3 color{1.0f, 0.73f, 0.48f};
  float intensity = 3.0f;
  float shadowExtent = 14.0f;
  float shadowNear = 0.1f;
  float shadowFar = 35.0f;
  std::uint32_t shadowMapSize = 1024;
  std::uint32_t shadowCascades = 1;
};

struct PointLight final {
  glm::vec3 position{};
  glm::vec3 color{1.0f, 0.7f, 0.35f};
  float intensity = 8.0f;
  float range = 8.0f;
  float glowRadius = 0.0f;
};

struct Lighting final {
  glm::vec3 ambientColor{0.06f, 0.1f, 0.13f};
  DirectionalLight directional{};
  std::vector<PointLight> pointLights{};
};

struct SkySettings final {
  bool enabled = true;
  glm::vec3 zenithColor{0.008f, 0.025f, 0.04f};
  glm::vec3 horizonColor{0.025f, 0.09f, 0.12f};
  glm::vec3 starColor{0.65f, 0.78f, 0.9f};
  glm::vec3 fogColor{0.025f, 0.075f, 0.09f};
  float starDensity = 0.0015f;
  float fogDensity = 0.025f;
  // Optional equirectangular source for the background and metallic IBL specular reflections.
  // Empty keeps the procedural sky/probe. For roughness-filtered reflections, use a mipmapped
  // texture; Renderer::createTexture generates mipmaps by default.
  // Rotation maps world-space rays to the texture's Y-up orientation, after iblRotationRadians:
  // +Z is u=0.5, +X is u=0.75, and +Y is v=0 (top row). The renderer
  // repeats longitude and clamps latitude; filter options are honored, while
  // the texture's single addressMode is ignored for this two-axis sampler.
  TextureHandle equirectangularTexture{};
  // Keep an authored environment for IBL without projecting it as the visible sky.
  bool showEquirectangularBackground = true;
  glm::mat3 equirectangularRotation{1.0f};
  // Linear per-channel multiplier for the sky image and its reflections (may combine tint and gain).
  glm::vec3 equirectangularTint{1.0f};
};

enum class DebugLineDepth : std::uint8_t { Test, Overlay };

struct DebugLine3D final {
  glm::vec3 from{};
  glm::vec3 to{};
  glm::vec4 color{1.0f};
  DebugLineDepth depth = DebugLineDepth::Test;
};

class DebugDraw3D final {
 public:
  std::vector<DebugLine3D> lines{};

  void addLine(glm::vec3 from, glm::vec3 to, glm::vec4 color = glm::vec4(1.0f),
               DebugLineDepth depth = DebugLineDepth::Test);
  void addWireBox(const core::Aabb& box, glm::vec4 color = glm::vec4(1.0f),
                  DebugLineDepth depth = DebugLineDepth::Test);
  void addWireSphere(glm::vec3 center, float radius, glm::vec4 color = glm::vec4(1.0f),
                     std::uint32_t segments = 16,
                     DebugLineDepth depth = DebugLineDepth::Test);
  void addAxes(const glm::mat4& transform = glm::mat4(1.0f), float size = 1.0f,
               DebugLineDepth depth = DebugLineDepth::Test);
  void addGrid(glm::vec3 center = glm::vec3(0.0f), float halfExtent = 10.0f,
               float spacing = 1.0f, glm::vec4 color = glm::vec4(0.35f, 0.35f, 0.35f, 1.0f),
               DebugLineDepth depth = DebugLineDepth::Test);
  void clear() noexcept { lines.clear(); }
};

struct SceneObject final {
  MeshHandle mesh{};
  MaterialHandle material{};
  glm::mat4 transform{1.0f};
  std::string name{};
  std::vector<glm::mat4> joints{};
  bool castShadow = true;
  glm::vec3 emissiveMultiplier{1.0f};
  // Multiplies the material's base-color alpha for this instance. Values below
  // one render through the transparent pass without changing shared materials.
  float opacity = 1.0f;
};

}  // namespace wyrm::render3d

namespace wyrm {

struct Scene final {
  render3d::Camera camera{};
  std::vector<render3d::SceneObject> objects{};
  render3d::Lighting lighting{};
  render3d::SkySettings sky{};
  render3d::DebugDraw3D debugLines{};
};

}  // namespace wyrm

namespace wyrm::render3d {

enum class ToneMap : std::uint32_t { ACES = 0, Linear = 1 };

struct RenderSettings final {
  bool ibl = true;
  bool ao = true;
  bool volume = true;
  bool bloom = true;
  bool aa = true;
  bool pointGlow = true;
  bool fog = true;
  float exposureEV = 0.0f;
  ToneMap toneMap = ToneMap::ACES;
  // Positive angles yaw the environment about world +Y; authored sky and reflection use the same yaw.
  float iblRotationRadians = 0.0f;
  // Linear-HDR bright-pass threshold, soft-knee width [0, 1], and additive
  // bloom gain (threshold and gain must be non-negative).
  float bloomThreshold = 1.6f;
  float bloomSoftKnee = 0.6f;
  float bloomIntensity = 0.14f;
  float aoRadius = 0.7f;
  float aoIntensity = 0.9f;
  float volumeDensity = 0.025f;
  float volumeStart = 4.0f;
  std::uint32_t volumeSteps = 12;
  float volumeDistance = 100.0f;
  // Multiplies colored ambient fill and indirect IBL radiance without
  // changing their hue. Non-negative; 1 keeps the existing behavior.
  float ambientFillIntensity = 1.0f;
  // Quantizes direct diffuse lighting into toon bands; smooth specular and
  // ambient fill remain intact. toonSteps is the band count, at least 2.
  bool toonShading = false;
  std::uint32_t toonSteps = 4;
};

class Renderer final {
 public:
  explicit Renderer(graphics::Device& device);
  ~Renderer();

  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;
  Renderer(Renderer&&) = delete;
  Renderer& operator=(Renderer&&) = delete;

  [[nodiscard]] MeshHandle createMesh(const MeshData& data);
  [[nodiscard]] MaterialHandle createMaterial(const MaterialDesc& desc);
  [[nodiscard]] TextureHandle createTexture(const ImageData& data, TextureOptions options = {});
  [[nodiscard]] TextureHandle createTexture(const std::filesystem::path& path,
                                            ImageColorSpace colorSpace,
                                            TextureOptions options = {});
  // Creates a stable sRGB sampleable output texture with its own fixed extent.
  [[nodiscard]] TextureHandle createRenderTarget(core::Extent2D extent);
  // Replaces the texture image without changing its dimensions, color space, or sampling options.
  // Submitted frames retain the old image until their GPU work has completed.
  void updateTexture(const TextureHandle& texture, std::span<const std::uint8_t> rgba8);

  void renderFrame(const wyrm::Scene& scene);
  // Uses these settings for this frame only; stored settings are unchanged.
  void renderFrame(const wyrm::Scene& scene, const RenderSettings& settings);
  // Renders the scene and post stack into a renderer-created target without
  // changing the Device's visible color target. The target can be sampled by
  // later draws, including renderFrame calls in the same frame sequence.
  void renderToTexture(const wyrm::Scene& scene, const TextureHandle& target);
  // Uses these settings for this render only; stored settings are unchanged.
  void renderToTexture(const wyrm::Scene& scene, const TextureHandle& target,
                       const RenderSettings& settings);
  void setSettings(const RenderSettings& settings);
  [[nodiscard]] const RenderSettings& settings() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::render3d
