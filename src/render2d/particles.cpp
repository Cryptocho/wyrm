#include <wyrm/render2d/particles.hpp>

#include <wyrm/render2d.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace wyrm::render2d {
namespace {

bool finiteColor(const Color& color) noexcept {
  return std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) &&
         std::isfinite(color.a);
}

bool validColor(const Color& color) noexcept {
  return finiteColor(color) && color.r >= 0.0f && color.r <= 1.0f && color.g >= 0.0f &&
         color.g <= 1.0f && color.b >= 0.0f && color.b <= 1.0f && color.a >= 0.0f &&
         color.a <= 1.0f;
}

bool finiteVector(glm::vec2 value) noexcept {
  return std::isfinite(value.x) && std::isfinite(value.y);
}

float interpolate(float from, float to, float progress) noexcept {
  return from + (to - from) * progress;
}

Color interpolate(Color from, Color to, float progress) noexcept {
  return {interpolate(from.r, to.r, progress), interpolate(from.g, to.g, progress),
          interpolate(from.b, to.b, progress), interpolate(from.a, to.a, progress)};
}

}  // namespace

ParticleEmitter::ParticleEmitter(ParticleEmitterConfig config)
    : config_(config), randomState_(config.seed == 0 ? 0x6d2b79f5U : config.seed) {
  if (!std::isfinite(config_.minLifetime) || !std::isfinite(config_.maxLifetime) ||
      config_.minLifetime <= 0.0f || config_.maxLifetime < config_.minLifetime) {
    throw std::invalid_argument("particle lifetime range must be finite, positive, and ordered");
  }
  if (!std::isfinite(config_.minSpeed) || !std::isfinite(config_.maxSpeed) ||
      config_.minSpeed < 0.0f || config_.maxSpeed < config_.minSpeed) {
    throw std::invalid_argument("particle speed range must be finite, non-negative, and ordered");
  }
  if (!std::isfinite(config_.directionRadians) || !std::isfinite(config_.spreadRadians) ||
      config_.spreadRadians < 0.0f) {
    throw std::invalid_argument("particle direction and spread must be finite");
  }
  if (!finiteVector(config_.acceleration)) {
    throw std::invalid_argument("particle acceleration must be finite");
  }
  if (!std::isfinite(config_.startSize) || !std::isfinite(config_.endSize) ||
      config_.startSize < 0.0f || config_.endSize < 0.0f) {
    throw std::invalid_argument("particle sizes must be finite and non-negative");
  }
  if (!validColor(config_.startColor) || !validColor(config_.endColor)) {
    throw std::invalid_argument("particle colors must have finite channels in [0, 1]");
  }
}

void ParticleEmitter::setPosition(glm::vec2 position) {
  if (!finiteVector(position)) {
    throw std::invalid_argument("particle emitter position must be finite");
  }
  position_ = position;
}

void ParticleEmitter::setEmissionRate(float particlesPerSecond) {
  if (!std::isfinite(particlesPerSecond) || particlesPerSecond < 0.0f) {
    throw std::invalid_argument("particle emission rate must be finite and non-negative");
  }
  if (particlesPerSecond == 0.0f) {
    stopEmission();
    return;
  }
  emissionRate_ = particlesPerSecond;
}

void ParticleEmitter::stopEmission() noexcept {
  emissionRate_ = 0.0f;
  emissionRemainder_ = 0.0;
}

void ParticleEmitter::emitBurst(glm::vec2 position, std::size_t count) {
  if (!finiteVector(position)) {
    throw std::invalid_argument("particle burst position must be finite");
  }
  const std::size_t available = config_.capacity - particles_.size();
  const std::size_t emitted = std::min(count, available);
  for (std::size_t index = 0; index < emitted; ++index) {
    emitOne(position);
  }
}

void ParticleEmitter::update(float elapsedSeconds) {
  if (!std::isfinite(elapsedSeconds) || elapsedSeconds < 0.0f) {
    throw std::invalid_argument("particle update must be finite and non-negative");
  }

  const double duration = elapsedSeconds;
  const auto advanceParticles = [this](double elapsed) {
    if (elapsed <= 0.0) {
      return;
    }
    const auto firstExpired = std::remove_if(
        particles_.begin(), particles_.end(),
        [this, elapsed](Particle& particle) {
          if (elapsed >= particle.lifetime - particle.age) {
            return true;
          }
          const float step = static_cast<float>(elapsed);
          const float halfTimeSquared = 0.5f * step * step;
          particle.position += particle.velocity * step + config_.acceleration * halfTimeSquared;
          particle.velocity += config_.acceleration * step;
          particle.age += elapsed;
          return false;
        });
    particles_.erase(firstExpired, particles_.end());
  };

  if (emissionRate_ <= 0.0f || duration <= 0.0) {
    advanceParticles(duration);
    return;
  }
  const double previousRemainder = emissionRemainder_;
  const double generated = static_cast<double>(emissionRate_) * duration;
  const double generatedWhole = std::floor(generated);
  const double fractionalTotal = previousRemainder + (generated - generatedWhole);
  const double carry = std::floor(fractionalTotal);
  double emissionsRemaining = generatedWhole + carry;
  constexpr double maxExactlyRepresentableCount = 9007199254740991.0;  // 2^53 - 1
  if (generatedWhole > maxExactlyRepresentableCount ||
      emissionsRemaining > maxExactlyRepresentableCount) {
    throw std::length_error("particle update emission count exceeds exact double precision");
  }
  const double emissionPeriod = 1.0 / emissionRate_;
  const double firstEmission = (1.0 - previousRemainder) / emissionRate_;
  if (emissionsRemaining > 1.0) {
    const double lastEmission = firstEmission + (emissionsRemaining - 1.0) * emissionPeriod;
    if (!std::isfinite(lastEmission) || lastEmission + emissionPeriod <= lastEmission) {
      throw std::length_error("particle update emission times exceed double precision");
    }
  }
  emissionRemainder_ = fractionalTotal - carry;
  if (emissionsRemaining <= 0.0 || config_.capacity == 0) {
    advanceParticles(duration);
    return;
  }

  double nextEmission = firstEmission;
  double currentTime = 0.0;
  while (emissionsRemaining > 0.0) {
    if (particles_.size() == config_.capacity) {
      double timeUntilExpiry = std::numeric_limits<double>::infinity();
      for (const Particle& particle : particles_) {
        timeUntilExpiry = std::min(timeUntilExpiry, particle.lifetime - particle.age);
      }
      const double expiryTime = currentTime + timeUntilExpiry;
      if (nextEmission < expiryTime) {
        double skipped = std::ceil((expiryTime - nextEmission) / emissionPeriod);
        skipped = std::max(skipped, 1.0);
        double nextAfterSkipped = nextEmission + skipped * emissionPeriod;
        if (nextAfterSkipped < expiryTime) {
          skipped += 1.0;
          nextAfterSkipped += emissionPeriod;
        }
        if (skipped >= emissionsRemaining) {
          advanceParticles(duration - currentTime);
          return;
        }
        emissionsRemaining -= skipped;
        nextEmission = nextAfterSkipped;
      }
    }

    const double eventTime = std::max(currentTime, std::min(nextEmission, duration));
    advanceParticles(eventTime - currentTime);
    currentTime = eventTime;
    if (particles_.size() < config_.capacity) {
      emitOne(position_);
    }
    emissionsRemaining -= 1.0;
    nextEmission += emissionPeriod;
  }
  if (currentTime < duration) {
    advanceParticles(duration - currentTime);
  }
}

std::size_t ParticleEmitter::capacity() const noexcept { return config_.capacity; }

std::span<const Particle> ParticleEmitter::particles() const noexcept { return particles_; }

void ParticleEmitter::draw(SpriteBatch& batch, Texture& texture, Rect source) const {
  for (const Particle& particle : particles_) {
    const float progress = static_cast<float>(particle.age / particle.lifetime);
    const float size = interpolate(config_.startSize, config_.endSize, progress);
    if (size <= 0.0f) {
      continue;
    }
    const Color color = interpolate(config_.startColor, config_.endColor, progress);
    batch.draw(texture,
               {particle.position.x - size * 0.5f, particle.position.y - size * 0.5f, size, size},
               source, color);
  }
}

float ParticleEmitter::randomUnit() noexcept {
  randomState_ ^= randomState_ << 13U;
  randomState_ ^= randomState_ >> 17U;
  randomState_ ^= randomState_ << 5U;
  return static_cast<float>(randomState_ >> 8U) * (1.0f / 16777216.0f);
}

void ParticleEmitter::emitOne(glm::vec2 position) {
  const auto randomBetween = [this](float minimum, float maximum) {
    return minimum == maximum ? minimum : minimum + (maximum - minimum) * randomUnit();
  };
  const float lifetime = randomBetween(config_.minLifetime, config_.maxLifetime);
  const float speed = randomBetween(config_.minSpeed, config_.maxSpeed);
  const double angle =
      static_cast<double>(config_.directionRadians) +
      (config_.spreadRadians == 0.0f
           ? 0.0
           : (static_cast<double>(randomUnit()) - 0.5) * config_.spreadRadians);
  particles_.push_back({position,
                        {static_cast<float>(std::cos(angle) * speed),
                         static_cast<float>(std::sin(angle) * speed)},
                        0.0f,
                        static_cast<double>(lifetime)});
}

}  // namespace wyrm::render2d
