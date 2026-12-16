#include "graphics/image.hpp"

#include "graphics/device_access.hpp"

#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace wyrm::graphics::detail {

namespace {

std::string pathToUtf8(const std::filesystem::path& path) {
  const auto value = path.u8string();
  return {reinterpret_cast<const char*>(value.data()), value.size()};
}

}  // namespace

RgbaImage loadRgbaImage(const std::filesystem::path& path) {
  const std::string filename = pathToUtf8(path);
  int width = 0;
  int height = 0;
  if (!stbi_info(filename.c_str(), &width, &height, nullptr)) {
    const char* reason = stbi_failure_reason();
    throw std::runtime_error("cannot inspect image '" + filename + "': " +
                             (reason != nullptr ? reason : "unknown stb_image error"));
  }
  if (width <= 0 || height <= 0) {
    throw std::runtime_error("image has invalid dimensions: " + filename);
  }

  const auto imageWidth = static_cast<std::uint32_t>(width);
  const auto imageHeight = static_cast<std::uint32_t>(height);
  checkTransferExtent({imageWidth, imageHeight});

  int decodedWidth = 0;
  int decodedHeight = 0;
  stbi_uc* decoded = stbi_load(filename.c_str(), &decodedWidth, &decodedHeight, nullptr,
                               STBI_rgb_alpha);
  if (decoded == nullptr) {
    const char* reason = stbi_failure_reason();
    throw std::runtime_error("cannot load image '" + filename + "': " +
                             (reason != nullptr ? reason : "unknown stb_image error"));
  }
  const auto releaseDecoded = std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(
      decoded, &stbi_image_free);
  if (decodedWidth != width || decodedHeight != height) {
    throw std::runtime_error("image dimensions changed while loading: " + filename);
  }

  const std::size_t pixelBytes = static_cast<std::size_t>(imageWidth) * imageHeight * 4;
  RgbaImage image;
  image.width = imageWidth;
  image.height = imageHeight;
  image.pixels.assign(decoded, decoded + pixelBytes);
  return image;
}

}  // namespace wyrm::graphics::detail
