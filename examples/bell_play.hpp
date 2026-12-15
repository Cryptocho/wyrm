#pragma once

#include <glm/glm.hpp>

#include <array>
#include <vector>

namespace bell {

struct Echo final {
  glm::vec3 center{0.0f};
  float radius = 0.0f;
};

enum class Phase { Title, Playing, Won, Lost };

struct State final {
  Phase phase = Phase::Title;
  glm::vec3 hero{0.0f, 0.0f, 7.0f};
  float facing = 0.0f;
  float runTime = 0.0f;
  float speed = 0.0f;
  float elapsed = 0.0f;
  float remaining = 32.0f;
  int health = 3;
  float dashCooldown = 0.0f;
  float dashTimer = 0.0f;
  float invulnerability = 0.0f;
  float hitFlash = 0.0f;
  std::array<glm::vec3, 3> bells{{{-7.0f, 0.0f, -3.0f},
                                  {0.0f, 0.0f, -7.0f},
                                  {7.0f, 0.0f, -3.0f}}};
  std::array<bool, 3> rung{};
  glm::vec3 gate{0.0f, 0.0f, -12.5f};
  std::vector<Echo> echoes;
  bool debug = false;
  glm::vec3 aim{0.0f};
};

}  // namespace bell
