#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace wyrm::render3d {

struct Vertex final {
  glm::vec3 position{};
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  glm::vec2 texCoord{};
  // Reserved for glTF tangent space; zero w means the renderer derives a basis.
  glm::vec4 tangent{};
};

struct MeshData final {
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
};

// Metallic-roughness factors follow glTF conventions; this first renderer uses opaque materials.
struct Material final {
  glm::vec4 baseColor{1.0f};
  float metallic = 0.0f;
  float roughness = 0.7f;
  glm::vec3 emissive{0.0f};
  std::filesystem::path baseColorTexture;
  std::filesystem::path metallicRoughnessTexture;  // glTF channels: G=roughness, B=metallic.
  std::filesystem::path normalTexture;
  std::filesystem::path emissiveTexture;
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  std::filesystem::path occlusionTexture;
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
};

struct PointLight final {
  glm::vec3 position{};
  glm::vec3 color{1.0f, 0.7f, 0.35f};
  float intensity = 8.0f;
  float range = 8.0f;
  // Optional soft camera-visible halo radius in world units; zero disables the halo.
  float glowRadius = 0.0f;
};

struct Lighting final {
  glm::vec3 ambientColor{0.06f, 0.1f, 0.13f};
  DirectionalLight directional{};
  std::array<PointLight, 4> pointLights{};
  std::uint32_t pointLightCount = 0;
};

struct SkySettings final {
  bool enabled = true;
  glm::vec3 zenithColor{0.008f, 0.025f, 0.04f};
  glm::vec3 horizonColor{0.025f, 0.09f, 0.12f};
  glm::vec3 starColor{0.65f, 0.78f, 0.9f};
  glm::vec3 fogColor{0.025f, 0.075f, 0.09f};
  float starDensity = 0.0015f;
  float fogDensity = 0.025f;
};

// Mesh and material are immutable assets: after their first draw, replace the shared
// pointer to change geometry or textures. Instance transforms are read on every draw.
struct SceneObject final {
  std::shared_ptr<const MeshData> mesh;
  std::shared_ptr<const Material> material;
  glm::mat4 transform{1.0f};
};

}  // namespace wyrm::render3d

namespace wyrm {

// CPU-authored scene data can be shared across renderers and uploaded lazily.
struct Scene final {
  render3d::Camera camera;
  std::vector<render3d::SceneObject> objects;
  render3d::Lighting lighting;
  render3d::SkySettings sky;
};

}  // namespace wyrm
namespace wyrm::render3d {

// ACES uses the per-channel Narkowicz fit; Linear bypasses the curve.
// Both paths apply the sRGB display transfer after exposure.
enum class ToneMap : std::uint32_t { ACES = 0, Linear = 1 };

enum class DebugView : std::uint32_t {
  Final = 0,
  Linear = 1,
  Normal = 2,
  Roughness = 3,
  Depth = 4,
  Shadow = 5,
  AO = 6,
  Bloom = 7,
  Metallic = 8,
  Albedo = 9,
};

struct RenderSettings final {
  bool ibl = true;
  bool ao = true;
  bool volume = true;
  bool bloom = true;
  bool aa = true;
  bool pointGlow = true;
  bool fog = true;
  // Fixed gain of 2^EV after scene-linear bloom composition. Applications choose
  // their own exposure; the neutral default leaves independent HDR scenes at 1x.
  float exposureEV = 0.0f;  // setSettings accepts [-16,+16] stops
  ToneMap toneMap = ToneMap::ACES;
  DebugView debugView = DebugView::Final;
  // Positive angles yaw the environment about world +Y using the right-handed convention.
  float iblRotationRadians = 0.0f;
};
}  // namespace wyrm::render3d

namespace wyrm::graphics {
class Device;
}

namespace wyrm::render3d {

// Device must outlive Renderer. Use both on the same thread. Uploaded meshes and
// materials are retained for the renderer's lifetime; textures are cached by path
// and color space. Replacing a file on disk does not invalidate an existing upload.
class Renderer final {
 public:
  explicit Renderer(graphics::Device& device);
  ~Renderer();

  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;
  Renderer(Renderer&&) = delete;
  Renderer& operator=(Renderer&&) = delete;

  // Draws a complete frame through HDR, graph, tone-map and optional AA.
  void renderFrame(const wyrm::Scene& scene);
  void setSettings(const RenderSettings& settings);
  [[nodiscard]] const RenderSettings& settings() const noexcept;
  // Actual executed graph dump from the latest renderFrame call.
  [[nodiscard]] const std::string& lastGraph() const noexcept;
  // Stable JSON for effective settings and fixed tuning values.
  [[nodiscard]] std::string settingsJson() const;
  // Test-only synchronous pre-exposure/pre-tone-map linear RGBA16F readback.
  // Returns width*height row-major RGBA32F values from resolved HDR (no bloom).
  [[nodiscard]] std::vector<glm::vec4> readLinear();
  // Draws only the sky over the existing target; legacy independent entry point.
  void drawBackground(const wyrm::Scene& scene);
  // Draws scene meshes into the existing target; legacy independent entry point.
  void draw(const wyrm::Scene& scene);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::render3d
