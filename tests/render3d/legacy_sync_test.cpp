#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <memory>
#include <stdexcept>

int main() {
  using namespace wyrm;
  graphics::Device device({.extent = {65, 49}});

  Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1},
                  .verticalFovRadians = glm::half_pi<float>()};
  scene.sky.zenithColor = {0.02f, 0.03f, 0.05f};
  scene.sky.horizonColor = scene.sky.zenithColor;
  scene.sky.fogColor = scene.sky.zenithColor;
  scene.sky.fogDensity = 0.0f;
  scene.sky.starDensity = 0.0f;
  scene.lighting.ambientColor = glm::vec3(0.0f);
  scene.lighting.directional.intensity = 0.0f;
  scene.lighting.directional.shadowMapSize = 128;

  auto mesh = std::make_shared<render3d::MeshData>();
  mesh->vertices = {{{-0.7f, -0.7f, 0.0f}, {0, 0, 1}, {0, 0}},
                    {{0.7f, -0.7f, 0.0f}, {0, 0, 1}, {1, 0}},
                    {{0.7f, 0.7f, 0.0f}, {0, 0, 1}, {1, 1}},
                    {{-0.7f, 0.7f, 0.0f}, {0, 0, 1}, {0, 1}}};
  mesh->indices = {0, 1, 2, 0, 2, 3};
  auto material = std::make_shared<render3d::Material>();
  material->baseColor = {0, 0, 0, 1};
  material->emissive = {1.5f, 0.05f, 0.02f};
  scene.objects.push_back({mesh, material, glm::translate(glm::mat4(1.0f), {0, 0, -2})});

  {
    render3d::Renderer renderer(device);
    auto settings = renderer.settings();
    settings.ibl = false;
    settings.ao = false;
    settings.volume = false;
    settings.bloom = false;
    settings.aa = false;
    settings.pointGlow = false;
    settings.fog = false;
    renderer.setSettings(settings);

    // Alternate renderFrame and the legacy entry points across frame slots,
    // leaving submissions pending while the other slot is used.
    renderer.renderFrame(scene);
    renderer.renderFrame(scene);
    renderer.drawBackground(scene);
    renderer.draw(scene);

    // Resizing drains device targets; the next graph frame must rebuild its
    // per-slot targets while legacy submissions continue to use frame data.
    device.resize({39, 57});
    renderer.renderFrame(scene);
    renderer.drawBackground(scene);
    renderer.draw(scene);
  }  // Destroy with the last legacy submission potentially still in flight.

  const auto pixels = device.pixels();
  if (pixels.size() != 39U * 57U) {
    throw std::runtime_error("legacy resize readback has an unexpected extent");
  }
  const graphics::Pixel center = pixels[28U * 39U + 19U];
  if (center.r <= center.g + 80U || center.r < 100U || center.a != 255U) {
    throw std::runtime_error("legacy draw after resize did not preserve the expected emissive object");
  }
  return 0;
}
