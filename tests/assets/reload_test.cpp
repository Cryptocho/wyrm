#include "glb_fixture.hpp"
#include "scene_assets.hpp"

#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using wyrm::graphics::Pixel;
using wyrm::render3d::SceneObject;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

struct Options final {
  std::filesystem::path normal;
  std::filesystem::path wide;
  std::filesystem::path scratch;
};

Options parseOptions(int argc, char** argv) {
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    require(i + 1 < argc, "option requires a value");
    const std::filesystem::path value(argv[++i]);
    if (arg == "--normal-glb") options.normal = value;
    else if (arg == "--wide-glb") options.wide = value;
    else if (arg == "--scratch-dir") options.scratch = value;
    else throw std::invalid_argument("unknown option: " + std::string(arg));
  }
  require(!options.scratch.empty(), "missing --scratch-dir");
  require(options.normal.empty() == options.wide.empty(),
          "--normal-glb and --wide-glb must be supplied together");
  if (!options.normal.empty()) {
    require(std::filesystem::is_regular_file(options.normal), "normal GLB fixture does not exist");
    require(std::filesystem::is_regular_file(options.wide), "wide GLB fixture does not exist");
  }
  return options;
}

void copyFixture(const std::filesystem::path& fixture, const std::filesystem::path& destination) {
  std::filesystem::copy_file(fixture, destination, std::filesystem::copy_options::overwrite_existing);
}

void prepareFixtures(const Options& options, const std::filesystem::path& normal,
                    const std::filesystem::path& wide) {
  std::filesystem::create_directories(normal.parent_path());
  std::filesystem::create_directories(wide.parent_path());
  if (options.normal.empty()) {
    using wyrm::test::assets::FixtureKind;
    wyrm::test::assets::GlbBuilder{}.write(normal, FixtureKind::Nominal);
    wyrm::test::assets::GlbBuilder{}.write(wide, FixtureKind::AlternateVersion);
  } else {
    copyFixture(options.normal, normal);
    copyFixture(options.wide, wide);
  }
}

bool sameObjects(const std::vector<SceneObject>& left, const std::vector<SceneObject>& right) {
  if (left.size() != right.size()) return false;
  for (std::size_t i = 0; i < left.size(); ++i) {
    if (left[i].mesh.get() != right[i].mesh.get() || left[i].material.get() != right[i].material.get() ||
        left[i].name != right[i].name) return false;
    for (std::size_t column = 0; column < 4; ++column)
      for (std::size_t row = 0; row < 4; ++row)
        if (left[i].transform[column][row] != right[i].transform[column][row]) return false;
  }
  return true;
}

bool sameCamera(const wyrm::render3d::Camera& a, const wyrm::render3d::Camera& b) {
  return a.position == b.position && a.target == b.target && a.up == b.up &&
         a.verticalFovRadians == b.verticalFovRadians && a.nearPlane == b.nearPlane &&
         a.farPlane == b.farPlane;
}

bool sameLighting(const wyrm::render3d::Lighting& a, const wyrm::render3d::Lighting& b) {
  if (a.ambientColor != b.ambientColor || a.directional.direction != b.directional.direction ||
      a.directional.color != b.directional.color || a.directional.intensity != b.directional.intensity ||
      a.directional.shadowExtent != b.directional.shadowExtent ||
      a.directional.shadowNear != b.directional.shadowNear ||
      a.directional.shadowFar != b.directional.shadowFar ||
      a.directional.shadowMapSize != b.directional.shadowMapSize ||
      a.pointLightCount != b.pointLightCount) return false;
  for (std::size_t i = 0; i < a.pointLights.size(); ++i) {
    const auto& left = a.pointLights[i];
    const auto& right = b.pointLights[i];
    if (left.position != right.position || left.color != right.color || left.intensity != right.intensity ||
        left.range != right.range || left.glowRadius != right.glowRadius) return false;
  }
  return true;
}

bool sameSky(const wyrm::render3d::SkySettings& a, const wyrm::render3d::SkySettings& b) {
  return a.enabled == b.enabled && a.zenithColor == b.zenithColor &&
         a.horizonColor == b.horizonColor && a.starColor == b.starColor &&
         a.fogColor == b.fogColor && a.starDensity == b.starDensity &&
         a.fogDensity == b.fogDensity;
}

bool sameRenderSettings(const wyrm::render3d::RenderSettings& a,
                       const wyrm::render3d::RenderSettings& b) {
  return a.ibl == b.ibl && a.ao == b.ao && a.volume == b.volume &&
         a.bloom == b.bloom && a.aa == b.aa && a.pointGlow == b.pointGlow &&
         a.fog == b.fog && a.exposureEV == b.exposureEV && a.toneMap == b.toneMap &&
         a.debugView == b.debugView && a.iblRotationRadians == b.iblRotationRadians;
}

void requireFixedState(const wyrm::Scene& scene, const wyrm::render3d::Camera& camera,
                       const wyrm::render3d::Lighting& lighting,
                       const wyrm::render3d::SkySettings& sky,
                       const wyrm::render3d::Renderer& renderer,
                       const wyrm::render3d::RenderSettings& settings,
                       std::string_view stage) {
  require(sameCamera(scene.camera, camera), std::string(stage) + " changed the camera");
  require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          std::string(stage) + " changed lighting or sky settings");
  require(sameRenderSettings(renderer.settings(), settings),
          std::string(stage) + " changed typed renderer settings");
}

std::vector<Pixel> readPixels(const wyrm::graphics::Device& device) {
  const auto pixels = device.pixels();
  return {pixels.begin(), pixels.end()};
}

std::size_t changedPixelCount(const std::vector<Pixel>& a, const std::vector<Pixel>& b) {
  require(a.size() == b.size(), "rendered image extents differ");
  std::size_t changed = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i] != b[i]) ++changed;
  return changed;
}

struct Counts final {
  wyrm::render3d::CacheStats cache{};
  wyrm::graphics::ResourceStats device{};
};

Counts counts(const wyrm::render3d::Renderer& renderer, const wyrm::graphics::Device& device) {
  return {renderer.cacheStats(), device.resourceStats()};
}

struct PeakCounts final {
  std::uint64_t meshes = 0;
  std::uint64_t materials = 0;
  std::uint64_t images = 0;
  std::uint64_t textures = 0;
  std::uint64_t buffers = 0;

  void observe(const Counts& value) {
    meshes = std::max(meshes, value.cache.cachedMeshes);
    materials = std::max(materials, value.cache.cachedMaterials);
    images = std::max(images, value.cache.cachedImages);
    textures = std::max(textures, value.device.textures);
    buffers = std::max(buffers, value.device.buffers);
  }
};

void requireSameSettledCounts(const Counts& baseline, const Counts& settled) {
  require(baseline.cache.cachedMeshes == settled.cache.cachedMeshes &&
              baseline.cache.cachedMaterials == settled.cache.cachedMaterials &&
              baseline.cache.cachedImages == settled.cache.cachedImages,
          "settled asset-cache counts changed after reloads");
  require(baseline.device == settled.device,
          "settled device resource counts changed after reloads");
}

bool reloadOne(wyrm::examples::SceneSetup& setup, wyrm::render3d::Renderer& renderer,
               const std::filesystem::path& path, std::string* error = nullptr) {
  const std::vector<std::filesystem::path> paths{path};
  auto results = wyrm::examples::reloadSceneComponents(setup, renderer, paths);
  if (results.size() != 1) {
    if (error) *error = "one component reload did not return exactly one result";
    return false;
  }
  if (error) *error = results.front().error;
  return results.front().committed;
}

void externalAssetPinProbe(const wyrm::Scene& scene, wyrm::render3d::Renderer& renderer,
                           wyrm::graphics::Device& device,
                           const std::filesystem::path& logicalAssetPath,
                           const wyrm::render3d::RenderSettings& settings) {
  wyrm::assets::Asset retained = wyrm::assets::loadGlb(logicalAssetPath);
  wyrm::Scene retainedScene = scene;
  retainedScene.objects = retained.objects;
  renderer.prepareScene(retainedScene);
  renderer.renderFrame(retainedScene);
  require(sameRenderSettings(renderer.settings(), settings),
          "preparing an externally pinned Asset changed typed renderer settings");

  retainedScene.objects.clear();
  wyrm::Scene emptyScene = scene;
  emptyScene.objects.clear();
  renderer.prepareScene(emptyScene);
  renderer.renderFrame(emptyScene);
  renderer.collectGarbage();
  device.collectGarbage();
  const auto whilePinned = renderer.cacheStats();
  require(whilePinned.cachedMeshes > 0,
          "externally held Asset did not retain its uploaded cache generation");

  retained = {};
  renderer.collectGarbage();
  device.collectGarbage();
  const auto afterRelease = renderer.cacheStats();
  require(whilePinned.cachedMeshes > afterRelease.cachedMeshes,
          "releasing the external Asset did not prune its unpinned cache generation");
  require(whilePinned.cachedMaterials >= afterRelease.cachedMaterials &&
              whilePinned.cachedImages >= afterRelease.cachedImages,
          "releasing the external Asset increased cached materials or images");
  require(sameRenderSettings(renderer.settings(), settings),
          "external Asset pin probe changed typed renderer settings");
}

void run(const Options& options) {
  const auto fixtureDirectory = options.scratch / "fixtures";
  const auto normalFixture = fixtureDirectory / "normal" / "meridian.glb";
  const auto wideFixture = fixtureDirectory / "wide" / "meridian.glb";
  const auto runtimeDirectory = options.scratch / "runtime";
  const auto logicalAssetPath = runtimeDirectory / "meridian.glb";
  const auto evidenceDirectory = options.scratch / "evidence";
  std::filesystem::create_directories(runtimeDirectory);
  std::filesystem::create_directories(evidenceDirectory);
  prepareFixtures(options, normalFixture, wideFixture);
  copyFixture(normalFixture, logicalAssetPath);

  wyrm::Scene pinBaseScene;

  bool validation = false;
#if defined(WYRM_DEFAULT_VALIDATION) && WYRM_DEFAULT_VALIDATION
  validation = true;
#endif
  wyrm::graphics::Device device({.extent = {960, 540}, .enableValidation = validation,
                                 .framesInFlight = 2});
  wyrm::render3d::Renderer renderer(device);
  wyrm::render3d::RenderSettings settings;
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
  renderer.setSettings(settings);
  const auto configuredSettings = renderer.settings();

  externalAssetPinProbe(pinBaseScene, renderer, device, logicalAssetPath, configuredSettings);

  auto setup = wyrm::examples::makeSceneWithAssets(runtimeDirectory, "meridian");
  auto& scene = setup.scene;
  const auto camera = scene.camera;
  const auto lighting = scene.lighting;
  const auto sky = scene.sky;
  const auto initialReloads = wyrm::examples::initializeSceneAssets(
      setup, renderer, std::vector<std::filesystem::path>{logicalAssetPath});
  require(initialReloads.size() == 1, "initial asset setup did not return one reload result");
  require(initialReloads.front().committed,
          initialReloads.front().error.empty() ? "initial component reload failed" :
                                                initialReloads.front().error);
  requireFixedState(scene, camera, lighting, sky, renderer, configuredSettings,
                    "initial component setup");
  renderer.renderFrame(scene);
  require(!readPixels(device).empty(), "first imported-GLB frame returned no pixels");
  device.savePng(evidenceDirectory / "initial-meridian.png");

  const auto normalPixels = readPixels(device);
  device.savePng(evidenceDirectory / "normal.png");

  copyFixture(wideFixture, logicalAssetPath);
  std::string error;
  require(reloadOne(setup, renderer, logicalAssetPath, &error),
          error.empty() ? "wide meridian reload failed" : error);
  requireFixedState(scene, camera, lighting, sky, renderer, configuredSettings,
                    "wide component reload");
  renderer.renderFrame(scene);
  const auto widePixels = readPixels(device);
  device.savePng(evidenceDirectory / "wide.png");
  const auto visualDelta = changedPixelCount(normalPixels, widePixels);
  require(visualDelta > 0, "normal and wide GLB variants rendered identical pixels");

  copyFixture(normalFixture, logicalAssetPath);
  require(reloadOne(setup, renderer, logicalAssetPath, &error),
          error.empty() ? "failed to restore normal meridian before stress reloads" : error);
  renderer.renderFrame(scene);
  renderer.renderFrame(scene);
  renderer.collectGarbage();
  device.collectGarbage();
  const Counts baseline = counts(renderer, device);

  PeakCounts peak;
  peak.observe(baseline);
  constexpr std::size_t reloadCount = 24;
  for (std::size_t i = 0; i < reloadCount; ++i) {
    copyFixture(i % 2 == 0 ? wideFixture : normalFixture, logicalAssetPath);
    error.clear();
    require(reloadOne(setup, renderer, logicalAssetPath, &error),
            error.empty() ? "alternating GLB hot replacement failed" : error);
    requireFixedState(scene, camera, lighting, sky, renderer, configuredSettings,
                      "alternating component reload");
    peak.observe(counts(renderer, device));
    renderer.renderFrame(scene);
    peak.observe(counts(renderer, device));
    renderer.renderFrame(scene);
    peak.observe(counts(renderer, device));
  }
  renderer.collectGarbage();
  device.collectGarbage();
  const Counts settled = counts(renderer, device);
  requireSameSettledCounts(baseline, settled);
  std::cout << "reload_peak cached(mesh/material/image)=" << peak.meshes << '/'
            << peak.materials << '/' << peak.images << " device(texture/buffer)="
            << peak.textures << '/' << peak.buffers << '\n';

  // A corrupt candidate must not alter either the displayed frame or the live scene;
  // the same component path must remain retryable once valid bytes return.
  copyFixture(normalFixture, logicalAssetPath);
  error.clear();
  require(reloadOne(setup, renderer, logicalAssetPath, &error),
          error.empty() ? "failed to restore normal variant before corruption check" : error);
  renderer.renderFrame(scene);
  const auto lastGoodPixels = readPixels(device);
  auto objectsBeforeFailure = scene.objects;
  const auto cameraBeforeFailure = scene.camera;
  {
    std::ofstream corrupt(logicalAssetPath, std::ios::binary | std::ios::trunc);
    require(corrupt.good(), "could not create corrupted runtime GLB");
    corrupt << "not a GLB: deliberate transactional reload failure\n";
    require(corrupt.good(), "could not write corrupted runtime GLB");
  }
  error.clear();
  require(!reloadOne(setup, renderer, logicalAssetPath, &error),
          "corrupted GLB unexpectedly replaced the active component");
  require(!error.empty(), "failed replacement returned no error diagnostic");
  require(sameObjects(scene.objects, objectsBeforeFailure),
          "failed replacement changed the active scene object handles");
  require(sameCamera(scene.camera, cameraBeforeFailure),
          "failed replacement changed the active scene camera");
  requireFixedState(scene, camera, lighting, sky, renderer, configuredSettings,
                    "failed component reload");
  require(readPixels(device) == lastGoodPixels,
          "failed reload changed the already rendered frame");
  renderer.renderFrame(scene);
  const auto retainedPixels = readPixels(device);
  device.savePng(evidenceDirectory / "retained-after-corrupt.png");
  require(retainedPixels == lastGoodPixels, "failed reload did not preserve the last rendered frame");
  objectsBeforeFailure.clear();

  copyFixture(wideFixture, logicalAssetPath);
  error.clear();
  require(reloadOne(setup, renderer, logicalAssetPath, &error),
          error.empty() ? "valid replacement did not recover after corruption" : error);
  requireFixedState(scene, camera, lighting, sky, renderer, configuredSettings,
                    "post-failure retry");
  renderer.renderFrame(scene);
  const auto recoveredPixels = readPixels(device);
  device.savePng(evidenceDirectory / "recovered-wide.png");
  require(changedPixelCount(lastGoodPixels, recoveredPixels) > 0,
          "valid replacement after corruption did not change rendered pixels");
  renderer.collectGarbage();
  device.collectGarbage();
  requireSameSettledCounts(baseline, counts(renderer, device));

  std::cout << "visual_delta_pixels=" << visualDelta << " reload_round_trips=" << reloadCount
            << " frames_in_flight=2 corrupt_retained_frame=true retry=true\n";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    run(parseOptions(argc, argv));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "asset reload test: " << error.what() << '\n';
    return 1;
  }
}
