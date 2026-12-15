#include "graphics/shader_loader.hpp"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace wyrm::graphics {

std::vector<std::uint32_t> loadShaderSpirv(const std::filesystem::path& path) {
  if (path.empty()) {
    throw std::invalid_argument("SPIR-V path must not be empty");
  }

  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) {
    throw std::runtime_error("cannot open SPIR-V file: " + path.string());
  }

  const std::streamoff size = stream.tellg();
  if (size <= 0 || size % static_cast<std::streamoff>(sizeof(std::uint32_t)) != 0 ||
      static_cast<std::uintmax_t>(size) > std::numeric_limits<std::size_t>::max()) {
    throw std::runtime_error("invalid SPIR-V file size: " + path.string());
  }

  std::vector<std::uint32_t> words(static_cast<std::size_t>(size) / sizeof(std::uint32_t));
  stream.seekg(0, std::ios::beg);
  stream.read(reinterpret_cast<char*>(words.data()), size);
  if (!stream) {
    throw std::runtime_error("cannot read SPIR-V file: " + path.string());
  }
  if (words.size() < 5 || words.front() != 0x07230203u) {
    throw std::runtime_error("invalid SPIR-V header: " + path.string());
  }
  return words;
}

lvk::Holder<lvk::ShaderModuleHandle> createShaderModule(
    lvk::IContext& context, std::span<const std::uint32_t> code, lvk::ShaderStage stage,
    const char* debugName) {
  if (code.size() < 5 || code.front() != 0x07230203u ||
      code.size() > std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t)) {
    throw std::runtime_error(std::string("invalid SPIR-V module: ") +
                             (debugName != nullptr ? debugName : "(unnamed)"));
  }

  lvk::Result result;
  auto shader = context.createShaderModule(
      lvk::ShaderModuleDesc(code.data(), code.size() * sizeof(std::uint32_t), stage, debugName), &result);
  if (!result.isOk()) {
    throw std::runtime_error(std::string("LVK create shader module: ") + result.message);
  }
  if (!shader.valid()) {
    throw std::runtime_error(std::string("LVK returned an invalid shader module: ") +
                             (debugName != nullptr ? debugName : "(unnamed)"));
  }
  return shader;
}

lvk::Holder<lvk::ShaderModuleHandle> createShaderModule(
    lvk::IContext& context, const std::filesystem::path& path, lvk::ShaderStage stage,
    const char* debugName) {
  const std::vector<std::uint32_t> code = loadShaderSpirv(path);
  return createShaderModule(context, code, stage, debugName);
}

}  // namespace wyrm::graphics
