#include <wyrm/assets.hpp>

#include <fastgltf/parser.hpp>
#include <fastgltf/tools.hpp>
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#define WYRM_ASSETS_UNDEFINE_GLM_EXPERIMENTAL
#endif
#include <glm/gtx/matrix_decompose.hpp>
#ifdef WYRM_ASSETS_UNDEFINE_GLM_EXPERIMENTAL
#undef GLM_ENABLE_EXPERIMENTAL
#undef WYRM_ASSETS_UNDEFINE_GLM_EXPERIMENTAL
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace wyrm::assets {
namespace {

using ByteSpan = std::span<const std::byte>;
constexpr std::uint32_t kGlbMagic = 0x46546C67u;
constexpr std::uint32_t kJsonChunk = 0x4E4F534Au;
constexpr std::uint32_t kMaxResourceIndex = std::numeric_limits<std::uint32_t>::max() - 1u;

[[noreturn]] void fail(const std::filesystem::path& path, std::string_view stage,
                       std::string message, std::string_view node = {}) {
  std::ostringstream out;
  out << path.generic_string() << ": " << stage;
  if (!node.empty()) out << " (node " << node << ')';
  out << ": " << message;
  throw AssetLoadError(out.str());
}

std::string nodeLabel(const fastgltf::Node& node, std::size_t index) {
  if (!node.name.empty()) return node.name;
  return "node[" + std::to_string(index) + "]";
}

std::uint32_t readU32LE(ByteSpan bytes, std::size_t offset) {
  if (offset > bytes.size() || bytes.size() - offset < 4) return 0;
  return std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset])) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8u) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 2])) << 16u) |
         (std::uint32_t(std::to_integer<std::uint8_t>(bytes[offset + 3])) << 24u);
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input) fail(path, "open", "could not open GLB file");
  const auto end = input.tellg();
  if (end < 0) fail(path, "read", "could not determine GLB file size");
  const auto unsignedSize = static_cast<std::uintmax_t>(end);
  if (unsignedSize < 20) fail(path, "read", "file is too small to be a GLB 2.0 container");
  if (unsignedSize > std::numeric_limits<std::uint32_t>::max()) {
    fail(path, "read", "GLB exceeds the 32-bit container length limit");
  }
  std::vector<std::byte> bytes(static_cast<std::size_t>(unsignedSize));
  input.seekg(0, std::ios::beg);
  if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
    fail(path, "read", "could not read complete GLB file");
  }
  const ByteSpan view(bytes.data(), bytes.size());
  if (readU32LE(view, 0) != kGlbMagic) fail(path, "container", "expected binary glTF (GLB) magic");
  if (readU32LE(view, 4) != 2) fail(path, "container", "only GLB version 2 is supported");
  if (readU32LE(view, 8) != bytes.size()) fail(path, "container", "GLB header length does not match file size");
  const auto jsonLength = static_cast<std::size_t>(readU32LE(view, 12));
  if (readU32LE(view, 16) != kJsonChunk || jsonLength > bytes.size() - 20) {
    fail(path, "container", "first GLB chunk must be a complete JSON chunk");
  }
  return bytes;
}

std::string parseJsonString(std::string_view json, std::size_t& cursor) {
  if (cursor >= json.size() || json[cursor] != '"') return {};
  ++cursor;
  std::string value;
  while (cursor < json.size()) {
    const char ch = json[cursor++];
    if (ch == '"') return value;
    if (ch != '\\') {
      value.push_back(ch);
      continue;
    }
    if (cursor >= json.size()) return {};
    const char escape = json[cursor++];
    switch (escape) {
      case '"': value.push_back('"'); break;
      case '\\': value.push_back('\\'); break;
      case '/': value.push_back('/'); break;
      case 'b': value.push_back('\b'); break;
      case 'f': value.push_back('\f'); break;
      case 'n': value.push_back('\n'); break;
      case 'r': value.push_back('\r'); break;
      case 't': value.push_back('\t'); break;
      case 'u':
        if (cursor + 4 > json.size()) return {};
        cursor += 4;
        value.push_back('?');
        break;
      default: return {};
    }
  }
  return {};
}

std::vector<std::string> requiredExtensions(std::string_view json) {
  std::vector<std::string> required;
  std::size_t cursor = 0;
  std::size_t objectDepth = 0;
  const auto skipWhitespace = [&] {
    while (cursor < json.size() && (json[cursor] == ' ' || json[cursor] == '\n' ||
           json[cursor] == '\r' || json[cursor] == '\t')) ++cursor;
  };
  while (cursor < json.size()) {
    const char ch = json[cursor];
    if (ch == '{') {
      ++objectDepth;
      ++cursor;
    } else if (ch == '}') {
      if (objectDepth != 0) --objectDepth;
      ++cursor;
    } else if (ch == '"') {
      const auto key = parseJsonString(json, cursor);
      if (objectDepth != 1 || key != "extensionsRequired") continue;
      skipWhitespace();
      if (cursor >= json.size() || json[cursor] != ':') continue;
      ++cursor;
      skipWhitespace();
      if (cursor >= json.size() || json[cursor] != '[') return {};
      ++cursor;
      for (;;) {
        skipWhitespace();
        if (cursor < json.size() && json[cursor] == ',') {
          ++cursor;
          continue;
        }
        if (cursor >= json.size() || json[cursor] == ']') return required;
        if (json[cursor] != '"') return {};
        auto extension = parseJsonString(json, cursor);
        if (extension.empty()) return {};
        required.push_back(std::move(extension));
      }
    } else {
      ++cursor;
    }
  }
  return required;
}

std::span<const std::byte> bufferData(const fastgltf::Asset& asset, std::size_t bufferIndex,
                                      const std::filesystem::path& path, std::string_view stage,
                                      std::string_view node) {
  if (bufferIndex >= asset.buffers.size()) fail(path, stage, "buffer index is out of range", node);
  const auto& source = asset.buffers[bufferIndex].data;
  return std::visit([&](const auto& value) -> ByteSpan {
    using T = std::decay_t<decltype(value)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::Array> || std::is_same_v<T, fastgltf::sources::Vector>) {
      return {value.bytes.data(), value.bytes.size()};
    } else if constexpr (std::is_same_v<T, fastgltf::sources::ByteView>) {
      return value.bytes;
    } else if constexpr (std::is_same_v<T, fastgltf::sources::URI>) {
      fail(path, stage, "external buffer URI is unsupported; embed binary buffers in the GLB", node);
    } else {
      fail(path, stage, "buffer data source was not loaded into CPU memory", node);
    }
  }, source);
}

ByteSpan checkedBufferView(const fastgltf::Asset& asset, std::size_t viewIndex,
                           const std::filesystem::path& path, std::string_view stage,
                           std::string_view node) {
  if (viewIndex >= asset.bufferViews.size()) fail(path, stage, "bufferView index is out of range", node);
  const auto& view = asset.bufferViews[viewIndex];
  const auto bytes = bufferData(asset, view.bufferIndex, path, stage, node);
  const auto& buffer = asset.buffers[view.bufferIndex];
  if (view.byteOffset > buffer.byteLength || view.byteLength > buffer.byteLength - view.byteOffset) {
    fail(path, stage, "bufferView byte range exceeds the buffer's declared byteLength", node);
  }
  if (view.byteOffset > bytes.size() || view.byteLength > bytes.size() - view.byteOffset) {
    fail(path, stage, "bufferView byte range exceeds its backing buffer", node);
  }
  return bytes.subspan(view.byteOffset, view.byteLength);
}

bool rangeFits(std::size_t offset, std::size_t count, std::size_t stride,
               std::size_t elementSize, std::size_t totalSize) {
  if (offset > totalSize) return false;
  if (count == 0) return true;
  if (stride < elementSize || elementSize > totalSize - offset) return false;
  const auto remaining = totalSize - offset - elementSize;
  return count - 1 <= remaining / stride;
}

void validateAccessor(const fastgltf::Asset& asset, std::size_t accessorIndex,
                      const std::filesystem::path& path, std::string_view stage,
                      std::string_view node) {
  if (accessorIndex >= asset.accessors.size()) fail(path, stage, "accessor index is out of range", node);
  const auto& accessor = asset.accessors[accessorIndex];
  if (accessor.type == fastgltf::AccessorType::Invalid || accessor.componentType == fastgltf::ComponentType::Invalid) {
    fail(path, stage, "accessor has an invalid type", node);
  }
  if (accessor.count > std::numeric_limits<std::uint32_t>::max()) {
    fail(path, stage, "accessor count exceeds the renderer's 32-bit vertex/index limit", node);
  }
  const auto elementSize = fastgltf::getElementByteSize(accessor.type, accessor.componentType);
  if (elementSize == 0) fail(path, stage, "accessor element has zero byte size", node);
  if (accessor.bufferViewIndex) {
    const auto viewBytes = checkedBufferView(asset, *accessor.bufferViewIndex, path, stage, node);
    const auto& view = asset.bufferViews[*accessor.bufferViewIndex];
    const auto stride = view.byteStride.value_or(elementSize);
    if (accessor.byteOffset % fastgltf::getComponentByteSize(accessor.componentType) != 0 ||
        !rangeFits(accessor.byteOffset, accessor.count, stride, elementSize, viewBytes.size())) {
      fail(path, stage, "accessor byte range/stride exceeds its bufferView", node);
    }
  } else if (!accessor.sparse && accessor.count != 0) {
    // A sparse-only accessor is legal and its unspecified base is all zero.
  }
  if (accessor.sparse) {
    const auto& sparse = *accessor.sparse;
    if (sparse.count > accessor.count) fail(path, stage, "sparse accessor count exceeds base accessor count", node);
    std::size_t indexSize = 0;
    switch (sparse.indexComponentType) {
      case fastgltf::ComponentType::UnsignedByte: indexSize = 1; break;
      case fastgltf::ComponentType::UnsignedShort: indexSize = 2; break;
      case fastgltf::ComponentType::UnsignedInt: indexSize = 4; break;
      default: fail(path, stage, "sparse accessor indices must be unsigned byte/short/int", node);
    }
    const auto indices = checkedBufferView(asset, sparse.indicesBufferView, path, stage, node);
    const auto values = checkedBufferView(asset, sparse.valuesBufferView, path, stage, node);
    if (!rangeFits(sparse.indicesByteOffset, sparse.count, indexSize, indexSize, indices.size()) ||
        !rangeFits(sparse.valuesByteOffset, sparse.count, elementSize, elementSize, values.size())) {
      fail(path, stage, "sparse accessor byte range exceeds its bufferView", node);
    }
    const auto sparseIndexBytes = indices.subspan(sparse.indicesByteOffset, sparse.count * indexSize);
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < sparse.count; ++i) {
      std::uint32_t value = 0;
      for (std::size_t b = 0; b < indexSize; ++b) {
        value |= std::uint32_t(std::to_integer<std::uint8_t>(sparseIndexBytes[i * indexSize + b])) << (8u * b);
      }
      if (value >= accessor.count || (i != 0 && value <= previous)) {
        fail(path, stage, "sparse accessor indices are unsorted, duplicated, or out of range", node);
      }
      previous = value;
    }
  }
}

const fastgltf::Accessor& getAccessor(const fastgltf::Asset& asset, std::size_t accessorIndex,
                                      fastgltf::AccessorType expectedType,
                                      const std::filesystem::path& path, std::string_view stage,
                                      std::string_view node) {
  validateAccessor(asset, accessorIndex, path, stage, node);
  const auto& accessor = asset.accessors[accessorIndex];
  if (accessor.type != expectedType) fail(path, stage, "accessor has the wrong vector type", node);
  return accessor;
}

bool isFloatComponent(fastgltf::ComponentType type) {
  return type == fastgltf::ComponentType::Float;
}

bool isFloatOrSignedNormalized(const fastgltf::Accessor& accessor) {
  if (accessor.componentType == fastgltf::ComponentType::Float) return !accessor.normalized;
  return accessor.normalized &&
         (accessor.componentType == fastgltf::ComponentType::Byte ||
          accessor.componentType == fastgltf::ComponentType::Short);
}

bool isFloatOrUnsignedNormalized(const fastgltf::Accessor& accessor) {
  if (accessor.componentType == fastgltf::ComponentType::Float) return !accessor.normalized;
  return accessor.normalized &&
         (accessor.componentType == fastgltf::ComponentType::UnsignedByte ||
          accessor.componentType == fastgltf::ComponentType::UnsignedShort);
}

std::vector<std::uint32_t> readIndices(const fastgltf::Asset& asset,
                                       const fastgltf::Primitive& primitive,
                                       std::size_t vertexCount,
                                       const std::filesystem::path& path,
                                       std::string_view node) {
  std::vector<std::uint32_t> indices;
  if (!primitive.indicesAccessor) {
    if (vertexCount % 3 != 0) fail(path, "indices", "non-indexed triangle vertex count is not divisible by three", node);
    indices.resize(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i) indices[i] = static_cast<std::uint32_t>(i);
    return indices;
  }
  const auto& accessor = getAccessor(asset, *primitive.indicesAccessor, fastgltf::AccessorType::Scalar,
                                     path, "indices", node);
  if (accessor.normalized || (accessor.componentType != fastgltf::ComponentType::UnsignedByte &&
                              accessor.componentType != fastgltf::ComponentType::UnsignedShort &&
                              accessor.componentType != fastgltf::ComponentType::UnsignedInt)) {
    fail(path, "indices", "indices must use an unnormalized unsigned byte/short/int accessor", node);
  }
  if (accessor.count == 0 || accessor.count % 3 != 0) {
    fail(path, "indices", "triangle index count must be a non-zero multiple of three", node);
  }
  indices.reserve(accessor.count);
  for (std::size_t i = 0; i < accessor.count; ++i) {
    const auto index = fastgltf::getAccessorElement<std::uint32_t>(asset, accessor, i);
    if (index >= vertexCount) fail(path, "indices", "index references a vertex outside POSITION accessor", node);
    indices.push_back(index);
  }
  return indices;
}

glm::vec3 finiteNormal(glm::vec3 candidate, glm::vec3 fallback) {
  const float lengthSquared = glm::dot(candidate, candidate);
  if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-16f) return fallback;
  return candidate / std::sqrt(lengthSquared);
}

std::vector<glm::vec3> generatedNormals(const std::vector<glm::vec3>& positions,
                                        const std::vector<std::uint32_t>& indices) {
  std::vector<glm::vec3> accumulated(positions.size(), glm::vec3(0.0f));
  for (std::size_t i = 0; i < indices.size(); i += 3) {
    const auto a = indices[i];
    const auto b = indices[i + 1];
    const auto c = indices[i + 2];
    const glm::vec3 face = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
    if (!std::isfinite(face.x) || !std::isfinite(face.y) || !std::isfinite(face.z)) continue;
    accumulated[a] += face;
    accumulated[b] += face;
    accumulated[c] += face;
  }
  for (auto& normal : accumulated) normal = finiteNormal(normal, glm::vec3(0.0f, 1.0f, 0.0f));
  return accumulated;
}
void flattenTrianglesForNormals(std::vector<glm::vec3>& positions,
                                std::vector<glm::vec3>& normals,
                                std::vector<glm::vec2>& texcoords,
                                std::vector<glm::uvec4>& joints,
                                std::vector<glm::vec4>& weights,
                                std::vector<std::uint32_t>& indices,
                                const std::filesystem::path& path,
                                std::string_view node) {
  if (indices.size() > kMaxResourceIndex) {
    fail(path, "NORMAL", "flat-normal vertex expansion exceeds 32-bit index range", node);
  }
  std::vector<glm::vec3> flatPositions;
  std::vector<glm::vec3> flatNormals;
  std::vector<glm::vec2> flatTexcoords;
  std::vector<glm::uvec4> flatJoints;
  std::vector<glm::vec4> flatWeights;
  std::vector<std::uint32_t> flatIndices;
  flatPositions.reserve(indices.size());
  flatNormals.reserve(indices.size());
  flatTexcoords.reserve(indices.size());
  flatJoints.reserve(indices.size());
  flatWeights.reserve(indices.size());
  flatIndices.reserve(indices.size());
  for (std::size_t triangle = 0; triangle < indices.size(); triangle += 3) {
    const auto a = indices[triangle];
    const auto b = indices[triangle + 1];
    const auto c = indices[triangle + 2];
    const auto faceNormal = finiteNormal(glm::cross(positions[b] - positions[a], positions[c] - positions[a]),
                                         glm::vec3(0.0f, 1.0f, 0.0f));
    for (std::size_t corner = 0; corner < 3; ++corner) {
      const auto sourceIndex = indices[triangle + corner];
      const auto outputIndex = static_cast<std::uint32_t>(flatPositions.size());
      flatPositions.push_back(positions[sourceIndex]);
      flatNormals.push_back(faceNormal);
      flatTexcoords.push_back(texcoords[sourceIndex]);
      flatJoints.push_back(joints[sourceIndex]);
      flatWeights.push_back(weights[sourceIndex]);
      flatIndices.push_back(outputIndex);
    }
  }
  positions = std::move(flatPositions);
  normals = std::move(flatNormals);
  texcoords = std::move(flatTexcoords);
  joints = std::move(flatJoints);
  weights = std::move(flatWeights);
  indices = std::move(flatIndices);
}

void generateTangentsWithSplits(std::vector<glm::vec3>& positions,
                                std::vector<glm::vec3>& normals,
                                std::vector<glm::vec2>& texcoords,
                                std::vector<glm::uvec4>& joints,
                                std::vector<glm::vec4>& weights,
                                std::vector<std::uint32_t>& indices,
                                std::vector<glm::vec4>& tangents,
                                const std::filesystem::path& path,
                                std::string_view node) {
  constexpr std::uint32_t kMissing = std::numeric_limits<std::uint32_t>::max();
  std::vector<std::array<std::uint32_t, 2>> variants(
      positions.size(), std::array<std::uint32_t, 2>{kMissing, kMissing});
  std::vector<glm::vec3> tangentSum(positions.size(), glm::vec3(0.0f));
  std::vector<glm::vec3> bitangentSum(positions.size(), glm::vec3(0.0f));
  std::vector<std::uint32_t> sourceVertex(positions.size());
  for (std::size_t i = 0; i < sourceVertex.size(); ++i) sourceVertex[i] = static_cast<std::uint32_t>(i);
  for (std::size_t triangle = 0; triangle < indices.size(); triangle += 3) {
    const std::array<std::uint32_t, 3> original{
        indices[triangle], indices[triangle + 1], indices[triangle + 2]};
    const auto a = original[0];
    const auto b = original[1];
    const auto c = original[2];
    const glm::vec3 edge1 = positions[b] - positions[a];
    const glm::vec3 edge2 = positions[c] - positions[a];
    const glm::vec2 uv1 = texcoords[b] - texcoords[a];
    const glm::vec2 uv2 = texcoords[c] - texcoords[a];
    const float determinant = uv1.x * uv2.y - uv1.y * uv2.x;
    if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-12f) continue;
    const float inverse = 1.0f / determinant;
    const glm::vec3 tangent = (edge1 * uv2.y - edge2 * uv1.y) * inverse;
    const glm::vec3 bitangent = (edge2 * uv1.x - edge1 * uv2.x) * inverse;
    if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) || !std::isfinite(tangent.z) ||
        !std::isfinite(bitangent.x) || !std::isfinite(bitangent.y) || !std::isfinite(bitangent.z)) continue;
    for (std::size_t corner = 0; corner < 3; ++corner) {
      const auto sourceIndex = sourceVertex[original[corner]];
      const glm::vec3 normal = normals[sourceIndex];
      glm::vec3 orthogonalTangent = tangent - normal * glm::dot(normal, tangent);
      const float tangentLength = glm::dot(orthogonalTangent, orthogonalTangent);
      if (!std::isfinite(tangentLength) || tangentLength < 1.0e-16f) continue;
      orthogonalTangent /= std::sqrt(tangentLength);
      const float orientation = glm::dot(glm::cross(normal, orthogonalTangent), bitangent);
      const std::size_t signSlot = orientation < 0.0f ? 1u : 0u;
      auto& remap = variants[sourceIndex][signSlot];
      if (remap == kMissing) {
        const auto otherSlot = 1u - signSlot;
        if (variants[sourceIndex][otherSlot] == kMissing) {
          remap = sourceIndex;
        } else {
          if (positions.size() >= kMaxResourceIndex) {
            fail(path, "TANGENT", "tangent handedness split exceeds 32-bit index range", node);
          }
          remap = static_cast<std::uint32_t>(positions.size());
          positions.push_back(positions[sourceIndex]);
          normals.push_back(normals[sourceIndex]);
          texcoords.push_back(texcoords[sourceIndex]);
          joints.push_back(joints[sourceIndex]);
          weights.push_back(weights[sourceIndex]);
          sourceVertex.push_back(sourceIndex);
          tangentSum.emplace_back(0.0f);
          bitangentSum.emplace_back(0.0f);
        }
      }
      indices[triangle + corner] = remap;
      tangentSum[remap] += orthogonalTangent;
      bitangentSum[remap] += bitangent;
    }
  }
  tangents.assign(positions.size(), glm::vec4(0.0f));
  for (std::size_t i = 0; i < positions.size(); ++i) {
    const glm::vec3 normal = normals[i];
    glm::vec3 tangent = tangentSum[i] - normal * glm::dot(normal, tangentSum[i]);
    const float lengthSquared = glm::dot(tangent, tangent);
    if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-16f) continue;
    tangent /= std::sqrt(lengthSquared);
    const float handedness = glm::dot(glm::cross(normal, tangent), bitangentSum[i]) < 0.0f ? -1.0f : 1.0f;
    tangents[i] = glm::vec4(tangent, handedness);
  }
}


bool finiteMatrix(const glm::mat4& matrix) {
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      if (!std::isfinite(matrix[column][row])) return false;
    }
  }
  return true;
}
bool affineMatrix(const glm::mat4& matrix) {
  constexpr float kTolerance = 1.0e-5f;
  return std::abs(matrix[0][3]) <= kTolerance && std::abs(matrix[1][3]) <= kTolerance &&
         std::abs(matrix[2][3]) <= kTolerance && std::abs(matrix[3][3] - 1.0f) <= kTolerance;
}

glm::mat4 nodeLocalMatrix(const fastgltf::Node& node) {
  if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
    const glm::vec3 translation(static_cast<float>(trs->translation[0]), static_cast<float>(trs->translation[1]),
                                static_cast<float>(trs->translation[2]));
    const glm::vec3 scale(static_cast<float>(trs->scale[0]), static_cast<float>(trs->scale[1]),
                          static_cast<float>(trs->scale[2]));
    const glm::quat rotation(static_cast<float>(trs->rotation[3]), static_cast<float>(trs->rotation[0]),
                             static_cast<float>(trs->rotation[1]), static_cast<float>(trs->rotation[2]));
    if (!std::isfinite(glm::dot(rotation, rotation)) || glm::dot(rotation, rotation) < 1.0e-16f) {
      return glm::mat4(0.0f);
    }
    const glm::mat4 translationMatrix = glm::translate(glm::mat4(1.0f), translation);
    const glm::mat4 rotationMatrix = glm::mat4_cast(glm::normalize(rotation));
    const glm::mat4 scaleMatrix = glm::scale(glm::mat4(1.0f), scale);
    return translationMatrix * rotationMatrix * scaleMatrix;
  }
  const auto& source = std::get<fastgltf::math::nmat4x4>(node.transform);
  glm::mat4 matrix(0.0f);
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      matrix[column][row] = static_cast<float>(
          source[static_cast<std::size_t>(column)][static_cast<std::size_t>(row)]);
    }
  }
  return matrix;
}

core::Transform nodeLocalTransform(const fastgltf::Node& node,
                                   const std::filesystem::path& path,
                                   std::string_view label) {
  const glm::mat4 matrix = nodeLocalMatrix(node);
  if (!finiteMatrix(matrix) || !affineMatrix(matrix)) {
    fail(path, "transform", "node local transform is non-finite or non-affine", label);
  }
  if (const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)) {
    core::Transform result;
    result.position = glm::vec3(static_cast<float>(trs->translation[0]),
                                static_cast<float>(trs->translation[1]),
                                static_cast<float>(trs->translation[2]));
    result.scale = glm::vec3(static_cast<float>(trs->scale[0]),
                             static_cast<float>(trs->scale[1]),
                             static_cast<float>(trs->scale[2]));
    const glm::quat rotation(static_cast<float>(trs->rotation[3]),
                             static_cast<float>(trs->rotation[0]),
                             static_cast<float>(trs->rotation[1]),
                             static_cast<float>(trs->rotation[2]));
    if (!std::isfinite(result.position.x) || !std::isfinite(result.position.y) ||
        !std::isfinite(result.position.z) || !std::isfinite(result.scale.x) ||
        !std::isfinite(result.scale.y) || !std::isfinite(result.scale.z) ||
        !std::isfinite(glm::dot(rotation, rotation)) ||
        glm::dot(rotation, rotation) < 1.0e-16f) {
      fail(path, "transform", "node TRS contains non-finite or degenerate values", label);
    }
    result.rotation = glm::normalize(rotation);
    return result;
  }
  glm::vec3 scale(1.0f);
  glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
  glm::vec3 translation(0.0f);
  glm::vec3 skew(0.0f);
  glm::vec4 perspective(0.0f, 0.0f, 0.0f, 1.0f);
  const auto finiteVec3 = [](const glm::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
  };
  if (!glm::decompose(matrix, scale, rotation, translation, skew, perspective) ||
      !finiteVec3(scale) || !finiteVec3(translation) || !finiteVec3(skew) ||
      !std::isfinite(perspective.x) || !std::isfinite(perspective.y) ||
      !std::isfinite(perspective.z) || !std::isfinite(perspective.w) ||
      !std::isfinite(glm::dot(rotation, rotation)) ||
      glm::dot(rotation, rotation) < 1.0e-16f ||
      glm::dot(skew, skew) > 1.0e-8f ||
      std::abs(perspective.x) > 1.0e-5f ||
      std::abs(perspective.y) > 1.0e-5f ||
      std::abs(perspective.z) > 1.0e-5f ||
      std::abs(perspective.w - 1.0f) > 1.0e-5f) {
    fail(path, "transform", "node matrix cannot be represented as TRS", label);
  }
  return {translation, glm::normalize(rotation), scale};
}

fastgltf::MimeType imageMimeType(const fastgltf::DataSource& source) {
  return std::visit([](const auto& value) -> fastgltf::MimeType {
    using T = std::decay_t<decltype(value)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::BufferView> ||
                  std::is_same_v<T, fastgltf::sources::URI> ||
                  std::is_same_v<T, fastgltf::sources::Array> ||
                  std::is_same_v<T, fastgltf::sources::Vector> ||
                  std::is_same_v<T, fastgltf::sources::ByteView> ||
                  std::is_same_v<T, fastgltf::sources::CustomBuffer>) return value.mimeType;
    return fastgltf::MimeType::None;
  }, source);
}

ByteSpan imageBytes(const fastgltf::Asset& asset, const fastgltf::Image& image,
                    const std::filesystem::path& path, std::string_view node,
                    std::size_t imageIndex) {
  const auto where = "image[" + std::to_string(imageIndex) + "]";
  return std::visit([&](const auto& source) -> ByteSpan {
    using T = std::decay_t<decltype(source)>;
    if constexpr (std::is_same_v<T, fastgltf::sources::Array> || std::is_same_v<T, fastgltf::sources::Vector>) {
      return {source.bytes.data(), source.bytes.size()};
    } else if constexpr (std::is_same_v<T, fastgltf::sources::ByteView>) {
      return source.bytes;
    } else if constexpr (std::is_same_v<T, fastgltf::sources::BufferView>) {
      return checkedBufferView(asset, source.bufferViewIndex, path, "image decode", node);
    } else if constexpr (std::is_same_v<T, fastgltf::sources::URI>) {
      fail(path, "image decode", "external image URI is unsupported; embed PNG/JPEG data in the GLB", node);
    } else {
      fail(path, "image decode", where + " has no decodable embedded/local image data", node);
    }
  }, image.data);
}

struct ImageKey final {
  std::size_t imageIndex = 0;
  render3d::ImageColorSpace colorSpace = render3d::ImageColorSpace::Linear;
  friend bool operator<(const ImageKey& a, const ImageKey& b) {
    return a.imageIndex < b.imageIndex || (a.imageIndex == b.imageIndex && a.colorSpace < b.colorSpace);
  }
};

struct Importer final {
  const std::filesystem::path sourcePath;
  const fastgltf::Asset& gltf;
  ModelData output;
  std::map<ImageKey, std::uint32_t> imageCache;
  std::map<std::size_t, std::uint32_t> materialCache;
  std::map<std::pair<std::size_t, std::size_t>, std::uint32_t> meshCache;

  Importer(const std::filesystem::path& originalPath, const std::filesystem::path& resolvedPath,
           const fastgltf::Asset& parsed)
      : sourcePath(originalPath), gltf(parsed) {
    output.source = resolvedPath;
  }

  std::uint32_t decodeImage(std::size_t imageIndex,
                            render3d::ImageColorSpace colorSpace,
                            std::string_view node) {
    if (imageIndex >= gltf.images.size()) fail(sourcePath, "image", "texture references an image index out of range", node);
    if (imageIndex > kMaxResourceIndex) {
      fail(sourcePath, "image", "image index exceeds the renderer's 32-bit resource range", node);
    }
    const ImageKey key{imageIndex, colorSpace};
    if (const auto found = imageCache.find(key); found != imageCache.end()) return found->second;
    const auto bytes = imageBytes(gltf, gltf.images[imageIndex], sourcePath, node, imageIndex);
    if (bytes.empty()) fail(sourcePath, "image decode", "embedded image has no data", node);
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
      fail(sourcePath, "image decode", "encoded image exceeds stb_image's input size limit", node);
    }
    const bool png = bytes.size() >= 8 && std::to_integer<std::uint8_t>(bytes[0]) == 0x89u &&
                     std::memcmp(bytes.data() + 1, "PNG\r\n\x1a\n", 7) == 0;
    const bool jpeg = bytes.size() >= 3 && std::to_integer<std::uint8_t>(bytes[0]) == 0xffu &&
                      std::to_integer<std::uint8_t>(bytes[1]) == 0xd8u &&
                      std::to_integer<std::uint8_t>(bytes[2]) == 0xffu;
    const auto mime = imageMimeType(gltf.images[imageIndex].data);
    if ((!png && !jpeg) || (mime != fastgltf::MimeType::None &&
                             ((mime == fastgltf::MimeType::PNG && !png) ||
                              (mime == fastgltf::MimeType::JPEG && !jpeg) ||
                              (mime != fastgltf::MimeType::PNG && mime != fastgltf::MimeType::JPEG)))) {
      fail(sourcePath, "image decode", "image must be a valid embedded PNG or JPEG", node);
    }
    int width = 0, height = 0, channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                             static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (!decoded) {
      const char* reason = stbi_failure_reason();
      fail(sourcePath, "image decode", "stb_image could not decode image[" + std::to_string(imageIndex) + "]: " +
           (reason ? reason : "unknown decoder error"), node);
    }
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(decoded, &stbi_image_free);
    if (width <= 0 || height <= 0 || std::uint64_t(width) * std::uint64_t(height) >
        std::numeric_limits<std::size_t>::max() / 4u) {
      fail(sourcePath, "image decode", "decoded image dimensions are invalid or overflow RGBA8 storage", node);
    }
    if (output.images.size() > kMaxResourceIndex) {
      fail(sourcePath, "image", "decoded image count exceeds the 32-bit resource range", node);
    }
    render3d::ImageData image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    const auto pixelBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    image.rgba8.resize(pixelBytes);
    std::memcpy(image.rgba8.data(), pixels.get(), pixelBytes);
    image.colorSpace = colorSpace;
    const auto resourceIndex = static_cast<std::uint32_t>(output.images.size());
    output.images.push_back(std::move(image));
    imageCache.emplace(key, resourceIndex);
    return resourceIndex;
  }

  std::uint32_t textureImage(const fastgltf::TextureInfo& info,
                             render3d::ImageColorSpace colorSpace,
                             std::string_view node,
                             std::size_t materialIndex,
                             std::string_view semantic) {
    if (info.texCoordIndex != 0) {
      fail(sourcePath, "material", "material[" + std::to_string(materialIndex) + "] " + std::string(semantic) +
           " texture requests TEXCOORD_" + std::to_string(info.texCoordIndex) + "; only UV0 is supported", node);
    }
    if (info.transform) {
      fail(sourcePath, "material", "KHR_texture_transform is not supported for material[" +
           std::to_string(materialIndex) + "] " + std::string(semantic), node);
    }
    if (info.textureIndex >= gltf.textures.size()) {
      fail(sourcePath, "material", "material[" + std::to_string(materialIndex) + "] " + std::string(semantic) +
           " texture index is out of range", node);
    }
    const auto& texture = gltf.textures[info.textureIndex];
    if (!texture.imageIndex) {
      fail(sourcePath, "material", "texture[" + std::to_string(info.textureIndex) +
           "] has no core PNG/JPEG image source (texture compression extensions are unsupported)", node);
    }
    return decodeImage(*texture.imageIndex, colorSpace, node);
  }

  std::uint32_t material(std::optional<std::size_t> materialIndex,
                         std::string_view node) {
    const std::size_t key = materialIndex.value_or(std::numeric_limits<std::size_t>::max());
    if (const auto found = materialCache.find(key); found != materialCache.end()) return found->second;
    if (materialIndex && *materialIndex > kMaxResourceIndex) {
      fail(sourcePath, "material", "material index exceeds the renderer's 32-bit resource range", node);
    }
    if (output.materials.size() > kMaxResourceIndex) {
      fail(sourcePath, "material", "material count exceeds the 32-bit resource range", node);
    }
    MaterialData result;
    if (!materialIndex) {
      result.metallic = 1.0f;
      result.roughness = 1.0f;
      result.doubleSided = false;
      const auto index = static_cast<std::uint32_t>(output.materials.size());
      output.materials.push_back(std::move(result));
      materialCache.emplace(key, index);
      return index;
    }
    if (*materialIndex >= gltf.materials.size()) {
      fail(sourcePath, "material", "primitive material index is out of range", node);
    }
    const auto& input = gltf.materials[*materialIndex];
    result.name = input.name;
    result.doubleSided = input.doubleSided;
    const std::string prefix = "material[" + std::to_string(*materialIndex) + "]";
    switch (input.alphaMode) {
      case fastgltf::AlphaMode::Opaque:
        result.alphaMode = render3d::AlphaMode::Opaque;
        break;
      case fastgltf::AlphaMode::Mask:
        result.alphaMode = render3d::AlphaMode::Mask;
        break;
      case fastgltf::AlphaMode::Blend:
        result.alphaMode = render3d::AlphaMode::Blend;
        break;
      default:
        fail(sourcePath, "material", prefix + " uses an unknown alpha mode", node);
    }
    result.alphaCutoff = static_cast<float>(input.alphaCutoff);
    const auto& pbr = input.pbrData;
    result.baseColor = glm::vec4(static_cast<float>(pbr.baseColorFactor[0]), static_cast<float>(pbr.baseColorFactor[1]),
                                 static_cast<float>(pbr.baseColorFactor[2]), static_cast<float>(pbr.baseColorFactor[3]));
    result.metallic = static_cast<float>(pbr.metallicFactor);
    result.roughness = static_cast<float>(pbr.roughnessFactor);
    result.emissive = glm::vec3(static_cast<float>(input.emissiveFactor[0]), static_cast<float>(input.emissiveFactor[1]),
                                static_cast<float>(input.emissiveFactor[2]));
    result.emissiveStrength = static_cast<float>(input.emissiveStrength);
    result.normalScale = 1.0f;
    result.occlusionStrength = 1.0f;
    const auto finite = [](float value) { return std::isfinite(value); };
    const auto inUnitRange = [&](float value) { return finite(value) && value >= 0.0f && value <= 1.0f; };
    if (!inUnitRange(result.baseColor.x) || !inUnitRange(result.baseColor.y) ||
        !inUnitRange(result.baseColor.z) || !inUnitRange(result.baseColor.w) ||
        !inUnitRange(result.metallic) || !inUnitRange(result.roughness) ||
        !inUnitRange(result.emissive.x) || !inUnitRange(result.emissive.y) ||
        !inUnitRange(result.emissive.z) || !finite(result.emissiveStrength) ||
        result.emissiveStrength < 0.0f ||
        !finite(result.alphaCutoff) || result.alphaCutoff < 0.0f ||
        result.alphaCutoff > 1.0f) {
      fail(sourcePath, "material", prefix + " contains non-finite or out-of-range PBR factors", node);
    }
    if (pbr.baseColorTexture) {
      result.baseColorImage = textureImage(*pbr.baseColorTexture, render3d::ImageColorSpace::SRGB,
                                           node, *materialIndex, "baseColor");
    }
    if (pbr.metallicRoughnessTexture) {
      result.metallicRoughnessImage = textureImage(*pbr.metallicRoughnessTexture, render3d::ImageColorSpace::Linear,
                                                   node, *materialIndex, "metallicRoughness");
    }
    if (input.normalTexture) {
      result.normalScale = static_cast<float>(input.normalTexture->scale);
      if (!finite(result.normalScale)) fail(sourcePath, "material", prefix + " normal scale is not finite", node);
      result.normalImage = textureImage(*input.normalTexture, render3d::ImageColorSpace::Linear,
                                        node, *materialIndex, "normal");
    }
    if (input.occlusionTexture) {
      result.occlusionStrength = static_cast<float>(input.occlusionTexture->strength);
      if (!finite(result.occlusionStrength) || result.occlusionStrength < 0.0f ||
          result.occlusionStrength > 1.0f) {
        fail(sourcePath, "material", prefix + " occlusion strength is outside [0,1]", node);
      }
      result.occlusionImage = textureImage(*input.occlusionTexture, render3d::ImageColorSpace::Linear,
                                           node, *materialIndex, "occlusion");
    }
    if (input.emissiveTexture) {
      result.emissiveImage = textureImage(*input.emissiveTexture, render3d::ImageColorSpace::SRGB,
                                          node, *materialIndex, "emissive");
    }
    const auto index = static_cast<std::uint32_t>(output.materials.size());
    output.materials.push_back(std::move(result));
    materialCache.emplace(key, index);
    return index;
  }

  std::uint32_t mesh(std::size_t meshIndex, std::size_t primitiveIndex,
                     std::string_view node) {
    const auto key = std::make_pair(meshIndex, primitiveIndex);
    if (const auto found = meshCache.find(key); found != meshCache.end()) return found->second;
    if (meshIndex >= gltf.meshes.size() || primitiveIndex >= gltf.meshes[meshIndex].primitives.size()) {
      fail(sourcePath, "mesh", "mesh or primitive index is out of range", node);
    }
    const auto& primitive = gltf.meshes[meshIndex].primitives[primitiveIndex];
    if (primitive.type != fastgltf::PrimitiveType::Triangles) {
      fail(sourcePath, "mesh", "mesh primitive mode is not TRIANGLES", node);
    }
    if (!primitive.targets.empty()) {
      fail(sourcePath, "mesh", "morph targets are unsupported; export a static mesh", node);
    }
    if (primitive.dracoCompression) {
      fail(sourcePath, "mesh", "KHR_draco_mesh_compression is unsupported; export uncompressed triangles", node);
    }
    const auto positionAttribute = primitive.findAttribute("POSITION");
    if (positionAttribute == primitive.attributes.end()) fail(sourcePath, "mesh", "primitive is missing POSITION", node);
    const auto& positionAccessor = getAccessor(gltf, positionAttribute->accessorIndex, fastgltf::AccessorType::Vec3,
                                               sourcePath, "POSITION", node);
    if (!isFloatComponent(positionAccessor.componentType) || positionAccessor.normalized) {
      fail(sourcePath, "POSITION", "positions must use unnormalized FLOAT components", node);
    }
    if (positionAccessor.count == 0) fail(sourcePath, "POSITION", "position accessor is empty", node);
    std::vector<glm::vec3> positions;
    positions.reserve(positionAccessor.count);
    for (std::size_t i = 0; i < positionAccessor.count; ++i) {
      const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec3>(gltf, positionAccessor, i);
      glm::vec3 position(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
      if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
        fail(sourcePath, "POSITION", "position accessor contains NaN or infinity", node);
      }
      positions.push_back(position);
    }
    auto indices = readIndices(gltf, primitive, positions.size(), sourcePath, node);
    std::vector<glm::vec3> normals;
    const auto normalAttribute = primitive.findAttribute("NORMAL");
    const bool normalsProvided = normalAttribute != primitive.attributes.end();
    if (normalsProvided) {
      const auto& accessor = getAccessor(gltf, normalAttribute->accessorIndex, fastgltf::AccessorType::Vec3,
                                         sourcePath, "NORMAL", node);
      if (accessor.count != positions.size() || !isFloatOrSignedNormalized(accessor)) {
        fail(sourcePath, "NORMAL", "normal accessor must match POSITION count and use FLOAT or normalized signed integer data", node);
      }
      normals.reserve(accessor.count);
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec3>(gltf, accessor, i);
        normals.emplace_back(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
        if (!std::isfinite(normals.back().x) || !std::isfinite(normals.back().y) ||
            !std::isfinite(normals.back().z)) {
          fail(sourcePath, "NORMAL", "normal accessor contains NaN or infinity", node);
        }
      }
      const auto generated = generatedNormals(positions, indices);
      for (std::size_t i = 0; i < normals.size(); ++i) normals[i] = finiteNormal(normals[i], generated[i]);
    }
    std::vector<glm::vec2> texcoords(positions.size(), glm::vec2(0.0f));
    const auto uvAttribute = primitive.findAttribute("TEXCOORD_0");
    if (uvAttribute != primitive.attributes.end()) {
      const auto& accessor = getAccessor(gltf, uvAttribute->accessorIndex, fastgltf::AccessorType::Vec2,
                                         sourcePath, "TEXCOORD_0", node);
      if (accessor.count != positions.size() || !isFloatOrUnsignedNormalized(accessor)) {
        fail(sourcePath, "TEXCOORD_0", "UV0 accessor must match POSITION count and use FLOAT or normalized integer data", node);
      }
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec2>(gltf, accessor, i);
        texcoords[i] = glm::vec2(static_cast<float>(value[0]), static_cast<float>(value[1]));
        if (!std::isfinite(texcoords[i].x) || !std::isfinite(texcoords[i].y)) {
          fail(sourcePath, "TEXCOORD_0", "UV accessor contains NaN or infinity", node);
        }
      }
    }
    std::vector<glm::uvec4> joints(positions.size(), glm::uvec4(0u));
    std::vector<glm::vec4> weights(positions.size(), glm::vec4(0.0f));
    const auto jointsAttribute = primitive.findAttribute("JOINTS_0");
    const auto weightsAttribute = primitive.findAttribute("WEIGHTS_0");
    if ((jointsAttribute == primitive.attributes.end()) !=
        (weightsAttribute == primitive.attributes.end())) {
      fail(sourcePath, "skin attributes", "JOINTS_0 and WEIGHTS_0 must be provided together", node);
    }
    for (const auto& attribute : primitive.attributes) {
      if ((attribute.name.starts_with("JOINTS_") && attribute.name != "JOINTS_0") ||
          (attribute.name.starts_with("WEIGHTS_") && attribute.name != "WEIGHTS_0")) {
        fail(sourcePath, "skin attributes", "only JOINTS_0 and WEIGHTS_0 are supported", node);
      }
    }
    if (jointsAttribute != primitive.attributes.end()) {
      const auto& jointAccessor = getAccessor(gltf, jointsAttribute->accessorIndex,
                                               fastgltf::AccessorType::Vec4,
                                               sourcePath, "JOINTS_0", node);
      if (jointAccessor.count != positions.size() || jointAccessor.normalized ||
          (jointAccessor.componentType != fastgltf::ComponentType::UnsignedByte &&
           jointAccessor.componentType != fastgltf::ComponentType::UnsignedShort)) {
        fail(sourcePath, "JOINTS_0",
             "joint indices must match POSITION and use unnormalized unsigned byte/short VEC4 data", node);
      }
      const auto& weightAccessor = getAccessor(gltf, weightsAttribute->accessorIndex,
                                                fastgltf::AccessorType::Vec4,
                                                sourcePath, "WEIGHTS_0", node);
      if (weightAccessor.count != positions.size() || !isFloatOrUnsignedNormalized(weightAccessor)) {
        fail(sourcePath, "WEIGHTS_0",
             "weights must match POSITION and use FLOAT or normalized unsigned integer VEC4 data", node);
      }
      for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto jointValue = fastgltf::getAccessorElement<fastgltf::math::fvec4>(gltf, jointAccessor, i);
        const auto weightValue = fastgltf::getAccessorElement<fastgltf::math::fvec4>(gltf, weightAccessor, i);
        glm::vec4 floatJoints(static_cast<float>(jointValue[0]), static_cast<float>(jointValue[1]),
                              static_cast<float>(jointValue[2]), static_cast<float>(jointValue[3]));
        weights[i] = glm::vec4(static_cast<float>(weightValue[0]), static_cast<float>(weightValue[1]),
                               static_cast<float>(weightValue[2]), static_cast<float>(weightValue[3]));
        if (!std::isfinite(floatJoints.x) || !std::isfinite(floatJoints.y) ||
            !std::isfinite(floatJoints.z) || !std::isfinite(floatJoints.w) ||
            glm::any(glm::lessThan(floatJoints, glm::vec4(0.0f))) ||
            glm::any(glm::greaterThan(floatJoints, glm::vec4(static_cast<float>(kMaxResourceIndex)))) ||
            !std::isfinite(weights[i].x) || !std::isfinite(weights[i].y) ||
            !std::isfinite(weights[i].z) || !std::isfinite(weights[i].w) ||
            glm::any(glm::lessThan(weights[i], glm::vec4(0.0f)))) {
          fail(sourcePath, "skin attributes", "joint indices or weights contain invalid values", node);
        }
        joints[i] = glm::uvec4(floatJoints);
        const float totalWeight = weights[i].x + weights[i].y + weights[i].z + weights[i].w;
        if (!std::isfinite(totalWeight)) {
          fail(sourcePath, "WEIGHTS_0", "influence weight sum is not finite", node);
        }
        if (totalWeight > 0.0f) weights[i] /= totalWeight;
        else weights[i] = glm::vec4(0.0f);
      }
    }
    if (!normalsProvided) {
      flattenTrianglesForNormals(positions, normals, texcoords, joints, weights, indices, sourcePath, node);
    }
    std::vector<glm::vec4> tangents(positions.size(), glm::vec4(0.0f));
    const auto tangentAttribute = primitive.findAttribute("TANGENT");
    if (normalsProvided && tangentAttribute != primitive.attributes.end()) {
      const auto& accessor = getAccessor(gltf, tangentAttribute->accessorIndex, fastgltf::AccessorType::Vec4,
                                         sourcePath, "TANGENT", node);
      if (accessor.count != positions.size() || !isFloatOrSignedNormalized(accessor)) {
        fail(sourcePath, "TANGENT", "tangent accessor must match POSITION count and use FLOAT or normalized signed integer data", node);
      }
      for (std::size_t i = 0; i < accessor.count; ++i) {
        const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec4>(gltf, accessor, i);
        glm::vec3 tangent(static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2]));
        const float handedness = static_cast<float>(value[3]);
        if (!std::isfinite(tangent.x) || !std::isfinite(tangent.y) || !std::isfinite(tangent.z) ||
            !std::isfinite(handedness) || std::abs(std::abs(handedness) - 1.0f) >= 0.01f) {
          fail(sourcePath, "TANGENT", "tangent accessor contains non-finite data or handedness other than +/-1", node);
        }
        tangent -= normals[i] * glm::dot(normals[i], tangent);
        tangent = finiteNormal(tangent, glm::vec3(0.0f));
        if (glm::dot(tangent, tangent) > 0.5f) {
          tangents[i] = glm::vec4(tangent, handedness < 0.0f ? -1.0f : 1.0f);
        }
      }
    } else {
      generateTangentsWithSplits(positions, normals, texcoords, joints, weights, indices, tangents,
                                 sourcePath, node);
    }
    if (output.primitives.size() > kMaxResourceIndex) {
      fail(sourcePath, "mesh", "primitive count exceeds the 32-bit resource range", node);
    }
    render3d::MeshData geometry;
    geometry.vertices.reserve(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
      render3d::Vertex vertex;
      vertex.position = positions[i];
      vertex.normal = normals[i];
      vertex.texCoord = texcoords[i];
      vertex.tangent = tangents[i];
      vertex.joints = joints[i];
      vertex.weights = weights[i];
      geometry.vertices.push_back(vertex);
    }
    geometry.indices = std::move(indices);
    PrimitiveData result;
    result.mesh = std::move(geometry);
    result.material = material(primitive.materialIndex, node);
    const auto& materialData = output.materials[result.material];
    if (primitive.findAttribute("TEXCOORD_0") == primitive.attributes.end() &&
        (materialData.baseColorImage || materialData.metallicRoughnessImage ||
         materialData.normalImage || materialData.emissiveImage ||
         materialData.occlusionImage)) {
      fail(sourcePath, "material", "textured material requires TEXCOORD_0, but this primitive has no UV0", node);
    }
    const auto resourceIndex = static_cast<std::uint32_t>(output.primitives.size());
    output.primitives.push_back(std::move(result));
    meshCache.emplace(key, resourceIndex);
    return resourceIndex;
  }

  void buildSkeletonAndNodes() {
    if (gltf.nodes.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(sourcePath, "hierarchy", "node count exceeds the skeleton's signed parent-index range");
    }
    output.skeleton.nodes.resize(gltf.nodes.size());
    output.nodes.resize(gltf.nodes.size());
    std::vector<std::int32_t> parents(gltf.nodes.size(), -1);
    for (std::size_t nodeIndex = 0; nodeIndex < gltf.nodes.size(); ++nodeIndex) {
      const auto& node = gltf.nodes[nodeIndex];
      const std::string label = nodeLabel(node, nodeIndex);
      output.nodes[nodeIndex].name = label;
      output.skeleton.nodes[nodeIndex].rest = nodeLocalTransform(node, sourcePath, label);
      for (const std::size_t child : node.children) {
        if (child >= gltf.nodes.size()) {
          fail(sourcePath, "hierarchy", "child node index is out of range", label);
        }
        if (parents[child] != -1) {
          fail(sourcePath, "hierarchy", "node has more than one parent", nodeLabel(gltf.nodes[child], child));
        }
        parents[child] = static_cast<std::int32_t>(nodeIndex);
      }
    }
    for (std::size_t i = 0; i < parents.size(); ++i) {
      output.skeleton.nodes[i].parent = parents[i];
    }

    std::vector<std::uint8_t> state(gltf.nodes.size(), 0u);
    const auto checkHierarchy = [&](const auto& self, std::size_t index) -> void {
      if (state[index] == 1u) {
        fail(sourcePath, "hierarchy", "cycle detected in node children", nodeLabel(gltf.nodes[index], index));
      }
      if (state[index] == 2u) return;
      state[index] = 1u;
      for (const auto child : gltf.nodes[index].children) self(self, child);
      state[index] = 2u;
    };
    for (std::size_t i = 0; i < gltf.nodes.size(); ++i) checkHierarchy(checkHierarchy, i);

    if (gltf.skins.size() > kMaxResourceIndex) {
      fail(sourcePath, "skin", "skin count exceeds the 32-bit resource range");
    }
    output.skeleton.skins.reserve(gltf.skins.size());
    for (std::size_t skinIndex = 0; skinIndex < gltf.skins.size(); ++skinIndex) {
      const auto& input = gltf.skins[skinIndex];
      const std::string label = input.name.empty() ? "skin[" + std::to_string(skinIndex) + "]" : input.name;
      if (input.joints.empty()) fail(sourcePath, "skin", "skin has no joints", label);
      if (input.joints.size() > kMaxResourceIndex) {
        fail(sourcePath, "skin", "joint count exceeds the 32-bit resource range", label);
      }
      render3d::Skin skin;
      skin.joints.reserve(input.joints.size());
      std::vector<bool> seen(gltf.nodes.size(), false);
      for (const std::size_t joint : input.joints) {
        if (joint >= gltf.nodes.size()) fail(sourcePath, "skin", "joint node index is out of range", label);
        if (seen[joint]) fail(sourcePath, "skin", "joint node is listed more than once", label);
        seen[joint] = true;
        skin.joints.push_back(static_cast<std::uint32_t>(joint));
      }
      if (input.inverseBindMatrices) {
        const auto& accessor = getAccessor(gltf, *input.inverseBindMatrices,
                                           fastgltf::AccessorType::Mat4,
                                           sourcePath, "inverse bind matrices", label);
        if (accessor.componentType != fastgltf::ComponentType::Float || accessor.normalized ||
            accessor.count != input.joints.size()) {
          fail(sourcePath, "inverse bind matrices",
               "accessor must contain one unnormalized FLOAT MAT4 per skin joint", label);
        }
        skin.inverseBindMatrices.reserve(accessor.count);
        for (std::size_t i = 0; i < accessor.count; ++i) {
          const auto value = fastgltf::getAccessorElement<fastgltf::math::fmat4x4>(gltf, accessor, i);
          glm::mat4 matrix(0.0f);
          for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 4; ++row) {
              matrix[static_cast<int>(column)][static_cast<int>(row)] =
                  static_cast<float>(value[column][row]);
            }
          }
          if (!finiteMatrix(matrix)) {
            fail(sourcePath, "inverse bind matrices", "matrix contains NaN or infinity", label);
          }
          skin.inverseBindMatrices.push_back(matrix);
        }
      }
      output.skeleton.skins.push_back(std::move(skin));
    }

    for (std::size_t nodeIndex = 0; nodeIndex < gltf.nodes.size(); ++nodeIndex) {
      const auto& node = gltf.nodes[nodeIndex];
      const std::string label = nodeLabel(node, nodeIndex);
      if (node.skinIndex && *node.skinIndex >= output.skeleton.skins.size()) {
        fail(sourcePath, "hierarchy", "node skin index is out of range", label);
      }
      if (node.skinIndex && !node.meshIndex) {
        fail(sourcePath, "hierarchy", "skinned node does not reference a mesh", label);
      }
      if (!node.meshIndex) continue;
      if (*node.meshIndex >= gltf.meshes.size()) {
        fail(sourcePath, "hierarchy", "node mesh index is out of range", label);
      }
      const auto& gltfMesh = gltf.meshes[*node.meshIndex];
      auto& modelNode = output.nodes[nodeIndex];
      modelNode.primitives.reserve(gltfMesh.primitives.size());
      for (std::size_t primitiveIndex = 0; primitiveIndex < gltfMesh.primitives.size(); ++primitiveIndex) {
        const auto& inputPrimitive = gltfMesh.primitives[primitiveIndex];
        const auto primitiveIndexOut = mesh(*node.meshIndex, primitiveIndex, label);
        PrimitiveInstance instance;
        instance.primitive = primitiveIndexOut;
        if (node.skinIndex) {
          const auto jointsAttribute = inputPrimitive.findAttribute("JOINTS_0");
          const auto weightsAttribute = inputPrimitive.findAttribute("WEIGHTS_0");
          if (jointsAttribute == inputPrimitive.attributes.end() ||
              weightsAttribute == inputPrimitive.attributes.end()) {
            fail(sourcePath, "skin attributes", "skinned primitive requires JOINTS_0 and WEIGHTS_0", label);
          }
          const auto& skin = output.skeleton.skins[*node.skinIndex];
          const auto& geometry = output.primitives[primitiveIndexOut].mesh;
          for (const auto& vertex : geometry.vertices) {
            for (int influence = 0; influence < 4; ++influence) {
              if (vertex.joints[influence] >= skin.joints.size()) {
                fail(sourcePath, "skin attributes", "vertex joint index is outside the node's skin", label);
              }
            }
          }
          instance.skin = static_cast<std::uint32_t>(*node.skinIndex);
        }
        modelNode.primitives.push_back(instance);
      }
    }
  }

  void importAnimations() {
    if (gltf.animations.size() > kMaxResourceIndex) {
      fail(sourcePath, "animations", "animation count exceeds the 32-bit resource range");
    }
    output.animations.reserve(gltf.animations.size());
    for (std::size_t animationIndex = 0; animationIndex < gltf.animations.size(); ++animationIndex) {
      const auto& source = gltf.animations[animationIndex];
      render3d::AnimationClip clip;
      clip.name = source.name.empty() ? "animation[" + std::to_string(animationIndex) + "]" : source.name;
      std::vector<std::pair<std::size_t, render3d::AnimationPath>> targets;
      for (const auto& sourceChannel : source.channels) {
        if (!sourceChannel.nodeIndex) {
          fail(sourcePath, "animations", "animation channel has no target node", clip.name);
        }
        const std::size_t node = *sourceChannel.nodeIndex;
        if (node >= output.skeleton.nodes.size()) {
          fail(sourcePath, "animations", "animation target node index is out of range", clip.name);
        }
        render3d::AnimationPath path;
        fastgltf::AccessorType valueType;
        switch (sourceChannel.path) {
          case fastgltf::AnimationPath::Translation:
            path = render3d::AnimationPath::Translation;
            valueType = fastgltf::AccessorType::Vec3;
            break;
          case fastgltf::AnimationPath::Rotation:
            path = render3d::AnimationPath::Rotation;
            valueType = fastgltf::AccessorType::Vec4;
            break;
          case fastgltf::AnimationPath::Scale:
            path = render3d::AnimationPath::Scale;
            valueType = fastgltf::AccessorType::Vec3;
            break;
          case fastgltf::AnimationPath::Weights:
            fail(sourcePath, "animations", "morph-weight animation channels are unsupported", clip.name);
          default:
            fail(sourcePath, "animations", "animation target path is invalid", clip.name);
        }
        if (std::find(targets.begin(), targets.end(), std::pair{node, path}) != targets.end()) {
          fail(sourcePath, "animations", "animation contains duplicate channels for one node property", clip.name);
        }
        targets.emplace_back(node, path);
        if (sourceChannel.samplerIndex >= source.samplers.size()) {
          fail(sourcePath, "animations", "animation channel sampler index is out of range", clip.name);
        }
        const auto& sampler = source.samplers[sourceChannel.samplerIndex];
        const auto& input = getAccessor(gltf, sampler.inputAccessor, fastgltf::AccessorType::Scalar,
                                        sourcePath, "animation input", clip.name);
        const auto& values = getAccessor(gltf, sampler.outputAccessor, valueType,
                                         sourcePath, "animation output", clip.name);
        const bool floatInput =
            input.componentType == fastgltf::ComponentType::Float && !input.normalized;
        const bool floatOutput =
            values.componentType == fastgltf::ComponentType::Float && !values.normalized;
        const bool normalizedRotationOutput =
            path == render3d::AnimationPath::Rotation && values.normalized &&
            (values.componentType == fastgltf::ComponentType::Byte ||
             values.componentType == fastgltf::ComponentType::UnsignedByte ||
             values.componentType == fastgltf::ComponentType::Short ||
             values.componentType == fastgltf::ComponentType::UnsignedShort);
        if (!floatInput || (!floatOutput && !normalizedRotationOutput)) {
          fail(sourcePath, "animations",
               "animation times must use unnormalized FLOAT and outputs must be FLOAT or normalized integer rotations",
               clip.name);
        }
        if (input.count == 0) fail(sourcePath, "animations", "animation sampler has no keyframes", clip.name);
        const std::size_t valuesPerKey =
            sampler.interpolation == fastgltf::AnimationInterpolation::CubicSpline ? 3u : 1u;
        if (input.count > std::numeric_limits<std::size_t>::max() / valuesPerKey ||
            values.count != input.count * valuesPerKey) {
          fail(sourcePath, "animations", "animation output count does not match sampler input/interpolation", clip.name);
        }
        render3d::AnimationChannel channel;
        channel.node = static_cast<std::uint32_t>(node);
        channel.path = path;
        switch (sampler.interpolation) {
          case fastgltf::AnimationInterpolation::Step:
            channel.interpolation = render3d::AnimationInterpolation::Step;
            break;
          case fastgltf::AnimationInterpolation::Linear:
            channel.interpolation = render3d::AnimationInterpolation::Linear;
            break;
          case fastgltf::AnimationInterpolation::CubicSpline:
            channel.interpolation = render3d::AnimationInterpolation::CubicSpline;
            break;
          default:
            fail(sourcePath, "animations", "animation sampler interpolation is invalid", clip.name);
        }
        channel.keys.reserve(input.count);
        float previousTime = -1.0f;
        for (std::size_t keyIndex = 0; keyIndex < input.count; ++keyIndex) {
          const float time = fastgltf::getAccessorElement<float>(gltf, input, keyIndex);
          if (!std::isfinite(time) || time < 0.0f ||
              (keyIndex != 0 && time <= previousTime)) {
            fail(sourcePath, "animations", "keyframe times must be finite, non-negative, and strictly increasing", clip.name);
          }
          previousTime = time;
          clip.duration = std::max(clip.duration, time);
          const auto readValue = [&](std::size_t index) {
            if (valueType == fastgltf::AccessorType::Vec3) {
              const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec3>(gltf, values, index);
              return glm::vec4(static_cast<float>(value[0]), static_cast<float>(value[1]),
                               static_cast<float>(value[2]), 0.0f);
            }
            const auto value = fastgltf::getAccessorElement<fastgltf::math::fvec4>(gltf, values, index);
            return glm::vec4(static_cast<float>(value[0]), static_cast<float>(value[1]),
                             static_cast<float>(value[2]), static_cast<float>(value[3]));
          };
          render3d::AnimationKey key;
          key.time = time;
          if (channel.interpolation == render3d::AnimationInterpolation::CubicSpline) {
            key.inTangent = readValue(keyIndex * 3u);
            key.value = readValue(keyIndex * 3u + 1u);
            key.outTangent = readValue(keyIndex * 3u + 2u);
          } else {
            key.value = readValue(keyIndex);
          }
          if (!std::isfinite(key.value.x) || !std::isfinite(key.value.y) ||
              !std::isfinite(key.value.z) || !std::isfinite(key.value.w) ||
              !std::isfinite(key.inTangent.x) || !std::isfinite(key.inTangent.y) ||
              !std::isfinite(key.inTangent.z) || !std::isfinite(key.inTangent.w) ||
              !std::isfinite(key.outTangent.x) || !std::isfinite(key.outTangent.y) ||
              !std::isfinite(key.outTangent.z) || !std::isfinite(key.outTangent.w)) {
            fail(sourcePath, "animations", "animation output contains NaN or infinity", clip.name);
          }
          channel.keys.push_back(key);
        }
        clip.channels.push_back(std::move(channel));
      }
      output.animations.push_back(std::move(clip));
    }
  }

  ModelData finish() {
    buildSkeletonAndNodes();
    importAnimations();
    std::vector<std::size_t> roots;
    if (gltf.defaultScene) {
      if (*gltf.defaultScene >= gltf.scenes.size()) {
        fail(sourcePath, "scene", "default scene index is out of range");
      }
      roots = gltf.scenes[*gltf.defaultScene].nodeIndices;
    } else if (!gltf.scenes.empty()) {
      roots = gltf.scenes.front().nodeIndices;
    } else {
      for (std::size_t i = 0; i < output.skeleton.nodes.size(); ++i) {
        if (output.skeleton.nodes[i].parent < 0) roots.push_back(i);
      }
    }
    std::vector<std::uint8_t> state(output.nodes.size(), 0u);
    const auto validateScene = [&](const auto& self, std::size_t index) -> void {
      if (index >= output.nodes.size()) fail(sourcePath, "scene", "scene references a node index out of range");
      if (state[index] != 0u) {
        fail(sourcePath, "scene", "scene root traversal references a node more than once",
             output.nodes[index].name);
      }
      state[index] = 1u;
      for (const auto child : gltf.nodes[index].children) self(self, child);
      state[index] = 2u;
    };
    for (const auto root : roots) {
      if (root >= output.nodes.size()) fail(sourcePath, "scene", "scene root node index is out of range");
      if (output.skeleton.nodes[root].parent >= 0) {
        fail(sourcePath, "scene", "scene root node also has a parent", output.nodes[root].name);
      }
      output.sceneRoots.push_back(static_cast<std::uint32_t>(root));
      validateScene(validateScene, root);
    }
    return std::move(output);
  }
};

}  // namespace

ModelData loadGlb(const std::filesystem::path& path) {
  if (path.empty()) fail(path, "input", "GLB path is empty");
  auto bytes = readFile(path);
  const ByteSpan sourceBytes(bytes.data(), bytes.size());
  const auto jsonLength = static_cast<std::size_t>(readU32LE(sourceBytes, 12));
  std::string_view json(reinterpret_cast<const char*>(bytes.data() + 20), jsonLength);
  while (!json.empty() && (json.back() == '\0' || json.back() == ' ' || json.back() == '\n' || json.back() == '\r' || json.back() == '\t')) {
    json.remove_suffix(1);
  }
  for (const auto& extension : requiredExtensions(json)) {
    if (extension != fastgltf::extensions::KHR_materials_emissive_strength) {
      fail(path, "extensions", "required extension '" + extension +
           "' is unsupported; supported required extension: KHR_materials_emissive_strength");
    }
  }
  std::error_code pathError;
  auto resolvedPath = std::filesystem::canonical(path, pathError);
  if (pathError) fail(path, "path", "could not resolve GLB path: " + pathError.message());
  auto dataResult = fastgltf::GltfDataBuffer::FromSpan(std::span<std::byte>(bytes.data(), bytes.size()));
  if (!dataResult) {
    fail(path, "fastgltf input", std::string(fastgltf::getErrorName(dataResult.error())) + ": " +
         std::string(fastgltf::getErrorMessage(dataResult.error())));
  }
  auto input = std::move(dataResult.get());
  const auto extensions = fastgltf::Extensions::KHR_materials_emissive_strength |
                          fastgltf::Extensions::KHR_texture_transform;
  fastgltf::Parser parser(extensions);
  const auto options = fastgltf::Options::None;
  auto parseResult = parser.loadGltfBinary(input, resolvedPath.parent_path(), options);
  if (!parseResult) {
    fail(path, "fastgltf parse", std::string(fastgltf::getErrorName(parseResult.error())) + ": " +
         std::string(fastgltf::getErrorMessage(parseResult.error())) +
         "; verify GLB 2.0 structure, required extensions, accessors, and referenced files");
  }
  auto parsed = std::move(parseResult.get());
  for (const auto& extension : parsed.extensionsRequired) {
    if (extension != fastgltf::extensions::KHR_materials_emissive_strength) {
      fail(path, "extensions", "required extension '" + extension +
           "' is unsupported; supported required extension: KHR_materials_emissive_strength");
    }
  }
  Importer importer(path, resolvedPath, parsed);
  return importer.finish();
}

UploadedModel uploadModel(render3d::Renderer& renderer, const ModelData& model) {
  if (model.nodes.size() != model.skeleton.nodes.size()) {
    fail(model.source, "upload", "node data and skeleton hierarchy have different lengths");
  }
  std::vector<render3d::TextureHandle> textures;
  textures.reserve(model.images.size());
  for (const auto& image : model.images) {
    textures.push_back(renderer.createTexture(image));
  }

  std::vector<render3d::MaterialHandle> materials;
  materials.reserve(model.materials.size());
  const auto textureFor = [&](std::optional<std::uint32_t> imageIndex,
                              std::string_view stage) -> render3d::TextureHandle {
    if (!imageIndex) return {};
    if (*imageIndex >= textures.size()) {
      fail(model.source, "upload", std::string(stage) + " image index is out of range");
    }
    return textures[*imageIndex];
  };
  for (const auto& material : model.materials) {
    render3d::MaterialDesc desc;
    desc.baseColor = material.baseColor;
    desc.metallic = material.metallic;
    desc.roughness = material.roughness;
    desc.emissive = material.emissive;
    desc.normalScale = material.normalScale;
    desc.occlusionStrength = material.occlusionStrength;
    desc.emissiveStrength = material.emissiveStrength;
    desc.alphaMode = material.alphaMode;
    desc.alphaCutoff = material.alphaCutoff;
    desc.doubleSided = material.doubleSided;
    desc.baseColorTexture = textureFor(material.baseColorImage, "base-color");
    desc.metallicRoughnessTexture = textureFor(material.metallicRoughnessImage, "metallic-roughness");
    desc.normalTexture = textureFor(material.normalImage, "normal");
    desc.emissiveTexture = textureFor(material.emissiveImage, "emissive");
    desc.occlusionTexture = textureFor(material.occlusionImage, "occlusion");
    materials.push_back(renderer.createMaterial(desc));
  }

  std::vector<render3d::MeshHandle> meshes;
  meshes.reserve(model.primitives.size());
  for (const auto& primitive : model.primitives) {
    meshes.push_back(renderer.createMesh(primitive.mesh));
  }

  UploadedModel uploaded;
  uploaded.skeleton = model.skeleton;
  uploaded.animations = model.animations;
  uploaded.nodeNames.reserve(model.nodes.size());
  for (const auto& node : model.nodes) uploaded.nodeNames.push_back(node.name);
  uploaded.materialNames.reserve(model.materials.size());
  for (const auto& material : model.materials) uploaded.materialNames.push_back(material.name);
  render3d::AnimationClip rest;
  auto restPose = render3d::sampleAnimation(uploaded.skeleton, rest, 0.0f, false);
  std::vector<std::vector<std::uint32_t>> children(uploaded.skeleton.nodes.size());
  for (std::size_t node = 0; node < uploaded.skeleton.nodes.size(); ++node) {
    const auto parent = uploaded.skeleton.nodes[node].parent;
    if (parent < -1 || (parent >= 0 &&
        static_cast<std::size_t>(parent) >= uploaded.skeleton.nodes.size())) {
      fail(model.source, "upload", "skeleton parent index is out of range", model.nodes[node].name);
    }
    if (parent >= 0) children[static_cast<std::size_t>(parent)].push_back(static_cast<std::uint32_t>(node));
  }

  std::vector<std::uint8_t> state(model.nodes.size(), 0u);
  const auto appendNode = [&](const auto& self, std::size_t node) -> void {
    if (node >= model.nodes.size()) fail(model.source, "upload", "scene root index is out of range");
    if (state[node] != 0u) {
      fail(model.source, "upload", "scene node appears more than once or hierarchy contains a cycle",
           model.nodes[node].name);
    }
    state[node] = 1u;
    for (const auto& instance : model.nodes[node].primitives) {
      if (instance.primitive >= meshes.size()) {
        fail(model.source, "upload", "node primitive index is out of range", model.nodes[node].name);
      }
      const auto& primitive = model.primitives[instance.primitive];
      if (primitive.material >= materials.size()) {
        fail(model.source, "upload", "primitive material index is out of range", model.nodes[node].name);
      }
      render3d::SceneObject object;
      object.mesh = meshes[instance.primitive];
      object.material = materials[primitive.material];
      object.transform = restPose.nodeWorldMatrices[node];
      object.name = model.nodes[node].name;
      ObjectBinding binding;
      binding.node = static_cast<std::uint32_t>(node);
      binding.skin = instance.skin;
      binding.material = primitive.material;
      if (binding.skin != kNoIndex) {
        object.joints = render3d::jointPalette(uploaded.skeleton, restPose, binding.skin, binding.node);
      }
      uploaded.objects.push_back(std::move(object));
      uploaded.bindings.push_back(binding);
    }
    for (const auto child : children[node]) self(self, child);
    state[node] = 2u;
  };
  for (const auto root : model.sceneRoots) {
    if (root >= model.nodes.size()) fail(model.source, "upload", "scene root node index is out of range");
    if (uploaded.skeleton.nodes[root].parent >= 0) {
      fail(model.source, "upload", "scene root node has a parent", model.nodes[root].name);
    }
    appendNode(appendNode, root);
  }
  uploaded.restNodeWorldMatrices = std::move(restPose.nodeWorldMatrices);
  return uploaded;
}

void applyPose(UploadedModel& model, const render3d::SkeletonPose& pose,
               const glm::mat4& actorWorld) {
  if (model.objects.size() != model.bindings.size()) {
    throw std::invalid_argument("uploaded model object bindings do not match its objects");
  }
  if (pose.nodeWorldMatrices.size() != model.skeleton.nodes.size() ||
      pose.localTransforms.size() != model.skeleton.nodes.size()) {
    throw std::invalid_argument("animation pose does not match uploaded model hierarchy");
  }
  for (std::size_t i = 0; i < model.objects.size(); ++i) {
    const auto& binding = model.bindings[i];
    model.objects[i].transform = render3d::meshWorldMatrix(pose, binding.node, actorWorld);
    if (binding.skin == kNoIndex) {
      model.objects[i].joints.clear();
    } else {
      model.objects[i].joints = render3d::jointPalette(model.skeleton, pose,
                                                       binding.skin, binding.node);
    }
  }
}

void applyAnimation(UploadedModel& model, std::size_t animationIndex,
                    float playPosition, bool loop, const glm::mat4& actorWorld) {
  if (animationIndex >= model.animations.size()) {
    throw std::out_of_range("animation index is outside uploaded model clips");
  }
  const auto pose = render3d::sampleAnimation(model.skeleton, model.animations[animationIndex],
                                               playPosition, loop);
  applyPose(model, pose, actorWorld);
}

}  // namespace wyrm::assets
