#pragma once

#include <chrono>
#include <cstdint>

namespace wyrm::core {

struct FrameTime {
  std::uint64_t frameIndex = 0;
  std::chrono::nanoseconds delta{};
  std::chrono::nanoseconds elapsed{};
};

class FixedStepClock final {
 public:
  explicit FixedStepClock(std::chrono::nanoseconds step = std::chrono::nanoseconds{16'666'667});

  [[nodiscard]] FrameTime advance() noexcept;
  void reset() noexcept;
  [[nodiscard]] std::uint64_t frameIndex() const noexcept;
  [[nodiscard]] std::chrono::nanoseconds step() const noexcept;

 private:
  std::chrono::nanoseconds step_;
  std::uint64_t frameIndex_ = 0;
};

}  // namespace wyrm::core
