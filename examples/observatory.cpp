#include "observatory.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <numbers>
#include <utility>

namespace observatory {
namespace {

using glm::mat3;
using glm::vec2;
using glm::vec3;
using wyrm::render3d::MeshData;

constexpr vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
constexpr float tau = 2 * std::numbers::pi_v<float>;

// A local coordinate frame. No non-uniform scales, so the same basis works for normals.
struct Frame {
  vec3 center{};
  mat3 basis{1};

  Frame move(float x, float y, float z) const { return {center + basis * vec3{x, y, z}, basis}; }
  Frame turn(float degrees, vec3 axis = Y) const {
    return {center, basis * mat3(glm::rotate(glm::mat4(1), glm::radians(degrees), axis))};
  }
};

void face(MeshData& mesh, const Frame& f, vec3 a, vec3 b, vec3 c, vec3 d) {
  const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
  const vec3 normal = f.basis * glm::normalize(glm::cross(b - a, c - a));
  auto vertex = [&](vec3 p, vec2 uv) { mesh.vertices.push_back({f.center + f.basis * p, normal, uv}); };
  vertex(a, {0, 0});
  vertex(b, {1, 0});
  vertex(c, {1, 1});
  mesh.indices.insert(mesh.indices.end(), {start, start + 1, start + 2});
  if (c != d) {
    vertex(d, {0, 1});
    mesh.indices.insert(mesh.indices.end(), {start, start + 2, start + 3});
  }
}

// Turn a (radius, height) profile around local Y. Each segment keeps its own
// normal at a crease. Low-sided profiles have flat facets rather than smooth rims.
void lathe(MeshData& mesh, const Frame& f, std::initializer_list<vec2> profile, int sides, float sweep = 360) {
  const float step = glm::radians(sweep) / sides;
  auto radial = [](float a) { return vec3{std::sin(a), 0, std::cos(a)}; };
  for (auto p = profile.begin(); p + 1 != profile.end(); ++p) {
    const auto q = p + 1;
    if (sides < 32) {
      for (int i = 0; i < sides; ++i) {
        const vec3 r = radial(step * i), s = radial(step * (i + 1));
        const vec3 a = p->x * r + p->y * Y, b = p->x * s + p->y * Y;
        const vec3 c = q->x * s + q->y * Y, d = q->x * r + q->y * Y;
        if (p->x == 0) face(mesh, f, a, c, d, d);
        else face(mesh, f, a, b, c, d);
      }
      continue;
    }
    const vec2 slope = glm::normalize(*q - *p);
    for (int i = 0; i <= sides; ++i) {
      const vec3 r = radial(step * i);
      const auto index = static_cast<std::uint32_t>(mesh.vertices.size());
      for (const auto t : {*p, *q}) {
        mesh.vertices.push_back({f.center + f.basis * (t.x * r + t.y * Y),
                                 f.basis * (r * slope.y - Y * slope.x), {i * step * t.x, t.y}});
      }
      if (i < sides) {
        if (p->x > 0) mesh.indices.insert(mesh.indices.end(), {index, index + 2, index + 1});
        if (q->x > 0) mesh.indices.insert(mesh.indices.end(), {index + 1, index + 2, index + 3});
      }
    }
  }
}

void band(MeshData& mesh, const Frame& f, float radius, float width, float thickness, int sides = 96) {
  const float a = radius - width / 2, b = radius + width / 2, h = thickness / 2;
  lathe(mesh, f, {{a, -h}, {b, -h}, {b, h}, {a, h}, {a, -h}}, sides);
}

void disk(MeshData& mesh, const Frame& f, float radius, float height, float bevel, int sides) {
  const float h = height / 2;
  lathe(mesh, f, {{0, -h}, {radius, -h}, {radius, h - bevel}, {radius - bevel, h}, {0, h}}, sides);
}

// A faceted compass needle: sharp on the ends, raised along the spine.
void needle(MeshData& mesh, const Frame& f, float length, float width, float rise) {
  const vec3 tip = Y * rise;
  for (float side : {-1.f, 1.f}) {
    const vec3 a = Z * (side * length / 2), b = X * (side * width / 2);
    face(mesh, f, a, b, tip, tip);
    face(mesh, f, b, -a, tip, tip);
  }
}

void sphere(MeshData& mesh, const Frame& f, float radius, int sides) {
  const int rows = sides / 2;
  for (int j = 0; j <= rows; ++j) {
    const float v = static_cast<float>(j) / rows;
    const float a = (v - .5f) * tau * .5f;
    for (int i = 0; i <= sides; ++i) {
      const float u = static_cast<float>(i) / sides;
      const vec3 n{std::cos(a) * std::sin(tau * u), std::sin(a), std::cos(a) * std::cos(tau * u)};
      const auto k = static_cast<std::uint32_t>(mesh.vertices.size());
      const auto l = k + sides + 1;
      mesh.vertices.push_back({f.center + radius * n, n, {u, v}});
      if (i < sides && j < rows) {
        if (j > 0) mesh.indices.insert(mesh.indices.end(), {k, k + 1, l});
        if (j + 1 < rows) mesh.indices.insert(mesh.indices.end(), {l, k + 1, l + 1});
      }
    }
  }
}

// Batch by finish, not by component: all the brasswork shares one indexed draw.
struct Archive {
  explicit Archive(std::span<const std::string_view> omitted = {}) : omittedComponents(omitted) {}

  bool includes(std::string_view component) const {
    return std::find(omittedComponents.begin(), omittedComponents.end(), component) == omittedComponents.end();
  }

  std::span<const std::string_view> omittedComponents;
  wyrm::Scene scene;

  MeshData& finish(vec3 color, float metal, float rough, vec3 glow = {}) {
    auto mesh = std::make_shared<MeshData>();
    auto material = std::make_shared<wyrm::render3d::Material>();
    material->baseColor = {color, 1};
    material->metallic = metal;
    material->roughness = rough;
    material->emissive = glow;
    scene.objects.push_back({mesh, material, glm::mat4(1)});
    return *mesh;
  }

  // The two alloys retain a little reflected warmth even on the unlit face of a ring.
  MeshData& gold = finish({.94f, .57f, .15f}, .7f, .29f, {.134f, .053f, .006f});
  MeshData& brass = finish({.56f, .24f, .062f}, .72f, .39f, {.041f, .014f, .002f});
  MeshData& enamel = finish({.015f, .11f, .12f}, .48f, .21f);
  MeshData& slate = finish({.063f, .099f, .135f}, .07f, .56f);
  MeshData& basalt = finish({.022f, .037f, .054f}, .1f, .73f);
  MeshData& marble = finish({.275f, .32f, .31f}, 0, .65f);
  MeshData& silk = finish({.225f, .019f, .027f}, .025f, .86f);
  MeshData& sun = finish({1, .8f, .46f}, 0, .84f, {6, 1.3f, .15f});
  MeshData& amber = finish({1, .37f, .06f}, .1f, .3f, {4, 1.05f, .1f});
  MeshData& turquoise = finish({.04f, .65f, .63f}, .25f, .16f, {.025f, .74f, .83f});

  void meridian(const Frame& center) {
    // The meridian is a double-lipped enamel dial with 144 hand divisions.
    const auto dial = center.turn(-23).turn(90, X);
    band(brass, dial, 1.85f, .18f, .133f, 144);
    for (float r : {1.756f, 1.944f}) band(gold, dial, r, .034f, .182f, 144);
    for (float side : {-1.f, 1.f}) {
      const auto rim = dial.turn(side < 0 ? 180 : 0, Z).move(0, .07f, 0);
      band(enamel, rim, 1.85f, .149f, .021f, 144);
      for (int i = 0; i < 144; ++i) {
        const auto tick = rim.turn(2.5f * i).move(0, .011f, 1.85f);
        if (i % 18 == 0) {
          const auto mount = tick.move(0, .012f, 0);
          needle(gold, tick.move(0, -.081f, 0), i % 36 == 0 ? .72f : .46f, .27f, .148f);
          disk(brass, mount.move(0, .05f, 0), .117f, .066f, .015f, 12);
          disk(turquoise, mount.move(0, .084f, 0), .079f, .047f, .022f, 8);
        } else {
          needle(gold, tick, i % 3 == 0 ? .147f : .074f, .023f, .011f);
        }
      }
    }
  }

  void orbits(const Frame& center) {
    // Two different inclinations keep the orbits clear of the luminous core.
    const auto ecliptic = center.turn(32, Z).turn(34, X);
    band(brass, ecliptic, 1.55f, .08f, .186f, 128);
    for (float y : {-.109f, .109f}) band(gold, ecliptic.move(0, y, 0), 1.55f, .105f, .037f, 128);
    for (int i = 0; i < 72; ++i) {
      const auto hour = ecliptic.turn(5.f * i).move(0, 0, 1.591f).turn(90, X);
      needle(gold, hour, .17f, i % 3 == 0 ? .071f : .024f, .012f);
    }
    const auto orbit = center.turn(-36, Z).turn(30, X);
    band(gold, orbit, 1.29f, .055f, .059f, 128);
    band(brass, orbit, 1.17f, .023f, .026f, 128);
    for (int i = 0; i < 8; ++i) {
      const auto satellite = orbit.turn(45.f * i + 22).move(0, 0, 1.23f);
      sphere(i % 2 == 0 ? enamel : gold, satellite, i % 2 == 0 ? .118f : .078f, 16);
      if (i % 2 == 0) band(gold, satellite, .122f, .024f, .043f, 32);
    }

    sphere(sun, center, .52f, 64);
    const auto corona = center.turn(82, X);
    band(amber, corona, .63f, .016f, .015f);
    for (int i = 0; i < 32; ++i) {
      const float length = i % 4 == 0 ? .38f : (i % 2 == 0 ? .20f : .091f);
      needle(amber, corona.turn(11.25f * i).move(0, 0, .69f + length / 2), length, .044f, .025f);
    }
  }

  void shrine(const Frame& f) {
    // Radial paving with recessed joints. A continuous dark slab lies underneath.
    disk(basalt, f.move(0, -.18f, 0), 9.4f, .29f, .05f, 96);
    for (int j = 0; j < 6; ++j) {
      const float radius = 2.42f + j * 1.16f;
      for (int i = 0; i < 36; ++i) {
        const auto stone = f.turn(i * 10.f + (j % 2) * 5.f);
        lathe((i + 2 * j) % 5 == 0 ? basalt : slate, stone,
              {{radius + 1.135f, -.05f}, {radius + 1.135f, 0}, {radius, 0}, {radius, -.05f}}, 3, 9.8f);
      }
    }
    for (float r : {2.94f, 3.04f, 4.27f, 4.56f, 4.66f, 6.91f})
      band(brass, f.move(0, .003f, 0), r, .032f, .011f, 144);
    for (int i = 0; i < 72; ++i) {
      const auto ray = f.turn(i * 5.f);
      needle(gold, ray.move(0, .014f, 4.415f), .235f, i % 2 ? .033f : .085f, .008f);
      if (i % 3 == 0) needle(brass, ray.move(0, .008f, 3.65f), 1.12f, .235f, .018f);
    }

    for (int i = 0; i < 4; ++i) {
      const auto step = f.move(0, .09f + .18f * i, 0).turn(7.5f);
      const float radius = 2.62f - .375f * i;
      disk(i % 2 == 0 ? slate : basalt, step, radius, .184f, .041f, 24);
      band(brass, step.move(0, .023f, 0), radius, .013f, .025f, 24);
      band(gold, step.move(0, .092f, 0), radius - .134f, .029f, .008f, 24);
    }

    // Turned altar, enamel frieze and a bronze pivot under the meridian.
    disk(brass, f.move(0, .771f, 0), 1.14f, .11f, .043f, 24);
    disk(enamel, f.move(0, .97f, 0), .97f, .31f, .015f, 24);
    for (int i = 0; i < 24; ++i) {
      const auto panel = f.turn(i * 15.f + 7.5f).move(0, .963f, .963f).turn(90, X);
      needle(gold, panel, .253f, .13f, .04f);
    }
    band(gold, f.move(0, 1.114f, 0), .99f, .11f, .056f, 24);
    disk(marble, f.move(0, 1.22f, 0), 1.21f, .165f, .056f, 24);
    band(brass, f.move(0, 1.305f, 0), 1.019f, .071f, .014f);
    lathe(brass, f, {{.7f, 1.3f}, {.65f, 1.38f}, {.39f, 1.42f}, {.23f, 1.48f}, {0, 1.48f}}, 24);
    band(gold, f.move(0, 1.41f, 0), .49f, .08f, .033f);
  }

  void lantern(const Frame& f) {
    disk(basalt, f.move(0, .1f, 0), .53f, .21f, .055f, 8);
    disk(brass, f.move(0, .238f, 0), .406f, .071f, .023f, 8);
    lathe(slate, f, {{.365f, .26f}, {.285f, .86f}, {.46f, 1.04f}, {0, 1.04f}}, 8);
    disk(brass, f.move(0, 1.069f, 0), .52f, .09f, .033f, 8);
    band(gold, f.move(0, 1.122f, 0), .38f, .065f, .036f, 8);
    lathe(amber, f, {{0, 1.11f}, {.243f, 1.36f}, {.19f, 1.55f}, {0, 1.88f}}, 8);
    for (int i = 0; i < 8; ++i) {
      const auto prong = f.turn(i * 45.f).move(0, 1.1f, .27f);
      lathe(gold, prong, {{.052f, 0}, {.06f, .22f}, {0, i % 2 == 0 ? .64f : .4f}}, 5);
      const auto inlay = f.turn(i * 45.f + 22.5f).move(0, .56f, .302f).turn(83, X);
      needle(brass, inlay, .51f, .145f, .028f);
      needle(gold, inlay.move(0, .027f, 0), .195f, .071f, .017f);
    }
  }

  void pillar(const Frame& f, float height) {
    disk(basalt, f.move(0, .17f, 0).turn(45), .92f, .35f, .061f, 4);
    disk(slate, f.move(0, .46f, 0), .684f, .25f, .055f, 12);
    disk(brass, f.move(0, .635f, 0), .554f, .115f, .031f, 12);
    lathe(basalt, f, {{.501f, .68f}, {.434f, height - .45f}, {.58f, height - .272f},
                       {.58f, height - .2f}, {0, height - .2f}}, 12);
    for (int i = 0; i < 12; ++i) {
      const auto flute = f.turn(i * 30.f).move(0, .68f, .5f);
      lathe(slate, flute.turn(-1, X), {{.077f, 0}, {.06f, height - 1.11f}, {0, height - 1.11f}}, 6);
    }
    for (float y : {.87f, height - .572f, height - .27f})
      band(brass, f.move(0, y, 0), .524f, .094f, .082f, 12);
    disk(slate, f.move(0, height - .117f, 0).turn(45), .86f, .245f, .037f, 4);
  }

  // A split arch of individual voussoirs opens the skyline behind the sun.
  void arcade(const Frame& plaza) {
    const auto gate = plaza.move(0, 2.58f, -6.65f).turn(90, X);
    for (float side : {-1.f, 1.f}) {
      const auto nearPillar = plaza.move(5.8f * side, 0, -.2f);
      if (includes("arcade")) {
        pillar(plaza.move(side * 5.2f, 0, -6.65f), 2.58f);
        const auto arc = gate.turn(side < 0 ? 180 : 0, Z).turn(90);
        const int blocks = side < 0 ? 6 : 4;
        for (int i = 0; i < blocks; ++i) {
          const auto stone = arc.turn(7.f * i);
          const float width = i % 3 == 0 ? .51f : .46f;
          const float a = 4.77f, b = i % 3 == 0 ? 5.65f : 5.58f;
          lathe(i % 3 == 0 ? basalt : slate, stone, {{a, -width}, {b, -width}, {b, width},
                                                    {a, width}, {a, -width}}, 3, 6.88f);
          const vec3 first{0, -width, a}, second{0, width, a}, third{0, width, b}, last{0, -width, b};
          face(slate, stone, last, third, second, first);
          face(slate, stone.turn(6.88f), first, second, third, last);
          const auto seal = stone.turn(3.5f).move(0, side * (width + .006f), 5.2f);
          needle(brass, seal.turn(side < 0 ? 180 : 0, Z), .49f, .146f, .024f);
        }
        // An exposed brass rib extends past the broken masonry.
        const float end = blocks * 7.f;
        lathe(brass, arc, {{4.85f, .529f}, {4.73f, .529f}, {4.73f, -.529f}, {4.85f, -.529f}}, 24, end + 2.f);
        face(brass, arc.turn(end + 2.f), {0, -.529f, 4.73f}, {0, .529f, 4.73f},
             {0, .529f, 4.85f}, {0, -.529f, 4.85f});
        const float fracture = side < 0 ? 1.6f : 5.2f;
        lathe(basalt, arc.turn(end), {{5.09f, -.38f}, {5.41f, -.38f}, {5.41f, .36f},
                                      {5.09f, .36f}, {5.09f, -.38f}}, 2, fracture);
        face(basalt, arc.turn(end + fracture), {0, -.38f, 5.09f}, {0, .36f, 5.09f},
             {0, .36f, 5.41f}, {0, -.38f, 5.41f});
        pillar(nearPillar, 7.42f);
      }
      if (includes("dressing")) banner(nearPillar.move(-1.13f * side, 5.7f, .19f));
      if (includes("arcade")) pillar(plaza.move(7.24f * side, 0, -3.33f), side > 0 ? 4.81f : 3.09f);
    }
  }

  void banner(const Frame& f) {
    // Shallow folds and an uneven, wind-frayed hem below the sun brooch.
    auto edge = [](int i, bool hem) {
      const float x = (i - 16) * .034f;
      const float z = std::sin(18 * x) * .037f;
      const float y = -3.62f + 1.44f * std::abs(x) + (i % 7 == 0 ? .18f : 0);
      return vec3{x, hem ? y : 0, z};
    };
    disk(brass, f.turn(90, Z), .049f, 2.21f, .01f, 12);
    for (int i = 0; i < 32; ++i) {
      face(i == 1 || i == 30 ? brass : silk, f, edge(i, false), edge(i, true), edge(i + 1, true), edge(i + 1, false));
    }
    for (float side : {-1.f, 1.f}) {
      sphere(brass, f.move(side * 1.08f, 0, 0), .087f, 12);
    }
    const auto crest = f.move(0, -1.61f, .046f).turn(90, X);
    band(gold, crest, .281f, .034f, .008f, 36);
    needle(brass, crest, 2.46f, .132f, .021f);
    needle(gold, crest.move(0, .018f, 0).turn(90), .92f, .095f, .022f);
    disk(gold, crest.move(0, .04f, 0), .11f, .022f, .009f, 12);
    sphere(brass, f.move(0, -3.59f, 0), .062f, 12);
  }

  void horizon(const Frame& plaza) {
    // Two ranges form an irregular silhouette around the observatory.
    for (float radius : {24.f, 38.f}) {
      auto peak = [radius](float angle) {
        const float a = glm::radians(angle);
        const float y = -2.64f + .83f * std::sin(7 * a + radius) + 1.26f * std::sin(13 * a + radius) +
                        .53f * std::sin(71 * a) + .41f * std::cos(121 * a);
        return vec3{radius * std::sin(a), y, radius * std::cos(a)};
      };
      for (int i = 0; i < 360; ++i) {
        const vec3 a = peak(i), b = peak(i + 1);
        face(basalt, plaza, a, b, b - 16.f * Y, a - 16.f * Y);
      }
    }
    if (includes("arcade")) watchtowers(plaza);
  }

  void watchtower(const Frame& plaza, float side, int i) {
    const float height = .5f + std::sin(i * 7.23f + side) * 1.24f;
    const auto tower = plaza.move(side * (6.19f + 2.63f * i), height, -17 - i % 2 * 4);
    lathe(basalt, tower, {{.73f, -14}, {.62f, 0}, {.82f, .18f}, {.82f, .38f}, {.51f, .38f},
                           {.51f, 1.05f}, {.63f, 1.05f}, {.21f, 1.86f}, {0, 2.61f}}, 8);
    for (int j = 0; j < 8; ++j) {
      const auto window = tower.turn(j * 45.f + 22.5f).move(0, .742f, .475f);
      face(amber, window, {-.041f, -.218f, 0}, {.041f, -.218f, 0}, {.041f, .218f, 0}, {-.041f, .218f, 0});
    }
  }

  void watchtowers(const Frame& plaza) {
    for (float side : {-1.f, 1.f}) {
      for (int i = 0; i < 4; ++i) {
        watchtower(plaza, side, i);
      }
    }
  }

  void sparks(const Frame& f, int count, float radius) {
    // Spiral the sparks slightly as they rise from the lanterns.
    for (int i = 0; i < count; ++i) {
      const float t = static_cast<float>(i) / count;
      const auto ember = f.turn(137.51f * i).move(0, 2.8f * t, radius * (.18f + t));
      const float r = .006f + .009f * (1 - t);
      lathe(i % 4 ? amber : sun, ember, {{0, -r}, {r, 0}, {0, 1.55f * r}}, 4);
    }
  }
};

}  // namespace

wyrm::Scene makeScene(std::span<const std::string_view> omittedComponents) {
  Archive archive(omittedComponents);
  auto& scene = archive.scene;
  scene.camera.position = {3, 4.55f, 11};
  scene.camera.target = {0, 2.64f, 0};
  scene.camera.verticalFovRadians = glm::radians(34.f);
  const auto plaza = Frame{}.turn(15);
  const auto center = plaza.move(0, 3.4f, 0);
  if (archive.includes("meridian")) archive.meridian(center);
  if (archive.includes("orbits")) archive.orbits(center);
  if (archive.includes("shrine")) archive.shrine(plaza);
  archive.arcade(plaza);
  archive.horizon(plaza);
  archive.sparks(plaza.move(0, 1.49f, 0), 87, 2.24f);
  scene.sky.zenithColor = {.001f, .002f, .016f};
  scene.sky.horizonColor = {.01f, .058f, .109f};
  scene.sky.fogColor = {.005f, .052f, .082f};
  scene.sky.starDensity = .013f;
  scene.sky.fogDensity = .018f;

  auto& light = scene.lighting;
  light.ambientColor = {.096f, .175f, .24f};
  light.directional.direction = {.7f, -.86f, .37f};
  light.directional.color = {.68f, .85f, 1};
  light.directional.intensity = 3.9f;
  light.pointLights[0] = {center.center, {1, .49f, .13f}, 55, 8, .8f};
  // A close, slightly off-axis fill fades across the curved photosphere,
  // taking its emissive amber limb to a creamy core without hard bands.
  light.pointLights[1] = {{.27f, 3.69f, 1.68f}, {1, .79f, .46f}, 58, 8};
  light.pointLightCount = 2;
  for (float side : {-1.f, 1.f}) {
    const auto stand = plaza.move(3.56f * side, 0, 1.44f);
    if (archive.includes("dressing")) archive.lantern(stand);
    archive.sparks(stand.move(0, 1.72f + side * .08f, 0), 29, .68f);
    light.pointLights[light.pointLightCount++] = {stand.move(0, 1.51f, 0).center, {1, .34f, .073f}, 71, 4.3f, .3f};
  }
  scene.objects.erase(
      std::remove_if(scene.objects.begin(), scene.objects.end(),
                     [](const auto& object) { return !object.mesh || object.mesh->indices.empty(); }),
      scene.objects.end());
  return std::move(scene);
}

}  // namespace observatory
