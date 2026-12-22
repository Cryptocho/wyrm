#pragma once

#include <spirv_reflect.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace wyrm::render2d::detail {

inline bool shaderHasPushConstantMember(std::span<const std::uint32_t> spirv,
                                        std::string_view name, std::uint32_t offset) {
  SpvReflectShaderModule module{};
  if (spvReflectCreateShaderModule(spirv.size_bytes(), spirv.data(), &module) !=
      SPV_REFLECT_RESULT_SUCCESS) {
    return false;
  }
  bool found = false;
  for (std::uint32_t blockIndex = 0; blockIndex < module.push_constant_block_count && !found;
       ++blockIndex) {
    const SpvReflectBlockVariable& block = module.push_constant_blocks[blockIndex];
    for (std::uint32_t memberIndex = 0; memberIndex < block.member_count; ++memberIndex) {
      const SpvReflectBlockVariable& member = block.members[memberIndex];
      if (member.name && name == member.name && member.absolute_offset == offset) {
        found = true;
        break;
      }
    }
  }
  spvReflectDestroyShaderModule(&module);
  return found;
}

}  // namespace wyrm::render2d::detail
