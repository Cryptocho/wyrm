#pragma once

namespace wyrm::imgui::detail {

template<typename Emit>
void emitInputTransitions(bool pressed, bool released, bool down, bool& previous, Emit&& emit) {
  if (pressed && released) {
    emit(!down);
  }
  if (pressed || released || down != previous) {
    emit(down);
  }
  previous = down;
}

}  // namespace wyrm::imgui::detail
