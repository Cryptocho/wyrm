#include "game_loop.hpp"

#include <wyrm/audio.hpp>
#include <wyrm/core/input.hpp>
#include <wyrm/physics2d.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/ui.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace demo {
namespace {

constexpr float kPixelsPerMeter = 64.0f;
constexpr float kTau = 6.2831853071795864769f;
constexpr float kKoiRadius = 0.36f;
constexpr float kLanternRadius = 0.58f;
constexpr int kLanternGoal = 5;
constexpr int kStrokeLimit = 4;
constexpr float kFooterHeight = 40.0f;
constexpr wyrm::core::Extent2D kBoardExtent{1280, 720};

using wyrm::render2d::Color;
using wyrm::render2d::Rect;
using wyrm::ui::Align;
using wyrm::ui::Axis;
using wyrm::ui::PanelStyle;

constexpr Color ink{0.018f, 0.067f, 0.13f, 1.0f};
constexpr Color moonGold{1.0f, 0.84f, 0.51f, 1.0f};
constexpr Color waterMint{0.50f, 0.92f, 0.86f, 1.0f};
constexpr Color paper{1.0f, 0.96f, 0.85f, 1.0f};
constexpr Color quiet{0.74f, 0.88f, 0.88f, 1.0f};
constexpr Color coral{1.0f, 0.54f, 0.48f, 1.0f};

float clamp01(float value) {
  return std::clamp(value, 0.0f, 1.0f);
}

Color withAlpha(Color color, float alpha) {
  color.a *= clamp01(alpha);
  return color;
}

float lengthSquared(glm::vec2 value) {
  return glm::dot(value, value);
}

glm::vec2 safeDirection(glm::vec2 value) {
  const float magnitude = glm::length(value);
  return magnitude > 0.0001f ? value / magnitude : glm::vec2{1.0f, 0.0f};
}

}  // namespace

class Moonwake final {
 public:
  Moonwake(wyrm::graphics::Device& device, wyrm::audio::AudioDevice& audio,
           const std::filesystem::path& dataDir, wyrm::render2d::Font& font)
      : device_(device),
        audio_(audio),
        font_(font),
        batch_(device),
        pond_(wyrm::render2d::Texture::loadFromFile(device, dataDir / "moon" / "pond.jpg")),
        koiTexture_(wyrm::render2d::Texture::loadFromFile(device, dataDir / "moon" / "koi.png")),
        lanternTexture_(wyrm::render2d::Texture::loadFromFile(device, dataDir / "moon" / "lantern.png")),
        lotusTexture_(wyrm::render2d::Texture::loadFromFile(device, dataDir / "moon" / "lotus.png")),
        mineTexture_(wyrm::render2d::Texture::loadFromFile(device, dataDir / "moon" / "mine.png")),
        ui_(font),
        world_({0.0f, 0.0f}),
        pickup_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_shimmer_pickup.wav")),
        bell_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_bronze_bell.wav")),
        dash_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_fox_dash.wav")),
        splash_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_water_flick.wav")),
        loss_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_loss.wav")),
        victory_(wyrm::audio::Sound::load(audio, dataDir / "sound" / "sfx_win_arpeggio.wav")),
        music_(wyrm::audio::Music::load(audio, dataDir / "sound" / "music_koi_night_crossing.flac")) {
    updateCamera(device.extent());
    music_.setLooping(true);
    music_.setVolume(0.38f);
    music_.play();
  }

  void update(const wyrm::core::InputState& input, float dt) {
    const float step = std::clamp(dt, 0.0f, 0.05f);
    simTime_ += step;
    lastInput_ = input;
    updateCamera(device_.extent());
    updateSparks(step);

    if (pendingStart_) {
      pendingStart_ = false;
      beginRound();
    } else if (input.keyPressed(wyrm::core::Key::R) && phase_ != Phase::Title) {
      beginRound();
    }

    if (phase_ != Phase::Playing) {
      buildUi(input, step);
      pendingStart_ = input.keyPressed(wyrm::core::Key::Enter) ||
                      input.keyPressed(wyrm::core::Key::R) || ui_.clicked("play");
      return;
    }

    roundTime_ += step;
    if (input.keyPressed(wyrm::core::Key::Space) && brakeCharges_ > 0) {
      const wyrm::physics2d::BodyVelocity velocity = world_.getVelocity(koiBody_);
      world_.setVelocity(koiBody_, {{velocity.linear.x * 0.16f, velocity.linear.y * 0.16f},
                                     velocity.angular * 0.1f});
      brakeCharges_ = 0;
      feedback_ = cjk_ ? "减速" : "Brake";
      feedbackTimer_ = 1.1f;
      emitSparks(world_.getPose(koiBody_).position, 7, waterMint, 0.45f);
      play(splash_, 0.48f, 0.78f);
    }

    steer(input, step);
    if (input.mousePressed(wyrm::core::MouseButton::Left) && onPlayfield(input.mousePosition()) &&
        strokesUsed_ < kStrokeLimit) {
      launch(input.mousePosition());
    }

    const float bodyStep = std::min(step, 1.0f / 30.0f);
    if (bodyStep > 0.0f && phase_ == Phase::Playing) {
      world_.step(bodyStep, 4);
      refreshKoiState();
      processPhysicsEvents();
      appendWake();
    }

    if (feedbackTimer_ > 0.0f) {
      feedbackTimer_ = std::max(0.0f, feedbackTimer_ - step);
    }
    if (trimEnergy_ < 3.0f && !steering_) {
      trimEnergy_ = std::min(3.0f, trimEnergy_ + step * 0.12f);
    }

    if (phase_ == Phase::Playing && strokesUsed_ >= kStrokeLimit &&
        glm::length(koiVelocity_) < 0.42f && pickups_ < kLanternGoal) {
      finishRound(false);
    }
    buildUi(input, step);
  }

  void draw() {
    const wyrm::core::Extent2D extent = device_.extent();
    if (extent.empty()) {
      return;
    }
    device_.clear({0, 0, 0, 255});
    const float width = static_cast<float>(extent.width);
    const float height = static_cast<float>(extent.height);
    updateCamera(extent);
    if (uiLayoutExtent_.width != extent.width || uiLayoutExtent_.height != extent.height) {
      // Drawing may be the first frame (or the first after a resize). Rebuild
      // layout only; an empty input and zero dt keep redraws from consuming input
      // or advancing simulation state.
      buildUi({}, 0.0f);
    }

    batch_.begin();
    batch_.draw(pond_, {0.0f, 0.0f, width, height});
    batch_.flush();

    if (phase_ == Phase::Title) {
      drawAttractFish();
    } else {
      drawWaterWorld(extent);
    }

    batch_.begin();
    if (phase_ == Phase::Playing) {
      drawFeedback(extent);
    } else if (phase_ == Phase::Title) {
      drawWordmark(ui_.bounds("wordmark").rect);
    } else {
      batch_.drawRect({0.0f, 0.0f, width, height}, withAlpha(ink, 0.77f));
    }
    ui_.render(batch_);
    drawOrnaments();
    batch_.flush();
  }

  void script(wyrm::core::InputState& input, std::uint64_t tick) const {
    // Enter the title's Clay play button first, then solve with three real mouse shots.
    if (tick == 1) {
      input.setKey(wyrm::core::Key::Enter, true);
    } else if (tick == 2) {
      input.setKey(wyrm::core::Key::Enter, false);
    }

    const auto clickAt = [&](std::uint64_t pressTick, glm::vec2 boardFraction) {
      if (tick == pressTick) {
        input.setMousePosition(camera_.worldToScreen(screenPoint(boardFraction.x, boardFraction.y),
                                                      device_.extent()));
        input.setMouseButton(wyrm::core::MouseButton::Left, true);
      } else if (tick == pressTick + 1) {
        input.setMouseButton(wyrm::core::MouseButton::Left, false);
      }
    };
    clickAt(16, {0.535f, 0.545f});
    clickAt(112, {0.93f, 0.39f});
    clickAt(207, {0.84f, 0.88f});
  }

  [[nodiscard]] std::string summary() const {
    const char* phase = phase_ == Phase::Title ? "title" : phase_ == Phase::Playing ? "playing"
                                                                      : phase_ == Phase::Won ? "won" : "lost";
    const glm::vec2 position = phase_ == Phase::Title || !koiBody_ || !world_.isValid(koiBody_)
                                   ? glm::vec2{0.0f}
                                   : world_.getPose(koiBody_).position;
    std::ostringstream text;
    text << "MOONWAKE phase=" << phase << " lanterns=" << pickups_ << '/' << kLanternGoal
         << " strokes=" << strokesUsed_ << '/' << kStrokeLimit << " score=" << score_
         << " chain=" << bestChain_ << " banks=" << banks_ << " koi=(" << std::fixed
         << std::setprecision(2) << position.x << ',' << position.y << ')';
    return text.str();
  }

 private:
  enum class Phase { Title, Playing, Won, Lost };

  struct Lantern {
    glm::vec2 position{0.0f};
    wyrm::physics2d::BodyId body{};
    bool lit = false;
    float litAt = 0.0f;
  };

  struct Hazard {
    glm::vec2 position{0.0f};
    wyrm::physics2d::BodyId body{};
  };

  struct Lotus {
    glm::vec2 position{0.0f};
    wyrm::physics2d::BodyId body{};
    float rotation = 0.0f;
  };

  struct Spark {
    glm::vec2 position{0.0f};
    glm::vec2 velocity{0.0f};
    Color color{};
    float age = 0.0f;
    float lifetime = 0.8f;
    float radius = 0.06f;
  };

  static glm::vec2 pxToWorld(glm::vec2 pixels) {
    return pixels / kPixelsPerMeter;
  }

  void updateCamera(wyrm::core::Extent2D viewport) {
    if (viewport.empty()) {
      return;
    }
    const float width = static_cast<float>(viewport.width);
    const float height = static_cast<float>(viewport.height);
    const float fitX = width / static_cast<float>(kBoardExtent.width);
    const float fitY = height / static_cast<float>(kBoardExtent.height);
    uiScale_ = std::min(fitX, fitY);
    camera_.origin = {width * 0.5f, height * 0.5f};
    camera_.position = {static_cast<float>(kBoardExtent.width) / (2.0f * kPixelsPerMeter),
                        static_cast<float>(kBoardExtent.height) / (2.0f * kPixelsPerMeter)};
    camera_.zoom = kPixelsPerMeter * std::min(fitX, fitY);
  }

  glm::vec2 screenPoint(float xFraction, float yFraction) const {
    return pxToWorld({static_cast<float>(kBoardExtent.width) * xFraction,
                      static_cast<float>(kBoardExtent.height) * yFraction});
  }

  bool onPlayfield(glm::vec2 point) const {
    const wyrm::core::Extent2D viewport = device_.extent();
    const float width = static_cast<float>(viewport.width);
    const float height = static_cast<float>(viewport.height);
    const float margin = 34.0f * uiScale_;
    if (point.x < margin || point.x > width - margin || point.y < margin ||
        point.y >= height - kFooterHeight * uiScale_) {
      return false;
    }
    const auto strip = ui_.bounds("status");
    if (strip.found && point.y < strip.rect.y + strip.rect.height &&
        point.x >= strip.rect.x && point.x <= strip.rect.x + strip.rect.width) return false;
    return true;
  }

  void beginRound() {
    phase_ = Phase::Playing;
    roundTime_ = 0.0f;
    pickups_ = 0;
    strokesUsed_ = 0;
    brakeCharges_ = 1;
    trimEnergy_ = 3.0f;
    chain_ = 0;
    bestChain_ = 0;
    score_ = 0;
    banks_ = 0;
    sparkSeed_ = 1;
    lastPickupTime_ = -100.0f;
    lastBankTime_ = -100.0f;
    feedback_.clear();
    feedbackTimer_ = 0.0f;
    sparks_.clear();
    wake_.clear();
    steering_ = false;
    buildPhysicsBoard();
  }

  void buildPhysicsBoard() {
    world_ = wyrm::physics2d::PhysicsWorld2D({0.0f, 0.0f});
    lanterns_.clear();
    hazards_.clear();
    lotus_.clear();
    const float width = static_cast<float>(kBoardExtent.width) / kPixelsPerMeter;
    const float height = static_cast<float>(kBoardExtent.height) / kPixelsPerMeter;

    wyrm::physics2d::BodyDef boundary;
    boundary.type = wyrm::physics2d::BodyType::Static;
    boundary.shapes = {
        {.geometry = wyrm::physics2d::BoxShape{{width * 0.5f, 0.28f}, {width * 0.5f, 0.22f}},
         .friction = 0.01f, .restitution = 0.92f},
        {.geometry = wyrm::physics2d::BoxShape{{width * 0.5f, 0.28f}, {width * 0.5f, height - 0.22f}},
         .friction = 0.01f, .restitution = 0.92f},
        {.geometry = wyrm::physics2d::BoxShape{{0.28f, height * 0.5f}, {0.22f, height * 0.5f}},
         .friction = 0.01f, .restitution = 0.92f},
        {.geometry = wyrm::physics2d::BoxShape{{0.28f, height * 0.5f}, {width - 0.22f, height * 0.5f}},
         .friction = 0.01f, .restitution = 0.92f},
    };
    boundaryBody_ = world_.createBody(boundary);

    const std::array<glm::vec2, 5> lanternPixels{{
        {0.27f, 0.72f}, {0.42f, 0.64f}, {0.59f, 0.57f}, {0.78f, 0.48f}, {0.84f, 0.78f},
    }};
    for (glm::vec2 fractions : lanternPixels) {
      Lantern target;
      target.position = screenPoint(fractions.x, fractions.y);
      wyrm::physics2d::BodyDef sensor;
      sensor.type = wyrm::physics2d::BodyType::Static;
      sensor.pose.position = target.position;
      wyrm::physics2d::ShapeDef shape;
      shape.geometry = wyrm::physics2d::CircleShape{kLanternRadius};
      shape.isSensor = true;
      sensor.shapes.push_back(shape);
      target.body = world_.createBody(sensor);
      lanterns_.push_back(target);
    }

    const std::array<glm::vec2, 3> minePixels{{
        {0.35f, 0.39f}, {0.64f, 0.75f}, {0.84f, 0.27f},
    }};
    for (glm::vec2 fractions : minePixels) {
      Hazard mine;
      mine.position = screenPoint(fractions.x, fractions.y);
      wyrm::physics2d::BodyDef body;
      body.type = wyrm::physics2d::BodyType::Static;
      body.pose.position = mine.position;
      wyrm::physics2d::ShapeDef shape;
      shape.geometry = wyrm::physics2d::CircleShape{0.48f};
      shape.friction = 0.1f;
      shape.restitution = 0.2f;
      body.shapes.push_back(shape);
      mine.body = world_.createBody(body);
      hazards_.push_back(mine);
    }

    const std::array<glm::vec2, 3> lotusPixels{{
        {0.22f, 0.37f}, {0.53f, 0.34f}, {0.72f, 0.78f},
    }};
    for (std::size_t index = 0; index < lotusPixels.size(); ++index) {
      Lotus leaf;
      leaf.position = screenPoint(lotusPixels[index].x, lotusPixels[index].y);
      leaf.rotation = (static_cast<float>(index) - 1.0f) * 0.13f;
      wyrm::physics2d::BodyDef body;
      body.type = wyrm::physics2d::BodyType::Static;
      body.pose.position = leaf.position;
      wyrm::physics2d::ShapeDef shape;
      shape.geometry = wyrm::physics2d::CircleShape{0.72f};
      shape.friction = 0.025f;
      shape.restitution = 0.94f;
      body.shapes.push_back(shape);
      leaf.body = world_.createBody(body);
      lotus_.push_back(leaf);
    }

    wyrm::physics2d::BodyDef koi;
    koi.type = wyrm::physics2d::BodyType::Dynamic;
    koi.pose.position = screenPoint(0.14f, 0.78f);
    koi.linearDamping = 1.42f;
    koi.angularDamping = 5.0f;
    koi.gravityScale = 0.0f;
    wyrm::physics2d::ShapeDef bodyShape;
    bodyShape.geometry = wyrm::physics2d::CircleShape{kKoiRadius};
    bodyShape.density = 2.2f;
    bodyShape.friction = 0.025f;
    bodyShape.restitution = 0.79f;
    koi.shapes.push_back(bodyShape);
    koiBody_ = world_.createBody(koi);
    koiMass_ = 3.14159265f * kKoiRadius * kKoiRadius * bodyShape.density;
    koiPosition_ = koi.pose.position;
    koiVelocity_ = {};
    heading_ = 0.0f;
    appendWake();
  }

  void launch(glm::vec2 mousePosition) {
    const glm::vec2 aim = camera_.screenToWorld(mousePosition, device_.extent());
    const wyrm::physics2d::BodyPose pose = world_.getPose(koiBody_);
    const glm::vec2 offset = aim - pose.position;
    const float distance = glm::length(offset);
    if (distance < 0.25f) {
      return;
    }
    const glm::vec2 direction = offset / distance;
    const float speed = std::clamp(5.3f + distance * 0.56f, 5.8f, 11.2f);
    world_.applyImpulse(koiBody_, direction * (koiMass_ * speed));
    heading_ = std::atan2(direction.y, direction.x);
    ++strokesUsed_;
    feedback_ = cjk_ ? "破水" : "Dash";
    feedbackTimer_ = 0.65f;
    emitSparks(pose.position, 10, waterMint, 0.34f);
    play(dash_, 0.64f, 0.9f);
    play(splash_, 0.32f, 1.1f);
  }

  void steer(const wyrm::core::InputState& input, float dt) {
    glm::vec2 direction{0.0f};
    if (input.keyDown(wyrm::core::Key::Left) || input.keyDown(wyrm::core::Key::A)) {
      direction.x -= 1.0f;
    }
    if (input.keyDown(wyrm::core::Key::Right) || input.keyDown(wyrm::core::Key::D)) {
      direction.x += 1.0f;
    }
    if (input.keyDown(wyrm::core::Key::Up) || input.keyDown(wyrm::core::Key::W)) {
      direction.y -= 1.0f;
    }
    if (input.keyDown(wyrm::core::Key::Down) || input.keyDown(wyrm::core::Key::S)) {
      direction.y += 1.0f;
    }
    steering_ = glm::length(direction) > 0.0f && trimEnergy_ > 0.0f;
    if (!steering_) {
      return;
    }
    direction = safeDirection(direction);
    const float spent = std::min(trimEnergy_, dt * 0.72f);
    trimEnergy_ -= spent;
    const float acceleration = 3.8f * spent;
    world_.applyImpulse(koiBody_, direction * (koiMass_ * acceleration));
  }

  void refreshKoiState() {
    const wyrm::physics2d::BodyPose pose = world_.getPose(koiBody_);
    const wyrm::physics2d::BodyVelocity velocity = world_.getVelocity(koiBody_);
    koiPosition_ = pose.position;
    koiVelocity_ = velocity.linear;
    if (glm::length(koiVelocity_) > 0.12f) {
      heading_ = std::atan2(koiVelocity_.y, koiVelocity_.x);
    }
  }

  void processPhysicsEvents() {
    for (const wyrm::physics2d::PhysicsEvent& event : world_.events()) {
      if (event.bodyA != koiBody_ && event.bodyB != koiBody_) continue;
      const wyrm::physics2d::BodyId other = event.bodyA == koiBody_ ? event.bodyB : event.bodyA;
      if (event.type == wyrm::physics2d::PhysicsEventType::SensorBegin) {
        for (Lantern& lantern : lanterns_) {
          if (lantern.body != other || lantern.lit) continue;
          lantern.lit = true;
          lantern.litAt = simTime_;
          ++pickups_;
          chain_ = simTime_ - lastPickupTime_ <= 2.2f ? chain_ + 1 : 1;
          lastPickupTime_ = simTime_;
          bestChain_ = std::max(bestChain_, chain_);
          const int reward = 100 + (chain_ - 1) * 35;
          score_ += reward;
          feedback_ = chain_ > 1 ? (cjk_ ? "连灯 ×" : "Chain x") + std::to_string(chain_)
                                 : (cjk_ ? "点灯" : "Lit");
          feedback_ += "   +" + std::to_string(reward);
          feedbackTimer_ = 1.45f;
          emitSparks(lantern.position, 22, moonGold, 1.85f);
          play(pickup_, 0.76f, 0.92f + static_cast<float>(chain_ % 3) * 0.06f);
          if (chain_ > 1 || pickups_ == kLanternGoal) {
            play(bell_, 0.48f, 0.82f + static_cast<float>(chain_ % 4) * 0.08f);
          }
          if (pickups_ == kLanternGoal) {
            finishRound(true);
            return;
          }
        }
        continue;
      }
      if (event.type != wyrm::physics2d::PhysicsEventType::ContactBegin) continue;
      for (const Hazard& mine : hazards_) {
        if (mine.body == other) {
          finishRound(false, true);
          return;
        }
      }
      bool safeBank = other == boundaryBody_;
      for (const Lotus& leaf : lotus_) safeBank = safeBank || leaf.body == other;
      if (safeBank && simTime_ - lastBankTime_ > 0.28f) {
        lastBankTime_ = simTime_;
        ++banks_;
        feedback_ = cjk_ ? "借力反弹" : "Bank";
        feedbackTimer_ = 1.0f;
        emitSparks(koiPosition_, 8, waterMint, 0.45f);
        play(splash_, 0.36f, 0.72f + static_cast<float>(banks_ % 4) * 0.11f);
      }
    }

    for (const Hazard& mine : hazards_) {
      const float peril = kKoiRadius + 0.48f;
      if (lengthSquared(koiPosition_ - mine.position) < peril * peril) {
        finishRound(false, true);
        return;
      }
    }
  }

  void appendWake() {
    if (wake_.empty() || lengthSquared(wake_.back() - koiPosition_) > 0.003f) {
      wake_.push_back(koiPosition_);
      if (wake_.size() > 24) {
        wake_.erase(wake_.begin());
      }
    }
  }

  void emitSparks(glm::vec2 center, int count, Color color, float power) {
    const std::uint32_t eventSeed = sparkSeed_++ * 747796405u + 2891336453u;
    for (int index = 0; index < count; ++index) {
      const std::uint32_t hash = eventSeed + static_cast<std::uint32_t>(index) * 277803737u;
      const float offset = (static_cast<float>((hash >> 9) & 1023u) / 1023.0f - 0.5f) * 0.22f;
      const float angle = kTau * static_cast<float>(index) / static_cast<float>(count) + offset;
      const float speed = power * (1.0f + static_cast<float>((hash >> 20) & 7u) * 0.19f);
      Spark spark;
      spark.position = center;
      spark.velocity = {std::cos(angle) * speed, std::sin(angle) * speed};
      spark.color = color;
      spark.lifetime = 0.55f + static_cast<float>((hash >> 5) & 15u) * 0.026f;
      spark.radius = 0.035f + static_cast<float>((hash >> 13) & 7u) * 0.009f;
      sparks_.push_back(spark);
    }
  }

  void updateSparks(float dt) {
    for (Spark& spark : sparks_) {
      spark.age += dt;
      spark.position += spark.velocity * dt;
      spark.velocity *= std::max(0.0f, 1.0f - dt * 1.9f);
    }
    std::erase_if(sparks_, [](const Spark& spark) { return spark.age >= spark.lifetime; });
  }

  void finishRound(bool won, bool hitMine = false) {
    if (phase_ != Phase::Playing) {
      return;
    }
    phase_ = won ? Phase::Won : Phase::Lost;
    feedbackTimer_ = 0.0f;
    if (won) {
      feedback_ = cjk_ ? "五灯归岸" : "All lamps lit";
      play(victory_, 0.9f, 1.0f);
    } else if (hitMine) {
      feedback_ = cjk_ ? "误触红刺" : "Hit a spike";
      play(loss_, 0.86f, 0.8f);
    } else {
      feedback_ = cjk_ ? "冲刺耗尽" : "Out of dashes";
      play(loss_, 0.75f, 0.95f);
    }
  }

  void play(const wyrm::audio::Sound& sound, float volume, float pitch) {
    (void)audio_.play(sound, {.volume = volume, .pitch = pitch, .pan = 0.0f});
  }

  void glint(glm::vec2 center, float radius, Color color) {
    const glm::vec2 x{radius, 0.0f};
    const glm::vec2 y{0.0f, radius};
    for (float sign : {-1.0f, 1.0f}) {
      batch_.drawTriangle(center - x * 0.22f, center + x * 0.22f, center + y * sign, color);
      batch_.drawTriangle(center - y * 0.22f, center + y * 0.22f, center + x * sign, color);
    }
  }

  void drawAttractFish() {
    batch_.begin(camera_);
    const float sway = std::sin(simTime_ * 0.72f);
    const glm::vec2 fish = pxToWorld({943.0f - 16.0f * sway, 346.0f - 10.0f * sway});
    const float heading = -2.49f + 0.10f * std::sin(simTime_ * 1.3f);
    // Broken, nested washes of gold and jade, centered on the tail rather than the pivot.
    const glm::vec2 water = pxToWorld({999.0f, 398.0f});
    for (int ring = 0; ring < 4; ++ring) {
      const float t = std::fmod(simTime_ * 0.12f + ring * 0.25f, 1.0f);
      const float radius = 1.24f + t * 2.62f;
      const auto point = [&](float a) {
        return water + radius * glm::vec2{std::cos(a), 0.51f * std::sin(a)};
      };
      for (int i = 0; i < 90; ++i) {
        const float a = kTau * i / 90.0f + 0.5f * t;
        const float edge = std::sin(3.0f * a + ring * 2.0f) + 0.46f;
        if (edge <= 0.0f) continue;
        const float fade = edge * (1.0f - t);
        batch_.drawLine(point(a), point(a + kTau / 90.0f),
                        withAlpha(ring % 2 == 0 ? waterMint : moonGold, fade * 0.48f),
                        0.012f + 0.027f * fade);
      }
    }
    for (int i = 0; i < 34; ++i) {
      const float a = i * 2.40f + simTime_ * 0.03f;
      const float pulse = 0.5f + 0.5f * std::sin(simTime_ * 1.5f + i * 4.0f);
      const glm::vec2 p = water + (1.72f + 0.38f * (i % 6)) * glm::vec2{std::cos(a), 0.73f * std::sin(a)};
      if (i % 5 == 0) {
        glint(p, 0.06f + 0.11f * pulse, withAlpha(moonGold, pulse));
      } else {
        batch_.drawCircle(p, 0.013f + 0.024f * pulse, withAlpha(moonGold, 0.24f + 0.58f * pulse), 8);
      }
    }
    drawKoi(fish, heading, {368.0f, 173.0f});
    batch_.flush();
  }

  void drawWaterWorld(wyrm::core::Extent2D extent) {
    batch_.begin(camera_);

    for (std::size_t index = 0; index < lotus_.size(); ++index) {
      const Lotus& leaf = lotus_[index];
      const float breathe = std::sin(simTime_ * 0.62f + static_cast<float>(index)) * 0.035f;
      drawCentered(lotusTexture_, leaf.position, {148.0f, 135.0f},
                   leaf.rotation + breathe, {1.0f, 1.0f, 1.0f, 0.91f});
      batch_.drawCircleOutline(leaf.position, 0.79f, {0.28f, 0.77f, 0.72f, 0.18f}, 0.012f, 40);
    }

    for (std::size_t index = 0; index < lanterns_.size(); ++index) {
      const Lantern& lantern = lanterns_[index];
      if (lantern.lit) {
        const float t = clamp01((simTime_ - lantern.litAt) / 0.82f);
        if (t < 1.0f) {
          batch_.drawCircleOutline(lantern.position, 0.35f + t * 1.2f,
                                   withAlpha(moonGold, 0.70f * (1.0f - t)), 0.03f, 48);
        }
        glint(lantern.position, 0.14f, withAlpha(moonGold, 0.75f));
        continue;
      }
      const float pulse = 0.5f + 0.5f * std::sin(simTime_ * 2.1f + static_cast<float>(index) * 1.2f);
      batch_.drawCircle(lantern.position, 0.82f + pulse * 0.12f,
                        {1.0f, 0.62f, 0.18f, 0.06f + pulse * 0.04f});
      batch_.drawCircleOutline(lantern.position, 0.76f + pulse * 0.1f,
                               {1.0f, 0.79f, 0.38f, 0.29f + pulse * 0.18f}, 0.014f, 44);
      drawCentered(lanternTexture_, lantern.position, {86.0f, 86.0f},
                   pulse * 0.035f, {1.0f, 1.0f, 1.0f, 0.95f});
    }

    for (std::size_t index = 0; index < hazards_.size(); ++index) {
      const Hazard& mine = hazards_[index];
      const float pulse = 0.5f + 0.5f * std::sin(simTime_ * 2.7f + static_cast<float>(index));
      batch_.drawCircle(mine.position, 0.69f + pulse * 0.08f,
                        {0.84f, 0.075f, 0.20f, 0.10f + pulse * 0.035f});
      batch_.drawCircleOutline(mine.position, 0.68f + pulse * 0.08f,
                               {1.0f, 0.15f, 0.26f, 0.48f + pulse * 0.24f}, 0.026f, 36);
      drawCentered(mineTexture_, mine.position, {76.0f, 76.0f},
                   simTime_ * (index % 2 == 0 ? 0.13f : -0.11f), {1.0f, 1.0f, 1.0f, 0.98f});
    }

    drawAimingGuide(extent);
    drawWakeAndSparks();
    drawKoi(koiPosition_, heading_, {120.0f, 56.0f});
    batch_.flush();
  }

  void drawFeedback(wyrm::core::Extent2D extent) {
    if (feedbackTimer_ <= 0.0f) return;
    const float scale = (cjk_ ? 28.0f : 16.0f) * uiScale_ / font_.lineHeight();
    const glm::vec2 size = font_.measureText(feedback_, scale);
    const glm::vec2 fish = camera_.worldToScreen(koiPosition_, extent);
    const float margin = 8.0f * uiScale_;
    const float rise = (72.0f - 12.0f * feedbackTimer_) * uiScale_;
    const float x = std::clamp(fish.x - size.x * 0.5f, margin, std::max(margin, extent.width - size.x - margin));
    const auto clearWater = [&](float y) {
      if (y < 64.0f * uiScale_ || y + size.y > extent.height - kFooterHeight * uiScale_) return false;
      for (const Hazard& mine : hazards_) {
        const glm::vec2 center = camera_.worldToScreen(mine.position, extent);
        const float radius = 0.78f * camera_.zoom;
        if (center.x + radius > x && center.x - radius < x + size.x &&
            center.y + radius > y && center.y - radius < y + size.y) return false;
      }
      return true;
    };
    glm::vec2 label{x, fish.y - rise - size.y};
    if (!clearWater(label.y)) {
      label.y = fish.y + rise;
      if (!clearWater(label.y)) return;
    }
    const float fade = clamp01(feedbackTimer_ * 2.6f);
    batch_.drawText(font_, feedback_, label + glm::vec2{1.0f, 2.0f} * uiScale_, scale, withAlpha(ink, fade));
    batch_.drawText(font_, feedback_, label, scale, withAlpha(paper, fade));
  }

  void drawAimingGuide(wyrm::core::Extent2D extent) {
    if (phase_ != Phase::Playing || strokesUsed_ >= kStrokeLimit || !onPlayfield(lastInput_.mousePosition())) {
      return;
    }
    const glm::vec2 aim = camera_.screenToWorld(lastInput_.mousePosition(), extent);
    const glm::vec2 offset = aim - koiPosition_;
    const float distance = glm::length(offset);
    if (distance < 0.25f) {
      return;
    }
    const glm::vec2 direction = offset / distance;
    const float lineLength = std::min(distance, 5.3f);
    const glm::vec2 end = koiPosition_ + direction * lineLength;
    batch_.drawLine(koiPosition_, end, {0.70f, 0.95f, 0.89f, 0.23f}, 0.012f);
    for (float along = 0.15f; along < lineLength; along += 0.24f) {
      const float alpha = 0.2f + 0.7f * (1.0f - along / std::max(lineLength, 0.01f));
      batch_.drawCircle(koiPosition_ + direction * along, 0.023f,
                        {0.91f, 0.96f, 0.83f, alpha});
    }
    const glm::vec2 side{-direction.y, direction.x};
    batch_.drawTriangle(end + direction * 0.11f, end - direction * 0.12f + side * 0.1f,
                        end - direction * 0.12f - side * 0.1f, {1.0f, 0.79f, 0.40f, 0.82f});
  }

  void drawWakeAndSparks() {
    if (wake_.size() > 1 && phase_ == Phase::Playing) {
      const float speed = clamp01(glm::length(koiVelocity_) * 0.55f);
      for (std::size_t index = 1; index < wake_.size(); ++index) {
        const glm::vec2 from = wake_[index - 1];
        const glm::vec2 to = wake_[index];
        const glm::vec2 dir = safeDirection(to - from);
        const float t = static_cast<float>(index) / static_cast<float>(wake_.size() - 1);
        const float alpha = t * speed;
        batch_.drawLine(from, to, withAlpha(waterMint, alpha * 0.18f), 0.09f + t * 0.23f);
        for (float side : {-1.0f, 1.0f}) {
          const float wave = std::sin(t * 8.0f + roundTime_ * 5.0f + side);
          const glm::vec2 edge = glm::vec2{-dir.y, dir.x} * (0.64f - 0.46f * t + 0.05f * wave) * side;
          batch_.drawLine(from + edge, to + edge, withAlpha(waterMint, alpha * 0.79f), 0.036f);
          if (index % 3 == 0) {
            batch_.drawCircle(from + edge * 1.24f, 0.026f + 0.011f * wave, withAlpha(paper, alpha), 8);
          }
        }
      }
    }
    for (const Spark& spark : sparks_) {
      const float life = clamp01(1.0f - spark.age / spark.lifetime);
      const float size = spark.radius * (0.56f + life * 0.55f);
      batch_.drawCircle(spark.position, size * 2.4f, withAlpha(spark.color, 0.14f * life), 12);
      if (spark.radius > 0.079f) {
        glint(spark.position, size * 2.9f, withAlpha(paper, life));
      } else {
        batch_.drawLine(spark.position - spark.velocity * 0.068f, spark.position,
                        withAlpha(spark.color, life), size);
      }
    }
  }

  void drawCentered(wyrm::render2d::Texture& texture, glm::vec2 center,
                    glm::vec2 pixelSize, float angle, Color tint) {
    const glm::vec2 size = pixelSize / kPixelsPerMeter;
    wyrm::render2d::SpriteDraw sprite;
    sprite.destination = {center.x - size.x * 0.5f, center.y - size.y * 0.5f, size.x, size.y};
    sprite.origin = size * 0.5f;
    sprite.rotationRadians = angle;
    sprite.tint = tint;
    batch_.draw(texture, sprite);
  }

  void drawKoi(glm::vec2 anchor, float angle, glm::vec2 pixelSize) {
    const glm::vec2 size = pixelSize / kPixelsPerMeter;
    // The supplied fish points right. Pivoting at source pixel (160, 64) keeps its head
    // planted while the tail swings through the turn.
    const glm::vec2 origin{(160.0f / 272.0f) * size.x, (64.0f / 128.0f) * size.y};
    wyrm::render2d::SpriteDraw sprite;
    sprite.destination = {anchor.x - origin.x, anchor.y - origin.y, size.x, size.y};
    sprite.origin = origin;
    sprite.rotationRadians = angle;
    const float depth = size.y * 0.15f;
    sprite.destination.y += depth;
    sprite.tint = withAlpha(ink, 0.45f);
    batch_.draw(koiTexture_, sprite);
    sprite.destination.y -= depth;
    sprite.tint = {};
    batch_.draw(koiTexture_, sprite);
  }

  void drawWordmark(Rect box) {
    // Original 夜渡 lettering. Each sample holds the two edges of a brush stroke;
    // keeping it in board units avoids magnifying 24 px atlas glyphs for the title.
    const float unit = box.width / 259.0f;
    const glm::vec2 origin{box.x, box.y};
    const auto stroke = [&](std::initializer_list<glm::vec4> samples) {
      glm::vec2 a = origin + unit * glm::vec2{samples.begin()->x, samples.begin()->y};
      glm::vec2 b = origin + unit * glm::vec2{samples.begin()->z, samples.begin()->w};
      for (auto it = samples.begin() + 1; it != samples.end(); ++it) {
        const glm::vec2 c = origin + unit * glm::vec2{it->x, it->y};
        const glm::vec2 d = origin + unit * glm::vec2{it->z, it->w};
        batch_.drawTriangle(a, b, c, moonGold);
        batch_.drawTriangle(b, c, d, moonGold);
        a = c;
        b = d;
      }
    };
    stroke({{45,0,45,0}, {57,1,51,7}, {65,7,56,17}, {65,13,62,20}, {63,19,63,20}});
    stroke({{6,25,6,25}, {19,26,14,33}, {60,20,61,27}, {99,13,89,24}, {108,15,109,24}, {116,22,113,24}});
    stroke({{36,31,36,31}, {35,37,45,35}, {23,56,45,39}, {11,71,33,54}, {0,82,16,72}, {0,82,0,82}});
    stroke({{24,56,24,56}, {25,65,33,60}, {23,102,32,74}, {25,114,29,110}, {28,118,28,118}});
    stroke({{66,27,66,27}, {65,35,76,31}, {50,59,76,35}, {37,73,60,55}, {37,73,37,73}});
    stroke({{61,48,61,48}, {73,45,68,53}, {94,38,89,47}, {103,44,99,48}});
    stroke({{91,45,100,45}, {80,67,89,65}, {67,84,74,82}, {52,98,55,99}, {33,109,33,109}});
    stroke({{66,55,66,55}, {76,58,73,67}, {79,65,78,68}});
    stroke({{48,63,48,63}, {65,75,61,81}, {84,86,77,94}, {104,94,93,106}, {126,99,104,106}, {127,99,127,99}});

    stroke({{139,9,139,9}, {155,12,147,18}, {160,22,155,27}, {158,26,158,26}});
    stroke({{128,39,128,39}, {145,40,140,49}, {150,49,147,54}, {148,53,148,53}});
    stroke({{127,92,127,92}, {136,91,139,105}, {161,58,145,102}, {161,58,161,58}});
    stroke({{196,0,196,0}, {211,4,204,11}, {213,13,209,18}, {212,17,212,17}});
    stroke({{169,22,169,22}, {184,21,182,28}, {229,13,222,22}, {236,15,241,21}, {244,20,244,20}});
    stroke({{166,19,166,19}, {169,33,180,25}, {165,69,175,60}, {158,96,166,85}, {146,113,154,107}, {146,113,146,113}});
    stroke({{174,42,174,42}, {194,40,180,49}, {235,33,225,41}, {246,39,245,41}});
    stroke({{185,31,185,31}, {189,39,195,33}, {192,61,197,40}, {195,65,197,62}});
    stroke({{218,24,218,24}, {219,31,229,28}, {215,53,228,32}, {214,59,222,57}, {214,59,219,61}});
    stroke({{195,56,195,56}, {217,52,196,62}, {218,58,218,58}});
    stroke({{174,72,174,72}, {188,70,180,78}, {222,63,214,72}, {230,69,227,72}});
    stroke({{218,69,228,69}, {207,84,217,84}, {190,98,204,96}, {170,109,186,106}, {156,115,156,115}});
    stroke({{181,77,181,77}, {206,88,198,94}, {231,96,223,108}, {258,100,235,109}, {259,100,259,100}});

    // Dry tips.
    stroke({{21,35,21,35}, {49,30,33,35}, {65,29,65,29}});
    stroke({{21,79,21,79}, {21,98,22,90}, {23,109,23,109}});
    stroke({{81,95,81,95}, {91,105,91,103}, {95,107,95,107}});
    stroke({{166,44,166,44}, {164,65,166,58}, {162,73,162,73}});
    stroke({{171,111,171,111}, {191,101,184,107}, {195,100,195,100}});
    stroke({{215,105,215,105}, {224,111,225,109}, {234,111,234,111}});

    const glm::vec2 seal = origin + unit * glm::vec2{267.0f, 78.0f};
    batch_.drawRect({seal.x, seal.y, 26.0f * unit, 32.0f * unit}, {0.80f, 0.18f, 0.10f, 1.0f});
    batch_.drawRectOutline({seal.x + 2 * unit, seal.y + 2 * unit, 22 * unit, 28 * unit}, paper, unit);
    const auto mark = cjk_ ? "月" : "M";
    const float scale = (cjk_ ? 24.0f : 16.0f) * unit / font_.lineHeight();
    const glm::vec2 center = seal + unit * glm::vec2{13.0f, 16.0f};
    batch_.drawText(font_, mark, center - font_.measureText(mark, scale) * 0.5f, scale, paper);
  }

  void uiText(std::string_view text, float height, Color color) {
    wyrm::ui::TextStyle style;
    style.size = {Axis::fit(), Axis::fit()};
    style.color = color;
    const float boost = height <= 35.0f ? std::clamp((1.0f - uiScale_) * 0.4f, 0.0f, 0.2f) : 0.0f;
    // The built-in 8x8 font advances a full line height for every ASCII character.
    style.fontSize = height * uiScale_ * (cjk_ ? 1.0f + boost : 0.57f);
    style.align = Align::Center;
    style.wrap = false;
    ui_.text(text, style);
  }

  void uiSlot(std::string_view id, float width, float height) {
    ui_.panel(id, {.size = {Axis::fixed(width * uiScale_), Axis::fixed(height * uiScale_)}});
    ui_.endPanel();
  }

  void lanternRow(float diameter) {
    ui_.panel("lamps", {.direction = wyrm::ui::Direction::Row});
    const auto side = Axis::fixed(diameter * uiScale_);
    for (int i = 0; i < kLanternGoal; ++i) {
      const Color unlit{0.44f, 0.68f, 0.80f, 0.48f};
      ui_.image("lamp-" + std::to_string(i), lanternTexture_, {{side, side}, i < pickups_ ? Color{} : unlit});
    }
    ui_.endPanel();
  }

  void playButton(std::string_view label) {
    wyrm::ui::ButtonStyle button;
    const float width = 268.0f * uiScale_;
    button.size = {Axis::fixed(width), Axis::fixed(60.0f * uiScale_)};
    button.fontSize = std::max(1.0f, std::round((cjk_ ? 31.0f : 16.0f) * uiScale_));
    const float labelWidth = font_.measureText(label, button.fontSize / font_.lineHeight()).x;
    const float pad = std::max(0.0f, (width - labelWidth) * 0.5f - 2.0f);
    button.padding = {pad, 0.0f, pad, 0.0f};
    button.background = moonGold;
    button.hoverBackground = {1.0f, 0.94f, 0.73f, 1.0f};
    button.pressedBackground = {0.88f, 0.65f, 0.31f, 1.0f};
    button.textColor = ink;
    ui_.button("play", label, button);
  }

  void buildUi(const wyrm::core::InputState& input, float dt) {
    const float s = uiScale_;
    const auto extent = device_.extent();
    PanelStyle root;
    root.alignX = Align::Center;
    root.alignY = Align::Center;
    if (phase_ == Phase::Title) root.padding.bottom = 42.0f * s;
    if (phase_ == Phase::Playing) root.padding = {0.0f, 8.0f * s, 0.0f, 6.0f * s};
    ui_.begin(input, {static_cast<float>(extent.width), static_cast<float>(extent.height)}, dt, root);

    PanelStyle center;
    center.alignX = Align::Center;
    center.alignY = Align::Center;
    center.gap = 8.0f * s;
    if (phase_ == Phase::Title) {
      PanelStyle intro = center;
      intro.size = {Axis::grow(), Axis::grow()};
      intro.padding = {0.0f, 76.0f * s, 222.0f * s, 0.0f};
      ui_.panel("intro", intro);
      uiSlot("wordmark", 308.0f, 140.0f);
      ui_.panel("caption", center);
      uiText("M O O N W A K E", 29.0f, moonGold);
      ui_.endPanel();
      uiSlot("lead", 1.0f, 13.0f);
      uiText(cjk_ ? "四次冲刺，点亮五盏河灯" : "Light 5 lamps in 4 dashes", 35.0f, paper);
      uiText(cjk_ ? "借荷叶和池岸反弹，避开红刺" : "Bank off pads. Dodge spikes.", 28.0f, quiet);
      uiSlot("space", 1.0f, 16.0f);
      playButton(cjk_ ? "开始夜渡   Enter" : "Play: Enter");
      ui_.endPanel();
      uiText(cjk_ ? "左键冲刺     ·     WASD / 方向键转向     ·     空格减速一次"
                  : "Click: dash   WASD/arrows: steer   Space: brake once", 27.0f, paper);
    } else if (phase_ == Phase::Playing) {
      PanelStyle strip = center;
      strip.direction = wyrm::ui::Direction::Row;
      strip.background = withAlpha(ink, 0.76f);
      strip.padding = {24.0f * s, 3.0f * s, 24.0f * s, 3.0f * s};
      strip.gap = 15.0f * s;
      ui_.panel("status", strip);
      uiText(cjk_ ? "河灯" : "Lamps", 28.0f, moonGold);
      lanternRow(43.0f);
      uiSlot("divider-a", 10.0f, 10.0f);
      uiText(cjk_ ? "冲刺" : "Dash", 28.0f, paper);
      uiSlot("strokes", 92.0f, 19.0f);
      uiSlot("divider-b", 10.0f, 10.0f);
      uiText(cjk_ ? "转向" : "Steer", 28.0f, quiet);
      uiSlot("steer", 78.0f, 6.0f);
      uiText((cjk_ ? "减速 ×" : "Brake ") + std::to_string(brakeCharges_), 28.0f,
             brakeCharges_ ? waterMint : quiet);
      uiSlot("divider-c", 10.0f, 10.0f);
      PanelStyle score = center;
      score.size.width = Axis::fixed(128.0f * s);
      ui_.panel("score", score);
      uiText((cjk_ ? "SCORE  " : "PTS ") + std::to_string(score_), 26.0f, moonGold);
      ui_.endPanel();
      ui_.endPanel();
      ui_.panel("water", {.size = {Axis::fixed(1.0f), Axis::grow()}});
      ui_.endPanel();
      uiText(cjk_ ? "左键冲刺    ·    WASD / 方向键转向    ·    空格减速    ·    R 重来"
                  : "Click: dash   WASD/arrows: steer   Space: brake   R: retry", 25.0f, quiet);
    } else {
      const bool won = phase_ == Phase::Won;
      ui_.panel("result", center);
      lanternRow(79.0f);
      uiText(feedback_, 74.0f, won ? moonGold : coral);
      ui_.panel("caption", center);
      uiText(won ? "V I C T O R Y" : "D E F E A T", 26.0f, won ? moonGold : coral);
      ui_.endPanel();
      uiSlot("lead", 1.0f, 10.0f);
      uiText((cjk_ ? "得分  " : "Score ") + std::to_string(score_) +
                 (cjk_ ? "     ·     最长连灯  " : "   Best chain ") + std::to_string(bestChain_) +
                 (cjk_ ? "     ·     冲刺  " : "   Dashes ") + std::to_string(strokesUsed_) + " / " +
                 std::to_string(kStrokeLimit), 30.0f, paper);
      uiSlot("space", 1.0f, 17.0f);
      playButton(cjk_ ? "再渡一次   R / Enter" : "Retry R/Enter");
      ui_.endPanel();
    }
    ui_.finish();
    uiLayoutExtent_ = extent;
  }

  void drawOrnaments() {
    const float s = uiScale_;
    if (phase_ == Phase::Playing) {
      const Rect strip = ui_.bounds("status").rect;
      const float y = strip.y + strip.height;
      batch_.drawLine({strip.x, y}, {strip.x + strip.width, y}, withAlpha(moonGold, 0.60f), s);
      for (const char* id : {"divider-a", "divider-b", "divider-c"}) {
        const Rect mark = ui_.bounds(id).rect;
        glint({mark.x + mark.width * 0.5f, mark.y + mark.height * 0.5f}, 7.0f * s, moonGold);
      }
      const Rect charges = ui_.bounds("strokes").rect;
      const float gap = charges.width / kStrokeLimit;
      for (int i = 0; i < kStrokeLimit; ++i) {
        const glm::vec2 base{charges.x + i * gap, charges.y + charges.height};
        const glm::vec2 top = base + glm::vec2{7.0f * s, -charges.height};
        const glm::vec2 edge{11.0f * s, 0.0f};
        const Color fill = i < kStrokeLimit - strokesUsed_ ? paper : withAlpha(quiet, 0.22f);
        batch_.drawTriangle(base, top, top + edge, fill);
        batch_.drawTriangle(base, top + edge, base + edge, fill);
      }
      Rect gauge = ui_.bounds("steer").rect;
      batch_.drawRect(gauge, withAlpha(waterMint, 0.22f));
      gauge.width *= clamp01(trimEnergy_ / 3.0f);
      if (gauge.width > 0.0f) batch_.drawRect(gauge, steering_ ? paper : waterMint);
      return;
    }

    const Color accent = phase_ == Phase::Lost ? coral : moonGold;
    const Rect caption = ui_.bounds("caption").rect;
    const Rect play = ui_.bounds("play").rect;
    const float pad = 4.0f * s;
    batch_.drawRectOutline({play.x + pad, play.y + pad, play.width - 2 * pad, play.height - 2 * pad},
                           withAlpha(ink, 0.64f), s);
    for (float side : {-1.0f, 1.0f}) {
      const glm::vec2 edge{caption.x + caption.width * (0.5f + 0.5f * side), caption.y + caption.height * 0.5f};
      const glm::vec2 step{s * side, 0.0f};
      batch_.drawLine(edge + step * 18.0f, edge + step * 80.0f, withAlpha(accent, 0.72f), s);
      glint(edge + step * 16.0f, 6.0f * s, accent);
      const glm::vec2 center{play.x + play.width * 0.5f, play.y + play.height * 0.5f};
      glint(center + step * 113.0f, 7.0f * s, withAlpha(ink, 0.74f));
    }
  }

  wyrm::graphics::Device& device_;
  wyrm::audio::AudioDevice& audio_;
  wyrm::render2d::Font& font_;
  const bool cjk_ = font_.hasGlyph(U'中');
  wyrm::render2d::SpriteBatch batch_;
  wyrm::render2d::Texture pond_;
  wyrm::render2d::Texture koiTexture_;
  wyrm::render2d::Texture lanternTexture_;
  wyrm::render2d::Texture lotusTexture_;
  wyrm::render2d::Texture mineTexture_;
  wyrm::ui::Context ui_;
  wyrm::physics2d::PhysicsWorld2D world_;
  wyrm::audio::Sound pickup_;
  wyrm::audio::Sound bell_;
  wyrm::audio::Sound dash_;
  wyrm::audio::Sound splash_;
  wyrm::audio::Sound loss_;
  wyrm::audio::Sound victory_;
  wyrm::audio::Music music_;

  wyrm::render2d::Camera2D camera_{};
  Phase phase_ = Phase::Title;
  wyrm::core::Extent2D uiLayoutExtent_{};
  wyrm::core::InputState lastInput_{};
  bool pendingStart_ = false;
  wyrm::physics2d::BodyId koiBody_{};
  wyrm::physics2d::BodyId boundaryBody_{};
  std::vector<Lantern> lanterns_;
  std::vector<Hazard> hazards_;
  std::vector<Lotus> lotus_;
  std::vector<glm::vec2> wake_;
  std::vector<Spark> sparks_;
  glm::vec2 koiPosition_{0.0f};
  glm::vec2 koiVelocity_{0.0f};
  float koiMass_ = 1.0f;
  float heading_ = 0.0f;
  float uiScale_ = 1.0f;
  float simTime_ = 0.0f;
  float roundTime_ = 0.0f;
  float lastPickupTime_ = -100.0f;
  float lastBankTime_ = -100.0f;
  float feedbackTimer_ = 0.0f;
  float trimEnergy_ = 3.0f;
  int pickups_ = 0;
  int strokesUsed_ = 0;
  int brakeCharges_ = 1;
  int chain_ = 0;
  int bestChain_ = 0;
  int score_ = 0;
  int banks_ = 0;
  std::uint32_t sparkSeed_ = 1;
  bool steering_ = false;
  std::string feedback_;
};

}  // namespace demo

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
  return demo::run<demo::Moonwake>(argc, argv, "MOONWAKE / 夜渡");
}
