#pragma once

#include <wyrm/render3d.hpp>

namespace wyrm::examples {

inline void applyRenderSettings(wyrm::render3d::Renderer& renderer, const wyrm::Scene& scene) {
  auto settings = renderer.settings();
  settings.exposureEV = -0.75f;
  settings.bloomThreshold = 1.6f;
  settings.bloomSoftKnee = 0.6f;
  settings.bloomIntensity = 0.14f;
  settings.aoRadius = 0.7f;
  settings.aoIntensity = 0.9f;
  settings.volumeDensity = scene.sky.fogDensity;
  settings.volumeStart = 4.0f;
  settings.volumeSteps = 12;
  settings.volumeDistance = scene.camera.farPlane;
  renderer.setSettings(settings);
}

}  // namespace wyrm::examples
