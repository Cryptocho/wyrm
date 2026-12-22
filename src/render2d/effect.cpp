#include <wyrm/render2d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "canvas_impl.hpp"
#include "effect_impl.hpp"
#include "graphics/device_access.hpp"
#include "graphics/shader_loader.hpp"
#include "shader_reflection.hpp"
#include "texture_impl.hpp"

#include <spirv_reflect.h>

#ifndef WYRM_RENDER2D_VERTEX_SPIRV_HEADER
#error WYRM_RENDER2D_VERTEX_SPIRV_HEADER must be provided by CMake
#endif

#include WYRM_RENDER2D_VERTEX_SPIRV_HEADER

namespace wyrm::render2d {
namespace {

void requireResult(const lvk::Result& result, const char* operation) {
  if (!result.isOk()) {
    throw std::runtime_error(std::string(operation) + ": " + result.message);
  }
}

void configureBlend(lvk::ColorAttachment& attachment, BlendMode mode) {
  attachment.format = graphics::kDeviceColorFormat;
  attachment.blendEnabled = true;
  attachment.rgbBlendOp = lvk::BlendOp_Add;
  attachment.alphaBlendOp = lvk::BlendOp_Add;
  switch (mode) {
    case BlendMode::Alpha:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_One;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      return;
    case BlendMode::Add:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_One;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_Zero;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_One;
      return;
    case BlendMode::Multiply:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_DstColor;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_OneMinusSrcAlpha;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_Zero;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_One;
      return;
    case BlendMode::Replace:
      attachment.srcRGBBlendFactor = lvk::BlendFactor_One;
      attachment.dstRGBBlendFactor = lvk::BlendFactor_Zero;
      attachment.srcAlphaBlendFactor = lvk::BlendFactor_One;
      attachment.dstAlphaBlendFactor = lvk::BlendFactor_Zero;
      return;
  }
  throw std::invalid_argument("effect blend mode is invalid");
}

constexpr std::array<BlendMode, 4> kBlendModes{
    BlendMode::Alpha, BlendMode::Add, BlendMode::Multiply, BlendMode::Replace};
constexpr std::array<const char*, 4> kPipelineNames{
    "wyrm-render2d-effect-alpha", "wyrm-render2d-effect-add",
    "wyrm-render2d-effect-multiply", "wyrm-render2d-effect-replace"};

class ReflectedShader final {
 public:
  explicit ReflectedShader(std::span<const std::uint32_t> spirv, std::string_view description)
      : description_(description) {
    const SpvReflectResult result =
        spvReflectCreateShaderModule(spirv.size_bytes(), spirv.data(), &module_);
    if (result != SPV_REFLECT_RESULT_SUCCESS) {
      throw std::invalid_argument(std::string(description_) +
                                  " could not be inspected by SPIRV-Reflect (result " +
                                  std::to_string(static_cast<int>(result)) + ")");
    }
    valid_ = true;
  }

  ~ReflectedShader() {
    if (valid_) {
      spvReflectDestroyShaderModule(&module_);
    }
  }

  ReflectedShader(const ReflectedShader&) = delete;
  ReflectedShader& operator=(const ReflectedShader&) = delete;

  [[nodiscard]] const SpvReflectShaderModule& module() const noexcept { return module_; }

 private:
  std::string description_;
  SpvReflectShaderModule module_{};
  bool valid_ = false;
};

[[noreturn]] void effectInterfaceError(std::string message) {
  throw std::invalid_argument("render2d effect shader interface mismatch: " + std::move(message) +
                              "; include render2d/effect.slang for the supported interface");
}

[[nodiscard]] bool hasTypeFlag(const SpvReflectTypeDescription* type, SpvReflectTypeFlagBits flag) {
  return type && (type->type_flags & flag) != 0;
}

[[nodiscard]] const SpvReflectBlockVariable* findBlockMember(const SpvReflectBlockVariable& block,
                                                             std::string_view name) {
  for (std::uint32_t i = 0; i < block.member_count; ++i) {
    const SpvReflectBlockVariable& member = block.members[i];
    if (member.name && name == member.name) {
      return &member;
    }
  }
  return nullptr;
}

[[nodiscard]] std::string describeType(const SpvReflectTypeDescription* type) {
  if (!type) {
    return "<unavailable>";
  }
  if (type->type_name && *type->type_name) {
    return type->type_name;
  }
  switch (type->op) {
    case SpvOpTypeInt:
      return type->traits.numeric.scalar.signedness == 0 ? "uint32" : "int32";
    case SpvOpTypeFloat:
      return "float" + std::to_string(type->traits.numeric.scalar.width);
    case SpvOpTypeVector:
      return std::string(hasTypeFlag(type, SPV_REFLECT_TYPE_FLAG_FLOAT) ? "float" : "numeric") +
             std::to_string(type->traits.numeric.vector.component_count);
    case SpvOpTypeArray:
      return "array";
    case SpvOpTypeStruct:
      return "struct";
    default:
      return "SPIR-V type " + std::to_string(static_cast<int>(type->op));
  }
}

[[nodiscard]] std::string describeMemberType(const SpvReflectBlockVariable& member) {
  std::string typeName = describeType(member.type_description);
  if (member.type_description && member.type_description->op == SpvOpTypeStruct &&
      member.member_count == 1 && member.members) {
    typeName += " wrapping " + describeMemberType(member.members[0]);
  } else if (member.type_description && member.type_description->op == SpvOpTypeArray &&
             member.array.dims_count == 1) {
    typeName += "[" + std::to_string(member.array.dims[0]) + "]";
  }
  return typeName;
}

void requirePushMember(const SpvReflectBlockVariable& block, std::string_view name,
                       std::uint32_t offset, std::uint32_t size, std::string_view expectedType,
                       const auto& matchesType) {
  const SpvReflectBlockVariable* member = findBlockMember(block, name);
  if (!member) {
    effectInterfaceError("push constant member '" + std::string(name) + "' is missing");
  }
  if (member->absolute_offset != offset || member->size != size || !matchesType(*member)) {
    effectInterfaceError("push constant member '" + std::string(name) + "' has type " +
                         describeMemberType(*member) + "; expected " + std::string(expectedType) +
                         ", offset " +
                         std::to_string(offset) + " and size " + std::to_string(size) +
                         " bytes (found offset " + std::to_string(member->absolute_offset) +
                         ", size " + std::to_string(member->size) + ")");
  }
}

[[nodiscard]] bool isUnsigned32(const SpvReflectBlockVariable& member) {
  const SpvReflectTypeDescription* type = member.type_description;
  return type && type->op == SpvOpTypeInt && type->traits.numeric.scalar.width == 32 &&
         type->traits.numeric.scalar.signedness == 0;
}

[[nodiscard]] bool isFloatVector(const SpvReflectTypeDescription* type, std::uint32_t components) {
  return type && type->op == SpvOpTypeVector && hasTypeFlag(type, SPV_REFLECT_TYPE_FLAG_FLOAT) &&
         type->traits.numeric.scalar.width == 32 &&
         type->traits.numeric.vector.component_count == components;
}

[[nodiscard]] bool isFloatParameterArrayType(const SpvReflectTypeDescription* type) {
  return type && type->op == SpvOpTypeArray && hasTypeFlag(type, SPV_REFLECT_TYPE_FLAG_FLOAT) &&
         type->traits.numeric.scalar.width == 32 && type->traits.array.dims_count == 1 &&
         type->traits.array.dims[0] == 16 && type->traits.array.stride == sizeof(float);
}

[[nodiscard]] bool isFloatParameterArray(const SpvReflectBlockVariable& member) {
  if (isFloatParameterArrayType(member.type_description)) {
    return true;
  }
  if (!member.type_description || member.type_description->op != SpvOpTypeStruct ||
      member.member_count != 1) {
    return false;
  }
  const SpvReflectBlockVariable& array = member.members[0];
  return array.offset == 0 && array.size == 64 && isFloatParameterArrayType(array.type_description);
}

void validateEffectInput(const SpvReflectInterfaceVariable& input) {
  if (input.built_in >= 0) {
    return;
  }
  const std::string name = input.name && *input.name ? input.name : "<unnamed>";
  if (input.location == 0) {
    if (!isFloatVector(input.type_description, 2)) {
      effectInterfaceError("fragment input '" + name + "' at location 0 must be float2 UV");
    }
  } else if (input.location == 1) {
    if (!isFloatVector(input.type_description, 4)) {
      effectInterfaceError("fragment input '" + name + "' at location 1 must be float4 tint");
    }
  } else {
    effectInterfaceError("fragment input '" + name + "' at unsupported location " +
                         std::to_string(input.location) + " (render2d provides only UV and tint)");
  }
}

bool validateEffectShaderInterface(std::span<const std::uint32_t> fragmentSpirv) {
  const ReflectedShader reflected(fragmentSpirv, "render2d effect fragment SPIR-V");
  const SpvReflectShaderModule& module = reflected.module();
  if (module.shader_stage != SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT) {
    effectInterfaceError("fragment shader module has the wrong shader stage");
  }

  for (std::uint32_t i = 0; i < module.input_variable_count; ++i) {
    const SpvReflectInterfaceVariable* input = module.input_variables[i];
    if (!input) {
      effectInterfaceError("fragment input reflection returned a null variable");
    }
    if (input->member_count > 0) {
      for (std::uint32_t member = 0; member < input->member_count; ++member) {
        validateEffectInput(input->members[member]);
      }
    } else {
      validateEffectInput(*input);
    }
  }

  for (std::uint32_t i = 0; i < module.descriptor_binding_count; ++i) {
    const SpvReflectDescriptorBinding& binding = module.descriptor_bindings[i];
    const std::string name = binding.name && *binding.name ? binding.name : "<unnamed>";
    SpvReflectDescriptorType expectedType = SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    if (binding.set == 0 && binding.binding == 0) {
      expectedType = SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    } else if (binding.set == 0 && binding.binding == 1) {
      expectedType = SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER;
    } else {
      effectInterfaceError("descriptor '" + name + "' at set " + std::to_string(binding.set) +
                           " binding " + std::to_string(binding.binding) +
                           " is unsupported (expected set 0 binding 0 sampled texture or binding 1 sampler)");
    }
    if (binding.descriptor_type != expectedType) {
      effectInterfaceError("descriptor '" + name + "' at set " + std::to_string(binding.set) +
                           " binding " + std::to_string(binding.binding) +
                           " has an incompatible descriptor type");
    }
    if (binding.array.dims_count != 1 ||
        binding.array.dims[0] != SPV_REFLECT_ARRAY_DIM_RUNTIME) {
      effectInterfaceError("descriptor '" + name + "' at set " + std::to_string(binding.set) +
                           " binding " + std::to_string(binding.binding) +
                           " must be a runtime array for the render2d bindless table");
    }
  }

  if (module.push_constant_block_count > 1) {
    effectInterfaceError("the fragment shader must declare at most one Wyrm effect push block");
  }
  if (module.push_constant_block_count == 0) {
    return false;
  }
  const SpvReflectBlockVariable& push = module.push_constant_blocks[0];
  if (push.offset != 0 || push.size < 96) {
    effectInterfaceError("the Wyrm effect push block must cover bytes 0 through 95");
  }
  requirePushMember(push, "textureId", 0, 4, "uint32", isUnsigned32);
  requirePushMember(push, "samplerId", 4, 4, "uint32", isUnsigned32);
  requirePushMember(push, "extent", 8, 8, "float2",
                    [](const auto& member) { return isFloatVector(member.type_description, 2); });
  requirePushMember(push, "additionalTextureId", 16, 4, "uint32", isUnsigned32);
  requirePushMember(push, "additionalSamplerId", 20, 4, "uint32", isUnsigned32);
  requirePushMember(push, "sourcePremultiplied", 24, 4, "uint32", isUnsigned32);
  requirePushMember(push, "additionalPremultiplied", 28, 4, "uint32", isUnsigned32);
  requirePushMember(push, "parameters", 32, 64, "float[16]", isFloatParameterArray);
  return true;
}

}  // namespace

Effect::Impl::Impl(graphics::Device& device, std::span<const std::uint32_t> fragmentSpirv,
                   std::initializer_list<std::string_view> floatParameters)
    : context(&graphics::context(device)) {
  usesEffectPushConstants = validateEffectShaderInterface(fragmentSpirv);
  if (floatParameters.size() > kEffectFloatParameterCount) {
    throw std::invalid_argument("effect declares more than 16 float parameters");
  }
  parameterIndices.reserve(floatParameters.size());
  for (const std::string_view name : floatParameters) {
    if (name.empty()) {
      throw std::invalid_argument("effect parameter names must not be empty");
    }
    if (std::find_if(parameterIndices.begin(), parameterIndices.end(), [name](const auto& item) {
          return item.first == name;
        }) != parameterIndices.end()) {
      throw std::invalid_argument("effect parameter '" + std::string(name) + "' is declared more than once");
    }
    parameterIndices.emplace_back(name, static_cast<std::uint32_t>(parameterIndices.size()));
  }

  vertexShader = graphics::createShaderModule(*context,
      std::span{wyrm::embedded::WYRM_RENDER2D_VERTEX_SPIRV}, lvk::Stage_Vert,
      "wyrm-render2d-effect-vertex");
  fragmentShader = graphics::createShaderModule(*context, fragmentSpirv, lvk::Stage_Frag,
                                                 "wyrm-render2d-effect-fragment");
  for (std::size_t i = 0; i < pipelines.size(); ++i) {
    lvk::RenderPipelineDesc desc;
    desc.smVert = vertexShader;
    desc.smFrag = fragmentShader;
    configureBlend(desc.color[0], kBlendModes[i]);
    desc.cullMode = lvk::CullMode_None;
    desc.vertexInput.inputBindings[0] = {
        .stride = static_cast<std::uint32_t>(sizeof(float) * 8U),
        .inputRate = lvk::VertexInputRate_Vertex,
    };
    desc.vertexInput.attributes[0] = {
        .location = 0,
        .binding = 0,
        .format = lvk::VertexFormat_Float2,
        .offset = 0,
    };
    desc.vertexInput.attributes[1] = {
        .location = 1,
        .binding = 0,
        .format = lvk::VertexFormat_Float2,
        .offset = sizeof(float) * 2U,
    };
    desc.vertexInput.attributes[2] = {
        .location = 2,
        .binding = 0,
        .format = lvk::VertexFormat_Float4,
        .offset = sizeof(float) * 4U,
    };
    desc.debugName = kPipelineNames[i];
    lvk::Result result;
    pipelines[i] = context->createRenderPipeline(desc, &result);
    requireResult(result, "LVK create parameterized render2d effect pipeline (check its shader bindings)");
    if (!pipelines[i].valid()) {
      throw std::runtime_error("LVK returned an invalid parameterized render2d effect pipeline; "
                               "the fragment shader bindings do not match the render2d effect interface");
    }
  }
}

Effect::Impl::~Impl() = default;

Effect::Effect(graphics::Device& device, std::span<const std::uint32_t> fragmentSpirv,
               std::initializer_list<std::string_view> floatParameters)
    : impl_(std::make_shared<Impl>(device, fragmentSpirv, floatParameters)) {}

Effect::~Effect() = default;
Effect::Effect(Effect&&) noexcept = default;
Effect& Effect::operator=(Effect&&) noexcept = default;

void Effect::setParameter(std::string_view name, float value) {
  if (!impl_) {
    throw std::logic_error("cannot set a parameter on a moved-from effect");
  }
  const auto found = std::find_if(impl_->parameterIndices.begin(), impl_->parameterIndices.end(),
                                  [name](const auto& parameter) { return parameter.first == name; });
  if (found == impl_->parameterIndices.end()) {
    throw std::invalid_argument("effect parameter '" + std::string(name) + "' is not declared by this effect");
  }
  if (!std::isfinite(value)) {
    throw std::invalid_argument("effect parameter '" + std::string(name) + "' must be finite");
  }
  impl_->parameters[found->second] = value;
}

void Effect::setTexture(Texture& texture) {
  if (!impl_) {
    throw std::logic_error("cannot bind a texture to a moved-from effect");
  }
  if (!texture.impl_ || !texture.impl_->texture.valid()) {
    throw std::invalid_argument("effect additional texture has no live LVK resource");
  }
  if (texture.impl_->context != impl_->context) {
    throw std::invalid_argument("effect additional texture must use the same graphics Device");
  }
  impl_->sampledTexture = texture.impl_;
  impl_->sampledCanvas.reset();
}

void Effect::setTexture(Canvas& canvas) {
  if (!impl_) {
    throw std::logic_error("cannot bind a canvas to a moved-from effect");
  }
  if (!canvas.impl_ || !canvas.impl_->texture.valid()) {
    throw std::invalid_argument("effect additional canvas has no live LVK resource");
  }
  if (canvas.impl_->context != impl_->context) {
    throw std::invalid_argument("effect additional canvas must use the same graphics Device");
  }
  impl_->sampledTexture.reset();
  impl_->sampledCanvas = canvas.impl_;
}

void Effect::clearTexture() {
  if (!impl_) {
    throw std::logic_error("cannot clear texture on a moved-from effect");
  }
  impl_->sampledTexture.reset();
  impl_->sampledCanvas.reset();
}

}  // namespace wyrm::render2d
