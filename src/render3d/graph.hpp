#pragma once

#include <wyrm/core/extent.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wyrm::render3d::graph {

using Extent2D = ::wyrm::core::Extent2D;

struct ResourceId final {
  static constexpr std::uint32_t invalidValue = UINT32_MAX;
  std::uint32_t value = invalidValue;

  [[nodiscard]] constexpr bool valid() const { return value != invalidValue; }
  friend constexpr bool operator==(ResourceId, ResourceId) = default;
};

struct PassId final {
  static constexpr std::uint32_t invalidValue = UINT32_MAX;
  std::uint32_t value = invalidValue;

  [[nodiscard]] constexpr bool valid() const { return value != invalidValue; }
  friend constexpr bool operator==(PassId, PassId) = default;
};

enum class Format : std::uint8_t { R8Unorm, R16Float, RGBA8Unorm, RGBA16Float, D32Float };
enum class Transfer : std::uint8_t { Data, Linear, SRGB };

enum class Usage : std::uint8_t {
  None = 0,
  Sampled = 1U << 0U,
  ColorAttachment = 1U << 1U,
  DepthAttachment = 1U << 2U,
  TransferSource = 1U << 3U,
  TransferDestination = 1U << 4U,
};

[[nodiscard]] constexpr Usage operator|(Usage left, Usage right) {
  return static_cast<Usage>(static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right));
}
[[nodiscard]] constexpr Usage operator&(Usage left, Usage right) {
  return static_cast<Usage>(static_cast<std::uint8_t>(left) & static_cast<std::uint8_t>(right));
}
constexpr Usage& operator|=(Usage& left, Usage right) { return left = left | right; }
[[nodiscard]] constexpr bool hasUsage(Usage value, Usage required) {
  return (value & required) == required;
}

enum class Op : std::uint8_t {
  Shadow,
  Prepass,
  AO,
  AODenoise,
  SkyOpaque,
  Scatter,
  ScatterComposite,
  BloomDown,
  BloomUp,
  ToneMap,
  FXAA,
};

enum class ReadAccess : std::uint8_t { Sampled, ColorAttachment, DepthAttachment };
enum class WriteAccess : std::uint8_t { ColorAttachment, DepthAttachment };

struct ResourceDesc final {
  std::string name;
  Extent2D extent{};
  Format format = Format::RGBA16Float;
  Transfer transfer = Transfer::Linear;
  Usage usage = Usage::None;
  // Imports can supply initial contents; external outputs can be written by a pass.
  bool external = false;
};

struct Resource final {
  ResourceId id{};
  ResourceDesc desc;
};

struct ResourceRead final {
  ResourceId resource{};
  ReadAccess access = ReadAccess::Sampled;
};

struct ResourceWrite final {
  ResourceId resource{};
  WriteAccess access = WriteAccess::ColorAttachment;
};

struct PassDesc final {
  std::string name;
  Op op = Op::SkyOpaque;
  std::vector<ResourceRead> reads;
  std::vector<ResourceWrite> writes;
  std::vector<PassId> after;
};

struct Pass final {
  PassId id{};
  PassDesc desc;
};

struct ExecutionPlan final {
  // Dependencies are indexed by the original PassId value.
  std::vector<PassId> order;
  std::vector<std::vector<PassId>> dependencies;
  std::string dumpText;

  [[nodiscard]] const std::string& dump() const noexcept { return dumpText; }
};

class Graph final {
 public:
  [[nodiscard]] ResourceId addResource(ResourceDesc desc);
  [[nodiscard]] PassId addPass(PassDesc desc);

  [[nodiscard]] const std::vector<Resource>& resources() const { return resources_; }
  [[nodiscard]] const std::vector<Pass>& passes() const { return passes_; }
  [[nodiscard]] const Resource& resource(ResourceId id) const;
  [[nodiscard]] const Pass& pass(PassId id) const;

  [[nodiscard]] ExecutionPlan compile() const;
  [[nodiscard]] std::string dump() const { return compile().dump(); }

 private:
  std::vector<Resource> resources_;
  std::vector<Pass> passes_;
};

[[nodiscard]] std::string_view toString(Format value);
[[nodiscard]] std::string_view toString(Transfer value);
[[nodiscard]] std::string_view toString(Usage value);
[[nodiscard]] std::string_view toString(Op value);
[[nodiscard]] std::string_view toString(ReadAccess value);
[[nodiscard]] std::string_view toString(WriteAccess value);

}  // namespace wyrm::render3d::graph
