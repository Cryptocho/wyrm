#include <wyrm/core/fixed_step_clock.hpp>

#include <stdexcept>

namespace wyrm::core {

FixedStepClock::FixedStepClock(std::chrono::nanoseconds step) : step_(step) {
  if (step_ <= std::chrono::nanoseconds::zero()) {
    throw std::invalid_argument("fixed step must be greater than zero");
  }
}

FrameTime FixedStepClock::advance() noexcept {
  ++frameIndex_;
  return {frameIndex_, step_, step_ * static_cast<std::chrono::nanoseconds::rep>(frameIndex_)};
}

void FixedStepClock::reset() noexcept {
  frameIndex_ = 0;
}

std::uint64_t FixedStepClock::frameIndex() const noexcept {
  return frameIndex_;
}

std::chrono::nanoseconds FixedStepClock::step() const noexcept {
  return step_;
}

}  // namespace wyrm::core
