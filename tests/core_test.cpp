#include <wyrm/core/extent.hpp>
#include <wyrm/core/fixed_step_clock.hpp>

#include <chrono>
#include <iostream>
#include <stdexcept>

int main() {
  using namespace std::chrono_literals;

  try {
    const wyrm::core::Extent2D extent{64, 64};
    if (extent.empty()) {
      throw std::runtime_error("nonzero extent reported empty");
    }

    wyrm::core::FixedStepClock clock{10ms};
    const auto first = clock.advance();
    const auto second = clock.advance();
    if (first.frameIndex != 1 || first.delta != 10ms || first.elapsed != 10ms || second.frameIndex != 2 ||
        second.delta != 10ms || second.elapsed != 20ms || clock.frameIndex() != 2) {
      throw std::runtime_error("fixed-step clock did not advance deterministically");
    }

    clock.reset();
    const auto afterReset = clock.advance();
    if (afterReset.frameIndex != 1 || afterReset.elapsed != 10ms) {
      throw std::runtime_error("fixed-step clock reset failed");
    }

    bool rejectedZeroStep = false;
    try {
      wyrm::core::FixedStepClock invalid{0ns};
      static_cast<void>(invalid);
    } catch (const std::invalid_argument&) {
      rejectedZeroStep = true;
    }
    if (!rejectedZeroStep) {
      throw std::runtime_error("fixed-step clock accepted a zero duration");
    }

    std::cout << "Core deterministic clock checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Core test failed: " << error.what() << '\n';
    return 1;
  }
}
