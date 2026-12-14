#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "png_writer.hpp"

#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <string>

namespace wyrm::graphics::detail {
namespace {

struct PngOutput final {
  explicit PngOutput(const std::filesystem::path& path) : stream(path, std::ios::binary | std::ios::trunc) {}

  std::ofstream stream;
  bool failed = false;
};

void writePngBytes(void* context, void* data, int size) {
  auto& output = *static_cast<PngOutput*>(context);
  if (size < 0 || output.failed) {
    output.failed = true;
    return;
  }
  output.stream.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
  output.failed = !output.stream;
}

}  // namespace

void writePng(const std::filesystem::path& path, core::Extent2D extent, std::span<const Pixel> pixels) {
  static_assert(sizeof(Pixel) == 4);
  const std::size_t width = extent.width;
  const std::size_t height = extent.height;
  if (extent.empty() || extent.width > static_cast<std::uint32_t>(std::numeric_limits<int>::max() / sizeof(Pixel)) ||
      extent.height > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
      height > std::numeric_limits<std::size_t>::max() / width || pixels.size() != width * height) {
    throw std::invalid_argument("invalid RGBA image dimensions");
  }

  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path());
  }
  PngOutput output(path);
  if (!output.stream.is_open()) {
    throw std::runtime_error("failed to open PNG output: " + path.string());
  }

  const int stride = static_cast<int>(width * sizeof(Pixel));
  const int encoded = stbi_write_png_to_func(writePngBytes, &output, static_cast<int>(extent.width),
                                             static_cast<int>(extent.height), 4, pixels.data(), stride);
  output.stream.flush();
  const bool flushSucceeded = output.stream.good();
  output.stream.close();
  const bool closeSucceeded = output.stream.good();
  if (!encoded || output.failed || !flushSucceeded || !closeSucceeded) {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    throw std::runtime_error("failed to write PNG: " + path.string());
  }
}

}  // namespace wyrm::graphics::detail
