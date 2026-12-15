#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

namespace lvk {
class ICommandBuffer;
}

namespace wyrm::graphics {
class Device;
}

namespace wyrm::metrics {

enum class GpuStage : std::uint8_t {
  Clear,
  Sky,
  Shadow,
  Scene,
  Prepass,
  AO,
  Atmosphere,
  Bloom,
  BloomDownsample,
  BloomUpsample,
  ToneMap,
  FXAA,
  HUD,
};
enum class WaitKind : std::uint8_t { Render, Present, Other };
enum class SubmitKind : std::uint8_t { Render, Present, Other };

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

  using FrameToken = std::uint64_t;

  // Called once around each rendered desktop frame. collect=false covers warmup frames.
  void beginFrame(bool collect);
  void endFrame(bool presented);
  [[nodiscard]] bool collectingFrame() const noexcept;
  [[nodiscard]] std::optional<FrameToken> frameToken() const noexcept;
  // One explicit end-of-run device drain; never call from the frame loop.
  void drain();
  [[nodiscard]] bool drained() const noexcept;

  // Explicit span hooks for a single renderFrame submission. Legacy A keeps the
  // first/last stage hooks and their original four-stage schema.
  void gpuFrameBegin(lvk::ICommandBuffer& commands);
  void gpuFrameEnd(lvk::ICommandBuffer& commands);

  // Raw Vulkan timestamps are placed in existing command buffers. Named graph
  // passes allow the B/C pipeline to evolve without changing the A enum.
  void gpuBegin(lvk::ICommandBuffer& commands, std::string_view stage);
  void gpuEnd(lvk::ICommandBuffer& commands, std::string_view stage);
  void gpuBegin(lvk::ICommandBuffer& commands, GpuStage stage);
  void gpuEnd(lvk::ICommandBuffer& commands, GpuStage stage);
  void setPresentMode(std::string_view mode) noexcept;
  void recordAcquire(double cpuMilliseconds) noexcept;
  void recordPresentCall(double cpuMilliseconds) noexcept;

  void recordPresentGpuMilliseconds(double milliseconds) noexcept;
  void recordPresentGpuMilliseconds(FrameToken frame, double milliseconds) noexcept;
  void setPresentBlitTimestampCapability(bool available) noexcept;
  void recordPresentGpuQueryUnavailable() noexcept;
  void recordPresentGpuQueryUnavailable(FrameToken frame) noexcept;

  void recordSubmit(double cpuMilliseconds, SubmitKind kind = SubmitKind::Render) noexcept;
  void recordWait(double cpuMilliseconds, WaitKind kind) noexcept;
  void recordDraw(std::uint64_t triangles) noexcept;
  void trackAllocation(std::string_view key, std::uint64_t bytes);
  void releaseAllocation(std::string_view key) noexcept;

  [[nodiscard]] bool timestampQueriesAvailable() const noexcept;
  [[nodiscard]] std::uint64_t trackedAllocationBytes() const noexcept;
  void writeJson(const std::filesystem::path& path, std::string_view version,
                 std::uint32_t width, std::uint32_t height,
                 std::uint32_t warmupFrames, std::uint32_t sampleFrames,
                 std::uint32_t round, std::string_view renderSettingsJson = {},
                 std::string_view renderGraphJson = {}) const;

 private:
  void beginPass(lvk::ICommandBuffer& commands, std::string_view name, bool includePassMap,
                 int legacyBucket, bool extended);
  void endPass(lvk::ICommandBuffer& commands, std::string_view name);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::metrics
