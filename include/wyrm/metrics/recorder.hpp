#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace lvk {
class ICommandBuffer;
}

namespace wyrm::graphics {
class Device;
}

namespace wyrm::metrics {

enum class GpuStage : std::uint8_t { Clear, Sky, Shadow, Scene };
enum class WaitKind : std::uint8_t { Render, Present, Other };

// Optional benchmark instrumentation. It observes existing submissions and waits; it never
// submits work or waits for the GPU itself. Construct only for benchmark runs.
class Recorder final {
 public:
  explicit Recorder(graphics::Device& device);
  ~Recorder();

  Recorder(const Recorder&) = delete;
  Recorder& operator=(const Recorder&) = delete;
  Recorder(Recorder&&) = delete;
  Recorder& operator=(Recorder&&) = delete;

  // Called once around each rendered desktop frame. collect=false covers warmup frames.
  void beginFrame(bool collect);
  void endFrame(bool presented);
  [[nodiscard]] bool collectingFrame() const noexcept;

  // Raw Vulkan timestamps are placed in the renderer's existing command buffers.
  void gpuBegin(lvk::ICommandBuffer& commands, GpuStage stage);
  void gpuEnd(lvk::ICommandBuffer& commands, GpuStage stage);
  void setPresentMode(std::string_view mode) noexcept;

  void recordAcquire(double cpuMilliseconds) noexcept;
  void recordPresentCall(double cpuMilliseconds) noexcept;
  void recordPresentGpuMilliseconds(double milliseconds) noexcept;
  void setPresentBlitTimestampCapability(bool available) noexcept;
  void recordPresentGpuQueryUnavailable() noexcept;

  void recordSubmit(double cpuMilliseconds) noexcept;
  void recordWait(double cpuMilliseconds, WaitKind kind) noexcept;
  void recordDraw(std::uint64_t triangles) noexcept;
  void trackAllocation(std::string_view key, std::uint64_t bytes);
  void releaseAllocation(std::string_view key) noexcept;

  [[nodiscard]] bool timestampQueriesAvailable() const noexcept;
  [[nodiscard]] std::uint64_t trackedAllocationBytes() const noexcept;
  void writeJson(const std::filesystem::path& path, std::string_view version,
                 std::uint32_t width, std::uint32_t height,
                 std::uint32_t warmupFrames, std::uint32_t sampleFrames,
                 std::uint32_t round) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::metrics
