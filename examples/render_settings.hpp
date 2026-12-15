#pragma once

#include "cli.hpp"
#include <wyrm/render3d.hpp>

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace wyrm::examples {

inline wyrm::render3d::DebugView debugView(std::string_view name) {
  using wyrm::render3d::DebugView;
  if (name == "final") return DebugView::Final;
  if (name == "linear") return DebugView::Linear;
  if (name == "normal") return DebugView::Normal;
  if (name == "roughness") return DebugView::Roughness;
  if (name == "depth") return DebugView::Depth;
  if (name == "shadow") return DebugView::Shadow;
  if (name == "ao") return DebugView::AO;
  if (name == "bloom") return DebugView::Bloom;
  if (name == "metallic") return DebugView::Metallic;
  if (name == "albedo") return DebugView::Albedo;
  throw std::invalid_argument("unsupported render debug view: " + std::string(name));
}

inline void applyRenderSettings(wyrm::render3d::Renderer& renderer, const CommandLine& options) {
  auto settings = renderer.settings();
  settings.debugView = debugView(options.debug);
  settings.gpuTimings = options.stats;
  settings.exposureEV = options.exposure.value_or(-0.75f);
  const auto toggle = [&](const std::string& effect, bool enabled) {
    if (effect == "ibl") settings.ibl = enabled;
    else if (effect == "ao") settings.ao = enabled;
    else if (effect == "volume") settings.volume = enabled;
    else if (effect == "bloom") settings.bloom = enabled;
    else if (effect == "aa") settings.aa = enabled;
    else if (effect == "point-glow") settings.pointGlow = enabled;
    else if (effect == "fog") settings.fog = enabled;
    else throw std::invalid_argument("unsupported render effect: " + effect);
  };
  for (const auto& effect : options.disableEffects) toggle(effect, false);
  for (const auto& effect : options.enableEffects) toggle(effect, true);
  renderer.setSettings(settings);
}

inline void printGpuTimings(wyrm::render3d::Renderer& renderer) {
  const auto timings = renderer.lastGpuTimings();
  if (timings.empty()) return;
  std::cout << "GPU pass timing:\n";
  for (const auto& timing : timings)
    std::cout << "  " << timing.name << ": " << timing.milliseconds << " ms\n";
}

}  // namespace wyrm::examples
