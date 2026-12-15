#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void checkProjection(const wyrm::render3d::Camera& camera) {
  const auto vp = camera.projection(1.0f) * camera.view();
  const auto project = [&](glm::vec3 p) {
    const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
    return glm::vec3(clip) / clip.w;
  };
  require(std::abs(project({0, 0, -camera.nearPlane}).z) < 0.0001f, "near plane must map to zero");
  require(std::abs(project({0, 0, -camera.farPlane}).z - 1.0f) < 0.0001f, "far plane must map to one");
  require(project({0, 1, -2}).y < 0, "positive world Y must project upward in Vulkan");
  require(project({1, 0, -2}).x > project({1, 0, -4}).x, "perspective must foreshorten distant geometry");
}

float acesReference(float linear) {
  const float x = std::max(linear, 0.0f);
  return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

float srgbReference(float linear) {
  const float value = std::clamp(linear, 0.0f, 1.0f);
  return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

std::uint8_t referenceByte(float linear, float exposureEV = 0.0f) {
  const float exposed = linear * std::exp2(exposureEV);
  return static_cast<std::uint8_t>(std::lround(srgbReference(acesReference(exposed)) * 255.0f));
}

void setEffectsOff(wyrm::render3d::RenderSettings& settings) {
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
}

struct HdrPatch final {
  const char* name;
  glm::vec3 color;
};

void testHdrPatches(const std::filesystem::path& evidencePath, bool validation) {
  using namespace wyrm;
  constexpr core::Extent2D extent{129, 73};
  graphics::Device device({.extent = extent, .enableValidation = validation});
  device.clear({0, 0, 0, 255});
  render3d::Renderer renderer(device);
  auto invalidExposure = renderer.settings();
  invalidExposure.exposureEV = 64.0f;
  bool ev64Rejected = false;
  try {
    renderer.setSettings(invalidExposure);
  } catch (const std::invalid_argument&) {
    ev64Rejected = true;
  }
  require(ev64Rejected && renderer.settings().exposureEV == 0.0f,
          "exposure EV +64 must be rejected without changing the effective settings");

  Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1}, .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;

  const auto mesh = std::make_shared<render3d::MeshData>();
  mesh->vertices = {{{-0.25f, -0.3f, 0.0f}, {0, 0, 1}, {0, 0}},
                    {{0.25f, -0.3f, 0.0f}, {0, 0, 1}, {1, 0}},
                    {{0.25f, 0.3f, 0.0f}, {0, 0, 1}, {1, 1}},
                    {{-0.25f, 0.3f, 0.0f}, {0, 0, 1}, {0, 1}}};
  mesh->indices = {0, 1, 2, 0, 2, 3};

  constexpr std::array<HdrPatch, 7> patches{{
      {"gray_0_18", {0.18f, 0.18f, 0.18f}},
      {"gray_1", {1.0f, 1.0f, 1.0f}},
      {"gray_4", {4.0f, 4.0f, 4.0f}},
      {"gray_16", {16.0f, 16.0f, 16.0f}},
      {"red", {1.0f, 0.0f, 0.0f}},
      {"green", {0.0f, 1.0f, 0.0f}},
      {"blue", {0.0f, 0.0f, 1.0f}},
  }};
  for (std::size_t index = 0; index < patches.size(); ++index) {
    auto material = std::make_shared<render3d::Material>();
    material->baseColor = {0.0f, 0.0f, 0.0f, 1.0f};
    material->emissive = patches[index].color;
    const float x = (static_cast<float>(index) - 3.0f) * 0.8f;
    scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1.0f), {x, 0.0f, -2.0f})});
  }

  auto settings = renderer.settings();
  setEffectsOff(settings);
  settings.exposureEV = 0.0f;
  settings.toneMap = render3d::ToneMap::ACES;
  renderer.setSettings(settings);
  const std::string referenceSettingsJson = renderer.settingsJson();
  renderer.renderFrame(scene);

  const std::vector<glm::vec4> linear = renderer.readLinear();
  const auto display = device.pixels();
  require(linear.size() == static_cast<std::size_t>(extent.width) * extent.height,
          "HDR readback must cover every pixel of the odd-sized render target");
  require(display.size() == linear.size(), "HDR display readback and float target must have matching extents");
  for (const glm::vec4& pixel : linear) {
    require(std::isfinite(pixel.r) && std::isfinite(pixel.g) && std::isfinite(pixel.b) && std::isfinite(pixel.a),
            "HDR output must not contain NaN or infinity");
  }

  struct Sample final {
    std::uint32_t x;
    std::uint32_t y;
    glm::vec3 linear;
    graphics::Pixel displayed;
    graphics::Pixel reference;
    graphics::Pixel ev1Displayed;
    graphics::Pixel ev1Reference;
  };
  std::array<Sample, patches.size()> samples{};
  float maxLinearError = 0.0f;
  unsigned int maxDisplayError = 0;
  for (std::size_t index = 0; index < patches.size(); ++index) {
    const float worldX = (static_cast<float>(index) - 3.0f) * 0.8f;
    const glm::vec4 clip = scene.camera.projection(static_cast<float>(extent.width) / extent.height) *
                           scene.camera.view() * glm::vec4(worldX, 0.0f, -2.0f, 1.0f);
    const float pixelX = (clip.x / clip.w * 0.5f + 0.5f) * extent.width;
    const float pixelY = (1.0f - clip.y / clip.w) * 0.5f * extent.height;
    const auto x = static_cast<std::uint32_t>(pixelX);
    const auto y = static_cast<std::uint32_t>(pixelY);
    const std::size_t offset = static_cast<std::size_t>(y) * extent.width + x;
    const glm::vec4 hdr = linear[offset];
    const graphics::Pixel output = display[offset];
    const graphics::Pixel expected{referenceByte(patches[index].color.r), referenceByte(patches[index].color.g),
                                   referenceByte(patches[index].color.b), 255};
    samples[index] = {x, y, glm::vec3(hdr), output, expected, {}, {}};

    for (int channel = 0; channel < 3; ++channel) {
      const float actual = hdr[channel];
      const float target = patches[index].color[channel];
      require(std::isfinite(actual), "HDR patches must not contain NaN or infinity");
      const float error = std::abs(actual - target);
      maxLinearError = std::max(maxLinearError, error);
      // RGBA16F has at most 1/1024 relative quantization near unit values; allow
      // a small extra margin for shader arithmetic while still detecting clamping.
      require(error <= 0.0015f + target * 0.001f, "linear HDR patch differs from its independent emissive reference");
    }
    const auto byteError = [](std::uint8_t actual, std::uint8_t expectedByte) {
      return static_cast<unsigned int>(std::abs(static_cast<int>(actual) - static_cast<int>(expectedByte)));
    };
    const unsigned int pixelError =
        std::max({byteError(output.r, expected.r), byteError(output.g, expected.g), byteError(output.b, expected.b)});
    require(output.a == 255 && expected.a == 255, "final HDR tone map must write opaque display alpha");
    maxDisplayError = std::max(maxDisplayError, pixelError);
    // One UNORM code is expected from rounding; two also covers half-float input
    // quantization at the 8-bit boundary without masking transfer-function errors.
    require(pixelError <= 2, "final patch differs from independent ACES plus sRGB CPU reference");
  }
  require(samples[2].linear.r > 3.9f && samples[3].linear.r > 15.0f,
          "floating scene color must retain radiance well above one before tone mapping");

  auto exposureSettings = settings;
  exposureSettings.exposureEV = 1.0f;
  renderer.setSettings(exposureSettings);
  renderer.renderFrame(scene);
  const auto exposureLinear = renderer.readLinear();
  const auto exposureDisplay = device.pixels();
  require(exposureLinear.size() == linear.size(), "exposure sample must preserve the odd-size HDR readback extent");
  unsigned int maxExposureByteError = 0;
  for (std::size_t index = 0; index < samples.size(); ++index) {
    const std::size_t offset = static_cast<std::size_t>(samples[index].y) * extent.width + samples[index].x;
    const glm::vec4 hdr = exposureLinear[offset];
    require(glm::all(glm::lessThanEqual(glm::abs(hdr - glm::vec4(samples[index].linear, 1.0f)),
                                        glm::vec4(0.002f))),
            "exposure must leave the pre-exposure linear HDR patches unchanged");
    const graphics::Pixel expected{referenceByte(patches[index].color.r, 1.0f),
                                   referenceByte(patches[index].color.g, 1.0f),
                                   referenceByte(patches[index].color.b, 1.0f), 255};
    const graphics::Pixel actual = exposureDisplay[offset];
    samples[index].ev1Displayed = actual;
    samples[index].ev1Reference = expected;
    const auto channelError = [](std::uint8_t a, std::uint8_t b) {
      return static_cast<unsigned int>(std::abs(static_cast<int>(a) - static_cast<int>(b)));
    };
    const unsigned int error =
        std::max({channelError(actual.r, expected.r), channelError(actual.g, expected.g),
                  channelError(actual.b, expected.b)});
    maxExposureByteError = std::max(maxExposureByteError, error);
    require(error <= 2 && actual.a == 255, "exposed patch differs from independent CPU tone-map reference");
  }
  require(samples[0].ev1Displayed.r > samples[0].displayed.r + 10,
          "one stop of exposure should visibly raise the mid-gray display patch");
  renderer.setSettings(settings);
  renderer.renderFrame(scene);

  auto enabled = settings;
  enabled.ao = true;
  enabled.volume = true;
  enabled.bloom = true;
  renderer.setSettings(enabled);
  renderer.renderFrame(scene);
  const std::string enabledGraph = renderer.lastGraph();
  require(enabledGraph.find("\"ao\"") != std::string::npos &&
              enabledGraph.find("\"scatter\"") != std::string::npos &&
              enabledGraph.find("\"scatter-composite\"") != std::string::npos &&
              enabledGraph.find("\"bloom-down.") != std::string::npos,
          "enabled AO, volume and bloom settings must record their executed odd-size passes");
  const auto enabledLinear = renderer.readLinear();
  require(enabledLinear.size() == linear.size(), "odd-size effect targets must preserve the full-resolution extent");
  for (const glm::vec4& value : enabledLinear) {
    require(std::isfinite(value.r) && std::isfinite(value.g) && std::isfinite(value.b) && std::isfinite(value.a),
            "enabled effects must produce finite output at odd render extents");
  }
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  const std::string disabledGraph = renderer.lastGraph();
  require(disabledGraph.find("\"ao\"") == std::string::npos &&
              disabledGraph.find("\"prepass\"") == std::string::npos &&
              disabledGraph.find("\"scatter\"") == std::string::npos &&
              disabledGraph.find("\"scatter-composite\"") == std::string::npos &&
              disabledGraph.find("\"bloom-down.") == std::string::npos,
          "disabled AO, volume and bloom settings must omit their graph passes");
  const auto restored = renderer.readLinear();
  for (std::size_t index = 0; index < linear.size(); ++index) {
    require(glm::all(glm::lessThanEqual(glm::abs(linear[index] - restored[index]), glm::vec4(0.002f))),
            "disabling effects after an odd-size enabled frame must restore the original HDR output");
  }

  constexpr std::uint32_t stacks = 20;
  constexpr std::uint32_t slices = 40;
  auto sphere = std::make_shared<render3d::MeshData>();
  for (std::uint32_t stack = 0; stack <= stacks; ++stack) {
    const float theta = glm::pi<float>() * static_cast<float>(stack) / stacks;
    for (std::uint32_t slice = 0; slice <= slices; ++slice) {
      const float phi = glm::two_pi<float>() * static_cast<float>(slice) / slices;
      const glm::vec3 normal{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
      sphere->vertices.push_back(
          {normal, normal, {static_cast<float>(slice) / slices, static_cast<float>(stack) / stacks}});
    }
  }
  for (std::uint32_t stack = 0; stack < stacks; ++stack) {
    for (std::uint32_t slice = 0; slice < slices; ++slice) {
      const std::uint32_t a = stack * (slices + 1) + slice;
      const std::uint32_t b = a + slices + 1;
      sphere->indices.insert(sphere->indices.end(), {a, a + 1, b, a + 1, b + 1, b});
    }
  }
  scene.objects.clear();
  scene.camera = {.position = {0, 0, 4}, .target = {0, 0, 0}, .verticalFovRadians = glm::radians(45.0f)};
  scene.sky.enabled = true;
  scene.sky.zenithColor = {0.015f, 0.035f, 0.25f};
  scene.sky.horizonColor = {4.0f, 0.8f, 0.12f};
  scene.sky.starDensity = 0.0f;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  auto sphereSettings = settings;
  sphereSettings.ibl = true;
  renderer.setSettings(sphereSettings);

  struct SphereMetric final {
    float roughness;
    float peak;
    std::uint32_t halfPeakPixels;
  };
  constexpr std::array<float, 4> roughnesses{0.08f, 0.25f, 0.5f, 0.85f};
  std::array<SphereMetric, roughnesses.size()> sphereMetrics{};
  for (std::size_t index = 0; index < roughnesses.size(); ++index) {
    auto material = std::make_shared<render3d::Material>();
    material->baseColor = {0.9f, 0.72f, 0.42f, 1.0f};
    material->metallic = 1.0f;
    material->roughness = roughnesses[index];
    scene.objects = {{sphere, material, glm::mat4(1.0f)}};
    renderer.renderFrame(scene);
    const auto sphereHdr = renderer.readLinear();
    require(sphereHdr.size() == linear.size(), "sphere IBL readback must cover the entire odd-sized target");
    float minLuminance = std::numeric_limits<float>::infinity();
    float peak = 0.0f;
    for (std::uint32_t y = 0; y < extent.height; ++y) {
      for (std::uint32_t x = 0; x < extent.width; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - static_cast<float>(extent.width) * 0.5f;
        const float dy = static_cast<float>(y) + 0.5f - static_cast<float>(extent.height) * 0.5f;
        if (dx * dx + dy * dy > 15.0f * 15.0f) {
          continue;
        }
        const glm::vec4 pixel = sphereHdr[static_cast<std::size_t>(y) * extent.width + x];
        const float luminance = pixel.r * 0.2126f + pixel.g * 0.7152f + pixel.b * 0.0722f;
        require(std::isfinite(luminance), "metal sphere IBL sweep must remain finite");
        minLuminance = std::min(minLuminance, luminance);
        peak = std::max(peak, luminance);
      }
    }
    const float halfPeak = minLuminance + (peak - minLuminance) * 0.5f;
    std::uint32_t halfPeakPixels = 0;
    for (std::uint32_t y = 0; y < extent.height; ++y) {
      for (std::uint32_t x = 0; x < extent.width; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - static_cast<float>(extent.width) * 0.5f;
        const float dy = static_cast<float>(y) + 0.5f - static_cast<float>(extent.height) * 0.5f;
        if (dx * dx + dy * dy > 15.0f * 15.0f) {
          continue;
        }
        const glm::vec4 pixel = sphereHdr[static_cast<std::size_t>(y) * extent.width + x];
        const float luminance = pixel.r * 0.2126f + pixel.g * 0.7152f + pixel.b * 0.0722f;
        halfPeakPixels += luminance >= halfPeak ? 1u : 0u;
      }
    }
    sphereMetrics[index] = {roughnesses[index], peak, halfPeakPixels};
  }
  // A three-percent peak drop and four-pixel footprint growth exceed half-float
  // noise and coarse raster quantization while allowing subtle IBL tuning changes.
  require(sphereMetrics.front().peak > sphereMetrics.back().peak * 1.02f,
          "increasing metallic-sphere roughness should lower the reflected highlight peak");
  require(sphereMetrics.back().halfPeakPixels > sphereMetrics.front().halfPeakPixels + 3,
          "increasing metallic-sphere roughness should broaden the reflected highlight");

  constexpr float angularYaw = 1.05f;
  constexpr std::uint32_t angularStacks = 48;
  constexpr std::uint32_t angularSlices = 96;
  auto angularSphere = std::make_shared<render3d::MeshData>();
  for (std::uint32_t stack = 0; stack <= angularStacks; ++stack) {
    const float theta = glm::pi<float>() * static_cast<float>(stack) / angularStacks;
    for (std::uint32_t slice = 0; slice <= angularSlices; ++slice) {
      const float phi = glm::two_pi<float>() * static_cast<float>(slice) / angularSlices;
      const glm::vec3 normal{std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)};
      angularSphere->vertices.push_back(
          {normal, normal, {static_cast<float>(slice) / angularSlices, static_cast<float>(stack) / angularStacks}});
    }
  }
  for (std::uint32_t stack = 0; stack < angularStacks; ++stack) {
    for (std::uint32_t slice = 0; slice < angularSlices; ++slice) {
      const std::uint32_t a = stack * (angularSlices + 1) + slice;
      const std::uint32_t b = a + angularSlices + 1;
      angularSphere->indices.insert(angularSphere->indices.end(), {a, a + 1, b, a + 1, b + 1, b});
    }
  }

  wyrm::Scene angularScene;
  angularScene.camera = {.position = {0, 0, 4}, .target = {0, 0, 0}, .verticalFovRadians = glm::radians(45.0f)};
  angularScene.sky.enabled = true;
  angularScene.sky.zenithColor = {0.001f, 0.002f, 0.004f};
  angularScene.sky.horizonColor = {0.002f, 0.004f, 0.008f};
  angularScene.sky.fogColor = glm::vec3(0.0f);
  angularScene.sky.starDensity = 0.0f;
  angularScene.sky.fogDensity = 0.0f;
  angularScene.lighting.ambientColor = glm::vec3(0.0f);
  const glm::vec3 sunDirection = glm::normalize(glm::vec3(0.8f, 0.2f, 0.5f));
  angularScene.lighting.directional.direction = -sunDirection;
  angularScene.lighting.directional.color = {1.0f, 0.82f, 0.62f};
  angularScene.lighting.directional.intensity = 8.0f;
  angularScene.lighting.directional.shadowMapSize = 128;
  auto angularMaterial = std::make_shared<render3d::Material>();
  angularMaterial->baseColor = {0.92f, 0.78f, 0.56f, 1.0f};
  angularMaterial->metallic = 1.0f;
  angularMaterial->roughness = 0.12f;
  angularScene.objects = {{angularSphere, angularMaterial, glm::mat4(1.0f)}};

  struct AngularCapture final {
    std::vector<glm::vec3> iblContribution;
    float peakLuminance = 0.0f;
    std::uint32_t peakX = 0;
    std::uint32_t peakY = 0;
    double energySquared = 0.0;
  };
  auto angularSettings = settings;
  angularSettings.ibl = true;
  const auto captureAngularIbl = [&](float cameraYaw, float environmentYaw) {
    angularScene.camera.position = {4.0f * std::sin(cameraYaw), 0.0f, 4.0f * std::cos(cameraYaw)};
    auto enabledSettings = angularSettings;
    enabledSettings.iblRotationRadians = environmentYaw;
    renderer.setSettings(enabledSettings);
    renderer.renderFrame(angularScene);
    const auto withIbl = renderer.readLinear();

    auto directOnlySettings = enabledSettings;
    directOnlySettings.ibl = false;
    renderer.setSettings(directOnlySettings);
    renderer.renderFrame(angularScene);
    const auto directOnly = renderer.readLinear();
    require(withIbl.size() == linear.size() && directOnly.size() == linear.size(),
            "IBL angular captures must retain the odd-sized HDR extent");

    AngularCapture capture;
    capture.iblContribution.assign(linear.size(), glm::vec3(0.0f));
    for (std::uint32_t y = 0; y < extent.height; ++y) {
      for (std::uint32_t x = 0; x < extent.width; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - static_cast<float>(extent.width) * 0.5f;
        const float dy = static_cast<float>(y) + 0.5f - static_cast<float>(extent.height) * 0.5f;
        if (dx * dx + dy * dy > 15.0f * 15.0f) {
          continue;
        }
        const std::size_t offset = static_cast<std::size_t>(y) * extent.width + x;
        const glm::vec3 contribution =
            glm::max(glm::vec3(withIbl[offset] - directOnly[offset]), glm::vec3(0.0f));
        const float luminance = glm::dot(contribution, glm::vec3(0.2126f, 0.7152f, 0.0722f));
        require(std::isfinite(luminance), "IBL-only angular reflection must remain finite");
        capture.iblContribution[offset] = contribution;
        capture.energySquared += glm::dot(contribution, contribution);
        if (luminance > capture.peakLuminance) {
          capture.peakLuminance = luminance;
          capture.peakX = x;
          capture.peakY = y;
        }
      }
    }
    return capture;
  };
  const AngularCapture cameraYaw = captureAngularIbl(angularYaw, 0.0f);
  const AngularCapture oppositeEnvironmentYaw = captureAngularIbl(0.0f, -angularYaw);
  const AngularCapture unrotatedReference = captureAngularIbl(0.0f, 0.0f);
  require(cameraYaw.energySquared > 1e-5 && oppositeEnvironmentYaw.energySquared > 1e-5 &&
              unrotatedReference.energySquared > 1e-5,
          "asymmetric directional IBL fixture must produce measurable reflection energy");
  const auto relativeRms = [](const AngularCapture& reference, const AngularCapture& candidate) {
    double differenceSquared = 0.0;
    for (std::size_t index = 0; index < reference.iblContribution.size(); ++index) {
      const glm::vec3 difference = reference.iblContribution[index] - candidate.iblContribution[index];
      differenceSquared += glm::dot(difference, difference);
    }
    return static_cast<float>(std::sqrt(differenceSquared / reference.energySquared));
  };
  const auto peakDistance = [](const AngularCapture& a, const AngularCapture& b) {
    const float dx = static_cast<float>(a.peakX) - static_cast<float>(b.peakX);
    const float dy = static_cast<float>(a.peakY) - static_cast<float>(b.peakY);
    return std::sqrt(dx * dx + dy * dy);
  };
  const float matchedAngularRms = relativeRms(cameraYaw, oppositeEnvironmentYaw);
  const float unrotatedAngularRms = relativeRms(cameraYaw, unrotatedReference);
  const float matchedPeakMotion = peakDistance(cameraYaw, oppositeEnvironmentYaw);
  const float unrotatedPeakMotion = peakDistance(cameraYaw, unrotatedReference);
  require(matchedAngularRms <= 0.06f && matchedPeakMotion <= 1.5f,
          "camera yaw and opposite IBL yaw must preserve the view-space reflection map and lobe direction");
  require(unrotatedAngularRms >= 0.20f && unrotatedPeakMotion >= 4.0f,
          "unrotated asymmetric IBL reference must visibly move the view-space reflection lobe");

  std::ofstream evidence(evidencePath);
  require(evidence.good(), "could not create machine-readable HDR numerical evidence");
  evidence << std::setprecision(9) << "{\"test\":\"hdr_reference\",\"extent\":[" << extent.width << ','
           << extent.height << "],\"exposure_ev\":0,\"exposure_sweep_ev\":1,\"ev64_rejected\":true,"
           << "\"tone_map\":\"aces_narkowicz\",\"srgb_oetf\":\"piecewise\",\"settings\":"
           << referenceSettingsJson
           << ",\"odd_effect_toggle\":{\"extent\":[129,73],\"enabled\":[\"ao\",\"volume\",\"bloom\"],"
           << "\"disabled_output_restored\":true},\"max_exposure_byte_error\":" << maxExposureByteError
           << ",\"max_linear_abs_error\":" << maxLinearError << ",\"max_display_byte_error\":" << maxDisplayError
           << ",\"ibl_angular\":{\"camera_yaw_radians\":" << angularYaw
           << ",\"counter_environment_yaw_radians\":" << -angularYaw
           << ",\"matched_relative_rms\":" << matchedAngularRms
           << ",\"unrotated_relative_rms\":" << unrotatedAngularRms
           << ",\"matched_peak_motion_pixels\":" << matchedPeakMotion
           << ",\"unrotated_peak_motion_pixels\":" << unrotatedPeakMotion
           << ",\"camera_yaw_peak_xy\":[" << cameraYaw.peakX << ',' << cameraYaw.peakY
           << "],\"counter_environment_peak_xy\":[" << oppositeEnvironmentYaw.peakX << ','
           << oppositeEnvironmentYaw.peakY << "],\"unrotated_peak_xy\":[" << unrotatedReference.peakX << ','
           << unrotatedReference.peakY << "],\"peak_luminance\":[" << cameraYaw.peakLuminance << ','
           << oppositeEnvironmentYaw.peakLuminance << ',' << unrotatedReference.peakLuminance
           << "]},\"ibl_roughness\":[";
  for (std::size_t index = 0; index < sphereMetrics.size(); ++index) {
    if (index != 0) {
      evidence << ',';
    }
    evidence << "{\"roughness\":" << sphereMetrics[index].roughness << ",\"peak_luminance\":"
             << sphereMetrics[index].peak << ",\"half_peak_pixels\":" << sphereMetrics[index].halfPeakPixels << '}';
  }
  evidence << "],\"samples\":[";
  for (std::size_t index = 0; index < samples.size(); ++index) {
    if (index != 0) {
      evidence << ',';
    }
    const Sample& sample = samples[index];
    evidence << "{\"name\":\"" << patches[index].name << "\",\"xy\":[" << sample.x << ',' << sample.y
             << "],\"linear\":[" << sample.linear.r << ',' << sample.linear.g << ',' << sample.linear.b
             << "],\"display_u8\":[" << unsigned(sample.displayed.r) << ',' << unsigned(sample.displayed.g) << ','
             << unsigned(sample.displayed.b) << ',' << unsigned(sample.displayed.a) << "],\"cpu_u8\":["
             << unsigned(sample.reference.r) << ',' << unsigned(sample.reference.g) << ','
             << unsigned(sample.reference.b) << ',' << unsigned(sample.reference.a) << "],\"ev1_display_u8\":["
             << unsigned(sample.ev1Displayed.r) << ',' << unsigned(sample.ev1Displayed.g) << ','
             << unsigned(sample.ev1Displayed.b) << ',' << unsigned(sample.ev1Displayed.a) << "],\"ev1_cpu_u8\":["
             << unsigned(sample.ev1Reference.r) << ',' << unsigned(sample.ev1Reference.g) << ','
             << unsigned(sample.ev1Reference.b) << ',' << unsigned(sample.ev1Reference.a) << "]}";
  }
  evidence << "]}\n";
  require(evidence.good(), "failed writing HDR numerical evidence");
  std::cout << "{\"test\":\"hdr_reference\",\"max_linear_abs_error\":" << maxLinearError
            << ",\"max_display_byte_error\":" << maxDisplayError << ",\"max_exposure_byte_error\":"
            << maxExposureByteError << ",\"samples\":" << samples.size() << "}\n";
}

void run(const char* texturePath, bool validation) {
  std::filesystem::path hdrEvidencePath(texturePath);
  hdrEvidencePath += ".hdr.json";
  testHdrPatches(hdrEvidencePath, validation);
  using namespace wyrm::render3d;
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1}, .verticalFovRadians = glm::half_pi<float>()};
  checkProjection(scene.camera);
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0;
  scene.lighting.directional.shadowMapSize = 128;
  scene.lighting.directional.intensity = 0;
  scene.lighting.ambientColor = glm::vec3(1.0f);

  wyrm::graphics::Device device({.extent = {96, 96}, .enableValidation = validation});
  device.clear({0, 255, 0, 255});
  device.savePng(texturePath);
  Renderer renderer(device);
  auto mesh = std::make_shared<MeshData>();
  mesh->vertices = {{{-1, -1, 0}, {0, 0, 1}, {0, 0}}, {{1, -1, 0}, {0, 0, 1}, {1, 0}},
                    {{1, 1, 0}, {0, 0, 1}, {1, 1}}, {{-1, 1, 0}, {0, 0, 1}, {0, 1}}};
  mesh->indices = {0, 1, 2, 0, 2, 3};
  auto nearMaterial = std::make_shared<Material>();
  nearMaterial->baseColorTexture = texturePath;
  auto farMaterial = std::make_shared<Material>();
  farMaterial->baseColor = {1, 0, 0, 1};
  scene.objects = {{mesh, nearMaterial, glm::translate(glm::mat4(1), {0.5f, 0.5f, -2.0f})},
                   {mesh, farMaterial, glm::scale(glm::translate(glm::mat4(1), {0, 0, -4}), glm::vec3(3))}};
  for (int order = 0; order < 2; ++order) {
    device.clear({0, 0, 0, 255});
    renderer.draw(scene);
    const auto pixels = device.pixels();
    const auto nearPixel = pixels[24 * 96 + 60];
    const auto farPixel = pixels[68 * 96 + 60];
    require(nearPixel.g > 120 && nearPixel.r < 40 && nearPixel.b < 40,
            "translated near surface should sample the green PNG in both draw orders");
    require(farPixel.r > 120 && farPixel.g < 40 && farPixel.b < 40,
            "unoccluded far surface should remain red below the translated quad");
    require(pixels[0] == wyrm::graphics::Pixel{0, 0, 0, 255}, "scene must load the existing clear color");
    std::reverse(scene.objects.begin(), scene.objects.end());
  }

  // The near quad casts onto the far quad at (-1.5, 0.5, -4), outside
  // its silhouette from the camera. Compare the same receiver with no caster.
  scene.lighting.ambientColor = glm::vec3(0.02f);
  scene.lighting.directional.direction = {-1, 0, -1};
  scene.lighting.directional.intensity = 4;
  scene.lighting.directional.shadowExtent = 5;
  device.clear({0, 0, 0, 255});
  renderer.draw(scene);
  const auto shadow = device.pixels()[42 * 96 + 30].r;
  scene.objects.erase(scene.objects.begin());
  device.clear({0, 0, 0, 255});
  renderer.draw(scene);
  require(device.pixels()[42 * 96 + 30].r > shadow + 30, "removing caster should illuminate the receiver");

  wyrm::Scene haloScene;
  haloScene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1},
                      .verticalFovRadians = glm::half_pi<float>()};
  haloScene.sky.zenithColor = {0.01f, 0.015f, 0.025f};
  haloScene.sky.horizonColor = haloScene.sky.zenithColor;
  haloScene.sky.fogColor = haloScene.sky.zenithColor;
  haloScene.sky.fogDensity = 0;
  haloScene.sky.starDensity = 0;
  haloScene.lighting.directional.intensity = 0;
  haloScene.lighting.pointLightCount = 1;
  haloScene.lighting.pointLights[0] = {{0, 0, -4}, {1, 0.35f, 0.08f}, 50, 0.25f, 0};
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  const auto unlitSky = device.pixels()[48 * 96 + 48];
  haloScene.lighting.pointLights[0].glowRadius = 0.6f;
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  const auto litSky = device.pixels()[48 * 96 + 48];
  require(litSky.r > unlitSky.r + 40 && litSky.r > litSky.b + 30,
          "opt-in point halo should appear as a warm world-space glow on the sky");

  auto blackMaterial = std::make_shared<Material>();
  blackMaterial->baseColor = {0, 0, 0, 1};
  haloScene.objects.push_back({mesh, blackMaterial,
                               glm::scale(glm::translate(glm::mat4(1), {0, 0, -2}), glm::vec3(4))});
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  renderer.draw(haloScene);
  const auto haloOccluded = device.pixels()[48 * 96 + 48];
  haloScene.lighting.pointLights[0].glowRadius = 0;
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  renderer.draw(haloScene);
  const auto noHaloOccluded = device.pixels()[48 * 96 + 48];
  require(haloOccluded == noHaloOccluded, "foreground opaque geometry must block the point halo");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2 && !(argc == 3 && std::string_view(argv[2]) == "--validation")) {
      throw std::invalid_argument("usage: wyrm_render3d_test <texture.png> [--validation]");
    }
    run(argv[1], argc == 3);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Render3D: " << error.what() << '\n';
    return 1;
  }
}
