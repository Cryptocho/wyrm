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
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wyrm::metrics {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::uint32_t kQueryCount = 10;
// A distinct query range per fixed sample avoids clobbering in-flight frames.
constexpr std::uint32_t kMaxRecordedSamples = 600;
constexpr std::uint32_t kFrameBeginQuery = 0;
constexpr std::uint32_t kFrameEndQuery = 1;
constexpr std::uint32_t kStageQueryBase = 2;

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
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t acquireCalls = 0;
    std::uint32_t presentCallCalls = 0;
    std::uint64_t drawCalls = 0;
    std::uint64_t triangles = 0;
    std::uint64_t submissions = 0;
    std::uint64_t waits = 0;
    std::uint32_t renderWaitCalls = 0;
    std::uint32_t presentWaitCalls = 0;
    bool presented = false;
    std::uint32_t queryBase = 0;
    std::array<bool, kQueryCount> queryWritten{};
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

  std::optional<double> queryDuration(std::uint32_t first) {
    if (!queriesAvailable) {
      return std::nullopt;
    }
    struct QueryResult final {
      std::uint64_t value = 0;
      std::uint64_t available = 0;
    };
    std::array<QueryResult, 2> results{};
    const VkResult result = vkGetQueryPoolResults(
        vkDevice, queryPool, first, 2, sizeof(results), results.data(), sizeof(QueryResult),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (result != VK_SUCCESS || results[0].available == 0 || results[1].available == 0) {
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
    if (!queriesAvailable) {
      return;
    }
    if (sample.queryWritten[kFrameBeginQuery] && sample.queryWritten[kFrameEndQuery]) {
      sample.gpuSubmitSpanMs = queryDuration(sample.queryBase + kFrameBeginQuery);
    }
    double gpuPassSum = 0.0;
    bool anyStage = false;
    bool allStagesAvailable = true;
    for (std::size_t stage = 0; stage < sample.gpuStagesMs.size(); ++stage) {
      const std::uint32_t first = kStageQueryBase + static_cast<std::uint32_t>(stage) * 2;
      if (!sample.queryWritten[first] || !sample.queryWritten[first + 1]) {
        allStagesAvailable = false;
        continue;
      }
      anyStage = true;
      sample.gpuStagesMs[stage] = queryDuration(sample.queryBase + first);
      if (sample.gpuStagesMs[stage]) {
        gpuPassSum += *sample.gpuStagesMs[stage];
      } else {
        allStagesAvailable = false;
      }
    }
    if (anyStage && allStagesAvailable) {
      sample.gpuFrameMs = gpuPassSum;
    }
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
  std::vector<FrameSample> samples;
  Clock::time_point frameStart{};
  core::Extent2D frameExtent{};
  FrameSample current{};
  std::array<bool, kQueryCount> frameQueryWritten{};
  std::uint32_t currentQueryBase = 0;
  std::array<bool, 4> stageStarted{};
  bool frameOpen = false;
  bool collectFrame = false;
  bool queryReset = false;
  bool frameTimestampStarted = false;
  bool resolutionStable = true;
  std::uint32_t warmupFrames = 0;
};

Recorder::Recorder(graphics::Device& device) : impl_(std::make_unique<Impl>(device)) {
  if (graphics::detail::DeviceAccess::recorder(device) != nullptr) {
    throw std::logic_error("only one metrics Recorder may be attached to a graphics Device");
  }
  graphics::detail::DeviceAccess::setRecorder(device, this);
  const auto extent = device.extent();
  const std::uint64_t pixels = static_cast<std::uint64_t>(extent.width) * extent.height;
  trackAllocation("device-color-target", pixels * 4);
  trackAllocation("device-depth-target", pixels * sizeof(float));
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
  const auto extent = impl_->device.extent();
  if (extent.width != impl_->expectedExtent.width || extent.height != impl_->expectedExtent.height) {
    impl_->resolutionStable = false;
    throw std::runtime_error("benchmark render extent changed from its initial framebuffer size");
  }
  impl_->frameOpen = true;
  impl_->collectFrame = collect;
  impl_->frameExtent = extent;
  if (collect) {
    impl_->frameStart = Clock::now();
    impl_->currentQueryBase = static_cast<std::uint32_t>(impl_->samples.size()) * kQueryCount;
  }
  impl_->current = {};
  impl_->queryReset = false;
  impl_->frameTimestampStarted = false;
  impl_->frameQueryWritten.fill(false);
  impl_->stageStarted.fill(false);
  if (!collect) {
    ++impl_->warmupFrames;
  }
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
    impl_->current.queryBase = impl_->currentQueryBase;
    impl_->current.queryWritten = impl_->frameQueryWritten;
    impl_->samples.push_back(impl_->current);
  }
  impl_->frameOpen = false;
  impl_->collectFrame = false;
}

bool Recorder::collectingFrame() const noexcept {
  return impl_->frameOpen && impl_->collectFrame;
}

void Recorder::gpuBegin(lvk::ICommandBuffer& commands, GpuStage stage) {
  if (!collectingFrame() || !impl_->queriesAvailable ||
      impl_->samples.size() >= kMaxRecordedSamples) {
    return;
  }
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  if (!impl_->queryReset) {
    vkCmdResetQueryPool(commandBuffer, impl_->queryPool, impl_->currentQueryBase, kQueryCount);
    impl_->queryReset = true;
  }
  const auto stageIndex = static_cast<std::size_t>(stage);
  const std::uint32_t localQuery = kStageQueryBase + static_cast<std::uint32_t>(stageIndex) * 2;
  if (!impl_->frameTimestampStarted) {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                         impl_->queryPool, impl_->currentQueryBase + kFrameBeginQuery);
    impl_->frameQueryWritten[kFrameBeginQuery] = true;
    impl_->frameTimestampStarted = true;
  }
  vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                       impl_->queryPool, impl_->currentQueryBase + localQuery);
  impl_->frameQueryWritten[localQuery] = true;
  impl_->stageStarted[stageIndex] = true;
}

void Recorder::gpuEnd(lvk::ICommandBuffer& commands, GpuStage stage) {
  if (!collectingFrame() || !impl_->queriesAvailable ||
      impl_->samples.size() >= kMaxRecordedSamples) {
    return;
  }
  const auto stageIndex = static_cast<std::size_t>(stage);
  if (!impl_->stageStarted[stageIndex]) {
    return;
  }
  const VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(commands);
  const std::uint32_t localQuery = kStageQueryBase + static_cast<std::uint32_t>(stageIndex) * 2 + 1;
  vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                       impl_->queryPool, impl_->currentQueryBase + localQuery);
  impl_->frameQueryWritten[localQuery] = true;
  if (stage == GpuStage::Scene) {
    vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                         impl_->queryPool, impl_->currentQueryBase + kFrameEndQuery);
    impl_->frameQueryWritten[kFrameEndQuery] = true;
  }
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
void Recorder::setPresentBlitTimestampCapability(bool available) noexcept {
  impl_->presentBlitQueriesAvailable = available;
}
void Recorder::recordPresentGpuQueryUnavailable() noexcept {
  if (collectingFrame()) ++impl_->presentBlitQueryMisses;
}



void Recorder::recordSubmit(double cpuMilliseconds) noexcept {
  if (!impl_->frameOpen || !impl_->collectFrame) return;
  impl_->current.cpuSubmitMs += cpuMilliseconds;
  ++impl_->current.submissions;
}

void Recorder::recordWait(double cpuMilliseconds, WaitKind kind) noexcept {
  if (!collectingFrame()) return;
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
                         std::uint32_t round) const {
  if (impl_->frameOpen) {
    throw std::logic_error("cannot write benchmark JSON while a frame is open");
  }
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path());
  }
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("cannot open benchmark metrics output: " + path.string());
  }

  for (auto& sample : impl_->samples) {
    impl_->updateSampleQueries(sample);
  }
  std::uint64_t drawCalls = 0;
  std::uint64_t triangles = 0;
  std::uint64_t submissions = 0;
  std::uint64_t waits = 0;
  std::uint64_t presentedFrames = 0;
  for (const auto& sample : impl_->samples) {
    drawCalls += sample.drawCalls;
    triangles += sample.triangles;
    submissions += sample.submissions;
    waits += sample.waits;
    presentedFrames += sample.presented ? 1 : 0;
  }

  output << "{\n  \"schema_version\":1,\n"
         << "  \"version\":" << jsonString(version) << ",\n"
         << "  \"round\":" << round << ",\n"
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
         << "  \"waits\":" << waits << ",\n"
         << "  \"peak_memory_bytes\":" << impl_->peakAllocationBytes << ",\n"
         << "  \"memory_metric\":\"tracked Wyrm render-target, buffer, and texture estimates; excludes pipelines, driver padding, and externally-owned swapchain images\",\n"
         << "  \"gpu_frame_scope\":\"gpu_frame_ms sums isolated clear/sky/shadow/scene intervals; gpu_render_span_ms includes inter-submit GPU queue gaps\",\n"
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
    output << "},\"draw_calls\":" << sample.drawCalls
           << ",\"triangles\":" << sample.triangles
           << ",\"submissions\":" << sample.submissions
           << ",\"waits\":" << sample.waits << "}";
  }
  output << "\n  ]\n}\n";
  if (!output) {
    throw std::runtime_error("failed while writing benchmark metrics output: " + path.string());
  }
}

}  // namespace wyrm::metrics
