#include <wyrm/render3d.hpp>

#include <glm/gtc/constants.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace wyrm::render3d::primitives {
namespace {

[[nodiscard]] bool finite(float value) noexcept { return std::isfinite(value); }

void requirePositive(float value, const char* label) {
  if (!finite(value) || value <= 0.0f) {
    throw std::invalid_argument(std::string(label) + " must be finite and positive");
  }
}

void requireSize(glm::vec2 size, const char* label) {
  requirePositive(size.x, label);
  requirePositive(size.y, label);
}

void requireSize(glm::vec3 size, const char* label) {
  requirePositive(size.x, label);
  requirePositive(size.y, label);
  requirePositive(size.z, label);
}

void requireVertexCount(std::uint64_t count) {
  if (count == 0 || count > std::numeric_limits<std::uint32_t>::max()) {
    throw std::invalid_argument("primitive resolution produces too many vertices");
  }
}

[[nodiscard]] Vertex vertex(glm::vec3 position, glm::vec3 normal, glm::vec2 uv,
                            glm::vec4 tangent) {
  return Vertex{position, normal, uv, tangent, glm::uvec4(0), glm::vec4(0.0f)};
}

struct Face final {
  glm::vec3 normal;
  glm::vec3 tangent;
};

}  // namespace

MeshData box(glm::vec3 size) {
  requireSize(size, "box size");
  const glm::vec3 half = size * 0.5f;
  const std::array<Face, 6> faces{{
      {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
      {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
      {{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
      {{0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
      {{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}},
      {{0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}},
  }};

  MeshData mesh;
  mesh.vertices.reserve(24);
  mesh.indices.reserve(36);
  constexpr std::array<glm::vec2, 4> uvs{{
      {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
  }};
  for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
    const Face& face = faces[faceIndex];
    const glm::vec3 center = face.normal * half;
    const glm::vec3 bitangent = glm::cross(face.normal, face.tangent);
    const glm::vec3 absTangent = glm::abs(face.tangent);
    const glm::vec3 absBitangent = glm::abs(bitangent);
    const float tangentHalf = glm::dot(absTangent, half);
    const float bitangentHalf = glm::dot(absBitangent, half);
    const std::array<glm::vec3, 4> corners{{
        center - face.tangent * tangentHalf - bitangent * bitangentHalf,
        center + face.tangent * tangentHalf - bitangent * bitangentHalf,
        center + face.tangent * tangentHalf + bitangent * bitangentHalf,
        center - face.tangent * tangentHalf + bitangent * bitangentHalf,
    }};
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::size_t i = 0; i < corners.size(); ++i) {
      mesh.vertices.push_back(vertex(corners[i], face.normal, uvs[i], glm::vec4(face.tangent, 1.0f)));
    }
    mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
  }
  return mesh;
}

MeshData sphere(float radius, std::uint32_t segments, std::uint32_t rings) {
  requirePositive(radius, "sphere radius");
  if (segments < 3 || rings < 2) {
    throw std::invalid_argument("sphere requires at least 3 segments and 2 rings");
  }
  const std::uint64_t columns = static_cast<std::uint64_t>(segments) + 1;
  const std::uint64_t rows = static_cast<std::uint64_t>(rings) + 1;
  const std::uint64_t vertexCount = columns * rows;
  requireVertexCount(vertexCount);

  MeshData mesh;
  mesh.vertices.reserve(static_cast<std::size_t>(vertexCount));
  mesh.indices.reserve(static_cast<std::size_t>(segments) * rings * 6);
  for (std::uint32_t row = 0; row <= rings; ++row) {
    const float v = static_cast<float>(row) / static_cast<float>(rings);
    const float phi = glm::pi<float>() * v;
    const float sinPhi = std::sin(phi);
    const float cosPhi = std::cos(phi);
    for (std::uint32_t column = 0; column <= segments; ++column) {
      const float u = static_cast<float>(column) / static_cast<float>(segments);
      const float theta = glm::two_pi<float>() * u;
      const float cosTheta = std::cos(theta);
      const float sinTheta = std::sin(theta);
      const glm::vec3 normal{sinPhi * cosTheta, cosPhi, sinPhi * sinTheta};
      const glm::vec3 tangent{-sinTheta, 0.0f, cosTheta};
      mesh.vertices.push_back(vertex(normal * radius, normal, {u, v}, glm::vec4(tangent, 1.0f)));
    }
  }

  const auto index = [segments](std::uint32_t row, std::uint32_t column) {
    return row * (segments + 1) + column;
  };
  for (std::uint32_t row = 0; row < rings; ++row) {
    for (std::uint32_t column = 0; column < segments; ++column) {
      const std::uint32_t a = index(row, column);
      const std::uint32_t b = index(row, column + 1);
      const std::uint32_t c = index(row + 1, column + 1);
      const std::uint32_t d = index(row + 1, column);
      mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
    }
  }
  return mesh;
}

MeshData plane(glm::vec2 size, std::uint32_t subdivisions) {
  requireSize(size, "plane size");
  if (subdivisions == 0) {
    throw std::invalid_argument("plane subdivisions must be positive");
  }
  const std::uint64_t side = static_cast<std::uint64_t>(subdivisions) + 1;
  requireVertexCount(side * side);

  MeshData mesh;
  mesh.vertices.reserve(static_cast<std::size_t>(side * side));
  mesh.indices.reserve(static_cast<std::size_t>(subdivisions) * subdivisions * 6);
  for (std::uint32_t row = 0; row <= subdivisions; ++row) {
    const float v = static_cast<float>(row) / static_cast<float>(subdivisions);
    const float z = (v - 0.5f) * size.y;
    for (std::uint32_t column = 0; column <= subdivisions; ++column) {
      const float u = static_cast<float>(column) / static_cast<float>(subdivisions);
      const float x = (u - 0.5f) * size.x;
      mesh.vertices.push_back(vertex({x, 0.0f, z}, {0.0f, 1.0f, 0.0f}, {u, v},
                                     {1.0f, 0.0f, 0.0f, -1.0f}));
    }
  }

  const auto index = [subdivisions](std::uint32_t row, std::uint32_t column) {
    return row * (subdivisions + 1) + column;
  };
  for (std::uint32_t row = 0; row < subdivisions; ++row) {
    for (std::uint32_t column = 0; column < subdivisions; ++column) {
      const std::uint32_t a = index(row, column);
      const std::uint32_t b = index(row + 1, column);
      const std::uint32_t c = index(row + 1, column + 1);
      const std::uint32_t d = index(row, column + 1);
      mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
    }
  }
  return mesh;
}

MeshData cylinder(float radius, float height, std::uint32_t segments) {
  requirePositive(radius, "cylinder radius");
  requirePositive(height, "cylinder height");
  if (segments < 3) {
    throw std::invalid_argument("cylinder requires at least 3 segments");
  }
  const std::uint64_t vertexCount = 2ull * (static_cast<std::uint64_t>(segments) + 1) +
                                    2ull * (static_cast<std::uint64_t>(segments) + 2);
  requireVertexCount(vertexCount);

  MeshData mesh;
  mesh.vertices.reserve(static_cast<std::size_t>(vertexCount));
  mesh.indices.reserve(static_cast<std::size_t>(segments) * 12);
  const float halfHeight = height * 0.5f;
  for (std::uint32_t row = 0; row < 2; ++row) {
    const float v = static_cast<float>(row);
    const float y = row == 0 ? -halfHeight : halfHeight;
    for (std::uint32_t segment = 0; segment <= segments; ++segment) {
      const float u = static_cast<float>(segment) / static_cast<float>(segments);
      const float theta = glm::two_pi<float>() * u;
      const float c = std::cos(theta);
      const float s = std::sin(theta);
      const glm::vec3 normal{c, 0.0f, s};
      const glm::vec3 tangent{-s, 0.0f, c};
      mesh.vertices.push_back(vertex({radius * c, y, radius * s}, normal, {u, v},
                                     glm::vec4(tangent, -1.0f)));
    }
  }
  const std::uint32_t ringSize = segments + 1;
  for (std::uint32_t segment = 0; segment < segments; ++segment) {
    const std::uint32_t bottom = segment;
    const std::uint32_t top = ringSize + segment;
    mesh.indices.insert(mesh.indices.end(), {bottom, top, top + 1, bottom, top + 1, bottom + 1});
  }

  const auto addCap = [&](bool top) {
    const glm::vec3 normal = top ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, -1.0f, 0.0f);
    const float y = top ? halfHeight : -halfHeight;
    const float tangentSign = top ? -1.0f : 1.0f;
    const std::uint32_t center = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(vertex({0.0f, y, 0.0f}, normal, {0.5f, 0.5f},
                                   {1.0f, 0.0f, 0.0f, tangentSign}));
    const std::uint32_t ring = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::uint32_t segment = 0; segment <= segments; ++segment) {
      const float u = static_cast<float>(segment) / static_cast<float>(segments);
      const float theta = glm::two_pi<float>() * u;
      const float x = std::cos(theta);
      const float z = std::sin(theta);
      mesh.vertices.push_back(vertex({radius * x, y, radius * z}, normal,
                                     {0.5f + 0.5f * x, 0.5f + 0.5f * z},
                                     {1.0f, 0.0f, 0.0f, tangentSign}));
    }
    for (std::uint32_t segment = 0; segment < segments; ++segment) {
      if (top) {
        mesh.indices.insert(mesh.indices.end(), {center, ring + segment + 1, ring + segment});
      } else {
        mesh.indices.insert(mesh.indices.end(), {center, ring + segment, ring + segment + 1});
      }
    }
  };
  addCap(true);
  addCap(false);
  return mesh;
}

}  // namespace wyrm::render3d::primitives
