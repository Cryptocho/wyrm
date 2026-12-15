#include <wyrm/render3d.hpp>
#include <wyrm/render3d/primitives.hpp>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

bool near(float a, float b, float tolerance = 1.0e-4f) {
  return std::abs(a - b) <= tolerance;
}

void checkMesh(const wyrm::render3d::MeshData& mesh, const std::string& name) {
  using namespace wyrm::render3d;
  require(!mesh.vertices.empty(), name + " has vertices");
  require(!mesh.indices.empty() && mesh.indices.size() % 3 == 0, name + " has triangles");
  for (const Vertex& vertex : mesh.vertices) {
    require(std::abs(glm::length(vertex.normal) - 1.0f) < 1.0e-4f, name + " unit normal");
    const glm::vec3 tangent(vertex.tangent);
    require(std::abs(glm::length(tangent) - 1.0f) < 1.0e-4f, name + " unit tangent");
    require(std::abs(glm::dot(vertex.normal, tangent)) < 1.0e-4f, name + " orthogonal tangent");
    require(near(std::abs(vertex.tangent.w), 1.0f), name + " tangent handedness");
    require(std::isfinite(vertex.texCoord.x) && std::isfinite(vertex.texCoord.y), name + " finite UV");
    require(vertex.texCoord.x >= -1.0e-5f && vertex.texCoord.x <= 1.00001f &&
                vertex.texCoord.y >= -1.0e-5f && vertex.texCoord.y <= 1.00001f,
            name + " normalized UV range");
  }
  for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
    const std::uint32_t ia = mesh.indices[i];
    const std::uint32_t ib = mesh.indices[i + 1];
    const std::uint32_t ic = mesh.indices[i + 2];
    require(ia < mesh.vertices.size() && ib < mesh.vertices.size() && ic < mesh.vertices.size(),
            name + " index bounds");
    const glm::vec3 a = mesh.vertices[ia].position;
    const glm::vec3 b = mesh.vertices[ib].position;
    const glm::vec3 c = mesh.vertices[ic].position;
    const glm::vec3 face = glm::cross(b - a, c - a);
    if (glm::dot(face, face) < 1.0e-10f) {
      continue;  // Pole triangles on a UV sphere intentionally collapse to points.
    }
    const glm::vec3 averageNormal = mesh.vertices[ia].normal + mesh.vertices[ib].normal +
                                    mesh.vertices[ic].normal;
    require(glm::dot(face, averageNormal) > 0.0f, name + " outward CCW winding");

    const glm::vec2 uv1 = mesh.vertices[ib].texCoord - mesh.vertices[ia].texCoord;
    const glm::vec2 uv2 = mesh.vertices[ic].texCoord - mesh.vertices[ia].texCoord;
    const float uvDeterminant = uv1.x * uv2.y - uv1.y * uv2.x;
    if (std::abs(uvDeterminant) > 1.0e-7f) {
      const glm::vec3 tangent = glm::normalize(((b - a) * uv2.y - (c - a) * uv1.y) /
                                               uvDeterminant);
      const glm::vec3 bitangent = glm::normalize(((c - a) * uv1.x - (b - a) * uv2.x) /
                                                 uvDeterminant);
      for (const std::uint32_t vertexIndex : {ia, ib, ic}) {
        const Vertex& vertex = mesh.vertices[vertexIndex];
        if (std::abs(vertex.normal.y) > 0.999f && name == "sphere") {
          continue;
        }
        const glm::vec3 vertexTangent(vertex.tangent);
        require(glm::dot(tangent, vertexTangent) > 0.75f, name + " tangent follows U");
        require(glm::dot(glm::cross(vertex.normal, vertexTangent), bitangent) *
                    vertex.tangent.w > 0.0f,
                name + " tangent handedness follows UV basis");
      }
    }
  }
}

template <typename Function>
void checkThrows(Function&& function, const std::string& description) {
  bool threw = false;
  try {
    function();
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  require(threw, description + " rejects invalid input");
}

void testPrimitiveMeshes() {
  using namespace wyrm::render3d::primitives;
  const auto cube = box({2.0f, 4.0f, 6.0f});
  checkMesh(cube, "box");
  require(cube.vertices.size() == 24 && cube.indices.size() == 36, "box has hard-edged face vertices");
  require(near(cube.vertices[0].position.x, 1.0f), "box +X face extent");
  require(near(cube.vertices[0].position.y, -2.0f), "box face vertical extent");
  require(near(cube.vertices[0].position.z, 3.0f), "box face depth extent");

  const auto ball = sphere(2.5f, 12, 8);
  checkMesh(ball, "sphere");
  require(ball.vertices.size() == 13u * 9u, "sphere vertex boundary count");
  require(ball.indices.size() == 12u * 8u * 6u, "sphere index boundary count");
  require(near(glm::length(ball.vertices[4 * 13 + 0].position), 2.5f), "sphere radius boundary");

  const auto floor = plane({8.0f, 6.0f}, 3);
  checkMesh(floor, "plane");
  require(floor.vertices.size() == 16 && floor.indices.size() == 54, "plane subdivision boundaries");
  require(near(floor.vertices.front().position.x, -4.0f) &&
              near(floor.vertices.front().position.z, -3.0f),
          "plane lower UV boundary maps to size boundary");
  require(floor.vertices.front().texCoord == glm::vec2(0.0f), "plane UV origin");
  require(floor.vertices.back().texCoord == glm::vec2(1.0f), "plane UV end");

  const auto tube = cylinder(1.5f, 4.0f, 9);
  checkMesh(tube, "cylinder");
  require(tube.indices.size() == 9u * 12u, "cylinder side and cap triangles");
  require(near(tube.vertices[0].position.y, -2.0f) &&
              near(tube.vertices[9 + 1].position.y, 2.0f),
          "cylinder bottom and top boundaries");

  checkThrows([] { (void)box({1.0f, 0.0f, 1.0f}); }, "box dimensions");
  checkThrows([] { (void)sphere(1.0f, 2, 8); }, "sphere segments");
  checkThrows([] { (void)sphere(1.0f, 8, 1); }, "sphere rings");
  checkThrows([] { (void)plane({1.0f, 1.0f}, 0); }, "plane subdivisions");
  checkThrows([] { (void)cylinder(1.0f, 1.0f, 2); }, "cylinder segments");
  checkThrows([] { (void)cylinder(0.0f, 1.0f, 8); }, "cylinder radius");
}

void testCameraRays() {
  using namespace wyrm;
  render3d::Camera camera;
  const core::Extent2D viewport{200, 100};
  const core::Ray center = camera.screenPointToRay({100.0f, 50.0f}, viewport);
  const glm::vec3 forward = glm::normalize(camera.target - camera.position);
  require(glm::length(center.origin - camera.position) < 1.0e-6f, "ray begins at camera");
  require(glm::length(center.direction - forward) < 1.0e-4f, "viewport center ray follows camera forward");
  require(near(glm::length(center.direction), 1.0f), "camera ray direction is normalized");

  const glm::vec3 right = glm::normalize(glm::cross(forward, camera.up));
  const core::Ray rightEdge = camera.screenPointToRay({200.0f, 50.0f}, viewport);
  const core::Ray leftEdge = camera.screenPointToRay({0.0f, 50.0f}, viewport);
  require(glm::dot(rightEdge.direction, right) > 0.0f, "right viewport boundary points right");
  require(glm::dot(leftEdge.direction, right) < 0.0f, "left viewport boundary points left");
  const core::Ray top = camera.screenPointToRay({100.0f, 0.0f}, viewport);
  const core::Ray bottom = camera.screenPointToRay({100.0f, 100.0f}, viewport);
  const glm::vec3 cameraUp = glm::normalize(camera.up - forward * glm::dot(camera.up, forward));
  require(glm::dot(top.direction, cameraUp) > 0.0f, "top-left-origin pixels point upward");
  require(glm::dot(bottom.direction, cameraUp) < 0.0f, "bottom viewport boundary points downward");
  require(glm::length(camera.screenPointToRay({0.0f, 0.0f}, viewport).direction) > 0.999f,
          "viewport corner boundary produces finite ray");
  checkThrows([&] { (void)camera.screenPointToRay({0.0f, 0.0f}, {}); }, "empty camera viewport");
  checkThrows([&] {
    (void)camera.screenPointToRay({std::numeric_limits<float>::infinity(), 2.0f}, viewport);
  }, "non-finite camera pixel");
}

void testDebugDrawHelpers() {
  using namespace wyrm;
  render3d::DebugDraw3D lines;
  lines.addLine({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f},
                render3d::DebugLineDepth::Overlay);
  require(lines.lines.size() == 1 && lines.lines[0].depth == render3d::DebugLineDepth::Overlay,
          "debug line stores overlay depth mode");
  lines.addWireBox({{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}});
  require(lines.lines.size() == 13, "wire box contributes twelve edges");
  lines.clear();
  lines.addWireSphere({0.0f, 0.0f, 0.0f}, 2.0f, glm::vec4(1.0f), 8);
  require(lines.lines.size() == 24, "wire sphere contributes three great circles");
  lines.clear();
  lines.addAxes(glm::mat4(1.0f), 2.0f);
  require(lines.lines.size() == 3, "axes contribute three colored lines");
  lines.clear();
  lines.addGrid({0.0f, 2.0f, 0.0f}, 2.0f, 1.0f);
  require(lines.lines.size() == 10, "grid includes centered orthogonal line families");
  lines.clear();
  require(lines.lines.empty(), "debug draw clear empties lines");
  checkThrows([&] { lines.addWireSphere({}, 1.0f, glm::vec4(1.0f), 2); }, "wire sphere resolution");
  checkThrows([&] { lines.addGrid({}, 1.0f, 0.0f); }, "debug grid spacing");
}

void testPublicAggregates() {
  using namespace wyrm::render3d;
  const MaterialDesc translucent{.baseColor = {0.8f, 0.9f, 1.0f, 0.5f},
                                 .alphaMode = AlphaMode::Blend};
  const SceneObject object{MeshHandle{}, MaterialHandle{}, glm::mat4(1.0f)};
  const wyrm::Scene scene{.objects = {object}};
  require(translucent.alphaMode == AlphaMode::Blend && near(translucent.alphaCutoff, 0.5f) &&
              !translucent.baseColorTexture,
          "MaterialDesc supports partial designated initialization with PBR defaults");
  require(scene.objects.size() == 1 && scene.objects[0].joints.empty(),
          "short SceneObject aggregate initialization keeps joint palette empty");
}

}  // namespace

int main() {
  try {
    testPrimitiveMeshes();
    testCameraRays();
    testDebugDrawHelpers();
    testPublicAggregates();
  } catch (const std::exception& error) {
    std::cerr << "render3d primitive test failed: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
