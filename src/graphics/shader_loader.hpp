#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace wyrm::graphics {

// Reads a validated SPIR-V binary module from disk.
[[nodiscard]] std::vector<std::uint32_t> loadShaderSpirv(const std::filesystem::path& path);

}  // namespace wyrm::graphics
