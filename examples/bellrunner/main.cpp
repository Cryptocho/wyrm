#include "bell_play.hpp"
#include "bell_view.hpp"
#include "game_loop.hpp"

#include <wyrm/audio.hpp>
#include <wyrm/core/geometry.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/physics3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

namespace demo {
namespace {

constexpr float kCapsuleRadius = 0.42f;
constexpr float kCapsuleHalfHeight = 0.55f;
constexpr float kHeroHalfHeight = kCapsuleRadius + kCapsuleHalfHeight;
constexpr float kWalkSpeed = 5.2f;
constexpr float kDashSpeed = 16.5f;
constexpr float kDashDuration = 0.24f;
constexpr float kDashCooldown = 1.15f;
constexpr float kJumpSpeed = 5.2f;
constexpr float kBellRadius = 1.75f;
constexpr float kGateRadius = 1.85f;
constexpr float kWarningDuration = 0.72f;
constexpr float kWaveSpeed = 8.0f;
constexpr float kWaveExtent = 7.2f;
constexpr float kWaveDangerHalfWidth = 0.48f;
constexpr float kHitInvulnerability = 0.88f;
constexpr float kDodgeRewardInvulnerability = 0.5f;
constexpr float kRoundDuration = 32.0f;
constexpr std::array<std::size_t, 3> kScriptOrder{1, 0, 2};

using wyrm::core::InputState;
using wyrm::core::Key;
using wyrm::core::MouseButton;

float planarDistance(glm::vec3 a, glm::vec3 b) {
  a.y = 0.0f;
  b.y = 0.0f;
  return glm::length(a - b);
}

glm::vec3 planarDirection(glm::vec3 direction) {
  direction.y = 0.0f;
  const float length = glm::length(direction);
  return length > 0.0001f ? direction / length : glm::vec3{0.0f, 0.0f, -1.0f};
}

const char* phaseName(bell::Phase phase) {
  switch (phase) {
    case bell::Phase::Title: return "title";
    case bell::Phase::Playing: return "playing";
    case bell::Phase::Won: return "won";
    case bell::Phase::Lost: return "lost";
  }
  return "unknown";
}

}  // namespace

class Bellrunner final {
 public:
  Bellrunner(wyrm::graphics::Device& device, wyrm::audio::AudioDevice& audio,
             const std::filesystem::path& dataDir, wyrm::render2d::Font& font)
      : device_(device),
        audio_(audio),
        view_(device, dataDir, font),
        world_(),
        dashSound_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_fox_dash.wav")),
        bellSound_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_bronze_bell.wav")),
        shimmerSound_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_shimmer_pickup.wav")),
        victorySound_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_win_arpeggio.wav")),
        lossSound_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_loss.wav")),
        music_(wyrm::audio::Music::load(audio, dataDir / "sound" / "music_fox_bell_valley.flac")) {
    buildPhysics();
    state_.remaining = kRoundDuration;
    state_.debug = debugMode_;
    music_.setLooping(true);
    music_.setVolume(0.34f);
    music_.play();
    updateListener();
  }

  void update(const InputState& input, float dt) {
    const float step = std::clamp(dt, 0.0f, 1.0f / 30.0f);
    view_.update(state_, input, step);

    if ((input.keyPressed(Key::F) || input.keyPressed(Key::G))) {
      debugMode_ = !debugMode_;
      state_.debug = debugMode_;
    }
    if (input.keyPressed(Key::R)) {
      beginRound();
      return;
    }
    if (state_.phase != bell::Phase::Playing &&
        (input.keyPressed(Key::Enter) || view_.clicked())) {
      beginRound();
      return;
    }
    if (state_.phase != bell::Phase::Playing || step <= 0.0f) {
      updateListener();
      return;
    }

    ++roundTick_;
    state_.elapsed += step;
    state_.remaining = std::max(0.0f, state_.remaining - step);
    state_.hitFlash = std::max(0.0f, state_.hitFlash - step);
    state_.invulnerability = std::max(0.0f, state_.invulnerability - step);
    state_.dashCooldown = std::max(0.0f, state_.dashCooldown - step);
    state_.dashTimer = std::max(0.0f, state_.dashTimer - step);

    updateAim(input);
    if (input.keyPressed(Key::Tab)) {
      cursorLocked_ = !cursorLocked_;
      if (cursorLocked_) {
        const auto extent = device_.extent();
        virtualCursor_ = {static_cast<float>(extent.width) * 0.5f,
                          static_cast<float>(extent.height) * 0.5f};
      }
      updateAim(input);
    }
    if (input.mousePressed(MouseButton::Left)) startDash();
    if (input.keyPressed(Key::Space) && grounded()) jump();

    const glm::vec3 previousHero = state_.hero;
    steer(input, step);
    world_.step(step);
    syncHero();
    updateWaves(step, previousHero, state_.hero);
    ringNearbyBell();
    if (state_.remaining <= 0.0f && state_.phase == bell::Phase::Playing)
      finishRound(false);
    if (state_.health <= 0 && state_.phase == bell::Phase::Playing)
      finishRound(false);
    if (state_.phase == bell::Phase::Playing) checkGate();
    const glm::vec3 velocity = world_.linearVelocity(heroBody_);
    state_.speed = glm::length(glm::vec2{velocity.x, velocity.z});
    if (state_.speed > 0.24f) state_.runTime += step;
    updateListener();
  }

  void draw() { view_.draw(state_); }

  void script(InputState& input, std::uint64_t tick) const {
    // Real controls solve center -> left -> right -> gate; 900 frames is ample and
    // summary roundTick records the solution. 180 frames captures the first live echo.
    if (state_.phase == bell::Phase::Title) {
      input.setKey(Key::Enter, tick == 1);
      return;
    }
    input.setKey(Key::Enter, false);
    input.setKey(Key::R, false);
    if (state_.phase != bell::Phase::Playing) {
      for (Key key : {Key::W, Key::A, Key::S, Key::D, Key::Space}) input.setKey(key, false);
      input.setMouseButton(MouseButton::Left, false);
      return;
    }

    const glm::vec3 target = scriptedTarget();
    glm::vec3 toward = target - state_.hero;
    toward.y = 0.0f;
    const float distance = glm::length(toward);
    const glm::vec3 direction = distance > 0.001f ? toward / distance : glm::vec3{0.0f};
    glm::vec3 forward = view_.camera().target - view_.camera().position;
    forward.y = 0.0f;
    forward = planarDirection(forward);
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3{0.0f, 1.0f, 0.0f}));
    const float forwardAmount = glm::dot(direction, forward);
    const float sideAmount = glm::dot(direction, right);
    const bool steering = distance > 1.45f;
    input.setKey(Key::W, steering && forwardAmount > 0.16f);
    input.setKey(Key::S, steering && forwardAmount < -0.16f);
    input.setKey(Key::D, steering && sideAmount > 0.16f);
    input.setKey(Key::A, steering && sideAmount < -0.16f);

    bool jumpPulse = false;
    if (state_.hero.y < 0.08f && (tick & 1U) == 0U) {
      for (const auto& echo : state_.echoes) {
        const float gap = planarDistance(state_.hero, echo.center) - echo.radius;
        if (gap > 0.15f && gap < 2.65f) {
          jumpPulse = true;
          break;
        }
      }
    }
    input.setKey(Key::Space, jumpPulse);

    const bool dashNow = distance > 7.4f && state_.dashCooldown <= 0.01f &&
                         state_.dashTimer <= 0.01f && (tick & 1U) == 0U;
    if (dashNow) {
      const auto extent = device_.extent();
      const float dashLength = std::min(6.0f, distance);
      glm::vec3 clickTarget = state_.hero + direction * dashLength;
      clickTarget.y = 0.0f;
      input.setMousePosition(projectToScreen(clickTarget, extent));
    }
    input.setMouseButton(MouseButton::Left, dashNow);
  }

  [[nodiscard]] bool lockCursor() const noexcept {
    return cursorLocked_ && state_.phase == bell::Phase::Playing;
  }

  [[nodiscard]] std::string summary() const {
    int rungCount = 0;
    for (const bool rung : state_.rung) rungCount += rung ? 1 : 0;
    const auto pose = world_.transform(heroBody_);
    const glm::vec3 position = pose ? pose->position - glm::vec3{0.0f, kHeroHalfHeight, 0.0f}
                                    : state_.hero;
    std::ostringstream text;
    text << "BELLRUNNER phase=" << phaseName(state_.phase) << " bells=" << rungCount << "/3"
         << " health=" << state_.health << " time=" << std::fixed << std::setprecision(2)
         << state_.remaining << " hero=(" << position.x << ',' << position.y << ',' << position.z
         << ") roundTick=" << roundTick_;
    return text.str();
  }

 private:
  struct Wave final {
    glm::vec3 center{0.0f};
    float age = 0.0f;
    float delay = 0.0f;
    bool hit = false;
  };

  void buildPhysics() {
    const auto staticBox = [this](glm::vec3 center, glm::vec3 halfExtents, float friction = 0.85f) {
      wyrm::physics3d::BodyDef body;
      body.type = wyrm::physics3d::BodyType::Static;
      body.shape = wyrm::physics3d::BoxShape{halfExtents};
      body.transform.position = center;
      body.friction = friction;
      body.restitution = 0.0f;
      (void)world_.createBody(body);
    };

    // The open stone court and invisible perimeter use the same dimensions as the view.
    staticBox({0.0f, -0.35f, -2.0f}, {12.0f, 0.35f, 12.0f});
    staticBox({-12.2f, 1.5f, -2.0f}, {0.3f, 1.5f, 12.3f});
    staticBox({12.2f, 1.5f, -2.0f}, {0.3f, 1.5f, 12.3f});
    staticBox({0.0f, 1.5f, -14.2f}, {12.3f, 1.5f, 0.3f});
    staticBox({0.0f, 1.5f, 10.2f}, {12.3f, 1.5f, 0.3f});

    // These low cairns are physical obstacles; bells themselves stay traversable.
    for (const glm::vec3 rock : {glm::vec3{-10.0f, 0.42f, 1.4f},
                                 glm::vec3{10.0f, 0.42f, 1.4f},
                                 glm::vec3{-10.0f, 0.42f, -9.3f},
                                 glm::vec3{10.0f, 0.42f, -9.3f}})
      staticBox(rock, {0.72f, 0.42f, 0.72f}, 0.92f);

    wyrm::physics3d::BodyDef hero;
    hero.type = wyrm::physics3d::BodyType::Dynamic;
    hero.shape = wyrm::physics3d::CapsuleShape{kCapsuleRadius, kCapsuleHalfHeight};
    hero.transform.position = {state_.hero.x, kHeroHalfHeight + 0.015f, state_.hero.z};
    hero.friction = 0.2f;
    hero.restitution = 0.0f;
    hero.density = 1.0f;
    hero.linearDamping = 0.18f;
    hero.angularDamping = 1.0f;
    hero.allowSleep = false;
    hero.fixedRotation = true;
    heroBody_ = world_.createBody(hero);
  }

  void beginRound() {
    state_ = bell::State{};
    state_.phase = bell::Phase::Playing;
    state_.remaining = kRoundDuration;
    state_.debug = debugMode_;
    waves_.clear();
    roundTick_ = 0;
    cursorLocked_ = false;
    const auto extent = device_.extent();
    virtualCursor_ = {static_cast<float>(extent.width) * 0.5f,
                      static_cast<float>(extent.height) * 0.5f};
    wyrm::core::Transform start;
    start.position = {state_.hero.x, kHeroHalfHeight + 0.015f, state_.hero.z};
    (void)world_.setTransform(heroBody_, start);
    (void)world_.setVelocity(heroBody_, {});
    music_.seek(0.0);
    music_.play();
    syncHero();
  }

  void updateAim(const InputState& input) {
    const auto extent = device_.extent();
    if (extent.width == 0 || extent.height == 0) {
      state_.aim = {state_.hero.x, 0.0f, state_.hero.z};
      return;
    }
    if (cursorLocked_) {
      virtualCursor_ += input.mouseDelta() * 0.82f;
      virtualCursor_.x = std::clamp(virtualCursor_.x, 0.0f, static_cast<float>(extent.width - 1));
      virtualCursor_.y = std::clamp(virtualCursor_.y, 0.0f, static_cast<float>(extent.height - 1));
    } else {
      virtualCursor_ = input.mousePosition();
    }
    const auto ray = view_.camera().screenPointToRay(virtualCursor_, extent);
    const auto distance = wyrm::core::rayIntersectPlane(
        ray, glm::vec3{0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
    if (distance && *distance >= 0.0f) {
      state_.aim = ray.origin + ray.direction * *distance;
    } else {
      state_.aim = {state_.hero.x, 0.0f, state_.hero.z};
    }
  }

  void startDash() {
    if (state_.dashCooldown > 0.0f || state_.dashTimer > 0.0f) return;
    glm::vec3 direction = state_.aim - state_.hero;
    direction.y = 0.0f;
    const float distance = glm::length(direction);
    if (distance < 0.25f) return;
    dashDirection_ = direction / distance;
    state_.dashTimer = kDashDuration;
    state_.dashCooldown = kDashCooldown;
    state_.invulnerability = std::max(state_.invulnerability, kDashDuration + 0.06f);
    auto velocity = world_.velocity(heroBody_);
    velocity.linear.x = dashDirection_.x * kDashSpeed;
    velocity.linear.z = dashDirection_.z * kDashSpeed;
    (void)world_.setVelocity(heroBody_, velocity);
    state_.facing = std::atan2(dashDirection_.x, dashDirection_.z);
    playSpatial(dashSound_, state_.hero, 0.9f, 1.0f);
  }

  glm::vec3 cameraForward() const {
    return planarDirection(view_.camera().target - view_.camera().position);
  }

  void steer(const InputState& input, float dt) {
    glm::vec3 desired{0.0f};
    const glm::vec3 forward = cameraForward();
    const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3{0.0f, 1.0f, 0.0f}));
    if (input.keyDown(Key::W)) desired += forward;
    if (input.keyDown(Key::S)) desired -= forward;
    if (input.keyDown(Key::D)) desired += right;
    if (input.keyDown(Key::A)) desired -= right;
    const float inputMagnitude = glm::length(desired);
    if (inputMagnitude > 0.001f) desired = desired / inputMagnitude;

    auto velocity = world_.velocity(heroBody_);
    if (state_.dashTimer > 0.0f) {
      velocity.linear.x = dashDirection_.x * kDashSpeed;
      velocity.linear.z = dashDirection_.z * kDashSpeed;
    } else {
      const glm::vec2 current{velocity.linear.x, velocity.linear.z};
      const glm::vec2 target{desired.x * kWalkSpeed, desired.z * kWalkSpeed};
      const float blend = std::clamp(dt * 13.0f, 0.0f, 1.0f);
      const glm::vec2 next = glm::mix(current, target, blend);
      velocity.linear.x = next.x;
      velocity.linear.z = next.y;
      if (inputMagnitude > 0.001f) {
        state_.facing = std::atan2(desired.x, desired.z);
      }
    }
    (void)world_.setVelocity(heroBody_, velocity);
  }

  bool grounded() const {
    const auto pose = world_.transform(heroBody_);
    if (!pose || pose->position.y > kHeroHalfHeight + 0.075f) return false;
    return world_.linearVelocity(heroBody_).y <= 0.45f;
  }

  void jump() {
    auto velocity = world_.velocity(heroBody_);
    velocity.linear.y = kJumpSpeed;
    (void)world_.setVelocity(heroBody_, velocity);
  }

  void syncHero() {
    if (const auto pose = world_.transform(heroBody_)) {
      state_.hero = pose->position - glm::vec3{0.0f, kHeroHalfHeight + 0.015f, 0.0f};
      if (state_.hero.y < 0.025f && world_.linearVelocity(heroBody_).y <= 0.0f)
        state_.hero.y = 0.0f;
    }
  }

  void ringNearbyBell() {
    for (std::size_t index = 0; index < state_.bells.size(); ++index) {
      if (state_.rung[index] || planarDistance(state_.hero, state_.bells[index]) > kBellRadius)
        continue;
      state_.rung[index] = true;
      waves_.push_back({state_.bells[index], 0.0f, 0.0f, false});
      waves_.push_back({state_.bells[index], 0.0f, 1.12f, false});
      playSpatial(bellSound_, state_.bells[index], 1.0f, 0.92f + 0.04f * static_cast<float>(index));
    }
  }

  float expandingRadius(float age, float delay) const {
    const float waveAge = age - delay - kWarningDuration;
    return waveAge <= 0.0f ? 0.0f : std::min(kWaveExtent, waveAge * kWaveSpeed);
  }

  void updateWaves(float dt, glm::vec3 previousHero, glm::vec3 currentHero) {
    state_.echoes.clear();
    for (auto it = waves_.begin(); it != waves_.end();) {
      const float previousAge = it->age;
      it->age += dt;
      const float radius = expandingRadius(it->age, it->delay);
      const bool expanding = it->age >= it->delay + kWarningDuration;
      const float warningPhase = std::max(0.0f, it->age - it->delay);
      const float visibleRadius = expanding
                                      ? radius
                                      : (it->age < it->delay ? 0.0f
                                                             : 0.55f + 0.12f * std::sin(warningPhase * 13.0f));
      if (it->age >= it->delay)
        state_.echoes.push_back({it->center, visibleRadius});

      if (!it->hit && expanding) {
        constexpr std::size_t samples = 4;
        std::array<float, samples + 1> gaps{};
        for (std::size_t sample = 0; sample <= samples; ++sample) {
          const float fraction = static_cast<float>(sample) / static_cast<float>(samples);
          const float sampleAge = previousAge + (it->age - previousAge) * fraction;
          const glm::vec3 hero = glm::mix(previousHero, currentHero, fraction);
          gaps[sample] = planarDistance(hero, it->center) - expandingRadius(sampleAge, it->delay);
        }
        float crossingFraction = -1.0f;
        for (std::size_t sample = 1; sample <= samples && crossingFraction < 0.0f; ++sample) {
          const float before = gaps[sample - 1];
          const float after = gaps[sample];
          float local = -1.0f;
          if (std::abs(before) <= kWaveDangerHalfWidth) {
            local = 0.0f;
          } else if (before > kWaveDangerHalfWidth && after <= kWaveDangerHalfWidth) {
            local = (before - kWaveDangerHalfWidth) / (before - after);
          } else if (before < -kWaveDangerHalfWidth && after >= -kWaveDangerHalfWidth) {
            local = (before + kWaveDangerHalfWidth) / (before - after);
          } else if (std::abs(after) <= kWaveDangerHalfWidth) {
            local = 1.0f;
          }
          if (local >= 0.0f) {
            crossingFraction = (static_cast<float>(sample - 1) + local) /
                               static_cast<float>(samples);
          }
        }
        if (crossingFraction >= 0.0f) {
          it->hit = true;
          const float crossingHeight = glm::mix(previousHero.y, currentHero.y, crossingFraction);
          const bool dodged = crossingHeight >= 0.72f || state_.dashTimer > 0.0f;
          if (dodged) {
            state_.invulnerability = std::max(state_.invulnerability,
                                              kDodgeRewardInvulnerability);
            playSpatial(shimmerSound_, currentHero, 0.64f, 1.22f);
          } else if (state_.invulnerability <= 0.0f) {
            takeHit(it->center);
          }
        }
      }

      if (it->age > it->delay + kWarningDuration + kWaveExtent / kWaveSpeed + 0.35f)
        it = waves_.erase(it);
      else
        ++it;
    }
  }

  void takeHit(glm::vec3 center) {
    state_.health = std::max(0, state_.health - 1);
    state_.remaining = std::max(0.0f, state_.remaining - 2.8f);
    state_.hitFlash = 0.48f;
    state_.invulnerability = kHitInvulnerability;
    glm::vec3 away = state_.hero - center;
    away.y = 0.0f;
    away = planarDirection(away);
    (void)world_.applyImpulse(heroBody_, {away.x * 2.4f, 1.8f, away.z * 2.4f});
  }

  void checkGate() {
    const bool allRung = std::all_of(state_.rung.begin(), state_.rung.end(), [](bool rung) { return rung; });
    if (allRung && planarDistance(state_.hero, state_.gate) <= kGateRadius)
      finishRound(true);
  }

  void finishRound(bool won) {
    state_.phase = won ? bell::Phase::Won : bell::Phase::Lost;
    cursorLocked_ = false;
    music_.pause();
    playSpatial(won ? victorySound_ : lossSound_, state_.hero, 0.95f, 1.0f, false);
  }

  glm::vec3 scriptedTarget() const {
    for (const std::size_t index : kScriptOrder)
      if (!state_.rung[index]) return state_.bells[index];
    return state_.gate;
  }

  glm::vec2 projectToScreen(glm::vec3 worldPoint, wyrm::core::Extent2D extent) const {
    if (extent.width == 0 || extent.height == 0) return glm::vec2{0.0f};
    const float aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);
    const glm::mat4 clipFromWorld = view_.camera().projection(aspect) * view_.camera().view();
    glm::vec4 clip = clipFromWorld * glm::vec4(worldPoint, 1.0f);
    if (clip.w <= 0.0001f) return {static_cast<float>(extent.width) * 0.5f,
                                   static_cast<float>(extent.height) * 0.5f};
    clip /= clip.w;
    return {std::clamp((clip.x * 0.5f + 0.5f) * static_cast<float>(extent.width), 0.0f,
                       static_cast<float>(extent.width - 1)),
            std::clamp((clip.y * 0.5f + 0.5f) * static_cast<float>(extent.height), 0.0f,
                       static_cast<float>(extent.height - 1))};
  }

  void playSpatial(const wyrm::audio::Sound& sound, glm::vec3 position, float volume,
                   float pitch, bool spatial = true) {
    (void)audio_.play(sound, {.volume = volume,
                              .pitch = pitch,
                              .pan = 0.0f,
                              .spatial = spatial,
                              .position = position,
                              .minDistance = 2.0f,
                              .maxDistance = 36.0f,
                              .rolloff = 1.15f});
  }

  void updateListener() {
    const auto& camera = view_.camera();
    audio_.setListener(camera.position, camera.target - camera.position, camera.up);
  }

  wyrm::graphics::Device& device_;
  wyrm::audio::AudioDevice& audio_;
  bell::View view_;
  wyrm::physics3d::PhysicsWorld3D world_;
  wyrm::physics3d::BodyId heroBody_{};
  wyrm::audio::Sound dashSound_;
  wyrm::audio::Sound bellSound_;
  wyrm::audio::Sound shimmerSound_;
  wyrm::audio::Sound victorySound_;
  wyrm::audio::Sound lossSound_;
  wyrm::audio::Music music_;
  bell::State state_{};
  std::vector<Wave> waves_;
  glm::vec3 dashDirection_{0.0f, 0.0f, -1.0f};
  glm::vec2 virtualCursor_{0.0f};
  std::uint64_t roundTick_ = 0;
  bool cursorLocked_ = false;
  bool debugMode_ = false;
};

}  // namespace demo

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
  return demo::run<demo::Bellrunner>(argc, argv, "BELLRUNNER / 钟鸣谷", 56.0f);
}
