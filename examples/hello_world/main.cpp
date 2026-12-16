#include <wyrm/core/input.hpp>
#include <wyrm/platform/desktop.hpp>
#include <wyrm/render2d.hpp>

int main() {
  using wyrm::core::Key;
  wyrm::platform::Desktop desktop({.window = {.extent = {800, 480}, .title = "Wyrm — Hello World"}});
  wyrm::core::InputState input;
  wyrm::render2d::SpriteBatch sprites(desktop.device());
  float x = 380.0f;
  float y = 220.0f;

  while (desktop.nextFrame(input)) {
    if (input.keyPressed(Key::Escape)) break;
    const float step = 240.0f * desktop.deltaSeconds();
    if (input.keyDown(Key::W)) y -= step;
    if (input.keyDown(Key::S)) y += step;
    if (input.keyDown(Key::A)) x -= step;
    if (input.keyDown(Key::D)) x += step;

    desktop.device().clear({18, 24, 40, 255});
    sprites.begin();
    sprites.drawRect({x, y, 40.0f, 40.0f}, {0.25f, 0.78f, 1.0f, 1.0f});
    sprites.flush();
    desktop.present();
  }
}
