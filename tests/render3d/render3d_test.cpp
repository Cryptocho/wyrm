#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void checkProjection(const wyrm::render3d::Camera& camera) {
  const auto vp = camera.projection(1.0f) * camera.view();
  const auto project = [&](glm::vec3 p) {
    const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
    return glm::vec3(clip) / clip.w;
  };
  require(std::abs(project({0, 0, -camera.nearPlane}).z) < 0.0001f, "near plane must map to zero");
  require(std::abs(project({0, 0, -camera.farPlane}).z - 1.0f) < 0.0001f, "far plane must map to one");
  require(project({0, 1, -2}).y < 0, "positive world Y must project upward in Vulkan");
  require(project({1, 0, -2}).x > project({1, 0, -4}).x, "perspective must foreshorten distant geometry");
}

void run(const char* texturePath, bool validation) {
  using namespace wyrm::render3d;
  wyrm::Scene scene;
  scene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1}, .verticalFovRadians = glm::half_pi<float>()};
  checkProjection(scene.camera);
  scene.sky.enabled = false;
  scene.sky.fogDensity = 0;
  scene.lighting.directional.shadowMapSize = 128;
  scene.lighting.directional.intensity = 0;
  scene.lighting.ambientColor = glm::vec3(1.0f);

  wyrm::graphics::Device device({.extent = {96, 96}, .enableValidation = validation});
  device.clear({0, 255, 0, 255});
  device.savePng(texturePath);
  Renderer renderer(device);
  auto mesh = std::make_shared<MeshData>();
  mesh->vertices = {{{-1, -1, 0}, {0, 0, 1}, {0, 0}}, {{1, -1, 0}, {0, 0, 1}, {1, 0}},
                    {{1, 1, 0}, {0, 0, 1}, {1, 1}}, {{-1, 1, 0}, {0, 0, 1}, {0, 1}}};
  mesh->indices = {0, 1, 2, 0, 2, 3};
  auto nearMaterial = std::make_shared<Material>();
  nearMaterial->baseColorTexture = texturePath;
  auto farMaterial = std::make_shared<Material>();
  farMaterial->baseColor = {1, 0, 0, 1};
  scene.objects = {{mesh, nearMaterial, glm::translate(glm::mat4(1), {0.5f, 0.5f, -2.0f})},
                   {mesh, farMaterial, glm::scale(glm::translate(glm::mat4(1), {0, 0, -4}), glm::vec3(3))}};
  for (int order = 0; order < 2; ++order) {
    device.clear({0, 0, 0, 255});
    renderer.draw(scene);
    const auto pixels = device.pixels();
    const auto nearPixel = pixels[24 * 96 + 60];
    const auto farPixel = pixels[68 * 96 + 60];
    require(nearPixel.g > 120 && nearPixel.r < 40 && nearPixel.b < 40,
            "translated near surface should sample the green PNG in both draw orders");
    require(farPixel.r > 120 && farPixel.g < 40 && farPixel.b < 40,
            "unoccluded far surface should remain red below the translated quad");
    require(pixels[0] == wyrm::graphics::Pixel{0, 0, 0, 255}, "scene must load the existing clear color");
    std::reverse(scene.objects.begin(), scene.objects.end());
  }

  // The near quad casts onto the far quad at (-1.5, 0.5, -4), outside
  // its silhouette from the camera. Compare the same receiver with no caster.
  scene.lighting.ambientColor = glm::vec3(0.02f);
  scene.lighting.directional.direction = {-1, 0, -1};
  scene.lighting.directional.intensity = 4;
  scene.lighting.directional.shadowExtent = 5;
  device.clear({0, 0, 0, 255});
  renderer.draw(scene);
  const auto shadow = device.pixels()[42 * 96 + 30].r;
  scene.objects.erase(scene.objects.begin());
  device.clear({0, 0, 0, 255});
  renderer.draw(scene);
  require(device.pixels()[42 * 96 + 30].r > shadow + 30, "removing caster should illuminate the receiver");

  wyrm::Scene haloScene;
  haloScene.camera = {.position = {0, 0, 0}, .target = {0, 0, -1},
                      .verticalFovRadians = glm::half_pi<float>()};
  haloScene.sky.zenithColor = {0.01f, 0.015f, 0.025f};
  haloScene.sky.horizonColor = haloScene.sky.zenithColor;
  haloScene.sky.fogColor = haloScene.sky.zenithColor;
  haloScene.sky.fogDensity = 0;
  haloScene.sky.starDensity = 0;
  haloScene.lighting.directional.intensity = 0;
  haloScene.lighting.pointLightCount = 1;
  haloScene.lighting.pointLights[0] = {{0, 0, -4}, {1, 0.35f, 0.08f}, 50, 0.25f, 0};
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  const auto unlitSky = device.pixels()[48 * 96 + 48];
  haloScene.lighting.pointLights[0].glowRadius = 0.6f;
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  const auto litSky = device.pixels()[48 * 96 + 48];
  require(litSky.r > unlitSky.r + 40 && litSky.r > litSky.b + 30,
          "opt-in point halo should appear as a warm world-space glow on the sky");

  auto blackMaterial = std::make_shared<Material>();
  blackMaterial->baseColor = {0, 0, 0, 1};
  haloScene.objects.push_back({mesh, blackMaterial,
                               glm::scale(glm::translate(glm::mat4(1), {0, 0, -2}), glm::vec3(4))});
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  renderer.draw(haloScene);
  const auto haloOccluded = device.pixels()[48 * 96 + 48];
  haloScene.lighting.pointLights[0].glowRadius = 0;
  device.clear({0, 0, 0, 255});
  renderer.drawBackground(haloScene);
  renderer.draw(haloScene);
  const auto noHaloOccluded = device.pixels()[48 * 96 + 48];
  require(haloOccluded == noHaloOccluded, "foreground opaque geometry must block the point halo");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2 && !(argc == 3 && std::string_view(argv[2]) == "--validation")) {
      throw std::invalid_argument("usage: wyrm_render3d_test <texture.png> [--validation]");
    }
    run(argv[1], argc == 3);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Render3D: " << error.what() << '\n';
    return 1;
  }
}
