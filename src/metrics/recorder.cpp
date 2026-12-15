#include <wyrm/metrics/recorder.hpp>

#include "graphics/device_access.hpp"

#include <lvk/vulkan/VulkanClasses.h>
#include <volk.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wyrm::metrics {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::uint32_t kFrameBeginQuery = 0;
constexpr std::uint32_t kFrameEndQuery = 1;
constexpr std::uint32_t kPassQueryBase = 2;
constexpr std::uint32_t kMaxPassEvents = 64;
constexpr std::uint32_t kQueryCount = kPassQueryBase + kMaxPassEvents * 2;
// A distinct query range per fixed sample avoids clobbering in-flight frames.
constexpr std::uint32_t kMaxRecordedSamples = 600;

std::string_view stageName(GpuStage stage) noexcept {
  switch (stage) {
    case GpuStage::Clear: return "clear";
    case GpuStage::Sky: return "sky";
    case GpuStage::Shadow: return "shadow";
    case GpuStage::Scene: return "scene";
    case GpuStage::Prepass: return "prepass";
    case GpuStage::AO: return "ao";
    case GpuStage::Atmosphere: return "atmosphere";
    case GpuStage::Bloom: return "bloom";
    case GpuStage::BloomDownsample: return "bloom_downsample";
    case GpuStage::BloomUpsample: return "bloom_upsample";
    case GpuStage::ToneMap: return "tone_map";
    case GpuStage::FXAA: return "fxaa";
    case GpuStage::HUD: return "hud";
  }
  return "unknown";
}

std::optional<std::size_t> legacyBucket(std::string_view stage) noexcept {
  if (stage == "clear") return 0;
  if (stage == "sky") return 1;
  if (stage == "shadow") return 2;
  if (stage == "sky-opaque" || stage == "sky_opaque") return 1;
  return 3;
}

struct PassQuery final {
  std::string name;
  std::uint32_t startQuery = 0;
  std::uint32_t endQuery = 0;
  std::optional<std::size_t> bucket;
  bool includePassMap = false;
  bool startWritten = false;
  bool endWritten = false;
};
std::string jsonString(std::string_view value) {
  std::string output;
  output.reserve(value.size() + 2);
  output.push_back('"');
  for (const unsigned char character : value) {
    switch (character) {
      case '"': output += "\\\""; break;
      case '\\': output += "\\\\"; break;
      case '\b': output += "\\b"; break;
      case '\f': output += "\\f"; break;
      case '\n': output += "\\n"; break;
      case '\r': output += "\\r"; break;
      case '\t': output += "\\t"; break;
      default:
        if (character < 0x20) {
          constexpr char digits[] = "0123456789abcdef";
          output += "\\u00";
          output.push_back(digits[(character >> 4) & 0xf]);
          output.push_back(digits[character & 0xf]);
        } else {
          output.push_back(static_cast<char>(character));
        }
    }
  }
  output.push_back('"');
  return output;
}

void writeOptional(std::ostream& output, const std::optional<double>& value) {
  if (value && std::isfinite(*value)) {
    output << std::setprecision(9) << *value;
  } else {
    output << "null";
  }
}

}  // namespace

struct Recorder::Impl final {
  struct FrameSample final {
    double cpuFrameMs = 0.0;
    double cpuSubmitMs = 0.0;
    double acquireMs = 0.0;
    double presentCallMs = 0.0;
    double renderWaitMs = 0.0;
    double presentWaitMs = 0.0;
    double otherWaitMs = 0.0;
    std::optional<double> gpuSubmitSpanMs;
    std::optional<double> gpuFrameMs;
    std::optional<double> gpuPresentBlitMs;
    std::array<std::optional<double>, 4> gpuStagesMs{};
    std::unordered_map<std::string, std::optional<double>> gpuPassesMs;
    std::vector<PassQuery> passQueries;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t acquireCalls = 0;
    std::uint32_t presentCallCalls = 0;
    std::uint64_t drawCalls = 0;
    std::uint64_t triangles = 0;
    std::uint64_t submissions = 0;
    std::uint64_t renderSubmissions = 0;
    std::uint64_t presentSubmissions = 0;
    std::uint64_t otherSubmissions = 0;
    std::uint64_t waits = 0;
    std::uint32_t renderWaitCalls = 0;
    std::uint32_t presentWaitCalls = 0;
    std::uint32_t otherWaitCalls = 0;
    bool presented = false;
    bool extendedMetrics = false;
    std::uint32_t queryBase = 0;
    bool frameBeginWritten = false;
    bool frameEndWritten = false;
  };

  explicit Impl(graphics::Device& renderDevice)
      : device(renderDevice),
        vkDevice(graphics::vkDevice(renderDevice)),
        expectedExtent(renderDevice.extent()) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(graphics::physicalDevice(device), &properties);
    gpuName = properties.deviceName;
    apiVersion = "Vulkan " + std::to_string(VK_VERSION_MAJOR(properties.apiVersion)) + "." +
                 std::to_string(VK_VERSION_MINOR(properties.apiVersion)) + "." +
                 std::to_string(VK_VERSION_PATCH(properties.apiVersion));
    driverVersion = "0x";
    constexpr char hex[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
      driverVersion.push_back(hex[(properties.driverVersion >> shift) & 0xf]);
    }
    timestampPeriodMs = static_cast<double>(properties.limits.timestampPeriod) * 1.0e-6;

    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(graphics::physicalDevice(device), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(graphics::physicalDevice(device), &familyCount, families.data());
    const std::uint32_t family = graphics::graphicsQueueFamilyIndex(device);
    if (family < familyCount) {
      timestampValidBits = families[family].timestampValidBits;
    }
    if (timestampValidBits != 0 && timestampPeriodMs > 0.0) {
      VkQueryPoolCreateInfo queryInfo{};
      queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
      queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
      queryInfo.queryCount = kQueryCount * kMaxRecordedSamples;
      const VkResult result = vkCreateQueryPool(vkDevice, &queryInfo, nullptr, &queryPool);
      queriesAvailable = result == VK_SUCCESS && queryPool != VK_NULL_HANDLE;
      if (!queriesAvailable) {
        timestampReason = "vkCreateQueryPool failed with VkResult " + std::to_string(result);
      }
    } else {
      timestampReason = "graphics queue does not support timestamp queries";
    }
  }

  ~Impl() {
    if (queryPool != VK_NULL_HANDLE) {
      vkDestroyQueryPool(vkDevice, queryPool, nullptr);
    }
  }

  double elapsedMs(Clock::time_point start, Clock::time_point end) const noexcept {
    return std::chrono::duration<double, std::milli>(end - start).count();
  }

  std::optional<double> queryDuration(std::uint32_t first, std::uint32_t second) {
    if (!queriesAvailable) return std::nullopt;
    struct QueryResult final {
      std::uint64_t value = 0;
      std::uint64_t available = 0;
    };
    std::array<QueryResult, 2> results{};
    const VkResult firstResult = vkGetQueryPoolResults(
        vkDevice, queryPool, first, 1, sizeof(QueryResult), &results[0], sizeof(QueryResult),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    const VkResult secondResult = vkGetQueryPoolResults(
        vkDevice, queryPool, second, 1, sizeof(QueryResult), &results[1], sizeof(QueryResult),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (firstResult != VK_SUCCESS || secondResult != VK_SUCCESS ||
        results[0].available == 0 || results[1].available == 0) {
      ++queryMisses;
      return std::nullopt;
    }
    std::uint64_t delta = results[1].value - results[0].value;
    if (timestampValidBits < 64) {
      delta &= (std::uint64_t{1} << timestampValidBits) - 1;
    }
    const double milliseconds = static_cast<double>(delta) * timestampPeriodMs;
    return std::isfinite(milliseconds) ? std::optional<double>{milliseconds} : std::nullopt;
  }

  void updateSampleQueries(FrameSample& sample) {
    if (!queriesAvailable) return;
    if (sample.frameBeginWritten && sample.frameEndWritten) {
      sample.gpuSubmitSpanMs =
          queryDuration(sample.queryBase + kFrameBeginQuery, sample.queryBase + kFrameEndQuery);
    }

    std::array<double, 4> bucketSums{};
    std::array<bool, 4> bucketValid{true, true, true, true};
    std::array<bool, 4> bucketSeen{};
    std::unordered_map<std::string, double> passSums;
    std::unordered_map<std::string, bool> passValid;
    for (const auto& pass : sample.passQueries) {
      std::optional<double> duration;
      if (pass.startWritten && pass.endWritten) {
        duration = queryDuration(pass.startQuery, pass.endQuery);
      }
      if (pass.includePassMap) {
        auto [sum, inserted] = passSums.try_emplace(pass.name, 0.0);
        (void)inserted;
        auto [valid, insertedValid] = passValid.try_emplace(pass.name, true);
        (void)insertedValid;
        if (duration) sum->second += *duration;
        else valid->second = false;
      }
      if (pass.bucket) {
        const std::size_t bucket = *pass.bucket;
        bucketSeen[bucket] = true;
        if (duration) bucketSums[bucket] += *duration;
        else bucketValid[bucket] = false;
      }
    }
    for (const auto& [name, sum] : passSums) {
      sample.gpuPassesMs.emplace(name, passValid[name] ? std::optional<double>{sum}
                                                       : std::nullopt);
    }

    if (sample.extendedMetrics) {
      double gpuFrame = 0.0;
      bool complete = true;
      for (std::size_t bucket = 0; bucket < sample.gpuStagesMs.size(); ++bucket) {
        if (!bucketSeen[bucket]) {
          sample.gpuStagesMs[bucket] = 0.0;
        } else if (bucketValid[bucket]) {
          sample.gpuStagesMs[bucket] = bucketSums[bucket];
        }
        if (sample.gpuStagesMs[bucket]) gpuFrame += *sample.gpuStagesMs[bucket];
        else complete = false;
      }
      if (complete) sample.gpuFrameMs = gpuFrame;
      return;
    }

    bool complete = true;
    double gpuFrame = 0.0;
    for (std::size_t bucket = 0; bucket < sample.gpuStagesMs.size(); ++bucket) {
      if (bucketSeen[bucket] && bucketValid[bucket]) {
        sample.gpuStagesMs[bucket] = bucketSums[bucket];
        gpuFrame += bucketSums[bucket];
      } else {
        complete = false;
      }
    }
    if (complete) sample.gpuFrameMs = gpuFrame;
  }

  graphics::Device& device;
  VkDevice vkDevice = VK_NULL_HANDLE;
  VkQueryPool queryPool = VK_NULL_HANDLE;
  core::Extent2D expectedExtent{};
  bool queriesAvailable = false;
  std::uint32_t timestampValidBits = 0;
  double timestampPeriodMs = 0.0;
  std::string timestampReason;
  std::string gpuName;
  std::string driverVersion;
  std::string apiVersion;
  std::optional<std::string> presentMode;
  bool presentBlitQueriesAvailable = false;
  std::uint64_t presentBlitQueryMisses = 0;
  std::unordered_map<std::string, std::uint64_t> allocations;
  std::uint64_t currentAllocationBytes = 0;
  std::uint64_t peakAllocationBytes = 0;
  std::uint64_t queryMisses = 0;
  bool drained = false;
  std::uint32_t shutdownDrainCalls = 0;
  double shutdownDrainMs = 0.0;
  std::uint64_t shutdownWaitCalls = 0;
  std::uint32_t shutdownRenderWaitCalls = 0;
  std::uint32_t shutdownPresentWaitCalls = 0;
  std::uint32_t shutdownOtherWaitCalls = 0;
  double shutdownWaitMs = 0.0;
  double shutdownRenderWaitMs = 0.0;
  double shutdownPresentWaitMs = 0.0;
  double shutdownOtherWaitMs = 0.0;
  std::vector<FrameSample> samples;
  Clock::time_point frameStart{};
  core::Extent2D frameExtent{};
  FrameSample current{};
  std::vector<std::size_t> openPasses;
  bool frameOpen = false;
  bool collectFrame = false;
  bool queryReset = false;
  bool frameTimestampStarted = false;
  bool submitTimestampStarted = false;
  bool explicitFrameSpan = false;
  bool extendedMetrics = false;
  bool resolutionStable = true;
  std::uint32_t warmupFrames = 0;
};

Recorder::Recorder(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {
  if (graphics::detail::DeviceAccess::recorder(device) != nullptr) {
    throw std::logic_error("only one metrics Recorder may be attached to a graphics Device");
  }
  graphics::detail::DeviceAccess::setRecorder(device, this);
  const auto extent = graphics::frameSlotExtent(device);
  const std::uint64_t pixels = static_cast<std::uint64_t>(extent.width) * extent.height;
  for (std::uint32_t slot = 0; slot < graphics::frameSlotCount(device); ++slot) {
    const std::string prefix = "device.slot." + std::to_string(slot) + ".";
    trackAllocation(prefix + "color", pixels * 4);
    trackAllocation(prefix + "depth", pixels * sizeof(float));
  }
}

Recorder::~Recorder() {
  if (impl_) {
    graphics::detail::DeviceAccess::setRecorder(impl_->device, nullptr);
  }
}

void Recorder::beginFrame(bool collect) {
  if (impl_->frameOpen) {
    throw std::logic_error("metrics Recorder beginFrame called before the previous frame ended");
  }
  if (impl_->drained) {
    throw std::logic_error("metrics Recorder cannot start a frame after the final drain");
  }
  const auto extent = impl_->device.extent();
  if (extent.width != impl_->expectedExtent.width || extent.height != impl_->expectedExtent.height) {
    impl_->resolutionStable = false;
    throw std::runtime_error("benchmark render extent changed from its initial framebuffer size");
  }
  impl_->frameOpen = true;
  impl_->collectFrame = collect;
  impl_->frameExtent = extent;
  impl_->current = {};
  if (collect) {
    impl_->frameStart = Clock::now();
    impl_->current.queryBase = static_cast<std::uint32_t>(impl_->samples.size()) * kQueryCount;
  } else {
    ++impl_->warmupFrames;
  }
  impl_->queryReset = false;
  impl_->frameTimestampStarted = false;
  impl_->submitTimestampStarted = false;
  impl_->explicitFrameSpan = false;
  impl_->extendedMetrics = false;
  impl_->openPasses.clear();
}

void Recorder::endFrame(bool presented) {
  if (!impl_->frameOpen) {
    throw std::logic_error("metrics Recorder endFrame called without beginFrame");
  }
  const auto extent = impl_->device.extent();
  if (extent.width != impl_->expectedExtent.width || extent.height != impl_->expectedExtent.height ||
      extent.width != impl_->frameExtent.width || extent.height != impl_->frameExtent.height) {
    impl_->resolutionStable = false;
    throw std::runtime_error("benchmark render extent changed during a measured frame");
  }
  if (impl_->collectFrame) {
    impl_->current.cpuFrameMs = impl_->elapsedMs(impl_->frameStart, Clock::now());
    impl_->current.presented = presented;
    impl_->current.width = extent.width;
    impl_->current.height = extent.height;
    impl_->current.extendedMetrics = impl_->extendedMetrics;
    impl_->samples.push_back(std::move(impl_->current));
  }
  impl_->frameOpen = false;
  impl_->collectFrame = false;
}

bool Recorder::collectingFrame() const noexcept {
  return impl_->frameOpen && impl_->collectFrame;
}

std::optional<Recorder::FrameToken> Recorder::frameToken() const noexcept {
  if (!collectingFrame()) return std::nullopt;
  return static_cast<FrameToken>(impl_->samples.size());
}
void Recorder::drain() {
  if (impl_->frameOpen) {
    throw std::logic_error("metrics Recorder cannot drain while a frame is open");
  }
  if (impl_->drained) return;
  const auto start = Clock::now();
  const VkResult result = vkDeviceWaitIdle(impl_->vkDevice);
  impl_->shutdownDrainMs += impl_->elapsedMs(start, Clock::now());
  ++impl_->shutdownDrainCalls;
  if (result != VK_SUCCESS) {
    throw std::runtime_error("final benchmark vkDeviceWaitIdle failed with VkResult " +
                             std::to_string(result));
  }
  if (impl_->queriesAvailable) {
    for (auto& sample : impl_->samples) {
      impl_->updateSampleQueries(sample);
    }
  }
  impl_->drained = true;
}

bool Recorder::drained() const noexcept {
  return impl_->drained;
}

void Recorder::gpuFrameBegin(lvk::ICommandBuffer& commands) {
  if (!collectingFrame() || impl_->samples.size() >= kMaxRecordedSamples) return;
  impl_->extendedMetrics = true;
  impl_->current.extendedMetrics = true;
  impl_->explicitFrameSpan = true;
  if (!impl_->queriesAvailable) return;
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  if (!impl_->queryReset) {
    vkCmdResetQueryPool(commandBuffer, impl_->queryPool, impl_->current.queryBase, kQueryCount);
    impl_->queryReset = true;
  }
  if (!impl_->frameTimestampStarted) {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                         impl_->queryPool, impl_->current.queryBase + kFrameBeginQuery);
    impl_->current.frameBeginWritten = true;
    impl_->frameTimestampStarted = true;
    impl_->submitTimestampStarted = true;
  }
}

void Recorder::gpuFrameEnd(lvk::ICommandBuffer& commands) {
  if (!collectingFrame() || !impl_->queriesAvailable ||
      impl_->samples.size() >= kMaxRecordedSamples ||
      !impl_->current.frameBeginWritten || impl_->current.frameEndWritten) {
    return;
  }
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                       impl_->queryPool, impl_->current.queryBase + kFrameEndQuery);
  impl_->current.frameEndWritten = true;
}

void Recorder::beginPass(lvk::ICommandBuffer& commands, std::string_view name,
                         bool includePassMap, int bucket, bool extended) {
  if (!collectingFrame() || name.empty() || impl_->samples.size() >= kMaxRecordedSamples ||
      impl_->current.passQueries.size() >= kMaxPassEvents) {
    return;
  }
  if (extended) {
    impl_->extendedMetrics = true;
    impl_->current.extendedMetrics = true;
  }
  PassQuery pass;
  pass.name = std::string(name);
  if (bucket >= 0 && bucket < 4) pass.bucket = static_cast<std::size_t>(bucket);
  pass.includePassMap = includePassMap;
  if (!impl_->queriesAvailable) {
    impl_->current.passQueries.push_back(std::move(pass));
    impl_->openPasses.push_back(impl_->current.passQueries.size() - 1);
    return;
  }
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  if (!impl_->queryReset) {
    vkCmdResetQueryPool(commandBuffer, impl_->queryPool, impl_->current.queryBase, kQueryCount);
    impl_->queryReset = true;
  }
  const std::uint32_t localQuery =
      kPassQueryBase + static_cast<std::uint32_t>(impl_->current.passQueries.size()) * 2;
  pass.startQuery = impl_->current.queryBase + localQuery;
  pass.endQuery = impl_->current.queryBase + localQuery + 1;

  if (!impl_->submitTimestampStarted) {
    if (!impl_->frameTimestampStarted) {
      vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                           impl_->queryPool, impl_->current.queryBase + kFrameBeginQuery);
      impl_->current.frameBeginWritten = true;
      impl_->frameTimestampStarted = true;
      pass.startQuery = impl_->current.queryBase + kFrameBeginQuery;
    } else {
      vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                           impl_->queryPool, pass.startQuery);
    }
    impl_->submitTimestampStarted = true;
  } else {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                         impl_->queryPool, pass.startQuery);
  }
  pass.startWritten = true;
  impl_->current.passQueries.push_back(std::move(pass));
  impl_->openPasses.push_back(impl_->current.passQueries.size() - 1);
}

void Recorder::endPass(lvk::ICommandBuffer& commands, std::string_view name) {
  if (!collectingFrame() || name.empty() || impl_->samples.size() >= kMaxRecordedSamples) {
    return;
  }
  auto open = impl_->openPasses.end();
  for (auto it = impl_->openPasses.rbegin(); it != impl_->openPasses.rend(); ++it) {
    if (impl_->current.passQueries[*it].name == name) {
      open = std::prev(it.base());
      break;
    }
  }
  if (open == impl_->openPasses.end()) return;
  const std::size_t index = *open;
  impl_->openPasses.erase(open);
  auto& pass = impl_->current.passQueries[index];
  if (pass.endWritten || !impl_->queriesAvailable) return;
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                       impl_->queryPool, pass.endQuery);
  pass.endWritten = true;
  if (!impl_->explicitFrameSpan && !impl_->extendedMetrics && name == "scene" &&
      !impl_->current.frameEndWritten) {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                         impl_->queryPool, impl_->current.queryBase + kFrameEndQuery);
    impl_->current.frameEndWritten = true;
  }
}

void Recorder::gpuBegin(lvk::ICommandBuffer& commands, std::string_view stage) {
  const auto bucket = legacyBucket(stage);
  beginPass(commands, stage, true, bucket ? static_cast<int>(*bucket) : -1, true);
}

void Recorder::gpuEnd(lvk::ICommandBuffer& commands, std::string_view stage) {
  endPass(commands, stage);
}

void Recorder::gpuBegin(lvk::ICommandBuffer& commands, GpuStage stage) {
  const auto name = stageName(stage);
  const auto value = static_cast<std::uint8_t>(stage);
  if (value <= static_cast<std::uint8_t>(GpuStage::Scene)) {
    if (impl_->extendedMetrics) return;
    beginPass(commands, name, false, static_cast<int>(value), false);
    return;
  }
  const auto bucket = legacyBucket(name);
  beginPass(commands, name, true, bucket ? static_cast<int>(*bucket) : -1, true);
}

void Recorder::gpuEnd(lvk::ICommandBuffer& commands, GpuStage stage) {
  endPass(commands, stageName(stage));
}


void Recorder::recordAcquire(double cpuMilliseconds) noexcept {
  if (!collectingFrame()) return;
  impl_->current.acquireMs += cpuMilliseconds;
  ++impl_->current.acquireCalls;
}

void Recorder::recordPresentCall(double cpuMilliseconds) noexcept {
  if (!collectingFrame()) return;
  impl_->current.presentCallMs += cpuMilliseconds;
  ++impl_->current.presentCallCalls;
}
void Recorder::recordPresentGpuMilliseconds(double milliseconds) noexcept {
  if (!collectingFrame() || !std::isfinite(milliseconds)) return;
  impl_->current.gpuPresentBlitMs = milliseconds;
}

void Recorder::recordPresentGpuMilliseconds(FrameToken frame, double milliseconds) noexcept {
  if (!std::isfinite(milliseconds)) return;
  if (collectingFrame() && frame == impl_->samples.size()) {
    impl_->current.gpuPresentBlitMs = milliseconds;
  } else if (frame < impl_->samples.size()) {
    impl_->samples[static_cast<std::size_t>(frame)].gpuPresentBlitMs = milliseconds;
  }
}

void Recorder::setPresentBlitTimestampCapability(bool available) noexcept {
  impl_->presentBlitQueriesAvailable = available;
}

void Recorder::recordPresentGpuQueryUnavailable() noexcept {
  if (collectingFrame()) ++impl_->presentBlitQueryMisses;
}

void Recorder::recordPresentGpuQueryUnavailable(FrameToken frame) noexcept {
  if ((collectingFrame() && frame == impl_->samples.size()) || frame < impl_->samples.size()) {
    ++impl_->presentBlitQueryMisses;
  }
}



void Recorder::recordSubmit(double cpuMilliseconds, SubmitKind kind) noexcept {
  if (!impl_->frameOpen || !impl_->collectFrame) return;
  impl_->current.cpuSubmitMs += cpuMilliseconds;
  ++impl_->current.submissions;
  switch (kind) {
    case SubmitKind::Render: ++impl_->current.renderSubmissions; break;
    case SubmitKind::Present: ++impl_->current.presentSubmissions; break;
    case SubmitKind::Other: ++impl_->current.otherSubmissions; break;
  }
  impl_->submitTimestampStarted = false;
}

void Recorder::recordWait(double cpuMilliseconds, WaitKind kind) noexcept {
  if (!std::isfinite(cpuMilliseconds)) return;
  if (collectingFrame()) {
    ++impl_->current.waits;
    switch (kind) {
      case WaitKind::Render:
        impl_->current.renderWaitMs += cpuMilliseconds;
        ++impl_->current.renderWaitCalls;
        break;
      case WaitKind::Present:
        impl_->current.presentWaitMs += cpuMilliseconds;
        ++impl_->current.presentWaitCalls;
        break;
      case WaitKind::Other:
        impl_->current.otherWaitMs += cpuMilliseconds;
        ++impl_->current.otherWaitCalls;
        break;
    }
    return;
  }
  if (!impl_->drained) return;
  ++impl_->shutdownWaitCalls;
  impl_->shutdownWaitMs += cpuMilliseconds;
  switch (kind) {
    case WaitKind::Render:
      ++impl_->shutdownRenderWaitCalls;
      impl_->shutdownRenderWaitMs += cpuMilliseconds;
      break;
    case WaitKind::Present:
      ++impl_->shutdownPresentWaitCalls;
      impl_->shutdownPresentWaitMs += cpuMilliseconds;
      break;
    case WaitKind::Other:
      ++impl_->shutdownOtherWaitCalls;
      impl_->shutdownOtherWaitMs += cpuMilliseconds;
      break;
  }
}

void Recorder::recordDraw(std::uint64_t triangles) noexcept {
  if (!impl_->frameOpen || !impl_->collectFrame) return;
  ++impl_->current.drawCalls;
  impl_->current.triangles += triangles;
}

void Recorder::trackAllocation(std::string_view key, std::uint64_t bytes) {
  if (key.empty()) return;
  const std::string ownedKey(key);
  const auto found = impl_->allocations.find(ownedKey);
  if (found != impl_->allocations.end()) {
    impl_->currentAllocationBytes -= found->second;
    if (bytes == 0) {
      impl_->allocations.erase(found);
    } else {
      found->second = bytes;
      impl_->currentAllocationBytes += bytes;
    }
  } else if (bytes != 0) {
    impl_->allocations.emplace(ownedKey, bytes);
    impl_->currentAllocationBytes += bytes;
  }
  impl_->peakAllocationBytes = std::max(impl_->peakAllocationBytes, impl_->currentAllocationBytes);
}

void Recorder::releaseAllocation(std::string_view key) noexcept {
  try {
    const auto found = impl_->allocations.find(std::string(key));
    if (found == impl_->allocations.end()) return;
    impl_->currentAllocationBytes -= found->second;
    impl_->allocations.erase(found);
  } catch (...) {
  }
}

void Recorder::setPresentMode(std::string_view mode) noexcept {
  try {
    impl_->presentMode = std::string(mode);
  } catch (...) {
    impl_->presentMode.reset();
  }
}

bool Recorder::timestampQueriesAvailable() const noexcept {
  return impl_->queriesAvailable;
}

std::uint64_t Recorder::trackedAllocationBytes() const noexcept {
  return impl_->peakAllocationBytes;
}

void Recorder::writeJson(const std::filesystem::path& path, std::string_view version,
                         std::uint32_t width, std::uint32_t height,
                         std::uint32_t warmupFrames, std::uint32_t sampleFrames,
                         std::uint32_t round, std::string_view renderSettingsJson,
                         std::string_view renderGraphJson) const {
  if (impl_->frameOpen) {
    throw std::logic_error("cannot write benchmark JSON while a frame is open");
  }
  if (!impl_->drained) {
    throw std::logic_error("call Recorder::drain before writing benchmark JSON");
  }
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path());
  }
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("cannot open benchmark metrics output: " + path.string());
  }

  std::set<std::string> passNames;
  std::uint64_t drawCalls = 0;
  std::uint64_t triangles = 0;
  std::uint64_t submissions = 0;
  std::uint64_t renderSubmissions = 0;
  std::uint64_t presentSubmissions = 0;
  std::uint64_t otherSubmissions = 0;
  std::uint64_t waits = 0;
  std::uint64_t otherWaitCalls = 0;
  std::uint64_t presentedFrames = 0;
  for (const auto& sample : impl_->samples) {
    drawCalls += sample.drawCalls;
    triangles += sample.triangles;
    submissions += sample.submissions;
    renderSubmissions += sample.renderSubmissions;
    presentSubmissions += sample.presentSubmissions;
    otherSubmissions += sample.otherSubmissions;
    otherWaitCalls += sample.otherWaitCalls;
    waits += sample.waits;
    presentedFrames += sample.presented ? 1 : 0;
    if (sample.extendedMetrics) {
      for (const auto& pass : sample.passQueries) {
        if (pass.includePassMap) passNames.insert(pass.name);
      }
    }
  }

  output << "{\n  \"schema_version\":1,\n"
         << "  \"version\":" << jsonString(version) << ",\n";
  if (!renderSettingsJson.empty()) {
    output << "  \"render_settings\":" << renderSettingsJson << ",\n";
  }
  if (!renderGraphJson.empty()) {
    output << "  \"render_graph\":" << renderGraphJson << ",\n";
  }
  output << "  \"round\":" << round << ",\n"
         << "  \"width\":" << impl_->device.extent().width << ",\n"
         << "  \"height\":" << impl_->device.extent().height << ",\n"
         << "  \"requested_width\":" << width << ",\n"
         << "  \"requested_height\":" << height << ",\n"
         << "  \"warmup_frames_requested\":" << warmupFrames << ",\n"
         << "  \"warmup_frames_recorded\":" << impl_->warmupFrames << ",\n"
         << "  \"sample_frames_requested\":" << sampleFrames << ",\n"
         << "  \"sample_frames_recorded\":" << impl_->samples.size() << ",\n"
         << "  \"presented_frames\":" << presentedFrames << ",\n"
         << "  \"resolution_stable\":"
         << ((impl_->resolutionStable && impl_->device.extent().width == impl_->expectedExtent.width &&
              impl_->device.extent().height == impl_->expectedExtent.height) ? "true" : "false") << ",\n"
         << "  \"cpu_frame_scope\":\"beginFrame before clear/render through present return; excludes event and camera updates\",\n"
         << "  \"counter_scope\":\"total across recorded sample frames\",\n"
         << "  \"draw_calls\":" << drawCalls << ",\n"
         << "  \"triangles\":" << triangles << ",\n"
         << "  \"submissions\":" << submissions << ",\n"
         << "  \"render_submissions\":" << renderSubmissions << ",\n"
         << "  \"present_submissions\":" << presentSubmissions << ",\n"
         << "  \"other_submissions\":" << otherSubmissions << ",\n"
         << "  \"waits\":" << waits << ",\n"
         << "  \"other_wait_calls\":" << otherWaitCalls << ",\n"
         << "  \"shutdown_drain_calls\":" << impl_->shutdownDrainCalls << ",\n"
         << "  \"shutdown_drain_ms\":" << std::setprecision(9) << impl_->shutdownDrainMs << ",\n"
         << "  \"shutdown_wait_calls\":" << impl_->shutdownWaitCalls << ",\n"
         << "  \"shutdown_wait_ms\":" << std::setprecision(9) << impl_->shutdownWaitMs << ",\n"
         << "  \"shutdown_render_wait_calls\":" << impl_->shutdownRenderWaitCalls << ",\n"
         << "  \"shutdown_render_wait_ms\":" << impl_->shutdownRenderWaitMs << ",\n"
         << "  \"shutdown_present_wait_calls\":" << impl_->shutdownPresentWaitCalls << ",\n"
         << "  \"shutdown_present_wait_ms\":" << impl_->shutdownPresentWaitMs << ",\n"
         << "  \"shutdown_other_wait_calls\":" << impl_->shutdownOtherWaitCalls << ",\n"
         << "  \"shutdown_other_wait_ms\":" << impl_->shutdownOtherWaitMs << ",\n"
         << "  \"peak_memory_bytes\":" << impl_->peakAllocationBytes << ",\n"
         << "  \"memory_metric\":\"tracked Wyrm render targets, per-slot intermediate targets, buffers and textures; excludes pipelines, driver padding, and externally-owned swapchain images\",\n"
         << "  \"gpu_frame_scope\":\"gpu_frame_ms sums disjoint clear/sky/shadow/scene rollups; exact graph intervals are in gpu_passes_ms; gpu_render_span_ms includes inter-submit GPU queue gaps\",\n"
         << "  \"device\":{\n"
         << "    \"gpu\":" << jsonString(impl_->gpuName) << ",\n"
         << "    \"driver\":" << jsonString(impl_->driverVersion) << ",\n"
         << "    \"api\":" << jsonString(impl_->apiVersion) << ",\n"
         << "    \"timestamp_queries\":" << (impl_->queriesAvailable ? "true" : "false") << ",\n"
         << "    \"timestamp_query_reason\":";
  if (impl_->timestampReason.empty()) output << "null";
  else output << jsonString(impl_->timestampReason);
  output << ",\n    \"timestamp_period_ms\":" << std::setprecision(12) << impl_->timestampPeriodMs << ",\n"
         << "    \"timestamp_query_read_misses\":" << impl_->queryMisses << ",\n"
         << "    \"present_blit_timestamp_queries\":" << (impl_->presentBlitQueriesAvailable ? "true" : "false") << ",\n"
         << "    \"present_blit_query_read_misses\":" << impl_->presentBlitQueryMisses << ",\n"
         << "    \"memory_stats\":true,\n"
         << "    \"memory_metric\":\"tracked Wyrm GPU-resource allocation estimates\"\n"
         << "  },\n"
         << "  \"vsync\":{\n    \"enabled\":";
  if (impl_->presentMode && (*impl_->presentMode == "FIFO" ||
                             *impl_->presentMode == "FIFO_RELAXED" ||
                             *impl_->presentMode == "MAILBOX")) {
    output << "true";
  } else if (impl_->presentMode && *impl_->presentMode == "IMMEDIATE") {
    output << "false";
  } else {
    output << "null";
  }
  output << ",\n    \"present_mode\":";
  if (impl_->presentMode) output << jsonString(*impl_->presentMode);
  else output << "null";
  output << ",\n    \"wait_included\":true,\n"
         << "    \"notes\":\"FIFO and MAILBOX are vblank paced; FIFO_RELAXED may tear when late. Acquire/present API durations are separate from explicit wait calls.\"\n  },\n"
         << "  \"samples\":[\n";

  for (std::size_t i = 0; i < impl_->samples.size(); ++i) {
    const auto& sample = impl_->samples[i];
    if (i != 0) output << ",\n";
    output << "    {\"presented\":" << (sample.presented ? "true" : "false")
           << ",\"width\":" << sample.width
           << ",\"height\":" << sample.height
           << ",\"cpu_frame_ms\":" << std::setprecision(9) << sample.cpuFrameMs
           << ",\"cpu_submit_ms\":" << sample.cpuSubmitMs
           << ",\"acquire_ms\":" << sample.acquireMs
           << ",\"acquire_calls\":" << sample.acquireCalls
           << ",\"present_call_ms\":" << sample.presentCallMs
           << ",\"present_call_calls\":" << sample.presentCallCalls
           << ",\"render_wait_ms\":" << sample.renderWaitMs
           << ",\"render_wait_calls\":" << sample.renderWaitCalls
           << ",\"present_wait_ms\":" << sample.presentWaitMs
           << ",\"present_wait_calls\":" << sample.presentWaitCalls
           << ",\"other_wait_ms\":" << sample.otherWaitMs
           << ",\"other_wait_calls\":" << sample.otherWaitCalls
           << ",\"gpu_frame_ms\":";
    writeOptional(output, sample.gpuFrameMs);
    output << ",\"gpu_render_span_ms\":";
    writeOptional(output, sample.gpuSubmitSpanMs);
    output << ",\"gpu_present_blit_ms\":";
    writeOptional(output, sample.gpuPresentBlitMs);
    output << ",\"gpu_stages_ms\":{\"clear\":";
    writeOptional(output, sample.gpuStagesMs[static_cast<std::size_t>(GpuStage::Clear)]);
    output << ",\"sky\":";
    writeOptional(output, sample.gpuStagesMs[static_cast<std::size_t>(GpuStage::Sky)]);
    output << ",\"shadow\":";
    writeOptional(output, sample.gpuStagesMs[static_cast<std::size_t>(GpuStage::Shadow)]);
    output << ",\"scene\":";
    writeOptional(output, sample.gpuStagesMs[static_cast<std::size_t>(GpuStage::Scene)]);
    output << "},";
    if (sample.extendedMetrics) {
      output << "\"gpu_passes_ms\":{";
      bool firstPass = true;
      for (const auto& name : passNames) {
        if (!firstPass) output << ',';
        firstPass = false;
        output << jsonString(name) << ':';
        const auto found = sample.gpuPassesMs.find(name);
        if (found == sample.gpuPassesMs.end()) output << "null";
        else writeOptional(output, found->second);
      }
      output << "},";
    }
    output << "\"draw_calls\":" << sample.drawCalls
           << ",\"triangles\":" << sample.triangles
           << ",\"submissions\":" << sample.submissions
           << ",\"render_submissions\":" << sample.renderSubmissions
           << ",\"present_submissions\":" << sample.presentSubmissions
           << ",\"other_submissions\":" << sample.otherSubmissions
           << ",\"waits\":" << sample.waits << "}";
  }
  output << "\n  ]\n}\n";
  if (!output) {
    throw std::runtime_error("failed while writing benchmark metrics output: " + path.string());
  }
}

}  // namespace wyrm::metrics
