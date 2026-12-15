#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/render3d.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void disableSceneEffects(wyrm::render3d::RenderSettings& settings) {
  settings.ibl = false;
  settings.ao = false;
  settings.volume = false;
  settings.bloom = false;
  settings.aa = false;
  settings.pointGlow = false;
  settings.fog = false;
}

wyrm::graphics::Pixel renderHudAtExposure(wyrm::render3d::Renderer& renderer, wyrm::graphics::Device& device,
                                          wyrm::render2d::SpriteBatch& sprites,
                                          wyrm::render2d::Texture& texture, wyrm::Scene& scene, float ev) {
  auto settings = renderer.settings();
  disableSceneEffects(settings);
  settings.exposureEV = ev;
  renderer.setSettings(settings);
  renderer.renderFrame(scene);
  sprites.begin();
  sprites.draw(texture, {1.0f, 1.0f, 19.0f, 15.0f});
  sprites.flush();
  const auto pixels = device.pixels();
  return pixels[8 * 21 + 10];
}

void run(bool validation) {
  using namespace wyrm;
  graphics::Device device({.extent = {21, 17}, .enableValidation = validation});
  device.clear({0, 0, 0, 255});
  render3d::Renderer renderer(device);
  render2d::SpriteBatch sprites(device);

  const std::array<graphics::Pixel, 1> rgba{{{240, 100, 20, 128}}};
  render2d::Texture texture(device, {1, 1}, rgba);
  Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1}, .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.enabled = true;
  scene.sky.zenithColor = {0.0f, 0.0f, 0.0f};
  scene.sky.horizonColor = {0.0f, 0.0f, 0.0f};
  scene.sky.fogColor = {0.0f, 0.0f, 0.0f};
  scene.sky.starDensity = 0.0f;
  scene.sky.fogDensity = 0.0f;
  scene.lighting.directional.intensity = 0.0f;

  const graphics::Pixel lowExposure = renderHudAtExposure(renderer, device, sprites, texture, scene, -3.0f);
  const graphics::Pixel highExposure = renderHudAtExposure(renderer, device, sprites, texture, scene, 3.0f);
  const auto close = [](std::uint8_t value, unsigned int expected) {
    return std::abs(static_cast<int>(value) - static_cast<int>(expected)) <= 2;
  };
  // A 1x1 byte sprite over black should equal its premultiplied channel product;
  // allow two UNORM codes for sampled-byte and blend rounding.
  require(close(lowExposure.r, 120) && close(lowExposure.g, 50) && close(lowExposure.b, 10) && lowExposure.a == 255,
          "real sprite HUD must composite its premultiplied color over the opaque display target");
  require(std::abs(static_cast<int>(lowExposure.r) - static_cast<int>(highExposure.r)) <= 1 &&
              std::abs(static_cast<int>(lowExposure.g) - static_cast<int>(highExposure.g)) <= 1 &&
              std::abs(static_cast<int>(lowExposure.b) - static_cast<int>(highExposure.b)) <= 1 &&
              lowExposure.a == highExposure.a,
          "HUD sprite pixels must be invariant under scene exposure changes");
  std::cout << "{\"test\":\"hdr_hud\",\"exposure_ev\":[-3,3],\"low\":[" << unsigned(lowExposure.r) << ','
            << unsigned(lowExposure.g) << ',' << unsigned(lowExposure.b) << ',' << unsigned(lowExposure.a)
            << "],\"high\":[" << unsigned(highExposure.r) << ',' << unsigned(highExposure.g) << ','
            << unsigned(highExposure.b) << ',' << unsigned(highExposure.a) << "]}\n";
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const bool validation = argc == 2 && std::string_view(argv[1]) == "--validation";
    if (argc > 1 && !validation) {
      throw std::invalid_argument("usage: wyrm_hdr_hud_test [--validation]");
    }
    run(validation);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "HDR HUD: " << error.what() << '\n';
    return 1;
  }
}
