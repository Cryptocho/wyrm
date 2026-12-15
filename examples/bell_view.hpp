#pragma once

#include "bell_play.hpp"

#include <wyrm/assets.hpp>
#include <wyrm/render2d.hpp>
#include <wyrm/ui.hpp>

#include <filesystem>

namespace bell {

class View final {
 public:
  View(wyrm::graphics::Device& device, const std::filesystem::path& dataDir,
       wyrm::render2d::Font& font);

  [[nodiscard]] const wyrm::render3d::Camera& camera() const { return camera_; }
  void update(const State& state, const wyrm::core::InputState& input, float dt);
  [[nodiscard]] bool clicked() const { return clicked_; }
  void draw(const State& state);

 private:
  void buildCourt(const std::filesystem::path& directory);
  void actors(const State& state);
  void layout(const State& state, const wyrm::core::InputState& input, float dt);
  void overlay(const State& state);

  wyrm::graphics::Device& device_;
  wyrm::render3d::Renderer renderer_;
  wyrm::render3d::Camera camera_;
  wyrm::Scene scene_;
  wyrm::assets::UploadedModel runner_;
  std::vector<wyrm::render3d::SceneObject> bell_;
  std::size_t fixedObjects_ = 0;
  std::size_t bellLight_ = 0;
  wyrm::render3d::MeshHandle hoop_, band_, wake_, disc_, petal_, sparks_;
  wyrm::render3d::MaterialHandle amber_, mint_, warning_, crimson_, shadow_, haze_, blossom_;
  float clock_ = 0.0f;
  float stride_ = 0.0f;

  wyrm::render2d::Font& font_;
  wyrm::render2d::SpriteBatch batch_;
  wyrm::render2d::Texture wash_;
  wyrm::ui::Context ui_;
  bool chinese_;
  bool clicked_ = false;
  Phase layoutPhase_ = Phase::Title;
  glm::vec2 viewport_{};
  float scale_ = 1.0f;
};

}  // namespace bell
