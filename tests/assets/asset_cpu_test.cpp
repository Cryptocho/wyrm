#include "glb_fixture.hpp"

#include <wyrm/assets.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

}  // namespace

int main() {
  const auto path = std::filesystem::current_path() / "asset-cpu.glb";
  try {
    wyrm::test::assets::GlbBuilder{}.write(path, wyrm::test::assets::FixtureKind::Nominal);
    const auto model = wyrm::assets::loadGlb(path);
    std::filesystem::remove(path);

    require(!model.primitives.empty(), "CPU GLB loading must retain mesh primitives");
    require(!model.images.empty(), "CPU GLB loading must decode embedded images");
    const auto& image = model.images.front();
    require(image.width == 2 && image.height == 2 && image.rgba8.size() == 16,
            "decoded embedded image must contain RGBA8 pixels");

    wyrm::render3d::Skeleton skeleton;
    skeleton.nodes.resize(1);
    wyrm::render3d::AnimationClip clip;
    clip.duration = 1.0f;
    wyrm::render3d::AnimationChannel channel;
    channel.path = wyrm::render3d::AnimationPath::Translation;
    channel.keys = {{0.0f, {0.0f, 0.0f, 0.0f, 0.0f}},
                    {1.0f, {2.0f, 0.0f, 0.0f, 0.0f}}};
    clip.channels.push_back(channel);
    const auto pose = wyrm::render3d::sampleAnimation(skeleton, clip, 0.25f);
    require(std::abs(pose.localTransforms.at(0).position.x - 0.5f) < 1.0e-5f,
            "CPU animation sampling must interpolate local transforms");
    std::cout << "CPU-only GLB decoding and animation sampling passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::filesystem::remove(path);
    std::cerr << "CPU-only assets test: " << error.what() << '\n';
    return 1;
  }
}
