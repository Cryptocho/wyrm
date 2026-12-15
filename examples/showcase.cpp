#include "cli.hpp"
#include "observatory.hpp"
#include "render_settings.hpp"
#ifdef WYRM_WITH_ASSETS
#include "scene_assets.hpp"
#endif
#ifdef WYRM_SHOWCASE_WITH_2D
#include "instrument.hpp"
#include <wyrm/render2d.hpp>
#endif

#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef WYRM_SHOWCASE_SCENE
#error WYRM_SHOWCASE_SCENE must be provided by CMake
#endif

namespace {

constexpr std::string_view kScene = WYRM_SHOWCASE_SCENE;

#ifdef WYRM_SHOWCASE_WITH_2D
void drawInstrumentOverlay(wyrm::render2d::SpriteBatch& batch, wyrm::render2d::Texture& atlas,
                           wyrm::core::Extent2D extent) {
  batch.begin();
  wyrm::examples::drawInstrumentHud(batch, atlas, extent);
  batch.flush();
}
#endif

}  // namespace

int main(int argc, char** argv) {
  try {
    const auto options = wyrm::examples::parseCommandLine(argc, argv, kScene);
    if (options.scene != kScene)
      throw std::invalid_argument("this executable contains the '" + std::string(kScene) + "' scene");

    const wyrm::core::Extent2D extent{options.width ? options.width : 1280,
                                      options.height ? options.height : 720};
    wyrm::graphics::Device device({.extent = extent, .enableValidation = options.validation});
    wyrm::render3d::Renderer renderer(device);
    auto scene = observatory::makeScene(renderer, !options.assets.empty());
#ifdef WYRM_WITH_ASSETS
    wyrm::examples::attachAssets(scene, renderer, options.assets);
#endif
    wyrm::examples::applyRenderSettings(renderer, scene);

#ifdef WYRM_SHOWCASE_WITH_2D
    auto instrument = wyrm::examples::makeInstrumentTexture(device);
    wyrm::render2d::SpriteBatch sprites(device);
#endif
    for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
      renderer.renderFrame(scene);
#ifdef WYRM_SHOWCASE_WITH_2D
      drawInstrumentOverlay(sprites, instrument, device.extent());
#endif
    }

    if (!options.screenshot.empty()) device.savePng(options.screenshot);
    std::cout << "Rendered the " << kScene << " scene at " << extent.width << 'x' << extent.height
              << " for " << options.frames << " frame(s)\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Showcase failed: " << error.what() << '\n';
    return 1;
  }
}
