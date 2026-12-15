#include <wyrm/assets.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render3d.hpp>

#include <glm/gtc/constants.hpp>

#include <filesystem>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
  try {
    if (argc != 3) {
      throw std::invalid_argument("usage: wyrm_external_consumer <asset.glb> <output.png>");
    }

    const std::filesystem::path assetPath(argv[1]);
    const std::filesystem::path outputPath(argv[2]);
    wyrm::assets::Asset asset = wyrm::assets::loadGlb(assetPath);

    wyrm::Scene scene;
    scene.camera.position = {3.0f, 4.55f, 11.0f};
    scene.camera.target = {0.0f, 2.64f, 0.0f};
    scene.camera.up = {0.0f, 1.0f, 0.0f};
    scene.camera.verticalFovRadians = glm::radians(34.0f);
    scene.objects = asset.objects;

    wyrm::graphics::Device device({.extent = {960, 540}});
    wyrm::render3d::Renderer renderer(device);
    renderer.renderFrame(scene);
    device.savePng(outputPath);
    std::cout << "rendered " << assetPath.string() << " -> " << outputPath.string()
              << " (objects=" << asset.objects.size() << ")\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "external consumer: " << error.what() << '\n';
    return 1;
  }
}
