#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

#include <lvk/LVK.h>

namespace wyrm::graphics {

// Reads a validated SPIR-V binary module from disk.
[[nodiscard]] std::vector<std::uint32_t> loadShaderSpirv(const std::filesystem::path& path);

// Creates a validated LVK shader module from embedded or caller-owned SPIR-V words.
[[nodiscard]] lvk::Holder<lvk::ShaderModuleHandle> createShaderModule(
    lvk::IContext& context, std::span<const std::uint32_t> code, lvk::ShaderStage stage,
    const char* debugName);

// Loads custom SPIR-V from disk and creates an LVK shader module.
[[nodiscard]] lvk::Holder<lvk::ShaderModuleHandle> createShaderModule(
    lvk::IContext& context, const std::filesystem::path& path, lvk::ShaderStage stage,
    const char* debugName);

}  // namespace wyrm::graphics
