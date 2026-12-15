#include <wyrm/assets.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/render3d.hpp>
#include <wyrm/render3d/primitives.hpp>
#include <wyrm/ui.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) {
  try {
    if (argc != 3 && argc != 4) {
      throw std::invalid_argument("usage: wyrm_external_consumer <asset.glb> <output.png> [cjk-font.ttf]");
    }

    const std::filesystem::path assetPath(argv[1]);
    const std::filesystem::path outputPath(argv[2]);
    const auto model = wyrm::assets::loadGlb(assetPath);

    constexpr wyrm::core::Extent2D extent{960, 540};
    wyrm::graphics::Device device({.extent = extent});
    wyrm::render3d::Renderer renderer(device);
    auto uploaded = wyrm::assets::uploadModel(renderer, model);

    wyrm::Scene scene;
    scene.camera.position = {3.0f, 4.55f, 11.0f};
    scene.camera.target = {0.0f, 2.64f, 0.0f};
    scene.camera.up = {0.0f, 1.0f, 0.0f};
    scene.camera.verticalFovRadians = glm::radians(34.0f);
    scene.objects = uploaded.objects;

    wyrm::render3d::MaterialDesc accent;
    accent.baseColor = {0.08f, 0.42f, 0.72f, 1.0f};
    accent.metallic = 0.15f;
    accent.roughness = 0.4f;
    const auto accentMaterial = renderer.createMaterial(accent);
    const auto box = renderer.createMesh(wyrm::render3d::primitives::box({0.8f, 0.8f, 0.8f}));
    const auto sphere = renderer.createMesh(wyrm::render3d::primitives::sphere(0.48f));
    scene.objects.push_back({box, accentMaterial,
                             glm::translate(glm::mat4(1.0f), {-1.8f, 0.6f, 0.2f}), "box"});
    scene.objects.push_back({sphere, accentMaterial,
                             glm::translate(glm::mat4(1.0f), {1.7f, 0.7f, 0.1f}), "sphere"});
    renderer.renderFrame(scene);

    auto font = argc == 4 ? wyrm::render2d::Font::load(device, argv[3], 20.0f)
                          : wyrm::render2d::Font::builtin(device);
    const bool cjk = argc == 4 && font.hasGlyph(U'中');
    const std::string_view title = cjk ? "运行中 · Wyrm" : "Wyrm ready";
    wyrm::core::InputState input;
    wyrm::ui::Context hud(font);
    wyrm::ui::PanelStyle root;
    root.padding = {16.0f, 16.0f, 16.0f, 16.0f};
    hud.begin(input, {static_cast<float>(extent.width), static_cast<float>(extent.height)}, 1.0f / 60.0f, root);
    wyrm::ui::PanelStyle panel;
    panel.size = {wyrm::ui::Axis::fixed(240.0f), wyrm::ui::Axis::fit()};
    panel.padding = {10.0f, 8.0f, 10.0f, 8.0f};
    panel.background = {0.015f, 0.035f, 0.065f, 0.88f};
    hud.panel("hud", panel);
    wyrm::ui::TextStyle label;
    label.fontSize = 20.0f;
    label.color = {0.9f, 0.96f, 1.0f, 1.0f};
    hud.text(title, label);
    hud.endPanel();
    hud.finish();

    wyrm::render2d::SpriteBatch sprites(device);
    sprites.begin();
    hud.render(sprites);
    sprites.flush();
    device.savePng(outputPath);
    std::cout << "rendered " << assetPath.string() << " -> " << outputPath.string() << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "external consumer: " << error.what() << '\n';
    return 1;
  }
}
