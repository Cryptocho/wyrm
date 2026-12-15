#include "ibl.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace wyrm::render3d::detail::ibl {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr std::uint32_t kMaxImageSize = 1024;
constexpr std::uint32_t kMaxSamples = 4096;

bool finite3(const glm::vec3& v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

glm::vec3 safeColor(const glm::vec3& v, const char* label) {
  if (!finite3(v)) throw std::invalid_argument(std::string("IBL ") + label + " must be finite");
  return glm::max(v, glm::vec3(0.0f));
}

glm::vec3 normalizeDirection(const glm::vec3& v, const char* label) {
  const float length2 = glm::dot(v, v);
  if (!finite3(v) || !std::isfinite(length2) || length2 < 1e-8f) {
    throw std::invalid_argument(std::string("IBL ") + label + " must be a finite non-zero vector");
  }
  return v / std::sqrt(length2);
}

glm::vec3 directionFromUv(float u, float v) {
  const float longitude = (u - 0.5f) * (2.0f * kPi);
  const float latitude = (v - 0.5f) * kPi;
  const float cosLatitude = std::cos(latitude);
  return {cosLatitude * std::cos(longitude), std::sin(latitude), cosLatitude * std::sin(longitude)};
}

struct Environment final {
  glm::vec3 zenith;
  glm::vec3 horizon;
  glm::vec3 sunDirection;
  glm::vec3 sunRadiance;
  glm::vec3 coolPlane;
  glm::vec3 warmRadiance;
  glm::vec3 coolRadiance;
};

Environment makeEnvironment(const SkySettings& sky, const DirectionalLight& directional) {
  const glm::vec3 zenith = safeColor(sky.zenithColor, "zenith color");
  const glm::vec3 horizon = safeColor(sky.horizonColor, "horizon color");
  const glm::vec3 star = safeColor(sky.starColor, "star color");
  (void)star;  // Point stars remain in the visible sky; they contribute negligible integrated IBL.
  if (!finite3(directional.color) || !std::isfinite(directional.intensity) || directional.intensity < 0.0f) {
    throw std::invalid_argument("IBL directional light color and intensity must be finite and non-negative");
  }
  const glm::vec3 rays = normalizeDirection(directional.direction, "directional light direction");
  const glm::vec3 sunColor = safeColor(directional.color, "directional light color");
  const glm::vec3 coolPlane = normalizeDirection(glm::vec3(-0.68f, 0.27f, 0.68f), "cool reflection strip");
  // Broad, tinted reflections of the directional source in the procedural
  // probe. No constant emitters: black inputs yield a black environment.
  const glm::vec3 sunRadiance = sunColor * directional.intensity;
  const glm::vec3 warmRadiance = sunRadiance * glm::vec3(1.0f, 0.61f, 0.32f);
  const glm::vec3 coolRadiance = sunRadiance * glm::vec3(0.34f, 0.44f, 0.59f);
  return {zenith, horizon, -rays, sunRadiance, coolPlane, warmRadiance, coolRadiance};
}

glm::vec3 evaluateEnvironment(const Environment& env, const glm::vec3& direction) {
  const glm::vec3 d = glm::normalize(direction);
  // Match proceduralSky in environment.slang; no cusp at zero elevation.
  const float horizonBand = (1.0f - d.y * d.y) / (1.0f + 38.0f * d.y * d.y);
  glm::vec3 radiance = glm::mix(env.zenith, env.horizon, horizonBand);

  // The warm horizon is stronger towards the source. The cooler, tilted
  // strip ends below the horizon instead of drawing a full ring on spheres.
  const float sunCos = glm::dot(d, env.sunDirection);
  const float warmDistance = std::asin(std::clamp(d.y, -1.0f, 1.0f));
  const float coolDistance = std::asin(std::clamp(glm::dot(d, env.coolPlane), -1.0f, 1.0f));
  const float warmBand = std::exp(-0.5f * (warmDistance / 0.047f) * (warmDistance / 0.047f));
  const float coolBand = std::exp(-0.5f * (coolDistance / 0.064f) * (coolDistance / 0.064f));
  radiance += env.warmRadiance * warmBand * (1.0f + 0.45f * sunCos);
  radiance += env.coolRadiance * coolBand * glm::smoothstep(-0.55f, 0.15f, d.y);

  if (sunCos > 0.0f) {
    const float angle = std::acos(std::clamp(sunCos, -1.0f, 1.0f));
    const float disc = std::exp(-0.5f * (angle / 0.035f) * (angle / 0.035f));
    radiance += env.sunRadiance * disc;
  }
  return glm::max(radiance, glm::vec3(0.0f));
}

std::uint32_t reverseBits(std::uint32_t bits) {
  bits = (bits << 16u) | (bits >> 16u);
  bits = ((bits & 0x00ff00ffu) << 8u) | ((bits & 0xff00ff00u) >> 8u);
  bits = ((bits & 0x0f0f0f0fu) << 4u) | ((bits & 0xf0f0f0f0u) >> 4u);
  bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xccccccccu) >> 2u);
  bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xaaaaaaaau) >> 1u);
  return bits;
}

glm::vec2 hammersley(std::uint32_t index, std::uint32_t count) {
  return {static_cast<float>(index) / static_cast<float>(count),
          static_cast<float>(reverseBits(index)) * 2.3283064365386963e-10f};
}

void tangentBasis(const glm::vec3& normal, glm::vec3& tangent, glm::vec3& bitangent) {
  const glm::vec3 up = std::abs(normal.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f)
                                                    : glm::vec3(1.0f, 0.0f, 0.0f);
  tangent = glm::normalize(glm::cross(up, normal));
  bitangent = glm::cross(normal, tangent);
}

glm::vec3 fromLocal(const glm::vec3& local, const glm::vec3& tangent,
                    const glm::vec3& bitangent, const glm::vec3& normal) {
  return glm::normalize(tangent * local.x + bitangent * local.y + normal * local.z);
}

glm::vec3 importanceSampleGgx(const glm::vec2& xi, const glm::vec3& normal, float roughness) {
  const float alpha = roughness * roughness;
  const float alpha2 = alpha * alpha;
  const float phi = 2.0f * kPi * xi.x;
  const float cosTheta = std::sqrt(std::max(0.0f, (1.0f - xi.y) /
                                                        (1.0f + (alpha2 - 1.0f) * xi.y)));
  const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
  const glm::vec3 local(sinTheta * std::cos(phi), sinTheta * std::sin(phi), cosTheta);
  glm::vec3 tangent;
  glm::vec3 bitangent;
  tangentBasis(normal, tangent, bitangent);
  return fromLocal(local, tangent, bitangent, normal);
}

glm::vec3 importanceSampleCosine(const glm::vec2& xi, const glm::vec3& normal) {
  const float radius = std::sqrt(xi.y);
  const float phi = 2.0f * kPi * xi.x;
  const glm::vec3 local(radius * std::cos(phi), radius * std::sin(phi), std::sqrt(1.0f - xi.y));
  glm::vec3 tangent;
  glm::vec3 bitangent;
  tangentBasis(normal, tangent, bitangent);
  return fromLocal(local, tangent, bitangent, normal);
}

std::uint32_t mipCount(std::uint32_t width, std::uint32_t height) {
  std::uint32_t count = 1;
  // Even the roughest lobe covers only one hemisphere. Keep at least
  // 8x4 directions rather than collapsing its lat-long map to one texel.
  while (width >= 16 && height >= 8) {
    ++count;
    width >>= 1u;
    height >>= 1u;
  }
  return count;
}

void validateConfig(const BakeConfig& config) {
  const std::uint32_t dimensions[] = {config.specularWidth, config.specularHeight, config.irradianceWidth,
                                      config.irradianceHeight, config.brdfSize};
  for (const std::uint32_t dimension : dimensions) {
    if (dimension == 0 || dimension > kMaxImageSize) {
      throw std::invalid_argument("IBL dimensions must be in [1, 1024]");
    }
  }
  if (config.specularWidth < 16 || config.specularHeight < 8 || config.specularWidth < config.specularHeight) {
    throw std::invalid_argument("IBL prefilter must be at least 16x8 and lat-long landscape");
  }
  const std::uint32_t sampleCounts[] = {config.irradianceSamples, config.specularSamples, config.brdfSamples};
  for (const std::uint32_t samples : sampleCounts) {
    if (samples < 16 || samples > kMaxSamples) {
      throw std::invalid_argument("IBL sample counts must be in [16, 4096]");
    }
  }
}

void validateImage(const Image& image, const char* label) {
  if (image.width == 0 || image.height == 0 ||
      image.pixels.size() != static_cast<std::size_t>(image.width) * image.height) {
    throw std::invalid_argument(std::string("invalid IBL image: ") + label);
  }
  for (const glm::vec4& pixel : image.pixels) {
    if (!std::isfinite(pixel.r) || !std::isfinite(pixel.g) || !std::isfinite(pixel.b) || !std::isfinite(pixel.a)) {
      throw std::invalid_argument(std::string("non-finite IBL texel in ") + label);
    }
  }
}

std::uint16_t floatToHalf(float value) {
  const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
  const std::uint32_t sign = (bits >> 16u) & 0x8000u;
  const std::uint32_t exponent = (bits >> 23u) & 0xffu;
  std::uint32_t mantissa = bits & 0x7fffffu;
  if (exponent == 0xffu) return static_cast<std::uint16_t>(sign | 0x7c00u | (mantissa != 0 ? 0x0200u : 0u));

  int halfExponent = static_cast<int>(exponent) - 127 + 15;
  if (halfExponent >= 31) return static_cast<std::uint16_t>(sign | 0x7bffu);
  if (halfExponent <= 0) {
    if (halfExponent < -10) return static_cast<std::uint16_t>(sign);
    mantissa |= 0x800000u;
    const int shift = 14 - halfExponent;
    const std::uint32_t rounding = (1u << (shift - 1)) - 1u + ((mantissa >> shift) & 1u);
    return static_cast<std::uint16_t>(sign | ((mantissa + rounding) >> shift));
  }
  mantissa += 0x0fffu + ((mantissa >> 13u) & 1u);
  if (mantissa & 0x800000u) {
    mantissa = 0;
    ++halfExponent;
    if (halfExponent >= 31) return static_cast<std::uint16_t>(sign | 0x7bffu);
  }
  return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(halfExponent) << 10u) | (mantissa >> 13u));
}

std::vector<std::uint16_t> toHalfPixels(const std::vector<Image>& images) {
  std::size_t texelCount = 0;
  for (const Image& image : images) texelCount += image.pixels.size();
  std::vector<std::uint16_t> result;
  result.reserve(texelCount * 4);
  for (const Image& image : images) {
    for (const glm::vec4& pixel : image.pixels) {
      result.push_back(floatToHalf(pixel.r));
      result.push_back(floatToHalf(pixel.g));
      result.push_back(floatToHalf(pixel.b));
      result.push_back(floatToHalf(pixel.a));
    }
  }
  return result;
}

void checkImageFormat(lvk::IContext& context, VkPhysicalDevice physicalDevice,
                      std::uint32_t width, std::uint32_t height, std::uint32_t mipLevels, const char* label) {
  constexpr lvk::Format format = lvk::Format_RGBA_F16;
  if (!context.supportsTextureFormat(format, lvk::TextureUsageBits_Sampled)) {
    throw std::runtime_error(std::string("IBL ") + label + ": RGBA16F sampling unsupported by LVK");
  }
  VkFormatProperties properties{};
  vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &properties);
  constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                            VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
  if ((properties.optimalTilingFeatures & required) != required) {
    throw std::runtime_error(std::string("IBL ") + label + ": RGBA16F optimal tiling lacks sampled, linear-filter, or transfer-dst support");
  }
  VkImageFormatProperties imageProperties{};
  const VkResult result = vkGetPhysicalDeviceImageFormatProperties(
      physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, &imageProperties);
  if (result != VK_SUCCESS || width > imageProperties.maxExtent.width || height > imageProperties.maxExtent.height ||
      mipLevels > imageProperties.maxMipLevels) {
    throw std::runtime_error(std::string("IBL ") + label + ": RGBA16F 2D image dimensions/usage unsupported");
  }
}

lvk::Holder<lvk::TextureHandle> uploadTexture(lvk::IContext& context, const std::vector<Image>& images,
                                              const char* name) {
  if (images.size() > 32) throw std::invalid_argument(std::string("too many IBL mip levels: ") + name);
  const std::uint32_t width = images.front().width;
  const std::uint32_t height = images.front().height;
  for (std::size_t level = 0; level < images.size(); ++level) {
    const Image& image = images[level];
    const std::uint32_t expectedWidth = std::max(1u, width >> level);
    const std::uint32_t expectedHeight = std::max(1u, height >> level);
    if (image.width != expectedWidth || image.height != expectedHeight) {
      throw std::invalid_argument(std::string("IBL mip dimensions are discontinuous: ") + name);
    }
    validateImage(image, name);
  }
  const std::vector<std::uint16_t> pixels = toHalfPixels(images);
  const std::uint32_t levels = static_cast<std::uint32_t>(images.size());
  lvk::Result result;
  auto texture = context.createTexture({
      .type = lvk::TextureType_2D,
      .format = lvk::Format_RGBA_F16,
      .dimensions = {width, height, 1},
      .usage = lvk::TextureUsageBits_Sampled,
      .numMipLevels = levels,
      .data = pixels.data(),
      .dataNumMipLevels = levels,
      .generateMipmaps = false,
      .debugName = name}, name, &result);
  if (!result.isOk() || !texture.valid()) {
    throw std::runtime_error(std::string("IBL upload failed for ") + name + ": " + result.message);
  }
  if (context.getFormat(texture) != lvk::Format_RGBA_F16) {
    throw std::runtime_error(std::string("IBL upload selected unexpected format for ") + name);
  }
  return texture;
}

}  // namespace

CpuData bake(const SkySettings& sky, const DirectionalLight& directional, const BakeConfig& config) {
  validateConfig(config);
  const Environment environment = makeEnvironment(sky, directional);
  CpuData result;

  result.irradiance.width = config.irradianceWidth;
  result.irradiance.height = config.irradianceHeight;
  result.irradiance.pixels.resize(static_cast<std::size_t>(config.irradianceWidth) * config.irradianceHeight);
  for (std::uint32_t y = 0; y < config.irradianceHeight; ++y) {
    for (std::uint32_t x = 0; x < config.irradianceWidth; ++x) {
      const glm::vec3 normal = directionFromUv((static_cast<float>(x) + 0.5f) / config.irradianceWidth,
                                                (static_cast<float>(y) + 0.5f) / config.irradianceHeight);
      glm::vec3 irradiance(0.0f);
      for (std::uint32_t sample = 0; sample < config.irradianceSamples; ++sample) {
        irradiance += evaluateEnvironment(environment, importanceSampleCosine(hammersley(sample, config.irradianceSamples), normal));
      }
      // Cosine-weighted PDF = N.L / pi; the sample mean already stores E/pi.
      irradiance /= static_cast<float>(config.irradianceSamples);
      result.irradiance.pixels[static_cast<std::size_t>(y) * config.irradianceWidth + x] = glm::vec4(irradiance, 1.0f);
    }
  }

  const std::uint32_t levels = mipCount(config.specularWidth, config.specularHeight);
  result.prefilteredSpecular.reserve(levels);
  for (std::uint32_t level = 0; level < levels; ++level) {
    Image mip;
    mip.width = std::max(1u, config.specularWidth >> level);
    mip.height = std::max(1u, config.specularHeight >> level);
    mip.pixels.resize(static_cast<std::size_t>(mip.width) * mip.height);
    // GGX lobe width scales with alpha = roughness^2. Match its growth
    // to the angular texel size, leaving the base level unfiltered.
    const float alpha = static_cast<float>((1u << level) - 1u) / ((1u << (levels - 1u)) - 1u);
    const float roughness = std::sqrt(alpha);
    for (std::uint32_t y = 0; y < mip.height; ++y) {
      for (std::uint32_t x = 0; x < mip.width; ++x) {
        const glm::vec3 reflection = directionFromUv((static_cast<float>(x) + 0.5f) / mip.width,
                                                      (static_cast<float>(y) + 0.5f) / mip.height);
        glm::vec3 filtered(0.0f);
        if (roughness <= 1e-4f) {
          filtered = evaluateEnvironment(environment, reflection);
        } else {
          const glm::vec3 normal = reflection;
          const glm::vec3 view = reflection;
          float totalWeight = 0.0f;
          for (std::uint32_t sample = 0; sample < config.specularSamples; ++sample) {
            const glm::vec3 halfVector = importanceSampleGgx(hammersley(sample, config.specularSamples), normal, roughness);
            const glm::vec3 light = glm::normalize(2.0f * glm::dot(view, halfVector) * halfVector - view);
            const float nDotL = std::max(glm::dot(normal, light), 0.0f);
            if (nDotL > 0.0f) {
              filtered += evaluateEnvironment(environment, light) * nDotL;
              totalWeight += nDotL;
            }
          }
          filtered /= std::max(totalWeight, 1e-6f);
        }
        mip.pixels[static_cast<std::size_t>(y) * mip.width + x] = glm::vec4(filtered, 1.0f);
      }
    }
    result.prefilteredSpecular.push_back(std::move(mip));
  }

  result.brdfLut.width = config.brdfSize;
  result.brdfLut.height = config.brdfSize;
  result.brdfLut.pixels.resize(static_cast<std::size_t>(config.brdfSize) * config.brdfSize);
  for (std::uint32_t y = 0; y < config.brdfSize; ++y) {
    const float roughness = (static_cast<float>(y) + 0.5f) / config.brdfSize;
    const float alpha = roughness * roughness;
    const float k = alpha * 0.5f;
    for (std::uint32_t x = 0; x < config.brdfSize; ++x) {
      const float nDotV = std::max((static_cast<float>(x) + 0.5f) / config.brdfSize, 1e-4f);
      const glm::vec3 normal(0.0f, 0.0f, 1.0f);
      const glm::vec3 view(std::sqrt(std::max(0.0f, 1.0f - nDotV * nDotV)), 0.0f, nDotV);
      float scale = 0.0f;
      float bias = 0.0f;
      for (std::uint32_t sample = 0; sample < config.brdfSamples; ++sample) {
        const glm::vec3 halfVector = importanceSampleGgx(hammersley(sample, config.brdfSamples), normal, roughness);
        const float vDotH = std::max(glm::dot(view, halfVector), 0.0f);
        const glm::vec3 light = glm::normalize(2.0f * vDotH * halfVector - view);
        const float nDotL = std::max(light.z, 0.0f);
        const float nDotH = std::max(halfVector.z, 0.0f);
        if (nDotL <= 0.0f || nDotH <= 0.0f || nDotV <= 0.0f) continue;
        const float gV = nDotV / (nDotV * (1.0f - k) + k);
        const float gL = nDotL / (nDotL * (1.0f - k) + k);
        const float visibility = (gV * gL * vDotH) / std::max(nDotH * nDotV, 1e-6f);
        const float fresnel = std::pow(1.0f - vDotH, 5.0f);
        scale += (1.0f - fresnel) * visibility;
        bias += fresnel * visibility;
      }
      scale /= static_cast<float>(config.brdfSamples);
      bias /= static_cast<float>(config.brdfSamples);
      result.brdfLut.pixels[static_cast<std::size_t>(y) * config.brdfSize + x] = glm::vec4(scale, bias, 0.0f, 1.0f);
    }
  }
  return result;
}

GpuData upload(lvk::IContext& context, VkPhysicalDevice physicalDevice, const CpuData& data,
               const char* debugPrefix) {
  if (physicalDevice == VK_NULL_HANDLE) throw std::invalid_argument("IBL upload requires a physical Vulkan device");
  if (debugPrefix == nullptr || *debugPrefix == '\0') throw std::invalid_argument("IBL upload requires a debug prefix");
  if (data.prefilteredSpecular.empty()) throw std::invalid_argument("IBL upload requires prefiltered mip levels");
  checkImageFormat(context, physicalDevice, data.irradiance.width, data.irradiance.height, 1, "irradiance");
  checkImageFormat(context, physicalDevice, data.prefilteredSpecular.front().width,
                   data.prefilteredSpecular.front().height,
                   static_cast<std::uint32_t>(data.prefilteredSpecular.size()), "prefiltered specular");
  checkImageFormat(context, physicalDevice, data.brdfLut.width, data.brdfLut.height, 1, "BRDF LUT");

  const std::string irradianceName = std::string(debugPrefix) + "-irradiance";
  const std::string specularName = std::string(debugPrefix) + "-ggx-prefilter";
  const std::string brdfName = std::string(debugPrefix) + "-brdf-lut";
  const std::vector<Image> irradiance{data.irradiance};
  const std::vector<Image> brdf{data.brdfLut};
  GpuData result;
  result.irradiance = uploadTexture(context, irradiance, irradianceName.c_str());
  result.prefilteredSpecular = uploadTexture(context, data.prefilteredSpecular, specularName.c_str());
  result.prefilteredMipCount = static_cast<std::uint32_t>(data.prefilteredSpecular.size());
  result.brdfLut = uploadTexture(context, brdf, brdfName.c_str());

  const std::string samplerName = std::string(debugPrefix) + "-latlong-linear";
  lvk::Result samplerResult;
  result.environmentSampler = context.createSampler({
      .minFilter = lvk::SamplerFilter_Linear,
      .magFilter = lvk::SamplerFilter_Linear,
      .mipMap = lvk::SamplerMip_Linear,
      .wrapU = lvk::SamplerWrap_Repeat,
      .wrapV = lvk::SamplerWrap_Clamp,
      .wrapW = lvk::SamplerWrap_Clamp,
      .maxAnisotropic = 1,
      .debugName = samplerName.c_str()}, &samplerResult);
  if (!samplerResult.isOk() || !result.environmentSampler.valid()) {
    throw std::runtime_error(std::string("IBL environment sampler creation failed: ") +
                             (samplerResult.message != nullptr ? samplerResult.message : "unknown LVK error"));
  }
  return result;
}

}  // namespace wyrm::render3d::detail::ibl
