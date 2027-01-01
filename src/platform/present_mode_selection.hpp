#pragma once

namespace wyrm::platform::detail {

enum class PresentModeSelection { Fifo, Immediate, Unsupported };

constexpr PresentModeSelection choosePresentMode(bool vsync, bool fifoSupported,
                                                 bool immediateSupported) noexcept {
  if (!vsync && immediateSupported) return PresentModeSelection::Immediate;
  return fifoSupported ? PresentModeSelection::Fifo
                       : PresentModeSelection::Unsupported;
}

}  // namespace wyrm::platform::detail
