#include <wyrm/assets.hpp>
#include <wyrm/assets/component_selection.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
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
  require(!options.normal.empty(), "missing --normal-glb");
  require(!options.wide.empty(), "missing --wide-glb");
  require(!options.scratch.empty(), "missing --scratch-dir");
  require(std::filesystem::is_regular_file(options.normal), "normal GLB fixture does not exist");
  require(std::filesystem::is_regular_file(options.wide), "wide GLB fixture does not exist");
  return options;
}


void copyFixture(const std::filesystem::path& fixture, const std::filesystem::path& logicalPath) {
  std::filesystem::copy_file(fixture, logicalPath, std::filesystem::copy_options::overwrite_existing);
}

std::vector<wyrm::assets::ProceduralIndexSpan> allIndexSpans(const std::vector<SceneObject>& objects) {
  std::vector<wyrm::assets::ProceduralIndexSpan> spans;
  spans.reserve(objects.size());
  for (std::size_t i = 0; i < objects.size(); ++i) {
    require(objects[i].mesh != nullptr, "seed GLB contains a null mesh");
    spans.push_back({i, 0, objects[i].mesh->indices.size()});
  }
  return spans;
}

bool sameObjects(const std::vector<SceneObject>& left, const std::vector<SceneObject>& right) {
  if (left.size() != right.size()) return false;
  for (std::size_t i = 0; i < left.size(); ++i) {
    if (left[i].mesh.get() != right[i].mesh.get() || left[i].material.get() != right[i].material.get() ||
        left[i].name != right[i].name) return false;
    for (std::size_t column = 0; column < 4; ++column) {
      for (std::size_t row = 0; row < 4; ++row) {
        if (left[i].transform[column][row] != right[i].transform[column][row]) return false;
      }
    }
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

std::vector<Pixel> readPixels(const wyrm::graphics::Device& device) {
  const auto span = device.pixels();
  return {span.begin(), span.end()};
}

std::size_t changedPixelCount(const std::vector<Pixel>& a, const std::vector<Pixel>& b) {
  require(a.size() == b.size(), "rendered image extents differ");
  std::size_t changed = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i] != b[i]) ++changed;
  }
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
  std::uint64_t cachedMeshes = 0;
  std::uint64_t cachedMaterials = 0;
  std::uint64_t cachedImages = 0;
  std::uint64_t textures = 0;
  std::uint64_t buffers = 0;
  std::uint64_t samplers = 0;
  std::uint64_t pipelines = 0;

  void observe(const Counts& current) {
    cachedMeshes = std::max(cachedMeshes, current.cache.cachedMeshes);
    cachedMaterials = std::max(cachedMaterials, current.cache.cachedMaterials);
    cachedImages = std::max(cachedImages, current.cache.cachedImages);
    textures = std::max(textures, current.device.textures);
    buffers = std::max(buffers, current.device.buffers);
    samplers = std::max(samplers, current.device.samplers);
    pipelines = std::max(pipelines, current.device.pipelines);
  }
};

void requireSameSettledCounts(const Counts& baseline, const Counts& settled) {
  require(baseline.cache.cachedMeshes == settled.cache.cachedMeshes,
          "settled cached mesh count grew or changed after reloads");
  require(baseline.cache.cachedMaterials == settled.cache.cachedMaterials,
          "settled cached material count grew or changed after reloads");
  require(baseline.cache.cachedImages == settled.cache.cachedImages,
          "settled cached image count grew or changed after reloads");
  require(baseline.device == settled.device,
          "settled LVK resource counts grew or changed after reloads");
}

void printCounts(std::string_view label, const Counts& value) {
  std::cout << label << " cached(mesh/material/image)=" << value.cache.cachedMeshes << '/'
            << value.cache.cachedMaterials << '/' << value.cache.cachedImages
            << " device(texture/buffer/sampler/pipeline)=" << value.device.textures << '/'
            << value.device.buffers << '/' << value.device.samplers << '/' << value.device.pipelines
            << " uploads(mesh/material/image)=" << value.cache.meshUploads << '/'
            << value.cache.materialUploads << '/' << value.cache.imageUploads
            << " hits=" << value.cache.cacheHits << '\n';
}
void printPeakCounts(std::string_view label, const PeakCounts& peak) {
  std::cout << label << " cached(mesh/material/image)=" << peak.cachedMeshes << '/'
            << peak.cachedMaterials << '/' << peak.cachedImages
            << " device(texture/buffer/sampler/pipeline)=" << peak.textures << '/'
            << peak.buffers << '/' << peak.samplers << '/' << peak.pipelines << '\n';
}

void partialImportedMeshProbe(const std::vector<SceneObject>& base, const wyrm::Scene& sceneTemplate,
                              wyrm::render3d::Renderer& renderer, wyrm::graphics::Device& device,
                              std::string_view component, const std::filesystem::path& logicalAssetPath,
                              const std::filesystem::path& imageDirectory,
                              const std::string& settingsAfterFirstFrame) {
  require(!base.empty(), "partial mesh probe requires imported base objects");
  const auto largest = std::max_element(base.begin(), base.end(), [](const SceneObject& a, const SceneObject& b) {
    return a.mesh->indices.size() < b.mesh->indices.size();
  });
  require(largest != base.end() && largest->mesh && largest->mesh->indices.size() >= 6,
          "no imported mesh has enough triangles for a partial-removal probe");
  const std::size_t objectIndex = static_cast<std::size_t>(largest - base.begin());
  const auto& sourceMesh = *largest->mesh;
  std::size_t removeIndexCount = ((sourceMesh.indices.size() / 2) / 3) * 3;
  if (removeIndexCount < 3) removeIndexCount = 3;
  if (removeIndexCount >= sourceMesh.indices.size()) removeIndexCount = sourceMesh.indices.size() - 3;
  require(removeIndexCount > 0 && removeIndexCount < sourceMesh.indices.size() &&
              removeIndexCount % 3 == 0,
          "partial mesh probe did not select a proper triangle subrange");

  wyrm::Scene originalOnly = sceneTemplate;
  originalOnly.objects = {*largest};
  renderer.prepareScene(originalOnly);
  renderer.renderFrame(originalOnly);
  const auto originalPixels = readPixels(device);
  device.savePng(imageDirectory / "partial-import-original.png");

  const std::vector<wyrm::assets::ProceduralIndexSpan> partialSpan{
      {objectIndex, 0, removeIndexCount}};
  wyrm::Scene partialCandidate = sceneTemplate;
  partialCandidate.objects = base;
  require(wyrm::assets::replaceComponent(partialCandidate, renderer, base, component,
                                         logicalAssetPath, partialSpan),
          "public component replacement failed to trim a partial imported-mesh range");
  require(partialCandidate.objects.size() > objectIndex,
          "partial replacement removed the imported object instead of retaining a clipped mesh");
  const auto& trimmed = partialCandidate.objects[objectIndex];
  require(trimmed.mesh && trimmed.mesh->assetId.starts_with(
                               wyrm::assets::kProceduralTrimAssetPrefix),
          "trimmed imported mesh has no derived-resource identity");
  require(trimmed.mesh->assetId != sourceMesh.assetId,
          "trimmed imported mesh reused its original resource identity");
  require(trimmed.mesh->indices.size() == sourceMesh.indices.size() - removeIndexCount,
          "trimmed imported mesh did not remove exactly the requested index range");

  wyrm::Scene repeatedCandidate = sceneTemplate;
  repeatedCandidate.objects = base;
  require(wyrm::assets::replaceComponent(repeatedCandidate, renderer, base, component,
                                         logicalAssetPath, partialSpan),
          "repeated partial component replacement failed");
  require(repeatedCandidate.objects.size() > objectIndex &&
              repeatedCandidate.objects[objectIndex].mesh &&
              repeatedCandidate.objects[objectIndex].mesh->assetId == trimmed.mesh->assetId,
          "identical partial index ranges did not produce a stable derived mesh identity");

  wyrm::Scene trimmedOnly = sceneTemplate;
  trimmedOnly.objects = {trimmed};
  renderer.prepareScene(trimmedOnly);
  renderer.renderFrame(trimmedOnly);
  const auto trimmedPixels = readPixels(device);
  device.savePng(imageDirectory / "partial-import-trimmed.png");
  const auto changed = changedPixelCount(originalPixels, trimmedPixels);
  require(changed > 0,
          "rendering the partially removed imported mesh reused its previously uploaded full index buffer");
  require(renderer.settingsJson() == settingsAfterFirstFrame,
          "partial-mesh preparation changed renderer settings");
  std::cout << "partial_trim source_indices=" << sourceMesh.indices.size()
            << " removed_indices=" << removeIndexCount
            << " retained_indices=" << trimmed.mesh->indices.size()
            << " changed_pixels=" << changed << " stable_distinct_id=true" << '\n';
}

void externalAssetPinProbe(wyrm::Scene& activeScene, wyrm::render3d::Renderer& renderer,
                           wyrm::graphics::Device& device, const std::filesystem::path& logicalAssetPath,
                           const std::string& settingsAfterFirstFrame) {
  wyrm::assets::Asset retainedAsset = wyrm::assets::loadGlb(logicalAssetPath);
  wyrm::Scene retainedScene = activeScene;
  retainedScene.objects = retainedAsset.objects;
  renderer.prepareScene(retainedScene);
  renderer.renderFrame(retainedScene);
  require(renderer.settingsJson() == settingsAfterFirstFrame,
          "preparing a pinned Asset changed renderer settings");

  retainedScene.objects.clear();
  activeScene.objects.clear();
  wyrm::Scene emptyScene = activeScene;
  emptyScene.objects.clear();
  renderer.prepareScene(emptyScene);
  renderer.renderFrame(emptyScene);
  renderer.collectGarbage();
  device.collectGarbage();
  const auto whilePinned = renderer.cacheStats();
  require(whilePinned.cachedMeshes > 0,
          "live external Asset handle did not retain its uploaded mesh cache generation");

  retainedAsset = {};
  renderer.collectGarbage();
  device.collectGarbage();
  const auto afterRelease = renderer.cacheStats();
  require(whilePinned.cachedMeshes > afterRelease.cachedMeshes,
          "released external Asset handle did not allow its unused mesh generation to be pruned");
  require(whilePinned.cachedMaterials >= afterRelease.cachedMaterials &&
              whilePinned.cachedImages >= afterRelease.cachedImages,
          "released external Asset handle increased cached materials or images");
  require(renderer.settingsJson() == settingsAfterFirstFrame,
          "external Asset pin probe changed renderer settings");
  std::cout << "external_asset_pin cached(mesh/material/image)="
            << whilePinned.cachedMeshes << '/' << whilePinned.cachedMaterials << '/'
            << whilePinned.cachedImages << " released="
            << afterRelease.cachedMeshes << '/' << afterRelease.cachedMaterials << '/'
            << afterRelease.cachedImages << '\n';
}

void run(const Options& options) {
  constexpr std::string_view component = "meridian";
  const std::filesystem::path runtimeDirectory = options.scratch / "runtime";
  const std::filesystem::path logicalAssetPath = runtimeDirectory / "meridian.glb";
  const std::filesystem::path imageDirectory = options.scratch / "evidence";
  std::filesystem::create_directories(runtimeDirectory);
  std::filesystem::create_directories(imageDirectory);

  copyFixture(options.normal, logicalAssetPath);
  wyrm::assets::Asset seed = wyrm::assets::loadGlb(logicalAssetPath);
  std::vector<SceneObject> proceduralBase = seed.objects;
  std::vector<wyrm::assets::ProceduralIndexSpan> spans = allIndexSpans(proceduralBase);

  wyrm::Scene scene;
  scene.camera.position = {3.0f, 4.55f, 11.0f};
  scene.camera.target = {0.0f, 2.64f, 0.0f};
  scene.camera.up = {0.0f, 1.0f, 0.0f};
  scene.camera.verticalFovRadians = glm::radians(34.0f);
  scene.lighting.ambientColor = {0.12f, 0.14f, 0.16f};
  scene.lighting.directional.shadowMapSize = 128;
  scene.sky.fogDensity = 0.0f;
  scene.objects = proceduralBase;
  const auto camera = scene.camera;
  const auto lighting = scene.lighting;
  const auto sky = scene.sky;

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
  renderer.prepareScene(scene);
  renderer.renderFrame(scene);
  require(!readPixels(device).empty(), "first valid imported-GLB frame returned no pixels");
  device.savePng(imageDirectory / "pre-reload-imported.png");
  const std::string settingsAfterFirstFrame = renderer.settingsJson();
  partialImportedMeshProbe(proceduralBase, scene, renderer, device, component,
                           logicalAssetPath, imageDirectory, settingsAfterFirstFrame);

  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "initial normal meridian replacement failed");
  require(sameCamera(scene.camera, camera), "initial replacement changed the camera");
  require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          "initial replacement changed scene lighting or sky");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "initial replacement changed renderer settings");
  renderer.renderFrame(scene);
  const auto normalPixels = readPixels(device);
  device.savePng(imageDirectory / "normal.png");

  copyFixture(options.wide, logicalAssetPath);
  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "wide meridian replacement failed");
  require(sameCamera(scene.camera, camera), "successful replacement changed the camera");
  require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          "successful replacement changed scene lighting or sky");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "successful replacement changed renderer settings");
  renderer.renderFrame(scene);
  const auto widePixels = readPixels(device);
  device.savePng(imageDirectory / "wide.png");
  const std::size_t visualDelta = changedPixelCount(normalPixels, widePixels);
  require(visualDelta > 0, "normal and wide tick variants produced identical rendered pixels");
  std::cout << "visual_delta_pixels=" << visualDelta << '\n';
  externalAssetPinProbe(scene, renderer, device, logicalAssetPath, settingsAfterFirstFrame);
  copyFixture(options.wide, logicalAssetPath);
  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "failed to restore the active wide scene after the external Asset pin probe");
  require(sameCamera(scene.camera, camera) &&
              sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          "restoring the active scene after the pin probe changed camera, lighting, or sky");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "restoring the active scene after the pin probe changed renderer settings");
  renderer.renderFrame(scene);

  // First verify that the temporary imported normal seed is retired. The active
  // wide scene remains valid, but no external Asset handle should pin normal.
  renderer.collectGarbage();
  device.collectGarbage();
  const Counts withImportedSeed = counts(renderer, device);
  printCounts("two imported generations before seed release", withImportedSeed);
  seed = {};
  proceduralBase.clear();
  spans.clear();
  renderer.collectGarbage();
  device.collectGarbage();
  const Counts oneAssetGeneration = counts(renderer, device);
  printCounts("after imported seed release", oneAssetGeneration);
  require(oneAssetGeneration.cache.cachedMeshes < withImportedSeed.cache.cachedMeshes &&
              oneAssetGeneration.cache.cachedMaterials < withImportedSeed.cache.cachedMaterials &&
              oneAssetGeneration.cache.cachedImages < withImportedSeed.cache.cachedImages,
          "released imported seed generation remained pinned in the renderer cache");
  require(oneAssetGeneration.device.textures < withImportedSeed.device.textures &&
              oneAssetGeneration.device.buffers < withImportedSeed.device.buffers,
          "released imported seed generation did not retire its GPU resources");

  // Keep a tiny synthetic procedural base for the stress loop so its caller-owned
  // base cannot pin either imported tick variant while both are alternated.
  auto syntheticMesh = std::make_shared<wyrm::render3d::MeshData>();
  syntheticMesh->vertices = {{{0.0f, 100.0f, 0.0f}, {0, 0, 1}, {0, 0}},
                             {{1.0f, 100.0f, 0.0f}, {0, 0, 1}, {1, 0}},
                             {{0.0f, 101.0f, 0.0f}, {0, 0, 1}, {0, 1}},
                             {{2.0f, 100.0f, 0.0f}, {0, 0, 1}, {0, 0}},
                             {{3.0f, 100.0f, 0.0f}, {0, 0, 1}, {1, 0}},
                             {{2.0f, 101.0f, 0.0f}, {0, 0, 1}, {0, 1}}};
  syntheticMesh->indices = {0, 1, 2, 3, 4, 5};
  auto syntheticMaterial = std::make_shared<wyrm::render3d::Material>();
  syntheticMaterial->baseColor = {0.16f, 0.18f, 0.2f, 1.0f};
  proceduralBase.push_back({syntheticMesh, syntheticMaterial, glm::mat4(1.0f),
                            "meridian-stress-seed"});
  spans.push_back({0, 0, 3});
  copyFixture(options.wide, logicalAssetPath);
  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "failed to establish the synthetic-seed reload baseline");
  require(sameCamera(scene.camera, camera) &&
              sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky) &&
              sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "synthetic-seed baseline replacement changed camera or settings");
  renderer.renderFrame(scene);
  renderer.collectGarbage();
  device.collectGarbage();
  const Counts baseline = counts(renderer, device);
  printCounts("single-generation stress baseline", baseline);

  // Sample live resources at prepare/commit, after the first submission, and after
  // both slots have submitted the new version; collect only after all 24 rounds.
  PeakCounts peakPrepare;
  PeakCounts peakAfterFirstSubmit;
  PeakCounts peakAfterTwoSlots;
  peakPrepare.observe(baseline);
  peakAfterFirstSubmit.observe(baseline);
  peakAfterTwoSlots.observe(baseline);
  renderer.renderFrame(scene);
  renderer.renderFrame(scene);
  constexpr std::size_t reloadCount = 24;
  for (std::size_t i = 0; i < reloadCount; ++i) {
    const bool loadWide = (i % 2) == 1;
    copyFixture(loadWide ? options.wide : options.normal, logicalAssetPath);
    require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                           logicalAssetPath, spans),
            "alternating in-process component replacement failed");
    require(sameCamera(scene.camera, camera), "alternating replacement changed the camera");
    require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
            "alternating replacement changed scene lighting or sky");
    require(sameRenderSettings(renderer.settings(), configuredSettings) &&
                renderer.settingsJson() == settingsAfterFirstFrame,
            "alternating replacement changed renderer settings");
    peakPrepare.observe(counts(renderer, device));
    renderer.renderFrame(scene);
    peakAfterFirstSubmit.observe(counts(renderer, device));
    renderer.renderFrame(scene);
    peakAfterTwoSlots.observe(counts(renderer, device));
  }

  renderer.collectGarbage();
  device.collectGarbage();
  const Counts settled = counts(renderer, device);
  printPeakCounts("peak at prepare/commit", peakPrepare);
  printPeakCounts("peak after first submit", peakAfterFirstSubmit);
  printPeakCounts("peak after two slots", peakAfterTwoSlots);
  printCounts("settled after " + std::to_string(reloadCount) + " reloads", settled);
  requireSameSettledCounts(baseline, settled);


  // The last alternating iteration leaves the wide version active. Restore the
  // normal version before corrupting the same logical file to check rollback.
  copyFixture(options.normal, logicalAssetPath);
  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "failed to restore normal variant before the corruption check");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "corruption-check setup replacement changed renderer settings");
  renderer.renderFrame(scene);
  const auto lastGoodPixels = readPixels(device);
  device.savePng(imageDirectory / "last-good-before-corrupt.png");
  std::vector<SceneObject> objectsBeforeFailure = scene.objects;
  const auto cameraBeforeFailure = scene.camera;
  {
    std::ofstream corrupt(logicalAssetPath, std::ios::binary | std::ios::trunc);
    require(corrupt.good(), "could not create corrupted runtime GLB");
    corrupt << "not a GLB: deliberate transactional reload failure\n";
    require(corrupt.good(), "could not write corrupted runtime GLB");
  }
  std::string corruptError;
  const bool corruptReplacementSucceeded = wyrm::assets::replaceComponent(
      scene, renderer, proceduralBase, component, logicalAssetPath, spans, nullptr, &corruptError);
  std::cout << "corrupt_reload_error=" << corruptError << '\n';
  require(!corruptError.empty(), "failed replacement returned no error diagnostic");
  require(corruptError.find(logicalAssetPath.string()) != std::string::npos,
          "corrupt-input diagnostic did not identify the logical GLB path");
  require(!corruptReplacementSucceeded, "corrupted GLB unexpectedly replaced the active component");
  require(sameObjects(scene.objects, objectsBeforeFailure), "failed replacement mutated the active scene objects");
  require(sameCamera(scene.camera, cameraBeforeFailure), "failed replacement mutated the camera");
  require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          "failed replacement mutated scene lighting or sky");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "failed replacement changed renderer settings");
  renderer.renderFrame(scene);
  const auto retainedPixels = readPixels(device);
  device.savePng(imageDirectory / "retained-after-corrupt.png");
  require(retainedPixels == lastGoodPixels, "failed reload did not preserve the last rendered frame");
  objectsBeforeFailure.clear();

  copyFixture(options.wide, logicalAssetPath);
  require(wyrm::assets::replaceComponent(scene, renderer, proceduralBase, component,
                                         logicalAssetPath, spans),
          "valid replacement did not recover after corrupted input");
  require(sameCamera(scene.camera, camera), "recovery replacement changed the camera");
  require(sameLighting(scene.lighting, lighting) && sameSky(scene.sky, sky),
          "recovery replacement changed scene lighting or sky");
  require(sameRenderSettings(renderer.settings(), configuredSettings) &&
              renderer.settingsJson() == settingsAfterFirstFrame,
          "recovery replacement changed renderer settings");
  renderer.renderFrame(scene);
  const auto recoveredPixels = readPixels(device);
  device.savePng(imageDirectory / "recovered-wide.png");
  require(changedPixelCount(lastGoodPixels, recoveredPixels) > 0,
          "valid replacement after corruption did not change rendered pixels");

  renderer.collectGarbage();
  device.collectGarbage();
  const Counts finalCounts = counts(renderer, device);
  printCounts("final after corrupt+recovery", finalCounts);
  requireSameSettledCounts(baseline, finalCounts);
  std::cout << "reload_round_trips=" << reloadCount
            << " frames_in_flight=2 corrupt_retained_frame=true recovery=true\n";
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
