#pragma once

#include <lvk/LVK.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wyrm/render2d.hpp>

namespace wyrm::render2d {

inline constexpr std::size_t kEffectFloatParameterCount = 16;
using EffectParameters = std::array<float, kEffectFloatParameterCount>;

struct Effect::Impl final {
  Impl(graphics::Device& device, std::span<const std::uint32_t> fragmentSpirv,
       std::initializer_list<std::string_view> floatParameters);
  ~Impl();

  lvk::IContext* context = nullptr;
  lvk::Holder<lvk::ShaderModuleHandle> vertexShader;
  lvk::Holder<lvk::ShaderModuleHandle> fragmentShader;
  std::array<lvk::Holder<lvk::RenderPipelineHandle>, 4> pipelines;
  std::vector<std::pair<std::string, std::uint32_t>> parameterIndices;
  EffectParameters parameters{};
  bool usesEffectPushConstants = false;
  std::shared_ptr<Texture::Impl> sampledTexture;
  std::shared_ptr<Canvas::Impl> sampledCanvas;
};

}  // namespace wyrm::render2d
