#include "present_mode_selection.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using wyrm::platform::detail::PresentModeSelection;
using wyrm::platform::detail::choosePresentMode;

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

}  // namespace

int main() {
  require(choosePresentMode(true, true, true) == PresentModeSelection::Fifo,
          "VSync must prefer FIFO even when IMMEDIATE is supported");
  require(choosePresentMode(true, true, false) == PresentModeSelection::Fifo,
          "VSync must use FIFO when IMMEDIATE is unavailable");
  require(choosePresentMode(false, true, true) == PresentModeSelection::Immediate,
          "VSync off must select IMMEDIATE when supported");
  require(choosePresentMode(false, true, false) == PresentModeSelection::Fifo,
          "unsupported VSync off must safely fall back to FIFO");
  require(choosePresentMode(true, false, true) == PresentModeSelection::Unsupported,
          "a surface without FIFO cannot satisfy required VSync");
  require(choosePresentMode(false, false, true) == PresentModeSelection::Immediate,
          "IMMEDIATE remains usable when FIFO is absent and VSync is explicitly off");
}
