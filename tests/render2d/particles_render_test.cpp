#include <wyrm/graphics/device.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/render2d/particles.hpp>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

}  // namespace

int main() {
  try {
    using wyrm::graphics::Pixel;
    using wyrm::render2d::Color;
    using wyrm::render2d::ParticleEmitter;
    using wyrm::render2d::ParticleEmitterConfig;
    using wyrm::render2d::SpriteBatch;
    using wyrm::render2d::Texture;

    constexpr wyrm::core::Extent2D extent{32, 32};
    wyrm::graphics::Device device({.extent = extent});
    constexpr std::array<Pixel, 1> white{{{255, 255, 255, 255}}};
    Texture texture(device, {1, 1}, white);
    SpriteBatch batch(device);

    ParticleEmitterConfig config;
    config.capacity = 1;
    config.minLifetime = 2.0f;
    config.maxLifetime = 2.0f;
    config.startSize = 8.0f;
    config.endSize = 8.0f;
    config.startColor = {0.0f, 1.0f, 0.0f, 1.0f};
    config.endColor = config.startColor;
    ParticleEmitter emitter(config);
    emitter.emitBurst({16.0f, 16.0f}, 1);

    constexpr Pixel background{7, 11, 17, 255};
    device.clear(background);
    batch.begin();
    emitter.draw(batch, texture);
    batch.flush();
    const auto pixels = device.pixels();
    const auto center = pixels[16U * extent.width + 16U];
    const auto outside = pixels[4U * extent.width + 4U];
    require(center == Pixel{0, 255, 0, 255},
            "particle draw must queue a textured, tinted sprite through SpriteBatch");
    require(outside == background, "particle draw must leave pixels outside particle bounds untouched");

    device.clear(background);
    batch.begin();
    bool rejectedOutOfBoundsSource = false;
    try {
      emitter.draw(batch, texture, {1.0f, 0.0f, 1.0f, 1.0f});
    } catch (const std::out_of_range&) {
      rejectedOutOfBoundsSource = true;
    }
    batch.flush();
    require(rejectedOutOfBoundsSource,
            "particle source rectangles must be checked against the texture extent when drawn");

    std::cout << "Particle rendering test passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Particle rendering test failed: " << error.what() << '\n';
    return 1;
  }
}
