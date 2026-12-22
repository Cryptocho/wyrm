#pragma once

#include <wyrm/render2d/types.hpp>

#include <glm/vec2.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wyrm::render2d {

class SpriteBatch;
class Texture;

struct ParticleEmitterConfig final {
  std::size_t capacity = 128;
  std::uint32_t seed = 1;
  float minLifetime = 1.0f;
  float maxLifetime = 1.0f;
  float minSpeed = 0.0f;
  float maxSpeed = 0.0f;
  float directionRadians = 0.0f;
  // Angles use screen coordinates (+x right, +y down). Spread is total width,
  // centered on directionRadians.
  float spreadRadians = 0.0f;
  glm::vec2 acceleration{0.0f};
  float startSize = 1.0f;
  float endSize = 0.0f;
  Color startColor{};
  Color endColor{1.0f, 1.0f, 1.0f, 0.0f};
};

struct Particle final {
  // Particle position is its center; draw() uses it as the center of a square.
  glm::vec2 position{0.0f};
  glm::vec2 velocity{0.0f};
  double age = 0.0;
  double lifetime = 0.0;
};

// CPU simulation only; drawing queues each live particle through SpriteBatch.
class ParticleEmitter final {
 public:
  explicit ParticleEmitter(ParticleEmitterConfig config = {});

  void setPosition(glm::vec2 position);
  void setEmissionRate(float particlesPerSecond);
  // Disables continuous emission but does not clear live particles.
  void stopEmission() noexcept;
  void emitBurst(glm::vec2 position, std::size_t count);
  // Throws std::length_error if an update's event count exceeds exact double precision.
  void update(float elapsedSeconds);

  [[nodiscard]] std::size_t capacity() const noexcept;
  [[nodiscard]] std::span<const Particle> particles() const noexcept;

  void draw(SpriteBatch& batch, Texture& texture, Rect source = {}) const;

 private:
  [[nodiscard]] float randomUnit() noexcept;
  void emitOne(glm::vec2 position);

  ParticleEmitterConfig config_;
  std::vector<Particle> particles_;
  glm::vec2 position_{0.0f};
  float emissionRate_ = 0.0f;
  double emissionRemainder_ = 0.0;
  std::uint32_t randomState_ = 1;
};

}  // namespace wyrm::render2d
