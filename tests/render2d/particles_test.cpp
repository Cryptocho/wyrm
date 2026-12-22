#include <wyrm/render2d/particles.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

void requireNear(float actual, float expected, std::string_view message) {
  if (std::abs(actual - expected) > 0.0001f) {
    throw std::runtime_error(std::string(message));
  }
}

template <typename Function>
void requireThrows(Function&& function, std::string_view message) {
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(std::string(message));
}

}  // namespace

int main() {
  try {
    using wyrm::render2d::ParticleEmitter;
    using wyrm::render2d::ParticleEmitterConfig;

    ParticleEmitterConfig motion;
    motion.capacity = 3;
    motion.seed = 42;
    motion.minLifetime = 1.0f;
    motion.maxLifetime = 1.0f;
    motion.minSpeed = 2.0f;
    motion.maxSpeed = 2.0f;
    motion.acceleration = {0.0f, 2.0f};
    motion.startSize = 4.0f;
    motion.endSize = 0.0f;
    motion.startColor = {1.0f, 0.0f, 0.0f, 1.0f};
    motion.endColor = {0.0f, 0.0f, 1.0f, 0.0f};
    ParticleEmitter burst(motion);
    burst.emitBurst({10.0f, 20.0f}, 1000000);
    require(burst.particles().size() == 3, "bursts must discard excess particles at capacity");
    burst.update(0.5f);
    requireNear(burst.particles()[0].position.x, 11.0f, "particle velocity must advance position");
    requireNear(burst.particles()[0].position.y, 20.25f,
                "particle acceleration must contribute to position");
    requireNear(burst.particles()[0].velocity.y, 1.0f,
                "particle acceleration must advance velocity");
    requireNear(burst.particles()[0].age, 0.5f, "simulation updates must advance particle age");
    burst.update(0.5f);
    require(burst.particles().empty(), "particles must expire at the exact lifetime boundary");

    ParticleEmitter continuous(motion);
    continuous.setPosition({5.0f, 6.0f});
    continuous.setEmissionRate(2.0f);
    continuous.update(0.25f);
    require(continuous.particles().empty(), "fractional emission must be retained between updates");
    continuous.update(0.25f);
    require(continuous.particles().size() == 1,
            "continuous emission must accumulate fractional particles across updates");
    requireNear(continuous.particles()[0].position.x, 5.0f,
                "continuous emission must use the current emitter position");
    continuous.stopEmission();
    continuous.update(0.5f);
    require(continuous.particles().size() == 1 && continuous.particles()[0].age == 0.5f,
            "stopping emission must leave live particles simulating");
    continuous.update(0.5f);
    require(continuous.particles().empty(), "stopped emitters must still expire live particles");

    ParticleEmitterConfig chronological = motion;
    chronological.capacity = 1;
    chronological.minLifetime = 0.75f;
    chronological.maxLifetime = 0.75f;
    ParticleEmitter overflow(chronological);
    overflow.emitBurst({0.0f, 0.0f}, 1);
    overflow.setEmissionRate(2.0f);
    overflow.update(0.875f);
    require(overflow.particles().empty(),
            "emissions while full must be discarded even if the live particle expires later in the step");
    ParticleEmitterConfig sameTimeExpiry = chronological;
    sameTimeExpiry.minLifetime = 0.5f;
    sameTimeExpiry.maxLifetime = 0.5f;
    ParticleEmitter exactExpiry(sameTimeExpiry);
    exactExpiry.emitBurst({0.0f, 0.0f}, 1);
    exactExpiry.setEmissionRate(2.0f);
    exactExpiry.update(0.5f);
    require(exactExpiry.particles().size() == 1 && exactExpiry.particles()[0].age == 0.0,
            "an emission at the exact expiry time must use the newly freed capacity");

    ParticleEmitterConfig shortLife = motion;
    shortLife.capacity = 2;
    shortLife.minSpeed = 0.0f;
    shortLife.maxSpeed = 0.0f;
    ParticleEmitter refill(shortLife);
    refill.setEmissionRate(2.0f);
    refill.update(2.0f);
    require(refill.particles().size() == 2, "continuous emission must respect capacity");
    refill.update(1.0f);
    require(refill.particles().size() == 2 && refill.particles()[1].age == 0.0,
            "expired particles must free capacity for subsequent emissions in the same update");

    ParticleEmitter largeStep(shortLife);
    largeStep.setEmissionRate(1000000.0f);
    largeStep.update(1.0f);
    require(largeStep.particles().size() == largeStep.capacity(),
            "a million excess emissions must be discarded without looping over them");
    ParticleEmitter impracticalStep(shortLife);
    impracticalStep.setEmissionRate(1.0e20f);
    bool rejectedImpracticalStep = false;
    try {
      impracticalStep.update(1.0e20f);
    } catch (const std::length_error&) {
      rejectedImpracticalStep = true;
    }
    require(rejectedImpracticalStep && impracticalStep.particles().empty(),
            "impractical emission counts must be rejected without synthesizing particles");

    ParticleEmitterConfig randomized = motion;
    randomized.capacity = 8;
    randomized.minLifetime = 0.5f;
    randomized.maxLifetime = 1.5f;
    randomized.minSpeed = 1.0f;
    randomized.maxSpeed = 3.0f;
    randomized.directionRadians = 0.4f;
    randomized.spreadRadians = 1.2f;
    ParticleEmitter first(randomized);
    ParticleEmitter second(randomized);
    first.emitBurst({2.0f, 3.0f}, 8);
    second.emitBurst({2.0f, 3.0f}, 8);
    first.update(0.2f);
    second.update(0.2f);
    const auto firstParticles = first.particles();
    const auto secondParticles = second.particles();
    require(firstParticles.size() == secondParticles.size(),
            "equal seeds and simulation steps must produce equal particle counts");
    for (std::size_t index = 0; index < firstParticles.size(); ++index) {
      require(firstParticles[index].position == secondParticles[index].position &&
                  firstParticles[index].velocity == secondParticles[index].velocity &&
                  firstParticles[index].age == secondParticles[index].age &&
                  firstParticles[index].lifetime == secondParticles[index].lifetime,
              "equal seeds and simulation steps must produce equal particle state");
    }

    ParticleEmitterConfig zeroCapacity = shortLife;
    zeroCapacity.capacity = 0;
    ParticleEmitter empty(zeroCapacity);
    empty.emitBurst({0.0f, 0.0f}, std::numeric_limits<std::size_t>::max());
    require(empty.particles().empty(), "zero-capacity emitters must discard emissions safely");

    requireThrows(
        [] {
          ParticleEmitterConfig invalid;
          invalid.minLifetime = 0.0f;
          (void)ParticleEmitter(invalid);
        },
        "particle lifetime must be positive");
    requireThrows([&] { burst.update(-0.1f); }, "negative simulation time must be rejected");
    requireThrows([&] { burst.setEmissionRate(std::numeric_limits<float>::infinity()); },
                  "non-finite emission rates must be rejected");
    requireThrows([&] { burst.emitBurst({std::numeric_limits<float>::quiet_NaN(), 0.0f}, 1); },
                  "non-finite burst positions must be rejected");

    std::cout << "Particle CPU tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Particle CPU tests failed: " << error.what() << '\n';
    return 1;
  }
}
